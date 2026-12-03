#include "server.hpp"
#include "handlers.hpp"
#include "config.hpp"
#include <iostream>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <getopt.h>
using namespace std;

// 仅长选项的编号：避开 char 取值区间，避免与短选项冲突
enum {
    OPT_HIGH_WATER = 1000,
    OPT_MAX_CONN,
    OPT_IDLE_TIMEOUT,
    OPT_TIMER_TICK,
    OPT_VERBOSE,
    OPT_DUMP_CONFIG
};

static void usage(const char* prog) {
    const ServerConfig d;   // 默认值直接来自 ServerConfig，帮助里显示的就是真值
    printf("用法: %s [选项]\n", prog);
    printf("  -p, --port <n>          监听端口 1~65535（默认 %u）\n",
           static_cast<unsigned>(d.port));
    printf("  -b, --backlog <n>       listen 队列长度 1~65535（默认 %zu）\n", d.backlog);
    printf("      --high-water <n>    单连接发送缓冲高水位，0=关闭（默认 %zu）\n",
           d.send_high_water);
    printf("      --max-conn <n>      并发连接上限，0=不限制（默认 %zu）\n", d.max_connections);
    printf("      --idle-timeout <n>  空闲连接超时秒数，0=关闭（默认 %d）\n", d.idle_timeout);
    printf("      --timer-tick <n>    空闲扫描周期秒数，必须 >=1（默认 %d）\n", d.timer_tick);
    printf("      --verbose           打印逐包日志\n");
    printf("      --dump-config       打印当前生效配置后退出（不启动服务）\n");
    printf("  -h, --help              显示本帮助\n");
    printf("  -v, --version           显示版本\n");
    printf("\n编译期常量只有三个，改它们才需要重编译：\n");
    printf("  NET_MAX_BODY_LEN(%zu) / NET_EVENTS_MAX(%zu) / NET_READ_BUF_SIZE(%zu)\n",
           net::kMaxBodyLen, net::kEventsMax, net::kReadBufSize);
    printf("  覆盖方式: make NET_MAX_BODY_LEN=4096，或写进 config.local.mk 后 make\n");
}

static void version(const char* prog) { printf("%s %s\n", prog, net::kVersion); }

// 整串必须被消费完且落在 [lo, hi]；拒绝 "12abc"、"-5"、溢出
static bool parse_num(const char* text, unsigned long low, unsigned long high, unsigned long& out) {
    errno = 0;
    char* end = nullptr;
    unsigned long v = strtoul(text, &end, 10);
    if(end == text || *end != '\0' || errno == ERANGE || v < low || v > high) return false;
    out = v;
    return true;
}

static void dump_config(const ServerConfig& cfg) {
    printf("# 运行期配置（命令行可覆盖）\n");
    printf("port            = %u\n", static_cast<unsigned>(cfg.port));
    printf("backlog         = %zu\n", cfg.backlog);
    printf("send_high_water = %zu   (0 = 关闭)\n", cfg.send_high_water);
    printf("max_connections = %zu   (0 = 不限制)\n", cfg.max_connections);
    printf("idle_timeout    = %d   (秒，0 = 关闭)\n", cfg.idle_timeout);
    printf("timer_tick      = %d   (秒)\n", cfg.timer_tick);
    printf("verbose         = %s\n", cfg.verbose ? "true" : "false");
    printf("# 编译期常量（需要重编译才能改）\n");
    printf("kMaxBodyLen     = %zu\n", net::kMaxBodyLen);
    printf("kEventsMax      = %zu\n", net::kEventsMax);
    printf("kReadBufSize    = %zu\n", net::kReadBufSize);
    printf("kBufferInitSize = %zu\n", net::kBufferInitSize);
}

static EpollServer* g_server = nullptr;

static void on_signal(int) { if(g_server) g_server->stop(); }

int main(int argc, char* argv[]) {
    ServerConfig cfg;
    bool dump = false;

    static const struct option long_opts[] = {
        {"port",         required_argument, nullptr, 'p'},
        {"backlog",      required_argument, nullptr, 'b'},
        {"high-water",   required_argument, nullptr, OPT_HIGH_WATER},
        {"max-conn",     required_argument, nullptr, OPT_MAX_CONN},
        {"idle-timeout", required_argument, nullptr, OPT_IDLE_TIMEOUT},
        {"timer-tick",   required_argument, nullptr, OPT_TIMER_TICK},
        {"verbose",      no_argument,       nullptr, OPT_VERBOSE},
        {"dump-config",  no_argument,       nullptr, OPT_DUMP_CONFIG},
        {"help",         no_argument,       nullptr, 'h'},
        {"version",      no_argument,       nullptr, 'v'},
        {nullptr,   0,                  nullptr,  0 }
    };

    opterr = 0;   // 关掉 getopt 自带报错，统一中文输出
    int c = 0;
    while((c = getopt_long(argc, argv, "p:b:hv", long_opts, nullptr)) != -1) {
        unsigned long v = 0;
        switch(c) {
        case 'p':
            if(!parse_num(optarg, 1, 65535, v)) {
                cerr << "错误: --port 必须是 1~65535 的整数，收到 \"" << optarg << "\"\n";
                return 2;
            }
            cfg.port = static_cast<uint16_t>(v);
            break;
        case 'b':
            if(!parse_num(optarg, 1, 65535, v)) {
                cerr << "错误: --backlog 必须是 1~65535 的整数，收到 \"" << optarg << "\"\n";
                return 2;
            }
            cfg.backlog = static_cast<size_t>(v);
            break;
        case OPT_HIGH_WATER:
            if(!parse_num(optarg, 0, 1UL << 30, v)) {
                cerr << "错误: --high-water 必须是 0~1073741824 的整数（0=关闭），收到 \""
                     << optarg << "\"\n";
                return 2;
            }
            cfg.send_high_water = static_cast<size_t>(v);
            break;
        case OPT_MAX_CONN:
            if(!parse_num(optarg, 0, 1000000, v)) {
                cerr << "错误: --max-conn 必须是 0~1000000 的整数（0=不限制），收到 \""
                     << optarg << "\"\n";
                return 2;
            }
            cfg.max_connections = static_cast<size_t>(v);
            break;
        case OPT_IDLE_TIMEOUT:
            if(!parse_num(optarg, 0, 86400, v)) {
                cerr << "错误: --idle-timeout 必须是 0~86400 的秒数（0=关闭），收到 \""
                     << optarg << "\"\n";
                return 2;
            }
            cfg.idle_timeout = static_cast<int>(v);
            break;
        case OPT_TIMER_TICK:
            if(!parse_num(optarg, 1, 3600, v)) {
                cerr << "错误: --timer-tick 必须是 1~3600 的秒数，收到 \"" << optarg << "\"\n";
                return 2;
            }
            cfg.timer_tick = static_cast<int>(v);
            break;
        case OPT_VERBOSE:
            cfg.verbose = true;
            break;
        case OPT_DUMP_CONFIG:
            dump = true;
            break;
        case 'h':
            usage(argv[0]);
            return 0;
        case 'v':
            version(argv[0]);
            return 0;
        default:   // 未知选项或缺参数
            if(optopt)
                cerr << "错误: 选项 -" << static_cast<char>(optopt) << " 缺少参数或无效\n";
            else
                cerr << "错误: 无法识别的选项\n";
            usage(argv[0]);
            return 2;
        }
    }
    if(optind < argc) {
        cerr << "错误: 不支持的参数 \"" << argv[optind]
             << "\"，参数请用选项形式（--help 查看）\n";
        return 2;
    }

    // 交叉校验：只有一条，其余已在 parse_num 里逐项卡过范围
    if(cfg.idle_timeout > 0 && cfg.timer_tick <= 0) {
        cerr << "错误: 启用空闲回收（--idle-timeout>0）时 --timer-tick 必须 > 0\n";
        return 2;
    }

    if(dump) {
        dump_config(cfg);
        return 0;
    }

    try {
        cout << "[Main] 正在启动单线程 EpollServer，监听端口 " << cfg.port
             << "，backlog=" << cfg.backlog
             << "，max_conn=" << cfg.max_connections
             << "，high_water=" << cfg.send_high_water
             << "，idle_timeout=" << cfg.idle_timeout << "s"
             << "，tick=" << cfg.timer_tick << "s" << endl;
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
        cout << "[Main] 已退出。" << endl;
    } catch (const exception& e) {
        cerr << "[Main] 服务器发生致命错误挂了: " << e.what() << endl;
        return 1;
    }
    return 0;
}
