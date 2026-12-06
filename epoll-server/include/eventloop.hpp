#pragma once
#include "channel.hpp"
#include "config.hpp"
#include "uniquefd.hpp"
#include <atomic>
#include <memory>
#include <utility>
#include <vector>
#include <sys/epoll.h>

namespace net {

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
    void quit();

    // 延后释放：把对象析构推迟到本轮 epoll 事件全部派发完之后。
    // 一次 epoll_wait 返回的 events[] 里可能还留着已关闭连接的 Channel*，
    // 在派发途中析构会让后续 handle_events 访问悬空指针。
    // 用 shared_ptr<void> 做类型擦除，EventLoop 不需要认识 Connection。
    void retire(std::shared_ptr<void> obj) { retired_.push_back(std::move(obj)); }

private:
    void handle_wakeup();

    UniqueFd epoll_fd_;
    UniqueFd wakeup_fd_;                   // eventfd：唤醒阻塞中的 epoll_wait
    std::unique_ptr<Channel> wakeup_channel_;
    std::vector<std::shared_ptr<void>> retired_;   // 本轮待析构对象，loop 末尾统一清空
    std::atomic<bool> stopping_{false};
};

} // namespace net
