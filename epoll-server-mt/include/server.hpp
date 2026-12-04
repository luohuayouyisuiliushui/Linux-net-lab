#pragma once
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "channel.hpp"
#include "connection.hpp"
#include "eventloop.hpp"
#include "uniquefd.hpp"

namespace net {

// main loop 只做 accept 和派发；连接一旦交给 sub loop，主线程不再碰它。
class EpollServer {
public:
    EpollServer(std::uint16_t port, int threads);
    ~EpollServer();

    void start();   // 阻塞：起 sub 线程后进入 main loop

private:
    void setup_listen();
    void setup_signal();
    void handle_accept();
    void remove_connection(int fd);
    void quit_all();

    std::uint16_t port_;
    int thread_count_;

    EventLoop main_loop_;
    std::vector<std::unique_ptr<EventLoop>> sub_loops_;
    std::vector<std::thread> worker_threads_;
    std::size_t next_ = 0;                 // 仅 main loop 线程访问，无需原子

    UniqueFd listen_fd_;
    std::unique_ptr<Channel> accept_channel_;
    UniqueFd signal_fd_;
    std::unique_ptr<Channel> signal_channel_;

    // 连接表是唯一的跨 loop 共享结构：增删都要过这把锁，
    // 锁内只做 map 操作，不涉及任何 I/O。
    std::mutex mu_;
    std::unordered_map<int, std::shared_ptr<Connection>> conns_;
};

} // namespace net
