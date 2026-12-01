#include "server.hpp"
#include "cli.hpp"
#include <iostream>
#include <csignal>
#include <thread>
using namespace std;

// 优雅停机：主线程先阻塞 SIGINT/SIGTERM，用一个专用线程 sigwait 同步等待，
// 收到信号后调用 server.stop()，让事件循环和各 worker 有序退出。
int main(int argc, char* argv[]) {
    cli::Options opt;
    int rc = cli::parse(argc, argv, /*with_workers=*/true, opt);
    if(rc != cli::kOk) return rc;
    if(opt.help)    { cli::print_usage(argv[0], true); return cli::kOk; }
    if(opt.version) { cli::print_version(argv[0]);     return cli::kOk; }

    try {
        // 阻塞信号：必须在创建其它线程之前，让所有线程继承该掩码
        sigset_t mask;
        sigemptyset(&mask);
        sigaddset(&mask, SIGINT);
        sigaddset(&mask, SIGTERM);
        pthread_sigmask(SIG_BLOCK, &mask, nullptr);

        cout << "[Main] 正在启动 EpollServer，监听端口 " << opt.port
             << "，worker=" << opt.workers << "，backlog=" << opt.backlog << "..." << endl;
        EpollServer server(opt.port, opt.workers, opt.backlog);

        // 信号等待线程：收到信号后通知 server 停止
        thread signal_thread([&]() {
            int sig = 0;
            sigwait(&mask, &sig);
            cout << "[Main] 收到信号 " << sig << "，优雅停机..." << endl;
            server.stop();
        });

        server.run();              // 主线程阻塞至 stop()

        // run() 也可能因 epoll_wait 失败等非信号原因返回：此时 signal_thread 仍阻塞在
        // sigwait 上，直接 join 会永久卡死。用定向信号把它唤出（SIGTERM 已在本线程被阻塞，
        // pthread_kill 只会投递给该线程，由 sigwait 消费）。
        if(signal_thread.joinable()) {
            pthread_kill(signal_thread.native_handle(), SIGTERM);
            signal_thread.join();
        }
        cout << "[Main] 已退出。" << endl;
    } catch (const exception& e) {
        cerr << "[Main] 服务器发生致命错误挂了: " << e.what() << endl;
        return 1;
    }
    return 0;
}
