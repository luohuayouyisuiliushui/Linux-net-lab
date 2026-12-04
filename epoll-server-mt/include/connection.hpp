#pragma once
#include <functional>
#include <memory>
#include <string>

#include "buffer.hpp"
#include "channel.hpp"
#include "uniquefd.hpp"

namespace net {

class EventLoop;

// 一条连接的全部状态：fd、Channel、收发缓冲、关闭标志。
// 生命周期约定：只被 Server 的连接表持有 shared_ptr；Channel 通过 tie_ 弱引用它。
// 所有方法都必须在所属 EventLoop 线程调用。
class Connection : public std::enable_shared_from_this<Connection> {
public:
    using CloseCallback = std::function<void(int fd)>;

    Connection(EventLoop* loop, int fd, CloseCallback on_close);
    ~Connection();

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    void start();
    void send(const char* data, std::size_t n);
    int fd() const { return fd_.get(); }
    bool closed() const { return closed_; }

private:
    void handle_read();
    void handle_write();
    void handle_close();
    void handle_error();
    void do_write();
    void close();

    EventLoop* loop_;
    UniqueFd fd_;
    std::unique_ptr<Channel> channel_;
    Buffer in_;
    Buffer out_;
    bool closed_ = false;
    CloseCallback on_close_;
};

} // namespace net
