#include "eventloop.hpp"

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <vector>

#include "channel.hpp"
#include "config.hpp"

namespace net {

EventLoop::EventLoop() : epfd_(::epoll_create1(EPOLL_CLOEXEC)) {
    // eventfd 作为跨线程唤醒源：写 8 字节即让 epoll_wait 返回。
    // 相比 pipe 只占一个 fd，且计数器语义天然做批处理（多次写只唤醒一次）。
    wakeup_fd_.reset(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    wakeup_channel_ = std::make_unique<Channel>(this, wakeup_fd_.get());
    wakeup_channel_->set_read_cb([this] { handle_wakeup(); });
    wakeup_channel_->enable_reading();
}

EventLoop::~EventLoop() {
    ::close(epfd_);
}

void EventLoop::loop() {
    // 线程归属在这里确定，而不是构造函数：EventLoop 可以在主线程创建、
    // 交给子线程执行，只有 loop() 跑起来才知道自己归谁。
    tid_ = std::this_thread::get_id();

    std::vector<epoll_event> events(kEventsMax);
    while(!quit_.load(std::memory_order_acquire)) {
        int n = ::epoll_wait(epfd_, events.data(), static_cast<int>(events.size()), -1);
        if(n < 0) {
            if(errno == EINTR) continue;
            break;
        }
        for(int i = 0; i < n; ++i) {
            auto* ch = static_cast<Channel*>(events[i].data.ptr);
            ch->set_revents(events[i].events);
            ch->handle_event();
        }
        // 一批事件派发完之后再执行跨线程任务：任务里可能删除本批其他 Channel，
        // 放在批次边界执行就不会破坏正在遍历的 events 数组。
        do_pending();
    }
    do_pending();
}

void EventLoop::quit() {
    quit_.store(true, std::memory_order_release);
    wakeup();
}

void EventLoop::run_in_loop(std::function<void()> cb) {
    if(is_in_loop_thread()) {
        cb();
        return;
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        pending_.push_back(std::move(cb));
    }
    wakeup();
}

void EventLoop::add_channel(Channel* ch) {
    epoll_event ev{};
    ev.events = ch->events();
    ev.data.ptr = ch;
    ::epoll_ctl(epfd_, EPOLL_CTL_ADD, ch->fd(), &ev);
    channels_[ch->fd()] = ch;
}

void EventLoop::mod_channel(Channel* ch) {
    epoll_event ev{};
    ev.events = ch->events();
    ev.data.ptr = ch;
    ::epoll_ctl(epfd_, EPOLL_CTL_MOD, ch->fd(), &ev);
}

void EventLoop::remove_channel(Channel* ch) {
    ::epoll_ctl(epfd_, EPOLL_CTL_DEL, ch->fd(), nullptr);
    channels_.erase(ch->fd());
}

void EventLoop::wakeup() {
    std::uint64_t one = 1;
    ssize_t n = ::write(wakeup_fd_.get(), &one, sizeof(one));
    (void)n;
}

void EventLoop::handle_wakeup() {
    std::uint64_t v = 0;
    while(::read(wakeup_fd_.get(), &v, sizeof(v)) > 0) {
    }
}

void EventLoop::do_pending() {
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard<std::mutex> lk(mu_);
        tasks.swap(pending_);
    }
    for(auto& task : tasks) task();
}

} // namespace net
