#pragma once
#include <cstdint>
#include <functional>
#include <memory>

namespace net {

class EventLoop;

// fd + 关注的事件掩码 + 回调。只做 epoll 的适配，不含业务语义。
// tie_ 的作用：回调执行期间用 weak_ptr 提升成 shared_ptr，钉住 Connection
// 的生命周期；否则回调里把对象从连接表删掉会导致 this 在函数中途被析构。
class Channel {
public:
    using Callback = std::function<void()>;

    Channel(EventLoop* loop, int fd);
    ~Channel();

    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    void set_read_cb(Callback cb)  { read_cb_ = std::move(cb); }
    void set_write_cb(Callback cb) { write_cb_ = std::move(cb); }
    void set_close_cb(Callback cb) { close_cb_ = std::move(cb); }
    void set_error_cb(Callback cb) { error_cb_ = std::move(cb); }

    void tie(const std::shared_ptr<void>& obj) {
        tie_ = obj;
        tied_ = true;
    }

    void enable_reading();
    void enable_writing();
    void disable_writing();
    void disable_all();
    void remove();

    int fd() const { return fd_; }
    std::uint32_t events() const { return events_; }
    void set_revents(std::uint32_t r) { revents_ = r; }
    bool writing() const { return writing_; }

    void handle_event();

private:
    void update();

    EventLoop* loop_;
    int fd_;
    std::uint32_t events_ = 0;
    std::uint32_t revents_ = 0;
    bool writing_ = false;
    bool added_ = false;
    bool tied_ = false;            // 是否绑定过所有者；空 weak_ptr 无法区分"未绑定"和"已失效"
    std::weak_ptr<void> tie_;
    Callback read_cb_;
    Callback write_cb_;
    Callback close_cb_;
    Callback error_cb_;
};

} // namespace net
