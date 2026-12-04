#include "channel.hpp"

#include <sys/epoll.h>

#include "eventloop.hpp"

namespace net {

Channel::Channel(EventLoop* loop, int fd) : loop_(loop), fd_(fd) {
    // EPOLLET 是 fd 级属性：创建时就带上，后续 enable/disable 只改关注位。
    events_ = EPOLLET;
}

Channel::~Channel() {
    // 析构时确保已从 epoll 摘除：内核里的 data.ptr 指向 this，
    // 若对象先销毁而注册项还在，下一次 epoll_wait 就会拿到悬空指针。
    if(added_) loop_->remove_channel(this);
}

void Channel::enable_reading() {
    events_ |= (EPOLLIN | EPOLLRDHUP);
    update();
}

void Channel::enable_writing() {
    if(writing_) return;
    writing_ = true;
    events_ |= EPOLLOUT;
    update();
}

void Channel::disable_writing() {
    if(!writing_) return;
    writing_ = false;
    events_ &= ~EPOLLOUT;
    update();
}

void Channel::disable_all() {
    events_ = 0;
    update();
}

void Channel::remove() {
    if(!added_) return;
    loop_->remove_channel(this);
    added_ = false;
}

void Channel::update() {
    if(!added_) {
        loop_->add_channel(this);
        added_ = true;
    } else {
        loop_->mod_channel(this);
    }
}

void Channel::handle_event() {
    // 只对"绑定过所有者"的 Channel 做生命周期保护：连接类 Channel 由 tie 钉住；
    // accept/signal/wakeup 这类 Channel 的生命周期由 EventLoop 或 Server 保证，
    // 若这里对空 weak_ptr 一律 return，它们的事件就永远派发不到。
    std::shared_ptr<void> guard;
    if(tied_) {
        guard = tie_.lock();
        if(!guard) return;
    }

    if(revents_ & EPOLLERR) {
        if(error_cb_) error_cb_();
        return;
    }
    if(revents_ & (EPOLLHUP | EPOLLRDHUP)) {
        if(close_cb_) close_cb_();
        return;
    }
    if(revents_ & (EPOLLIN | EPOLLPRI)) {
        if(read_cb_) read_cb_();
    }
    if((revents_ & EPOLLOUT) && write_cb_) {
        write_cb_();
    }
}

} // namespace net
