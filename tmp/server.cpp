#include "uniquefd.hpp"
#include "connection.hpp"
#include "framecodec.hpp"
#include <unordered_map>
#include <memory>
#include <stdexcept>
#include <cstring>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#define BACKLOG 64
using namespace std;
class EpollServer {
private:
    UniqueFd epoll_fd_;
    UniqueFd listen_fd_;
    unordered_map<int, shared_ptr<Connection>> connections_;
    unique_ptr<Channel> accept_channel_;
    void update_channel(Channel* channel) {
        struct epoll_event ev{};
        ev.events = channel->events() | EPOLLET | EPOLLRDHUP;
        ev.data.ptr = channel;
        if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_MOD, channel->fd(), &ev) < 0)
            perror("epoll_ctl MOD failed");
    }
public:
    int set_nonblocking(int fd) {
        int flags = fcntl(fd, F_GETFL, 0);
        if(flags == -1) return -1;
        return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    explicit EpollServer(uint16_t port) {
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
        setsockopt(listen_fd_.get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        if(bind(listen_fd_.get(), reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) 
            throw runtime_error("bind call failed: " + string(strerror(errno)));
        if(listen(listen_fd_.get(), BACKLOG) < 0)
            throw runtime_error("listen call failed: " + string(strerror(errno)));
        epoll_fd_.reset(epoll_create1(0));
        if(epoll_fd_.get() < 0)
            throw runtime_error("epoll_create1 call failed: " + string(strerror(errno)));
        accept_channel_ = make_unique<Channel>(listen_fd_.get());
        accept_channel_->set_read_callback([this]() {this->handle_new_connection();});
        struct epoll_event ev{};
        ev.events = EPOLLIN | EPOLLET;
        ev.data.ptr = accept_channel_.get();
        if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_ADD, listen_fd_.get(), &ev) < 0) {
            throw runtime_error("epoll_ctl call failed: " + string(strerror(errno)));
        }
    }
    void run() {
        struct epoll_event events[64];
        while(true) {
            int n = epoll_wait(epoll_fd_.get(), events, 64, -1);
            if(n < 0) {
                if(errno == EINTR) continue;
                break;
            }
            for(int i = 0; i < n; i++) {
                Channel* active_channel = static_cast<Channel*>(events[i].data.ptr);
                active_channel->set_revents(events[i].events);
                active_channel->handle_events();
            }
        }
    }
private: 
    void handle_new_connection() {
        while(true) {
            int conn_fd = accept(listen_fd_.get(), nullptr, nullptr); 
            if(conn_fd < 0) {
                if(errno == EAGAIN || errno == EWOULDBLOCK) return;
                if(errno == EINTR) continue;
                perror("accept");
                return;
            }
            if(set_nonblocking(conn_fd) < 0) {
                perror("set nonblocking conn_fd");
                close(conn_fd);
                continue;
            }
            connections_[conn_fd] = make_shared<Connection>(UniqueFd{conn_fd}, 
                [this](int fd, const FrameCodec::ParsedMessage& msg) {
                    cout << "[Server 收包] FD=" << fd << " Payload=" << msg.payload << endl;
                    if(this->connections_.find(fd) != this->connections_.end()) this->connections_[fd]->send_message(msg.payload);},
                [this](int fd) {this->remove_connection(fd);},
                [this](Channel* channel) {this->update_channel(channel);});
            Channel* channel = connections_[conn_fd]->get_channel();
            struct epoll_event ev{};
            ev.events = channel->events() | EPOLLET | EPOLLRDHUP;
            ev.data.ptr = channel;
            if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_ADD, conn_fd, &ev) < 0) {
                perror("epoll_ctl ADD failed");
                connections_.erase(conn_fd);
                continue;
            }
            connections_[conn_fd]->connect_established();
        }
    }
    void remove_connection(int fd) {
        if(connections_.find(fd) == connections_.end()) return;
        if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, fd, nullptr)  < 0) {
            perror("epoll_ctl DEL failed");
        }
        connections_.erase(fd);
    }
};
int main(int argc, const char** argv) {
    try {
        if(argc < 2) {
            fprintf(stderr, "usage<port>\n");
            return 1;
        }
        char* end = nullptr;
        uint16_t port = strtol(argv[1], &end, 10);
        if(*end != '\0' || port == 0 || port > 65535) {
            fprintf(stderr, "invalid port:%s\n", argv[1]);
            return 1;
        }
        cout << "[Main] 正在启动 EpollServer，监听端口 " << port << "..." << endl;
        EpollServer server(port);
        server.run();
    } catch (const exception& e) {
        cerr << "[Main] 服务器发生致命错误挂了: " << e.what() << endl;
        return 1;
    }
    return 0;
}