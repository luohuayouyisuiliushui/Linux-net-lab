#pragma once
#include "uniquefd.hpp"
#include "channel.hpp"
#include <vector>
#include <sys/epoll.h>
class EventLoop {
public:
    EventLoop();
    ~EventLoop() = default;
    void loop();
    void update_channel(Channel* channel);
    void remove_channel(Channel* channel);
private:
    UniqueFd epoll_fd_;
    bool quit_{false};
};