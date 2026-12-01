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

    // wakeup fd 注册进本 loop：可读时把任务队列 drain 出来执行
    wakeup_channel_ = make_unique<Channel>(this, wakeup_fd_.get());
    wakeup_channel_->set_read_callback([this]() { this->handle_wakeup(); });
    wakeup_channel_->enable_reading();
}

EventLoop::~EventLoop() = default;

void EventLoop::wakeup() {
    uint64_t one = 1;
    ssize_t n = ::write(wakeup_fd_.get(), &one, sizeof(one));
    if(n != sizeof(one) && errno != EAGAIN)
        perror("eventfd write failed");
}

bool EventLoop::run_in_loop(Task task) {
    // 停机后不再收任务：否则任务永远躺在队列里，里面捕获的 fd 无人关闭。
    if(stopping_.load()) return false;
    {
        lock_guard<mutex> lock(mutex_);
        pending_tasks_.push_back(move(task));
    }
    wakeup();
    return true;
}

void EventLoop::quit() {
    stopping_.store(true);
    wakeup();
}

void EventLoop::handle_wakeup() {
    uint64_t val;
    ssize_t n = ::read(wakeup_fd_.get(), &val, sizeof(val));
    if(n != sizeof(val) && errno != EAGAIN)
        perror("eventfd read failed");
    process_tasks();
}

void EventLoop::process_tasks() {
    vector<Task> tasks;
    {
        lock_guard<mutex> lock(mutex_);
        tasks.swap(pending_tasks_);
    }
    for(auto& t : tasks)
        if(t) t();
}

void EventLoop::loop() {
    struct epoll_event events[NET_EVENTS_MAX];
    while(!stopping_.load()) {
        int n = epoll_wait(epoll_fd_.get(), events, NET_EVENTS_MAX, -1);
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
    }
    process_tasks();   // 退出前把残留任务清掉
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
