#include "eventloop.hpp"
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <sys/eventfd.h>
#include <unistd.h>

namespace net {

EventLoop::EventLoop() {
    epoll_fd_.reset(::epoll_create1(EPOLL_CLOEXEC));
    if(epoll_fd_.get() < 0)
        throw std::runtime_error("epoll_create1 failed: " + std::string(std::strerror(errno)));
    wakeup_fd_.reset(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    if(wakeup_fd_.get() < 0)
        throw std::runtime_error("eventfd failed: " + std::string(std::strerror(errno)));

    // wakeup fd 注册进本 loop：可读时把 eventfd 计数读掉即可，没有任务要跑
    wakeup_channel_ = std::make_unique<Channel>(this, wakeup_fd_.get());
    wakeup_channel_->set_read_callback([this]() { this->handle_wakeup(); });
    wakeup_channel_->enable_reading();
    if(!wakeup_channel_->registered())
        throw std::runtime_error("eventfd 注册进 epoll 失败: " + std::string(std::strerror(errno)));
}

EventLoop::~EventLoop() = default;

void EventLoop::handle_wakeup() {
    // ET 模式必须把计数读干净；EINTR 是被信号打断的正常返回，不算错
    uint64_t val = 0;
    ssize_t n = ::read(wakeup_fd_.get(), &val, sizeof(val));
    if(n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        std::perror("eventfd read failed");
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

void EventLoop::drain_pending_tasks(int max_ms) {
    if(max_ms <= 0) return;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(max_ms);

    // 任务可能再次 queue_after_batch（read_budget 用尽时每帧一个续读任务），
    // 所以边跑边搬，直到队列空或预算到点。每轮结束清 retired_：任务里关掉的
    // 连接要到本批任务跑完才能析构，和 loop() 的时序保持一致。
    while(!pending_tasks_.empty() && std::chrono::steady_clock::now() < deadline) {
        auto tasks = std::move(pending_tasks_);
        pending_tasks_.clear();
        for(auto& task : tasks) task();
        if(!retired_.empty()) retired_.clear();
    }
    // 到点仍未跑的任务直接丢弃；捕获的 shared_ptr 在这里释放
    pending_tasks_.clear();
}

void EventLoop::loop() {
    struct epoll_event events[kEventsMax];
    while(!stopping_.load()) {
        // 有待跑任务时用 0 超时先回到 epoll 看一眼其它 fd，避免任务队列把 I/O 饿住；
        // 没有任务才阻塞等待。任务本身在本批事件派发之后执行。
        const int timeout = pending_tasks_.empty() ? -1 : 0;
        int n = ::epoll_wait(epoll_fd_.get(), events, static_cast<int>(kEventsMax), timeout);
        if(n < 0) {
            if(errno == EINTR) continue;
            std::perror("epoll_wait failed");
            break;
        }
        for(int i = 0; i < n; i++) {
            Channel* active_channel = static_cast<Channel*>(events[i].data.ptr);
            active_channel->set_revents(events[i].events);
            active_channel->handle_events();
        }

        // 本批事件全部派发完，才允许析构被摘除的连接：
        // 否则本批 events[] 里指向该连接的 Channel* 会变成悬空指针。
        // 延后任务在本批派发之后、retired 清理之前跑：任务里关闭的连接同样进 retired_。
        if(!pending_tasks_.empty()) {
            auto tasks = std::move(pending_tasks_);
            pending_tasks_.clear();
            for(auto& task : tasks) task();
        }
        if(!retired_.empty()) retired_.clear();
    }
}

void EventLoop::update_channel(Channel* channel) {
    int fd = channel->fd();
    if(channel->events() == 0) {
        // 从未注册过的 fd 不必 DEL，省一次必然 ENOENT 的系统调用
        if(!channel->registered()) return;
        if(::epoll_ctl(epoll_fd_.get(), EPOLL_CTL_DEL, fd, nullptr) < 0 && errno != ENOENT)
            std::perror("epoll_ctl DEL failed");
        channel->set_registered(false);
        return;
    }
    struct epoll_event ev{};
    ev.events   = channel->events() | EPOLLET | EPOLLRDHUP;
    ev.data.ptr = channel;

    // registered_ 决定起始 op：新 fd 直接 ADD，避免先 MOD 吃一次 ENOENT。
    // 两种回退都保留，防止标志与实际内核状态不同步（如上次 DEL 失败）。
    int op = channel->registered() ? EPOLL_CTL_MOD : EPOLL_CTL_ADD;
    if(::epoll_ctl(epoll_fd_.get(), op, fd, &ev) < 0) {
        const int first = errno;
        if(op == EPOLL_CTL_MOD && first == ENOENT)       op = EPOLL_CTL_ADD;
        else if(op == EPOLL_CTL_ADD && first == EEXIST)  op = EPOLL_CTL_MOD;
        else {
            std::perror(op == EPOLL_CTL_ADD ? "epoll_ctl ADD failed" : "epoll_ctl MOD failed");
            channel->set_registered(false);
            return;
        }
        if(::epoll_ctl(epoll_fd_.get(), op, fd, &ev) < 0) {
            std::perror(op == EPOLL_CTL_ADD ? "epoll_ctl ADD failed" : "epoll_ctl MOD failed");
            channel->set_registered(false);
            return;
        }
    }
    channel->set_registered(true);
}

} // namespace net
