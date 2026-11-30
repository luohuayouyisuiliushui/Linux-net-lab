#include "server.hpp"
#include <iostream>
#include <string>
#include <stdexcept>
#include <cstdlib>
#include <cstring>
#include <csignal>

// 单线程版入口。可调参数的默认值集中在 config.hpp，可被命令行参数覆盖。
static EpollServer* g_server = nullptr;
// 信号处理器只做 async-signal-safe 的两件事：置停止标志 + 写 eventfd
static void on_signal(int) { if(g_server) g_server->stop(); }

static void print_defaults() {
    std::cout << "  默认值: port=" << dsh::kDefaultPort
              << " backlog=" << dsh::kDefaultBacklog
              << " max_body=" << DSH_MAX_BODY_LEN
              << " events_max=" << DSH_EVENTS_MAX
              << " read_buf=" << DSH_READ_BUF_SIZE
              << " buffer_init=" << DSH_BUFFER_INIT_SIZE
              << " log_per_packet=" << DSH_LOG_PER_PACKET << std::endl;
}

int main(int argc, char* argv[]) {
    try {
        for(int i = 1; i < argc; ++i) {
            if(std::strcmp(argv[i], "-h") == 0 || std::strcmp(argv[i], "--help") == 0) {
                std::cout << "usage: " << argv[0] << " [port] [backlog]\n"
                          << "  port     监听端口 1-65535（默认 " << dsh::kDefaultPort << "）\n"
                          << "  backlog  listen 队列长度（默认 " << dsh::kDefaultBacklog << "）\n"
                          << "编译期参数用 -D 覆盖，如 -DDSH_MAX_BODY_LEN=4096\n";
                print_defaults();
                return 0;
            }
        }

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

        long port_val = parse_arg(1, 1, 65535, dsh::kDefaultPort, "port");
        long backlog  = parse_arg(2, 1, 65535, static_cast<long>(dsh::kDefaultBacklog), "backlog");

        uint16_t port = static_cast<uint16_t>(port_val);
        std::cout << "[Main] 正在启动单线程 EpollServer，监听端口 " << port
                  << "，backlog=" << backlog << "..." << std::endl;
        EpollServer server(port, static_cast<size_t>(backlog));
        g_server = &server;

        struct sigaction sa{};
        sa.sa_handler = on_signal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        sigaction(SIGINT, &sa, nullptr);
        sigaction(SIGTERM, &sa, nullptr);

        server.run();
        std::cout << "[Main] 已退出。" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "[Main] 服务器发生致命错误挂了: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
