#pragma once
#include "config.hpp"
#include "uniquefd.hpp"
#include "framecodec.hpp"
#include "channel.hpp"
#include "buffer.hpp"
#include <memory>
#include <functional>
#include <chrono>
#include <string>
using namespace std;
class Connection : public enable_shared_from_this<Connection> {
public:
    using CloseCallback = function<void(int)>;
    using MessageCallback = function<void(int, const FrameCodec::ParsedMessage&)>;
    // send_high_water：发送缓冲高水位，0 表示关闭背压保护
    explicit Connection(EventLoop* loop, UniqueFd&& fd, MessageCallback msg_cb, CloseCallback close_cb,
                        std::size_t send_high_water = net::kDefaultSendHighWater);
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    // 按给定帧头发一帧。业务层通过它发送任意数据，Connection 不假设业务语义。
    void send_frame(const FrameCodec::Header& hdr, const string& payload);
    // 原样回显：沿用请求帧头，等价于 send_frame(msg.hdr, msg.payload)
    void echo_message(const FrameCodec::ParsedMessage& msg);

    void connect_established();
    Channel* get_channel() { return channel_.get();}

    int fd() const { return fd_.get(); }
    // 距上次读写的秒数，用于空闲连接超时判断
    long idle_seconds() const;
    // 请求关闭：把发送缓冲排空后再断开，不丢数据（用于对端 FIN 的收尾）
    void graceful_close();
    // 立即关闭：不等待发送缓冲排空。用于资源保护路径（空闲回收、超限驱逐），
    // 这类场景对端通常已停读，等排空等于永不关闭。
    void force_close();

private:
    void handle_read();
    void handle_write();
    void handle_close();
    void handle_error();
    void flush_send_buf();
    void touch() { last_active_ = chrono::steady_clock::now(); }

    UniqueFd fd_;
    unique_ptr<Channel> channel_;
    FrameCodec codec_;
    Buffer send_buf_;
    Buffer recv_buf_;
    MessageCallback msg_cb_;
    CloseCallback close_cb_;
    chrono::steady_clock::time_point last_active_ = chrono::steady_clock::now();
    bool closed_ = false;
    // 对端已半关闭：发送缓冲排空后立即收尾（避免丢掉最后一批回显）
    bool close_after_flush_ = false;
    // 发送缓冲高水位（字节），0 = 关闭；由 ServerConfig 注入
    std::size_t send_high_water_ = net::kDefaultSendHighWater;
};
