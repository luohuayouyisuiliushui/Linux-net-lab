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

static void usage(const char* prog) {
    printf("用法: %s [选项]\n", prog);    
    printf("  -p, --port <n>      监听端口 1~65535（默认 %u）\n",
           static_cast<unsigned>(net::kDefaultPort));
    printf("  -b, --backlog <n>   listen 队列长度 1~65535（默认 %zu）\n", net::kDefaultBacklog);
    printf("  -h, --help          显示本帮助\n");
    printf("  -v, --version       显示版本\n");
    printf("编译期参数用 -D 覆盖，如 -DNET_MAX_BODY_LEN=4096\n");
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

static EpollServer* g_server = nullptr;

static void on_signal(int) { if(g_server) g_server->stop(); }

int main(int argc, char* argv[]) {
    unsigned long port    = net::kDefaultPort;
    unsigned long backlog = net::kDefaultBacklog;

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
                cerr << "错误: --port 必须是 1~65535 的整数，收到 \"" << optarg << "\"\n";
                return 2;
            }
            port = v; 
            break;
        case 'b':
            if(!parse_num(optarg, 1, 65535, v)) {
                cerr << "错误: --backlog 必须是 1~65535 的整数，收到 \"" << optarg << "\"\n";
                return 2;
            }
            backlog = v; 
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
        cerr << "错误: 不支持的参数 \"" << argv[optind] << "\"，请用 -p/-b 选项\n";
        return 2;
    }
    try {
        const uint16_t bind_port = static_cast<uint16_t>(port);
        cout << "[Main] 正在启动单线程 EpollServer，监听端口 " << bind_port
             << "，backlog=" << backlog << "..." << endl;
        // 业务在这里注入：换 handler 即可换业务，Server 本身不用改
        EpollServer server(bind_port, EchoHandler{}, static_cast<size_t>(backlog));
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
