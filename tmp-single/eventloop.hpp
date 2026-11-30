#pragma once
#include "config.hpp"
#include "uniquefd.hpp"
#include "channel.hpp"
#include <memory>
#include <atomic>
#include <sys/epoll.h>

// 单线程事件循环：持有 epoll_fd，驱动 loop()。
// quit() 用 eventfd 唤醒阻塞中的 epoll_wait，可从信号处理回调里调用。
class EventLoop {
public:
    EventLoop();
    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    void loop();
    void update_channel(Channel* channel);
    void remove_channel(Channel* channel);
    void quit();
    bool is_stopped() const { return stopping_.load(); }

private:
    void handle_wakeup();

    UniqueFd epoll_fd_;
    UniqueFd wakeup_fd_;
    std::unique_ptr<Channel> wakeup_channel_;
    std::atomic<bool> stopping_{false};
};
