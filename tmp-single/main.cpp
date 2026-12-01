#include "server.hpp"
#include "cli.hpp"
#include <iostream>
#include <csignal>
using namespace std;

// 单线程版入口：可调参数由 cli.hpp 统一解析（位置参数与长短选项均支持）。
static EpollServer* g_server = nullptr;
// 信号处理器只做 async-signal-safe 的两件事：置停止标志 + 写 eventfd
static void on_signal(int) { if(g_server) g_server->stop(); }

int main(int argc, char* argv[]) {
    cli::Options opt;
    int rc = cli::parse(argc, argv, /*with_workers=*/false, opt);
    if(rc != cli::kOk) return rc;
    if(opt.help)    { cli::print_usage(argv[0], false); return cli::kOk; }
    if(opt.version) { cli::print_version(argv[0]);      return cli::kOk; }

    try {
        cout << "[Main] 正在启动单线程 EpollServer，监听端口 " << opt.port
             << "，backlog=" << opt.backlog << "..." << endl;
        EpollServer server(opt.port, opt.backlog);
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
