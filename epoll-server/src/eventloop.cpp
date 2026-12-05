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
    // 可从信号处理函数里调用：这里只允许 atomic store 与 write()，
    // 两者都是 async-signal-safe。不要在这里加 perror/printf/cerr——
    // stdio 锁在信号上下文里可能死锁。
    stopping_.store(true);
    uint64_t one = 1;
    // eventfd 计数溢出才会 EAGAIN，视为已唤醒即可，不报错
    ssize_t n = ::write(wakeup_fd_.get(), &one, sizeof(one));
    (void)n;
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
        // 从未注册过的 fd 不必 DEL，省一次必然 ENOENT 的系统调用
        if(!channel->registered()) return;
        if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, fd, nullptr) < 0 && errno != ENOENT)
            perror("epoll_ctl DEL failed");
        channel->set_registered(false);
        return;
    }
    struct epoll_event ev{};
    ev.events   = channel->events() | EPOLLET | EPOLLRDHUP;
    ev.data.ptr = channel;

    // registered_ 决定起始 op：新 fd 直接 ADD，避免先 MOD 吃一次 ENOENT。
    // 两种回退都保留，防止标志与实际内核状态不同步（如上次 DEL 失败）。
    int op = channel->registered() ? EPOLL_CTL_MOD : EPOLL_CTL_ADD;
    if(epoll_ctl(epoll_fd_.get(), op, fd, &ev) < 0) {
        const int first = errno;
        if(op == EPOLL_CTL_MOD && first == ENOENT)       op = EPOLL_CTL_ADD;
        else if(op == EPOLL_CTL_ADD && first == EEXIST)  op = EPOLL_CTL_MOD;
        else {
            perror(op == EPOLL_CTL_ADD ? "epoll_ctl ADD failed" : "epoll_ctl MOD failed");
            channel->set_registered(false);
            return;
        }
        if(epoll_ctl(epoll_fd_.get(), op, fd, &ev) < 0) {
            perror(op == EPOLL_CTL_ADD ? "epoll_ctl ADD failed" : "epoll_ctl MOD failed");
            channel->set_registered(false);
            return;
        }
    }
    channel->set_registered(true);
}
