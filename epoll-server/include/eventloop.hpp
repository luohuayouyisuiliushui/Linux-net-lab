#pragma once
#include "config.hpp"
#include "uniquefd.hpp"
#include "channel.hpp"
#include <memory>
#include <atomic>
#include <sys/epoll.h>
using namespace std;

// 单线程事件循环：持有 epoll_fd，驱动 loop()。
// quit() 用 eventfd 唤醒阻塞中的 epoll_wait，可从信号处理回调里调用。
// 没有任务队列与互斥锁：所有回调都在本线程执行，不存在跨线程投递。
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

private:
    void handle_wakeup();

    UniqueFd epoll_fd_;
    UniqueFd wakeup_fd_;                   // eventfd：唤醒阻塞中的 epoll_wait
    unique_ptr<Channel> wakeup_channel_;
    atomic<bool> stopping_{false};
};
