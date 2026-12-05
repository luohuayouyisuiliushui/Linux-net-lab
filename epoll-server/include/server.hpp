#pragma once
#include "config.hpp"
#include "uniquefd.hpp"
#include "connection.hpp"
#include "eventloop.hpp"
#include "framecodec.hpp"
#include <unordered_map>
#include <memory>
#include <functional>
#include <cstdint>
using namespace std;

// 业务处理器：每收到一个完整帧调用一次。
// Server 只负责网络接入与连接生命周期，怎么处理由注入的 handler 决定，
// 因此换业务（echo / 广播 / 别的协议）不需要改 Server 源码。
using BusinessHandler = function<void(Connection&, const FrameCodec::ParsedMessage&)>;

// 单线程版：一个 EventLoop 管理 listen fd、定时器与所有 conn fd。
// 连接表归 Server 对象所有。
class EpollServer {
private:
    ServerConfig cfg_;                  // 必须最先声明：后续成员的初始化会读它
    EventLoop main_loop_;
    UniqueFd listen_fd_;
    UniqueFd timer_fd_;                 // 周期定时器，用于扫描空闲连接
    unordered_map<int, shared_ptr<Connection>> connections_;
    unique_ptr<Channel> accept_channel_;
    unique_ptr<Channel> timer_channel_;
    BusinessHandler handler_;
    int idle_fd_ = -1;   // EMFILE 时预留的 fd

public:
    // cfg 由 main 从命令行填好；handler 必填，Server 不假设任何业务语义
    EpollServer(ServerConfig cfg, BusinessHandler handler);
    ~EpollServer();
    EpollServer(const EpollServer&) = delete;
    EpollServer& operator=(const EpollServer&) = delete;

    void run();
    void stop();

private:
    int set_nonblocking(int fd);
    void handle_new_connection();
    void handle_timer();
    void remove_connection(int fd);
    void close_idle_connections();
    void drain_outgoing(int budget_ms);
};
