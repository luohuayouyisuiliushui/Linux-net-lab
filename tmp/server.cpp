#include "uniquefd.hpp"
#include "connection.hpp"
#include "eventloop.hpp"
#include "framecodec.hpp"
#include <unordered_map>
#include <memory>
#include <stdexcept>
#include <cstring>
#include <cstdio>    
#include <cstdlib>  
#include <cerrno>    
#include <unistd.h> 
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#define BACKLOG 64
using namespace std;

class EpollServer {
private:
    EventLoop main_loop_;
    UniqueFd listen_fd_;
    unordered_map<int, shared_ptr<Connection>> connections_;
    unique_ptr<Channel> accept_channel_;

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
        accept_channel_ = make_unique<Channel>(&main_loop_, listen_fd_.get());
        accept_channel_->set_read_callback([this]() { this->handle_new_connection(); });
        accept_channel_->enable_reading();
    }

    // TODO：抽离为 EventLoop
    void run() {
        main_loop_.loop();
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
            auto conn = make_shared<Connection>(&main_loop_, UniqueFd{conn_fd},
                [this](int fd, const FrameCodec::ParsedMessage& msg) {
                    cout << "[Server 收包] FD=" << fd << " Payload=" << msg.payload << endl;
                    if(this->connections_.find(fd) != this->connections_.end())
                        this->connections_[fd]->send_message(msg.payload);
                },
                [this](int fd) { this->remove_connection(fd); });
            // 让 Channel 在本轮事件处理期间钉住 Connection，回调里 remove 也不会 UAF
            conn->get_channel()->tie(conn);
            connections_[conn_fd] = conn;
            conn->connect_established();
        }
    }

    void remove_connection(int fd) {
        if(connections_.find(fd) == connections_.end()) return;
        main_loop_.remove_channel(connections_[fd]->get_channel());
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
        long port_val = strtol(argv[1], &end, 10);   // [FIX] 先用 long 接
        if(*end != '\0' || port_val <= 0 || port_val > 65535) {
            fprintf(stderr, "invalid port:%s\n", argv[1]);
            return 1;
        }
        uint16_t port = static_cast<uint16_t>(port_val);
        cout << "[Main] 正在启动 EpollServer，监听端口 " << port << "..." << endl;
        EpollServer server(port);
        server.run();
    } catch (const exception& e) {
        cerr << "[Main] 服务器发生致命错误挂了: " << e.what() << endl;
        return 1;
    }
    return 0;
}