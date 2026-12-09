#include "config.hpp"
#include "handlers.hpp"
#include "server.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <getopt.h>
#include <iostream>
#include <netinet/in.h>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <variant>
#include <vector>

using namespace net;
using namespace std;

// ============================================================================
// 选项表：解析、--help、--dump-config 三者都从这一张表生成。
// 加一个选项只改表，不用动 switch、帮助文案和打印配置。
// ============================================================================

// 指向 ServerConfig 数值字段的成员指针（三种宽度 + bool 开关）
using FieldRef = variant<uint16_t ServerConfig::*,
                         size_t   ServerConfig::*,
                         int      ServerConfig::*,
                         bool     ServerConfig::*>;

enum class Arg : uint8_t {
    Num,    // 需要参数，按 lo..hi 校验
    Str,    // 需要参数，按字符串规则校验（目前只有 bind_addr）
    Flag,   // 无参数，把 bool 字段置 true
    Mode    // 无参数，执行一个动作（help / version / dump-config）
};

struct OptSpec {
    const char* name;        // 长选项名
    char        sn;          // 短选项字符，0 = 无
    Arg         arg;
    const char* dump_name;   // --dump-config 里的字段名；nullptr = 不进配置输出
    const char* help;
    unsigned long lo, hi;    // 仅 Arg::Num 有效
    FieldRef    field;       // 仅 Num / Flag 有效
    void      (*act)();      // 仅 Mode 有效
    std::string ServerConfig::* str_field = nullptr;   // 仅 Str 有效
};

static bool        g_dump  = false;
static const char* g_prog  = "";

static void usage(const char* prog);

static void act_dump()    { g_dump = true; }
static void act_help()    { usage(g_prog); exit(0); }
static void act_version() { printf("%s %s\n", g_prog, kVersion); exit(0); }

static const OptSpec kOpts[] = {
    {"bind-addr",    'a', Arg::Str,  "bind_addr",       "监听地址（点分十进制 IPv4，0.0.0.0=全部网卡）", 0,      0,        FieldRef{},                    nullptr,  &ServerConfig::bind_addr},
    {"port",         'p', Arg::Num,  "port",            "监听端口",                    1,       65535,    &ServerConfig::port,           nullptr},
    {"backlog",      'b', Arg::Num,  "backlog",         "listen 队列长度",              1,       65535,    &ServerConfig::backlog,        nullptr},
    {"high-water",   0,   Arg::Num,  "send_high_water", "单连接发送缓冲高水位（字节，0=关闭）", 0,       1UL << 30, &ServerConfig::send_high_water, nullptr},
    {"global-send-budget", 0, Arg::Num, "global_send_budget", "所有连接待发字节总和上限（字节，0=关闭）", 0, 1UL << 30, &ServerConfig::global_send_budget, nullptr},
    {"max-conn",     0,   Arg::Num,  "max_connections", "并发连接上限（0=不限制；非 0 时按 RLIMIT_NOFILE 收敛）", 0, 1000000,  &ServerConfig::max_connections, nullptr},
    {"idle-timeout", 0,   Arg::Num,  "idle_timeout",    "空闲连接超时（秒，0=关闭）",     0,       86400,    &ServerConfig::idle_timeout,   nullptr},
    {"timer-tick",   0,   Arg::Num,  "timer_tick",      "空闲扫描/统计周期（秒，超时与统计最多滞后一个周期）", 1,  3600,     &ServerConfig::timer_tick,     nullptr},
    {"drain-ms",      0,   Arg::Num,  "drain_ms",        "停机排空总预算（毫秒，0=不排空，直接关闭）", 0, 10000, &ServerConfig::drain_ms, nullptr},
    {"read-budget",  0,   Arg::Num,  "read_budget",     "单次读事件最多处理帧数（0=不限，防单连接饿死其它连接）", 0, 1000000, &ServerConfig::read_budget, nullptr},
    {"stats-interval", 0, Arg::Num,  "stats_interval",  "每 N 秒打印一行连接/丢弃/发送缓冲统计（0=关闭）", 0, 86400, &ServerConfig::stats_interval, nullptr},
    {"tcp-nodelay",  0,   Arg::Flag, "tcp_nodelay",     "对新连接设置 TCP_NODELAY（关闭 Nagle）", 0, 0, &ServerConfig::tcp_nodelay, nullptr},
    {"verbose",      0,   Arg::Flag, "verbose",         "打印逐包日志",                 0,       0,        &ServerConfig::verbose,        nullptr},
    {"dump-config",  0,   Arg::Mode, nullptr,           "打印启动时会生效的配置（max-conn 已按 RLIMIT 收敛）后退出", 0, 0, FieldRef{}, act_dump},
    {"help",         'h', Arg::Mode, nullptr,           "显示本帮助",                   0,       0,        FieldRef{},                    act_help},
    {"version",      'v', Arg::Mode, nullptr,           "显示版本",                     0,       0,        FieldRef{},                    act_version},
};

static constexpr size_t kOptCount = sizeof(kOpts) / sizeof(kOpts[0]);

// 整串必须被消费完且落在 [lo, hi]；只收纯数字，拒绝 "12abc"、"-5"、" 22"、"+22"、溢出
static bool parse_num(const char* text, unsigned long low, unsigned long high, unsigned long& out) {
    if(!text || !*text) return false;
    for(const char* p = text; *p; ++p)
        if(*p < '0' || *p > '9') return false;
    errno = 0;
    char* end = nullptr;
    unsigned long v = strtoul(text, &end, 10);
    if(end == text || *end != '\0' || errno == ERANGE || v < low || v > high) return false;
    out = v;
    return true;
}

// 只收点分十进制 IPv4：inet_pton 会拒绝 "localhost"、"256.1.1.1"、"1.2.3"、"1.2.3.4 "。
// 在这里拦掉，地址写错就是命令行错误（exit 2），不会拖到 bind 才变成运行期异常。
static bool is_ipv4_literal(const char* text) {
    struct in_addr a{};
    return text && ::inet_pton(AF_INET, text, &a) == 1;
}

// --max-conn 是应用层上限，真正的天花板是 RLIMIT_NOFILE。不收敛的话，配 10000、ulimit 1024
// 时启动照样成功，之后每条新连接 accept 后立刻被丢掉，现场表现是"能连上但不回显"且日志全静默
// （实测见 PITFALLS 第 24 条）。这里把上限压到 fd 能支撑的范围，并明确告警。
// 返回 false 表示 fd 上限小到连服务都起不来，main 按命令行错误退出。
static bool apply_fd_limit(ServerConfig& cfg) {
    struct rlimit rl{};
    if(::getrlimit(RLIMIT_NOFILE, &rl) < 0) {
        cerr << "[Main] 警告: getrlimit(RLIMIT_NOFILE) 失败（" << std::strerror(errno)
             << "），--max-conn 不按 fd 上限收敛\n";
        return true;
    }
    if(rl.rlim_cur == RLIM_INFINITY) return true;

    // 这里收敛用的是软限制 rlim_cur（进程当前实际可用的 fd 数），不是 rlim_max。
    const auto soft   = static_cast<unsigned long long>(rl.rlim_cur);
    const auto usable = soft > kFdReserve ? soft - kFdReserve : 0ULL;

    if(cfg.max_connections == 0) {   // 不限制：仍受 fd 约束，至少把真实天花板说清楚
        cerr << "[Main] 提示: --max-conn 0（不限制）仍受 RLIMIT_NOFILE=" << soft
             << " 约束，实际并发连接上限约 " << usable << "\n";
        return true;
    }
    if(static_cast<unsigned long long>(cfg.max_connections) <= usable) return true;
    if(usable < 8) {
        cerr << "[Main] 错误: RLIMIT_NOFILE=" << soft << " 太小（预留 " << kFdReserve
             << " 个描述符后不足 8 个），请先 ulimit -n 再启动\n";
        return false;
    }
    cerr << "[Main] 警告: --max-conn " << cfg.max_connections << " 超过 fd 上限，按 RLIMIT_NOFILE="
         << soft << " 收敛为 " << usable << "（预留 " << kFdReserve
         << " 个给 epoll/eventfd/监听/定时器/预留 fd）\n";
    cfg.max_connections = static_cast<std::size_t>(usable);
    return true;
}

static unsigned long field_get(const ServerConfig& cfg, const FieldRef& f) {
    return visit([&cfg](auto m) -> unsigned long { return static_cast<unsigned long>(cfg.*m); }, f);
}

static void field_set(ServerConfig& cfg, const FieldRef& f, unsigned long v) {
    visit([&cfg, v](auto m) { cfg.*m = static_cast<remove_reference_t<decltype(cfg.*m)>>(v); }, f);
}

static bool field_is_bool(const FieldRef& f) {
    return holds_alternative<bool ServerConfig::*>(f);
}

// 长选项的 val：有短选项就用短字符，否则用 1000+下标；两种都从同一张表查回来
static bool takes_value(Arg a) { return a == Arg::Num || a == Arg::Str; }

static vector<struct option> build_long_opts() {
    vector<struct option> out;
    out.reserve(kOptCount + 1);
    for(size_t i = 0; i < kOptCount; ++i)
        out.push_back({kOpts[i].name,
                       takes_value(kOpts[i].arg) ? required_argument : no_argument,
                       nullptr,
                       kOpts[i].sn ? static_cast<int>(kOpts[i].sn)
                                   : 1000 + static_cast<int>(i)});
    out.push_back({nullptr, 0, nullptr, 0});
    return out;
}

static string build_short_opts() {
    string out;
    for(const auto& o : kOpts) {
        if(!o.sn) continue;
        out += o.sn;
        if(takes_value(o.arg)) out += ':';
    }
    return out;
}

static const OptSpec* spec_by_val(int c) {
    for(size_t i = 0; i < kOptCount; ++i) {
        int v = kOpts[i].sn ? static_cast<int>(kOpts[i].sn) : 1000 + static_cast<int>(i);
        if(v == c) return &kOpts[i];
    }
    return nullptr;
}

// 左列只有 ASCII（选项名由本文件的表决定），按字节数算列宽即可
static void usage(const char* prog) {
    const ServerConfig d;   // 默认值直接来自 ServerConfig，帮助里显示的就是真值
    const size_t kNarrow = 26;

    printf("用法: %s [选项]\n", prog);
    for(const auto& o : kOpts) {
        string left = "  ";
        if(o.sn) { left += '-'; left += o.sn; left += ", "; }
        else     { left += "    "; }
        left += "--";
        left += o.name;
        if(o.arg == Arg::Num)      left += " <n>";
        else if(o.arg == Arg::Str) left += " <ip>";

        string right = o.help;
        if(o.arg == Arg::Num) {
            char def[64];
            snprintf(def, sizeof(def), "（默认 %lu）", field_get(d, o.field));
            right += def;
        } else if(o.arg == Arg::Str) {
            right += "（默认 " + (d.*o.str_field) + "）";
        }
        size_t lw = left.size();
        printf("%s%s%s\n", left.c_str(),
               string(lw < kNarrow ? kNarrow - lw : 1, ' ').c_str(), right.c_str());
    }
    printf("\n编译期常量只有三个，改它们才需要重编译：\n");
    printf("  NET_MAX_BODY_LEN(%zu) / NET_EVENTS_MAX(%zu) / NET_READ_BUF_SIZE(%zu)\n",
           kMaxBodyLen, kEventsMax, kReadBufSize);
    printf("  覆盖方式: make NET_MAX_BODY_LEN=4096，或写进 config.local.mk 后 make\n");
}

static void dump_config(const ServerConfig& cfg) {
    size_t w = 0;
    for(const auto& o : kOpts)
        if(o.dump_name) w = max(w, strlen(o.dump_name));

    printf("# 运行期配置（命令行可覆盖；取值含义与 0 的语义见 --help）\n");
    for(const auto& o : kOpts) {
        if(!o.dump_name) continue;
        if(o.arg == Arg::Str)
            printf("%-*s = %s\n", static_cast<int>(w), o.dump_name, (cfg.*o.str_field).c_str());
        else if(field_is_bool(o.field))
            printf("%-*s = %s\n", static_cast<int>(w), o.dump_name,
                   field_get(cfg, o.field) ? "true" : "false");
        else
            printf("%-*s = %lu\n", static_cast<int>(w), o.dump_name, field_get(cfg, o.field));
    }
    printf("# 编译期常量（需要重编译才能改）\n");
    printf("%-*s = %zu\n", static_cast<int>(w), "kMaxBodyLen",     kMaxBodyLen);
    printf("%-*s = %zu\n", static_cast<int>(w), "kEventsMax",      kEventsMax);
    printf("%-*s = %zu\n", static_cast<int>(w), "kReadBufSize",    kReadBufSize);
    printf("%-*s = %zu\n", static_cast<int>(w), "kBufferInitSize", kBufferInitSize);
}

// 信号处理里只能碰 async-signal-safe 的东西：stop() 内部只有 atomic store + write(eventfd)。
// g_server 必须在 server 对象析构前清空，否则 catch 路径下晚到的信号会打到野指针上。
// 用 lock-free atomic 而不是裸指针：POSIX 只允许 volatile sig_atomic_t，
// C++ 额外允许无锁 atomic 在信号处理里读写，裸指针读写严格来说不在允许范围内。
static std::atomic<EpollServer*> g_server{nullptr};
static_assert(std::atomic<EpollServer*>::is_always_lock_free,
              "信号处理里访问 g_server 要求无锁 atomic");

static void on_signal(int) {
    if(auto* s = g_server.load(std::memory_order_relaxed)) s->stop();
}

int main(int argc, char* argv[]) {
    ServerConfig cfg;
    g_prog = argv[0];

    // 前导 ':' 让缺参数返回 ':'（而不是 '?'），这样缺参数与未知选项能分开报
    const string short_opts = ":" + build_short_opts();
    vector<struct option> long_opts = build_long_opts();

    opterr = 0;   // 关掉 getopt 自带报错，统一中文输出
    int c = 0;
    while((c = getopt_long(argc, argv, short_opts.c_str(), long_opts.data(), nullptr)) != -1) {
        if(c == ':') {
            // 长选项缺参数时 optopt 是 1000+下标，直接转 char 会打出乱码，
            // 所以报命令行里的原始 token 而不是 optopt
            cerr << "错误: 选项 " << ((optind > 0) ? argv[optind - 1] : argv[0])
                 << " 缺少参数\n";
            return 2;
        }
        const OptSpec* spec = spec_by_val(c);
        if(!spec) {
            const char* bad = (optind > 1) ? argv[optind - 1] : argv[0];
            cerr << "错误: 无法识别的选项 \"" << bad << "\"（--help 查看支持项）\n";
            return 2;
        }
        switch(spec->arg) {
        case Arg::Num: {
            unsigned long v = 0;
            if(!parse_num(optarg, spec->lo, spec->hi, v)) {
                cerr << "错误: --" << spec->name << " 必须是 " << spec->lo << "~"
                     << spec->hi << " 的整数，收到 \"" << (optarg ? optarg : "") << "\"\n";
                return 2;
            }
            field_set(cfg, spec->field, v);
            break;
        }
        case Arg::Str:
            if(!is_ipv4_literal(optarg)) {
                cerr << "错误: --" << spec->name << " 需要点分十进制 IPv4 地址，收到 \""
                     << (optarg ? optarg : "") << "\"\n";
                return 2;
            }
            cfg.*spec->str_field = optarg;
            break;
        case Arg::Flag:
            field_set(cfg, spec->field, 1);
            break;
        case Arg::Mode:
            if(spec->act) spec->act();   // help / version 在这里直接退出
            break;
        }
    }
    if(optind < argc) {
        cerr << "错误: 不支持的参数 \"" << argv[optind]
             << "\"，参数请用选项形式（--help 查看）\n";
        return 2;
    }

    // max-conn 的 RLIMIT 收敛是启动行为的一部分：dump 必须显示启动时真正生效的值。
    // 旧顺序先 dump 后收敛，现场会看到 1000000 而进程实际只允许 10224。
    if(!apply_fd_limit(cfg)) return 2;

    // dump 要能打印"当前这套参数原样"，包括不合法的组合：它的用途就是排查配置，
    // 放在高水位交叉校验之后会让 --high-water 100 --dump-config 直接报错退出，什么都看不到。
    if(g_dump) {
        dump_config(cfg);
        return 0;
    }

    // 高水位小于一帧时，每条连接发第一帧就会被判定为慢客户端断开（实测：发 1 帧即 EOF）。
    // 这种配置只会让人以为"服务端随机断连"，启动前直接拦掉。
    const unsigned long one_frame = FrameCodec::HEADER_SIZE + kMaxBodyLen;
    if(cfg.send_high_water > 0 && cfg.send_high_water < one_frame) {
        cerr << "错误: --high-water 必须为 0（关闭）或至少 " << one_frame
             << "（一帧大小 = 8 字节头 + " << kMaxBodyLen << " 字节 body），收到 "
             << cfg.send_high_water << "\n";
        return 2;
    }
    if(cfg.global_send_budget > 0 && cfg.global_send_budget < one_frame) {
        cerr << "错误: --global-send-budget 必须为 0（关闭）或至少 " << one_frame
             << "（一帧大小），收到 " << cfg.global_send_budget << "\n";
        return 2;
    }

    // 理论最坏待发内存：用户态 2×高水位（几何扩容）+ 内核发送队列估算。
    // 默认 10000 × (2 MiB + 4 MiB) ≈ 58 GiB，超过物理内存时只能靠空闲回收/高水位兜底。
    // 这不是常驻值，但配置时应该看得见。
    if(cfg.max_connections > 0 && cfg.send_high_water > 0) {
        struct sysinfo si{};
        const unsigned long long per_conn =
            2ULL * static_cast<unsigned long long>(cfg.send_high_water) + kKernelSendBufEstimate;
        const unsigned long long worst =
            per_conn * static_cast<unsigned long long>(cfg.max_connections);
        if(::sysinfo(&si) == 0) {
            const unsigned long long total =
                static_cast<unsigned long long>(si.totalram) * si.mem_unit;
            cout << "[Main] 提示: 理论最坏待发内存 ≈ " << (worst >> 20) << " MiB（"
                 << cfg.max_connections << " × (2×high_water + 内核队列估算 "
                 << (kKernelSendBufEstimate >> 20) << " MiB)），物理内存 "
                 << (total >> 20) << " MiB";
            if(worst > total) cout << "；超过物理内存时依赖空闲回收与高水位";
            cout << "\n";
        }
    }

    // 对端提前关闭时 write/send 的默认动作是 SIGPIPE 杀进程。
    // 数据面已经用 MSG_NOSIGNAL 兜住，这里再关一次是为了将来新增写路径时不会踩坑。
    signal(SIGPIPE, SIG_IGN);

    try {
        cout << "[Main] 正在启动单线程 EpollServer，监听 " << cfg.bind_addr << ":" << cfg.port
             << "，backlog=" << cfg.backlog
             << "，max_conn=" << cfg.max_connections
             << "，high_water=" << cfg.send_high_water
             << "，global_send_budget=" << cfg.global_send_budget
             << "，idle_timeout=" << cfg.idle_timeout << "s"
             << "，tick=" << cfg.timer_tick << "s"
             << "，drain=" << cfg.drain_ms << "ms"
             << "，read_budget=" << cfg.read_budget
             << "，stats=" << cfg.stats_interval << "s"
             << "，tcp_nodelay=" << (cfg.tcp_nodelay ? "on" : "off") << endl;
        // 业务在这里注入：换 handler 即可换业务，Server 本身不用改
        EpollServer server(cfg, EchoHandler{});
        g_server = &server;

        struct sigaction sa{};
        sa.sa_handler = on_signal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        sigaction(SIGINT, &sa, nullptr);
        sigaction(SIGTERM, &sa, nullptr);

        server.run();
        // run() 返回后 server 马上析构，此时若再来一个信号，on_signal 会拿到野指针
        g_server = nullptr;
        cout << "[Main] 已退出。" << endl;
    } catch (const exception& e) {
        g_server = nullptr;   // server 已随栈展开析构，别让后续信号再打进来
        cerr << "[Main] 服务器发生致命错误挂了: " << e.what() << endl;
        return 1;
    }
    return 0;
}
