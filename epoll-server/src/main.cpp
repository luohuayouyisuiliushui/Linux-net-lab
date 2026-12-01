#include "server.hpp"
#include "config.hpp"
#include <iostream>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <getopt.h>
using namespace std;

static void usage(const char* prog) {
    printf("用法: %s [选项] [port [backlog]]\n", prog);
    printf("  -p, --port <n>      监听端口 1..65535（默认 %u）\n",
           static_cast<unsigned>(net::kDefaultPort));
    printf("  -b, --backlog <n>   listen 队列长度 1..65535（默认 %zu）\n", net::kDefaultBacklog);
    printf("  -h, --help          显示本帮助\n");
    printf("  -v, --version       显示版本\n");
    printf("编译期参数用 -D 覆盖，如 -DNET_MAX_BODY_LEN=4096\n");
}

static void version(const char* prog) { printf("%s %s\n", prog, net::kVersion); }

// 整串必须被消费完且落在 [lo, hi]；拒绝 "12abc"、"-5"、溢出
static bool parse_num(const char* text, unsigned long lo, unsigned long hi, unsigned long& out) {
    errno = 0;
    char* end = nullptr;
    unsigned long v = strtoul(text, &end, 10);
    if(end == text || *end != '\0' || errno == ERANGE || v < lo || v > hi) return false;
    out = v;
    return true;
}

// 单线程版：可调参数与多线程版解析方式一致，只是没有 workers。
static EpollServer* g_server = nullptr;
// 信号处理器只做 async-signal-safe 的两件事：置停止标志 + 写 eventfd
static void on_signal(int) { if(g_server) g_server->stop(); }

int main(int argc, char* argv[]) {
    unsigned long port    = net::kDefaultPort;
    unsigned long backlog = net::kDefaultBacklog;
    bool port_set = false, backlog_set = false;

    static const struct option long_opts[] = {
        {"port",    required_argument, nullptr, 'p'},
        {"backlog", required_argument, nullptr, 'b'},
        {"help",    no_argument,       nullptr, 'h'},
        {"version", no_argument,       nullptr, 'v'},
        {nullptr,   0,                 nullptr,  0 }
    };

    opterr = 0;   // 关掉 getopt 自带报错，统一中文输出
    int c = 0;
    while((c = getopt_long(argc, argv, "p:b:hv", long_opts, nullptr)) != -1) {
        unsigned long v = 0;
        switch(c) {
        case 'p':
            if(!parse_num(optarg, 1, 65535, v)) {
                cerr << "错误: --port 必须是 1..65535 的整数，收到 \"" << optarg << "\"\n";
                return 2;
            }
            port = v; port_set = true;
            break;
        case 'b':
            if(!parse_num(optarg, 1, 65535, v)) {
                cerr << "错误: --backlog 必须是 1..65535 的整数，收到 \"" << optarg << "\"\n";
                return 2;
            }
            backlog = v; backlog_set = true;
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

    // 位置参数兼容：port [backlog]，已被选项指定的槽位不再接受位置值
    int idx = optind;
    struct { unsigned long lo, hi; unsigned long* dst; bool* set; const char* name; } slots[] = {
        {1, 65535, &port,    &port_set,    "port"},
        {1, 65535, &backlog, &backlog_set, "backlog"},
    };
    for(auto& slot : slots) {
        if(idx >= argc) break;
        if(*slot.set) {
            cerr << "错误: " << slot.name << " 已由选项指定，位置参数 \"" << argv[idx]
                 << "\" 无法归属\n";
            return 2;
        }
        unsigned long v = 0;
        if(!parse_num(argv[idx], slot.lo, slot.hi, v)) {
            cerr << "错误: " << slot.name << " 必须是 " << slot.lo << ".." << slot.hi
                 << " 的整数，收到 \"" << argv[idx] << "\"\n";
            return 2;
        }
        *slot.dst = v;
        *slot.set = true;
        ++idx;
    }
    if(idx < argc) {
        cerr << "错误: 多余的参数 \"" << argv[idx] << "\"\n";
        return 2;
    }

    try {
        const uint16_t bind_port = static_cast<uint16_t>(port);
        cout << "[Main] 正在启动单线程 EpollServer，监听端口 " << bind_port
             << "，backlog=" << backlog << "..." << endl;
        EpollServer server(bind_port, static_cast<size_t>(backlog));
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
