#pragma once
#include "config.hpp"
#include "connection.hpp"
#include "eventloop.hpp"
#include "framecodec.hpp"
#include "uniquefd.hpp"
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <unordered_map>

namespace net {

// 业务处理器：每收到一个完整帧调用一次。
// Server 只负责网络接入与连接生命周期，怎么处理由注入的 handler 决定，
// 因此换业务（echo / 广播 / 别的协议）不需要改 Server 源码。
using BusinessHandler = std::function<void(Connection&, const FrameCodec::ParsedMessage&)>;

// 单线程版：一个 EventLoop 管理 listen fd、定时器与所有 conn fd。
// 连接表归 Server 对象所有。
class EpollServer {
public:
    // cfg 由 main 从命令行填好；handler 必填，Server 不假设任何业务语义
    EpollServer(ServerConfig cfg, BusinessHandler handler);
    ~EpollServer();
    EpollServer(const EpollServer&) = delete;
    EpollServer& operator=(const EpollServer&) = delete;

    void run();
    void stop();

private:
    void handle_new_connection();
    void handle_timer();
    void remove_connection(int fd);
    void close_idle_connections();
    void drain_outgoing(int budget_ms);
    // 丢弃新连接的统一出口：按秒限速，避免被刷连接时日志把事件循环拖死
    void note_accept_dropped(const char* why, std::size_t count = 1);

    ServerConfig cfg_;                  // 必须最先声明：后续成员的初始化会读它
    EventLoop main_loop_;
    UniqueFd listen_fd_;
    UniqueFd timer_fd_;                 // 周期定时器，用于扫描空闲连接
    std::unordered_map<int, std::shared_ptr<Connection>> connections_;
    std::unique_ptr<Channel> accept_channel_;
    std::unique_ptr<Channel> timer_channel_;
    BusinessHandler handler_;
    UniqueFd idle_fd_;                  // EMFILE 时预留的 fd
    std::size_t dropped_since_log_ = 0; // 上次告警后丢弃的新连接数
    std::chrono::steady_clock::time_point last_drop_log_{};
};

} // namespace net
