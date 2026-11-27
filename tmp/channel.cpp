#include "channel.hpp"

// 注意：头文件里不需要写内联了，所有的实现都放在这里
void Channel::enable_reading() {
    events_ |= EPOLLIN;
    if(update_cb_) update_cb_(this);
}

void Channel::enable_writing() {
    events_ |= EPOLLOUT;
    if(update_cb_) update_cb_(this);
}

void Channel::disable_writing() {
    events_ &= ~EPOLLOUT;
    if(update_cb_) update_cb_(this);
}

void Channel::disable_all() {
    events_ = 0;
    if(update_cb_) update_cb_(this);
}

void Channel::handle_events() {
    if(revents_ & (EPOLLERR | EPOLLRDHUP | EPOLLHUP)) {
        if(error_cb_) error_cb_();
        else if(close_cb_) close_cb_();
        return;
    }
    if(revents_ & EPOLLIN)
        if(read_cb_) read_cb_();
    if(revents_ & EPOLLOUT)
        if(write_cb_) write_cb_();
}