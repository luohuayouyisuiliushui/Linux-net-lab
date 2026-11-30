#pragma once
#include "config.hpp"
#include "uniquefd.hpp"
#include "channel.hpp"
#include <vector>
#include <memory>
#include <functional>
#include <mutex>
#include <atomic>
#include <sys/epoll.h>

// 事件循环：持有 epoll_fd，驱动 loop()。
// 跨线程安全接口：run_in_loop() 投递任务、quit() 停止，二者可从任意线程调用；
// 其余（update_channel/remove_channel）只允许在本 loop 线程内调用。
class EventLoop {
public:
    using Task = std::function<void()>;
    EventLoop();
    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    void loop();
    void update_channel(Channel* channel);
    void remove_channel(Channel* channel);

    // 线程安全：把任务排进本 loop 的任务队列并唤醒
    void run_in_loop(Task task);
    // 线程安全：置停止标志并唤醒
    void quit();
    bool is_stopped() const { return stopping_.load(); }

private:
    void handle_wakeup();
    void wakeup();
    void process_tasks();

    UniqueFd epoll_fd_;
    UniqueFd wakeup_fd_;                       // eventfd：跨线程唤醒
    std::unique_ptr<Channel> wakeup_channel_;  // 注册到本 loop 的 epoll
    std::mutex mutex_;
    std::vector<Task> pending_tasks_;
    std::atomic<bool> stopping_{false};
};
