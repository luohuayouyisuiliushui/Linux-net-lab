#pragma once 
#include "config.hpp"
#include "uniquefd.hpp"
#include "framecodec.hpp"
#include "channel.hpp"
#include "buffer.hpp"
#include <memory>
#include <functional>
#include <string>
using namespace std;
class Connection : public enable_shared_from_this<Connection> {
public:
    using CloseCallback = function<void(int)>;
    using MessageCallback = function<void(int, const FrameCodec::ParsedMessage&)>;
    explicit Connection(EventLoop* loop, UniqueFd&& fd, MessageCallback msg_cb, CloseCallback close_cb);
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    // 原样回显：沿用请求帧头（seq/type/length），不做重新封包
    void echo_message(const FrameCodec::ParsedMessage& msg);
    void connect_established();
    Channel* get_channel() { return channel_.get();}
private:
    void handle_read();
    void handle_write();
    void handle_close();
    void handle_error();
    void flush_send_buf();
    UniqueFd fd_;
    unique_ptr<Channel> channel_;
    FrameCodec codec_;
    Buffer send_buf_;
    Buffer recv_buf_;
    MessageCallback msg_cb_;
    CloseCallback close_cb_;
    bool closed_ = false;
    // 对端已半关闭：发送缓冲排空后立即收尾（避免丢掉最后一批回显）
    bool close_after_flush_ = false;
};