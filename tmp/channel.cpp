#include "channel.hpp"
#include "eventloop.hpp"

void Channel::enable_reading() {
    events_ |= EPOLLIN;
    loop_->update_channel(this);
}

void Channel::enable_writing() {
    events_ |= EPOLLOUT;
    loop_->update_channel(this);
}

void Channel::disable_writing() {
    events_ &= ~EPOLLOUT;
    loop_->update_channel(this);
}

void Channel::disable_all() {
    events_ = 0;
    loop_->update_channel(this);
}

void Channel::handle_events() {
    // 回调里可能触发 Connection 析构（进而销毁本 Channel）：
    // 先锁住 owner，保证本函数执行期间 this 不会被释放
    auto guard = tie_.lock();

    if(revents_ & EPOLLERR) {
        if(error_cb_) { error_cb_(); return; }
        if(close_cb_) { close_cb_(); return; }
    }
    // 对端半关闭（EPOLLRDHUP）时缓冲区里可能还有数据，必须先交给读回调读干净，
    // 由它读到 0 之后再收尾；直接 close 会丢掉最后一批数据并向对端发 RST
    if(revents_ & (EPOLLIN | EPOLLRDHUP | EPOLLHUP)) {
        if(read_cb_) {
            read_cb_();
        } else if(revents_ & (EPOLLRDHUP | EPOLLHUP)) {
            if(close_cb_) { close_cb_(); return; }
        }
    }
    if(revents_ & EPOLLOUT) {
        if(write_cb_) write_cb_();
    }
}
