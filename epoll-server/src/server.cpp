#include "server.hpp"
#include <iostream>
#include <stdexcept>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <netinet/in.h>
using namespace std;

int EpollServer::set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags == -1) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

EpollServer::EpollServer(uint16_t port, BusinessHandler handler, size_t backlog)
    : handler_(move(handler))
{
    if(!handler_)
        throw runtime_error("EpollServer 需要一个业务处理器，不能为空");
    if(backlog == 0) backlog = 1;
    backlog_ = backlog;

    listen_fd_.reset(socket(AF_INET, SOCK_STREAM, 0));
    if(listen_fd_.get() < 0)
        throw runtime_error("socket call failed: " + string(strerror(errno)));
    if(set_nonblocking(listen_fd_.get()) < 0)
        throw runtime_error("set nonblocking failed: " + string(strerror(errno)));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    int opt = 1;
    if(setsockopt(listen_fd_.get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
        throw runtime_error("setsockopt failed: " + string(strerror(errno)));
    if(bind(listen_fd_.get(), reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
        throw runtime_error("bind call failed: " + string(strerror(errno)));
    if(listen(listen_fd_.get(), static_cast<int>(backlog_)) < 0)
        throw runtime_error("listen call failed: " + string(strerror(errno)));

    // 预留一个 fd：EMFILE 时腾出来完成一次 accept，避免 ET 模式下连接饥饿
    idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);

    accept_channel_ = make_unique<Channel>(&main_loop_, listen_fd_.get());
    accept_channel_->set_read_callback([this]() { this->handle_new_connection(); });
    accept_channel_->enable_reading();

    // 周期定时器：只做一件事——把长时间没有读写的连接关掉
    if(NET_IDLE_TIMEOUT_SEC > 0) {
        timer_fd_.reset(timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC));
        if(timer_fd_.get() < 0)
            throw runtime_error("timerfd_create failed: " + string(strerror(errno)));
        struct itimerspec spec{};
        spec.it_interval.tv_sec = NET_TIMER_TICK_SEC;
        spec.it_value.tv_sec    = NET_TIMER_TICK_SEC;
        if(timerfd_settime(timer_fd_.get(), 0, &spec, nullptr) < 0)
            throw runtime_error("timerfd_settime failed: " + string(strerror(errno)));

        timer_channel_ = make_unique<Channel>(&main_loop_, timer_fd_.get());
        timer_channel_->set_read_callback([this]() { this->handle_timer(); });
        timer_channel_->enable_reading();
    }
}

EpollServer::~EpollServer() {
    stop();
    if(idle_fd_ >= 0) ::close(idle_fd_);
}

void EpollServer::stop() { main_loop_.quit(); }
void EpollServer::run()  { main_loop_.loop(); }

void EpollServer::remove_connection(int fd) {
    if(connections_.find(fd) == connections_.end()) return;
    main_loop_.remove_channel(connections_[fd]->get_channel());
    connections_.erase(fd);
}

void EpollServer::handle_timer() {
    // timerfd 在 ET 模式下必须把累计计数读干净，否则会反复触发
    uint64_t expirations = 0;
    ssize_t n = ::read(timer_fd_.get(), &expirations, sizeof(expirations));
    if(n != sizeof(expirations) && errno != EAGAIN) {
        perror("timerfd read failed");
        return;
    }
    close_idle_connections();
}

void EpollServer::close_idle_connections() {
    if(NET_IDLE_TIMEOUT_SEC <= 0) return;

    // 收集先于删除：close 回调里会 erase connections_，边遍历边删会失效
    vector<int> expired;
    expired.reserve(8);
    for(const auto& kv : connections_) {
        const auto& conn = kv.second;
        if(conn->idle_seconds() >= NET_IDLE_TIMEOUT_SEC)
            expired.push_back(kv.first);
    }
    for(int fd : expired) {
        auto it = connections_.find(fd);
        if(it == connections_.end()) continue;
        cout << "[Server] 空闲超时 " << NET_IDLE_TIMEOUT_SEC << "s，关闭 FD=" << fd << endl;
        it->second->graceful_close();   // 有积压数据时先排空再关
    }
}

void EpollServer::handle_new_connection() {
    while(true) {
        int conn_fd = accept(listen_fd_.get(), nullptr, nullptr);
        if(conn_fd < 0) {
            if(errno == EINTR) continue;
            if(errno == EAGAIN || errno == EWOULDBLOCK) return;
            if(errno == EMFILE || errno == ENFILE) {
                // 关掉预留 fd 腾出描述符，重试一次 accept
                if(idle_fd_ >= 0) { ::close(idle_fd_); idle_fd_ = -1; }
                conn_fd = accept(listen_fd_.get(), nullptr, nullptr);
                if(idle_fd_ < 0) {
                    idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
                    if(idle_fd_ < 0)
                        cerr << "[Server] 警告: 预留 fd 重建失败（" << strerror(errno)
                             << "），下次 fd 耗尽将无兜底" << endl;
                }
                if(conn_fd < 0) { perror("accept (EMFILE retry)"); return; }
                // 拿到连接，继续往下处理
            } else {
                perror("accept");
                return;
            }
        }

        // 连接数上限：超过直接关掉，不进入连接表
        if(NET_MAX_CONNECTIONS > 0 &&
           connections_.size() >= static_cast<size_t>(NET_MAX_CONNECTIONS)) {
            cerr << "[Server] 连接数已达上限 " << NET_MAX_CONNECTIONS
                 << "，拒绝新连接 FD=" << conn_fd << endl;
            ::close(conn_fd);
            continue;
        }

        if(set_nonblocking(conn_fd) < 0) {
            perror("set nonblocking conn_fd");
            ::close(conn_fd);
            continue;
        }

        // 业务回调：只做查表与转发，具体处理由注入的 handler 决定
        auto conn = make_shared<Connection>(&main_loop_, UniqueFd{conn_fd},
            [this](int fd, const FrameCodec::ParsedMessage& msg) {
                if(NET_LOG_PER_PACKET)  // 逐包日志开关见 config.hpp
                    cout << "[Server 收包] FD=" << fd << " Payload=" << msg.payload << endl;
                auto it = this->connections_.find(fd);
                if(it != this->connections_.end())
                    this->handler_(*it->second, msg);
            },
            [this](int fd) { this->remove_connection(fd); });
        conn->get_channel()->tie(conn);
        connections_[conn_fd] = conn;
        conn->connect_established();
    }
}
