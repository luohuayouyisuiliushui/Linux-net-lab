#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <sys/epoll.h>

namespace net {

class EventLoop;

// fd + 事件掩码 + 回调的适配层：把 epoll 的事件位翻译成"该调哪个回调"。
// 自身不持有 fd，也不持有 owner；owner 通过 tie() 把自己钉在回调执行期间。
class Channel {
public:
    using ReadCallback  = std::function<void()>;
    using WriteCallback = std::function<void()>;
    using CloseCallback = std::function<void()>;
    // 读回调返回后是否还有已收未解析的数据（连接层自己判断）。
    using PendingCallback = std::function<bool()>;

    explicit Channel(EventLoop* loop, int fd) : loop_(loop), fd_(fd) {}
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    void tie(const std::shared_ptr<void>& owner) { tie_ = owner; }

    int fd() const { return fd_; }
    uint32_t events() const { return events_; }
    void set_revents(uint32_t revt) { revents_ = revt; }

    void set_read_callback(ReadCallback cb) { read_cb_ = std::move(cb); }
    void set_write_callback(WriteCallback cb) { write_cb_ = std::move(cb); }
    void set_close_callback(CloseCallback cb) { close_cb_ = std::move(cb); }
    void set_pending_callback(PendingCallback cb) { has_pending_cb_ = std::move(cb); }

    bool is_writing() const { return (events_ & EPOLLOUT) != 0; }
    bool is_none_event() const { return events_ == 0; }

    // 是否已成功注册进 epoll。events_ 只表达"期望订阅什么"，
    // epoll_ctl 失败时 events_ 仍非 0，但内核根本没在监听这个 fd。
    bool registered() const { return registered_; }
    void set_registered(bool v) { registered_ = v; }

    void enable_reading();
    void enable_writing();
    void disable_reading();
    void disable_writing();
    void disable_all();
    void handle_events();

private:
    EventLoop* loop_;
    const int fd_;
    uint32_t events_  = 0;
    uint32_t revents_ = 0;
    bool registered_  = false;
    ReadCallback read_cb_;
    WriteCallback write_cb_;
    CloseCallback close_cb_;
    PendingCallback has_pending_cb_;
    // owner 的弱引用：handle_events 期间临时锁住 owner，
    // 防止回调里把 Channel 连同 owner 一起销毁后 this 悬空
    std::weak_ptr<void> tie_;
};

} // namespace net
