#pragma once 
#include <iostream>
#include <cstdint>
#include <functional>
#include <sys/epoll.h>
using namespace std;
class Channel {
public:
    using ReadCallback = function<void()>;
    using WriteCallback = function<void()>;
    using CloseCallback = function<void()>;
    using ErrorCallback = function<void()>;
    using UpdateCallback = function<void(Channel*)>;
private:
    const int fd_;
    uint32_t events_ = 0;
    uint32_t revents_ = 0;
    ReadCallback read_cb_;
    WriteCallback write_cb_;
    CloseCallback close_cb_;
    ErrorCallback error_cb_;
    UpdateCallback update_cb_;
public:
    explicit Channel(int fd) : fd_(fd) {}
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    ~Channel() = default;
    int fd() const { return fd_; }
    uint32_t events() const { return events_; }
    void set_revents(uint32_t revt) { revents_ = revt; }
    void set_read_callback(ReadCallback cb) { read_cb_ = move(cb); }
    void set_write_callback(WriteCallback cb) { write_cb_ = move(cb); }
    void set_close_callback(CloseCallback cb) { close_cb_ = move(cb); }
    void set_error_callback(ErrorCallback cb) { error_cb_ = move(cb); }
    void set_update_callback(UpdateCallback cb) { update_cb_ = move(cb); }
    bool is_writing() const { return events_ & EPOLLOUT;}
    bool is_reading() const { return events_ & EPOLLIN;}
    bool is_none_event() const { return events_ == 0;}
    void enable_reading();
    void enable_writing();
    void disable_writing();
    void disable_all();
    void handle_events();
};