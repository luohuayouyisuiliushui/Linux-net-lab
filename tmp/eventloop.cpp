#include "eventloop.hpp"
#include <stdexcept>
#include <cstring>
#include <cerrno>
#include <cstdio>
using namespace std;
EventLoop::EventLoop() {
    epoll_fd_.reset(epoll_create1(0));
    if(epoll_fd_.get() < 0) 
        throw runtime_error("epoll_create1 failed: " + string(strerror(errno)));
}
void EventLoop::loop() {
    struct epoll_event events[64];
    while(!quit_) {
        int n = epoll_wait(epoll_fd_.get(), events, 64, -1);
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
}
void EventLoop::update_channel(Channel* channel) {
    int fd = channel->fd();
    if(channel->events() == 0) {
        if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, fd, nullptr) < 0 && errno != ENOENT)
            perror("epoll_ctl DEL failed");
        return;
    }
    struct epoll_event ev{};
    ev.events   = channel->events() | EPOLLET | EPOLLRDHUP;
    ev.data.ptr = channel;
    if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_MOD, fd, &ev) < 0) {
        if(errno == ENOENT) {
            // 首次注册：MOD 找不到该 fd 就走 ADD
            if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_ADD, fd, &ev) < 0)
                perror("epoll_ctl ADD failed");
        } else {
            perror("epoll_ctl MOD failed");
        }
    }
}

void EventLoop::remove_channel(Channel* channel) {
    // disable_all() 已经把 fd 摘掉时这里会 ENOENT，属正常幂等收尾，不该报错
    if(epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, channel->fd(), nullptr) < 0
       && errno != ENOENT && errno != EBADF)
        perror("epoll_ctl DEL failed");
}