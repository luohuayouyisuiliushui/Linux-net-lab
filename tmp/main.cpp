#include "server.hpp"
#include <iostream>
#include <string>
#include <stdexcept>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <thread>
#include <atomic>

// 打印内置默认值（编译期宏可覆盖，见 config.hpp）
static void print_defaults() {
    std::cout << "  默认值: port=" << net::kDefaultPort
              << " workers=" << net::kDefaultWorkerCount
              << " backlog=" << net::kDefaultBacklog
              << " max_body=" << NET_MAX_BODY_LEN
              << " events_max=" << NET_EVENTS_MAX
              << " read_buf=" << NET_READ_BUF_SIZE
              << " buffer_init=" << NET_BUFFER_INIT_SIZE
              << " log_per_packet=" << NET_LOG_PER_PACKET << std::endl;
}

// 优雅停机：主线程先阻塞 SIGINT/SIGTERM，用一个专用线程 sigwait 同步等待，
// 收到信号后调用 server.stop()，让事件循环和各 worker 有序退出。
int main(int argc, char* argv[]) {
    try {
        for(int i = 1; i < argc; ++i) {
            if(std::strcmp(argv[i], "-h") == 0 || std::strcmp(argv[i], "--help") == 0) {
                std::cout << "usage: " << argv[0]
                          << " [port] [worker_count] [backlog]\n"
                          << "  port          监听端口 1-65535（默认 " << net::kDefaultPort << "）\n"
                          << "  worker_count  事件循环线程数（默认 " << net::kDefaultWorkerCount << "）\n"
                          << "  backlog       listen 队列长度（默认 " << net::kDefaultBacklog << "）\n"
                          << "编译期参数用 -D 覆盖，如 -DNET_MAX_BODY_LEN=4096 -DNET_WORKER_COUNT=8\n";
                print_defaults();
                return 0;
            }
        }

        // 位置参数：port [worker_count] [backlog]，缺省值来自 config.hpp
        auto parse_arg = [&](int idx, long lo, long hi, long fallback, const char* name) -> long {
            if(idx >= argc) return fallback;
            char* end = nullptr;
            long v = std::strtol(argv[idx], &end, 10);
            if(end == argv[idx] || *end != '\0' || v < lo || v > hi) {
                std::cerr << "invalid " << name << ": " << argv[idx]
                          << "（允许范围 " << lo << ".." << hi << "）" << std::endl;
                std::exit(1);
            }
            return v;
        };

        long port_val = parse_arg(1, 1, 65535, net::kDefaultPort, "port");
        long workers  = parse_arg(2, 1, 256, static_cast<long>(net::kDefaultWorkerCount), "worker_count");
        long backlog  = parse_arg(3, 1, 65535, static_cast<long>(net::kDefaultBacklog), "backlog");

        // 阻塞信号：必须在创建其它线程之前，让所有线程继承该掩码
        sigset_t mask;
        sigemptyset(&mask);
        sigaddset(&mask, SIGINT);
        sigaddset(&mask, SIGTERM);
        pthread_sigmask(SIG_BLOCK, &mask, nullptr);

        uint16_t port = static_cast<uint16_t>(port_val);
        std::cout << "[Main] 正在启动 EpollServer，监听端口 " << port
                  << "，worker=" << workers << "，backlog=" << backlog << "..." << std::endl;
        EpollServer server(port, static_cast<size_t>(workers), static_cast<size_t>(backlog));

        // 信号等待线程：收到信号后通知 server 停止
        std::thread signal_thread([&]() {
            int sig = 0;
            sigwait(&mask, &sig);
            std::cout << "[Main] 收到信号 " << sig << "，优雅停机..." << std::endl;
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
        std::cout << "[Main] 已退出。" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "[Main] 服务器发生致命错误挂了: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
