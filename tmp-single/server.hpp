#pragma once
#include "config.hpp"
#include "uniquefd.hpp"
#include "connection.hpp"
#include "eventloop.hpp"
#include "framecodec.hpp"
#include <unordered_map>
#include <memory>
#include <cstdint>
using namespace std;

// 单线程版：一个 EventLoop 管理 listen fd 与所有 conn fd，连接表归 Server 对象所有。
class EpollServer {
private:
    EventLoop main_loop_;
    UniqueFd listen_fd_;
    unordered_map<int, shared_ptr<Connection>> connections_;
    unique_ptr<Channel> accept_channel_;
    int idle_fd_ = -1;   // EMFILE 时预留的 fd
    size_t backlog_ = net::kDefaultBacklog;

public:
    explicit EpollServer(uint16_t port, size_t backlog = net::kDefaultBacklog);
    ~EpollServer();
    EpollServer(const EpollServer&) = delete;
    EpollServer& operator=(const EpollServer&) = delete;

    int set_nonblocking(int fd);
    void run();
    void stop();

private:
    void handle_new_connection();
    void remove_connection(int fd);
};
