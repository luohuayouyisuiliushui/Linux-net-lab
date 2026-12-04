#include "server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "config.hpp"

namespace net {

EpollServer::EpollServer(std::uint16_t port, int threads)
    : port_(port), thread_count_(threads < 1 ? 1 : threads) {
    sub_loops_.reserve(static_cast<std::size_t>(thread_count_));
    for(int i = 0; i < thread_count_; ++i)
        sub_loops_.emplace_back(std::make_unique<EventLoop>());
}

EpollServer::~EpollServer() = default;

void EpollServer::setup_signal() {
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);

    // 必须在创建 sub 线程之前屏蔽：线程继承创建者的信号掩码，
    // 这样信号只会以 signalfd 的形式出现在 main loop 里，不会打到任意线程。
    ::pthread_sigmask(SIG_BLOCK, &mask, nullptr);

    signal_fd_.reset(::signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC));
    signal_channel_ = std::make_unique<Channel>(&main_loop_, signal_fd_.get());
    signal_channel_->set_read_cb([this] {
        signalfd_siginfo si{};
        while(::read(signal_fd_.get(), &si, sizeof(si)) == static_cast<ssize_t>(sizeof(si))) {
        }
        quit_all();
    });
    signal_channel_->enable_reading();
}

void EpollServer::setup_listen() {
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);

    int on = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port_);
    ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    ::listen(fd, static_cast<int>(kDefaultBacklog));

    listen_fd_.reset(fd);

    accept_channel_ = std::make_unique<Channel>(&main_loop_, listen_fd_.get());
    accept_channel_->set_read_cb([this] { handle_accept(); });
    accept_channel_->enable_reading();
}

void EpollServer::start() {
    setup_signal();   // 先屏蔽信号，保证随后创建的线程继承掩码
    setup_listen();

    for(int i = 0; i < thread_count_; ++i) {
        worker_threads_.emplace_back(
            [this, i] { sub_loops_[static_cast<std::size_t>(i)]->loop(); });
    }

    std::printf("[Server] 监听 %u，main loop + %d 个 sub loop\n",
                static_cast<unsigned>(port_), thread_count_);
    std::fflush(stdout);

    main_loop_.loop();

    for(auto& t : worker_threads_)
        if(t.joinable()) t.join();
}

void EpollServer::handle_accept() {
    // ET 下 accept 必须循环，否则同一批就绪里剩下的连接不会再通知。
    while(true) {
        sockaddr_in addr{};
        socklen_t len = sizeof(addr);
        int fd = ::accept4(listen_fd_.get(), reinterpret_cast<sockaddr*>(&addr), &len,
                           SOCK_NONBLOCK | SOCK_CLOEXEC);
        if(fd < 0) {
            if(errno == EINTR) continue;
            break;   // EAGAIN 或真实错误
        }

        // round-robin：main loop 单线程递增，不需要原子操作。
        // 选它而不是 least-connections，是因为后者要求所有 loop 共享连接计数，
        // 会把一个无锁设计变成有锁设计，而均匀派发在长连接场景已足够。
        EventLoop* sub = sub_loops_[next_].get();
        next_ = (next_ + 1) % sub_loops_.size();

        // fd 的所有权在 accept 后立刻移交：主线程不再持有，也不做任何 I/O。
        sub->run_in_loop([this, sub, fd] {
            auto conn = std::make_shared<Connection>(
                sub, fd, [this](int f) { remove_connection(f); });
            {
                std::lock_guard<std::mutex> lk(mu_);
                conns_[fd] = conn;
            }
            conn->start();
        });
    }
}

void EpollServer::remove_connection(int fd) {
    // 只做 map 操作，不在锁内回调任何业务逻辑。
    std::lock_guard<std::mutex> lk(mu_);
    conns_.erase(fd);
}

void EpollServer::quit_all() {
    main_loop_.quit();
    for(auto& l : sub_loops_) l->quit();
}

} // namespace net
