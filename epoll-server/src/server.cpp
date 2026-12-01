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
#include <netinet/in.h>
using namespace std;

int EpollServer::set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags == -1) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

EpollServer::EpollServer(uint16_t port, size_t backlog) {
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

    idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);

    accept_channel_ = make_unique<Channel>(&main_loop_, listen_fd_.get());
    accept_channel_->set_read_callback([this]() { this->handle_new_connection(); });
    accept_channel_->enable_reading();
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

void EpollServer::handle_new_connection() {
    while(true) {
        int conn_fd = accept(listen_fd_.get(), nullptr, nullptr);
        if(conn_fd < 0) {
            if(errno == EINTR) continue;
            if(errno == EAGAIN || errno == EWOULDBLOCK) return;
            if(errno == EMFILE || errno == ENFILE) {
                if(idle_fd_ >= 0) { ::close(idle_fd_); idle_fd_ = -1; }
                conn_fd = accept(listen_fd_.get(), nullptr, nullptr);
                if(idle_fd_ < 0) {
                    idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
                    if(idle_fd_ < 0)
                        cerr << "[Server] 警告: 预留 fd 重建失败（" << strerror(errno)
                             << "），下次 fd 耗尽将无兜底" << endl;
                }
                if(conn_fd < 0) { perror("accept (EMFILE retry)"); return; }
            } else {
                perror("accept");
                return;
            }
        }
        if(set_nonblocking(conn_fd) < 0) {
            perror("set nonblocking conn_fd");
            close(conn_fd);
            continue;
        }
        auto conn = make_shared<Connection>(&main_loop_, UniqueFd{conn_fd},
            [this](int fd, const FrameCodec::ParsedMessage& msg) {
                if(NET_LOG_PER_PACKET)  // 逐包日志开关见 config.hpp
                    cout << "[Server 收包] FD=" << fd << " Payload=" << msg.payload << endl;
                if(this->connections_.find(fd) != this->connections_.end())
                    this->connections_[fd]->echo_message(msg);
            },
            [this](int fd) { this->remove_connection(fd); });
        conn->get_channel()->tie(conn);
        connections_[conn_fd] = conn;
        conn->connect_established();
    }
}
