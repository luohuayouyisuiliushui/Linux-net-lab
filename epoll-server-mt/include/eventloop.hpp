#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "uniquefd.hpp"

namespace net {

class Channel;

// one loop per thread 的执行单元。
// 每个实例独占一个 epoll fd 和一个 eventfd；不同线程之间不共享任何可变状态，
// 唯一的跨线程入口是 run_in_loop()：投递到 pending_ 队列后写 eventfd 唤醒。
class EventLoop {
public:
    EventLoop();
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    void loop();
    void quit();

    // 线程安全。若已在 loop 所属线程，直接执行（避免不必要的队列往返）。
    void run_in_loop(std::function<void()> cb);

    void add_channel(Channel* ch);
    void mod_channel(Channel* ch);
    void remove_channel(Channel* ch);

    bool is_in_loop_thread() const {
        return tid_ == std::this_thread::get_id();
    }

private:
    void wakeup();
    void handle_wakeup();
    void do_pending();

    int epfd_;
    UniqueFd wakeup_fd_;
    std::unique_ptr<Channel> wakeup_channel_;

    std::mutex mu_;
    std::vector<std::function<void()>> pending_;

    std::atomic<bool> quit_{false};
    std::thread::id tid_;                       // 在 loop() 首次进入时确定
    std::unordered_map<int, Channel*> channels_; // 仅 loop 线程访问
};

} // namespace net
