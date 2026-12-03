#include "eventloop.hpp"
#include <stdexcept>
#include <cstring>
#include <cerrno>
#include <cstdio>
#include <sys/eventfd.h>
#include <unistd.h>
using namespace std;

EventLoop::EventLoop() {
    epoll_fd_.reset(epoll_create1(0));
    if(epoll_fd_.get() < 0)
        throw runtime_error("epoll_create1 failed: " + string(strerror(errno)));
    wakeup_fd_.reset(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    if(wakeup_fd_.get() < 0)
        throw runtime_error("eventfd failed: " + string(strerror(errno)));

    // wakeup fd 注册进本 loop：可读时把 eventfd 计数读掉即可，没有任务要跑
    wakeup_channel_ = make_unique<Channel>(this, wakeup_fd_.get());
    wakeup_channel_->set_read_callback([this]() { this->handle_wakeup(); });
    wakeup_channel_->enable_reading();
}

EventLoop::~EventLoop() = default;

void EventLoop::handle_wakeup() {
    uint64_t val;
    ssize_t n = ::read(wakeup_fd_.get(), &val, sizeof(val));
    if(n != sizeof(val) && errno != EAGAIN)
        perror("eventfd read failed");
}

void EventLoop::quit() {
    // 可从信号处理函数里调用：只有 atomic store 和 write()，都是 async-signal-safe
    stopping_.store(true);
    uint64_t one = 1;
    ssize_t n = ::write(wakeup_fd_.get(), &one, sizeof(one));
    if(n != sizeof(one) && errno != EAGAIN)
        perror("eventfd write failed");
}

void EventLoop::loop() {
    struct epoll_event events[net::kEventsMax];
    while(!stopping_.load()) {
        int n = epoll_wait(epoll_fd_.get(), events, static_cast<int>(net::kEventsMax), -1);
        if(n < 0) {
            if(errno == EINTR) continue;
            perror("epoll_wait failed");
            break;
        }
        for(int i = 0; i < n; i++) {
            Channel* active_channel = static_cast<Channel*>(events[i].data.ptr);
            active_channel->set_revents(events[i].events);
            active_channel->handle_events();
        }
        // 本轮事件全部派发完，才允许析构被摘除的连接：
        // 否则本批 events[] 里指向该连接的 Channel* 会变成悬空指针
        if(!retired_.empty()) retired_.clear();
    }
}

void EventLoop::update_channel(Channel* channel) {
    int fd = channel->fd();
    if(channel->events() == 0) {
        if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, fd, nullptr) < 0 && errno != ENOENT)
            perror("epoll_ctl DEL failed");
        channel->set_registered(false);
        return;
    }
    struct epoll_event ev{};
    ev.events   = channel->events() | EPOLLET | EPOLLRDHUP;
    ev.data.ptr = channel;
    if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_MOD, fd, &ev) < 0) {
        if(errno == ENOENT) {
            if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_ADD, fd, &ev) < 0) {
                perror("epoll_ctl ADD failed");
                channel->set_registered(false);
                return;
            }
        } else {
            perror("epoll_ctl MOD failed");
            channel->set_registered(false);
            return;
        }
    }
    channel->set_registered(true);
}

void EventLoop::remove_channel(Channel* channel) {
    if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, channel->fd(), nullptr) < 0
       && errno != ENOENT && errno != EBADF)
        perror("epoll_ctl DEL failed");
    channel->set_registered(false);
}
