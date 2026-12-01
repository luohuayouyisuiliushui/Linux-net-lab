#pragma once 
#include <cstdint>
#include <functional>
#include <memory>
#include <sys/epoll.h>
using namespace std;
class EventLoop;
class Channel {
public:
    using ReadCallback = function<void()>;
    using WriteCallback = function<void()>;
    using CloseCallback = function<void()>;
    using ErrorCallback = function<void()>;
private:
    EventLoop* loop_;
    const int fd_;
    uint32_t events_ = 0;
    uint32_t revents_ = 0;
    // 是否已成功注册进 epoll。events_ 只表达"期望订阅什么"，
    // epoll_ctl 失败时 events_ 仍非 0，但内核根本没在监听这个 fd。
    bool registered_ = false;
    ReadCallback read_cb_;
    WriteCallback write_cb_;
    CloseCallback close_cb_;
    ErrorCallback error_cb_;
    // owner 的弱引用：handle_events 期间临时锁住 owner，防止回调里把 Channel 连同 owner 一起销毁
    weak_ptr<void> tie_;
public:
    explicit Channel(EventLoop* loop, int fd) : loop_(loop), fd_(fd) {}
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    ~Channel() = default;
    void tie(const shared_ptr<void>& owner) { tie_ = owner; }
    int fd() const { return fd_; }
    uint32_t events() const { return events_; }
    void set_revents(uint32_t revt) { revents_ = revt; }
    void set_read_callback(ReadCallback cb) { read_cb_ = move(cb); }
    void set_write_callback(WriteCallback cb) { write_cb_ = move(cb); }
    void set_close_callback(CloseCallback cb) { close_cb_ = move(cb); }
    void set_error_callback(ErrorCallback cb) { error_cb_ = move(cb); }
    bool is_writing() const { return events_ & EPOLLOUT;}
    bool is_none_event() const { return events_ == 0;}
    bool registered() const { return registered_; }
    void set_registered(bool v) { registered_ = v; }
    void enable_reading();
    void enable_writing();
    void disable_reading();
    void disable_writing();
    void disable_all();
    void handle_events();
};