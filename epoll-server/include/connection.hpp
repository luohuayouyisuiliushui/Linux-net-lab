#pragma once
#include "buffer.hpp"
#include "channel.hpp"
#include "config.hpp"
#include "framecodec.hpp"
#include "uniquefd.hpp"
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace net {

class EventLoop;

// 一条连接的生命周期与读写状态机。
// 只认字节与帧，不认业务语义：完整帧交给 msg_cb_，由它决定怎么回。
class Connection : public std::enable_shared_from_this<Connection> {
public:
    // 关闭回调：fd 已经从 epoll 摘掉，Server 据此把连接从连接表里划掉
    using CloseCallback = std::function<void(int)>;
    // 收帧回调：直接给 Connection 自身，业务层不用再按 fd 反查对象
    using MessageCallback = std::function<void(Connection&, const FrameCodec::ParsedMessage&)>;

    // send_high_water：单连接发送缓冲高水位，0 表示关闭背压保护
    // read_budget：单次读事件最多处理多少帧，0 表示不限（防止单连接占住事件循环）
    // global_send_total/global_send_budget：所有连接待发字节的合计计数器与上限（0=关闭）。
    // 计数器由 Server 持有，Connection 只做增量维护，不做跨连接遍历。
    explicit Connection(EventLoop* loop, UniqueFd&& fd, MessageCallback msg_cb,
                        CloseCallback close_cb,
                        std::size_t send_high_water = kDefaultSendHighWater,
                        std::size_t read_budget = 256,
                        std::size_t* global_send_total = nullptr,
                        std::size_t global_send_budget = 0);
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    // 按给定帧头发一帧。业务层通过它发送任意数据，Connection 不假设业务语义。
    void send_frame(const FrameCodec::Header& hdr, const std::string& payload);

    void connect_established();
    Channel* get_channel() { return channel_.get(); }

    int fd() const { return fd_.get(); }
    // 距上次读写的秒数，用于空闲连接超时判断
    long idle_seconds() const;
    // 用户态待发字节数（统计与停机排空共用）
    std::size_t send_buffer_bytes() const { return send_buf_.readable_bytes(); }
    bool is_closed() const { return closed_; }
    // 立即关闭：不等待发送缓冲排空。用于资源保护路径（空闲回收、超限驱逐），
    // 这类场景对端通常已停读，等排空等于永不关闭。
    // 「排空后再关」不是独立入口：对端 FIN 时由 handle_read 置 close_after_flush_
    // 交给 EPOLLOUT 收尾（见 connection.cpp）。
    void force_close();
    // 停机排空：最多等到 deadline，把 send_buf_ 里的数据尽量发给对端再 FIN。
    // 返回 true 表示已排空或已关闭（调用方据此结束轮转）。
    bool drain_until(std::chrono::steady_clock::time_point deadline);

private:
    // flush_send_buf 期间把「已发出」的字节从全局计数里扣掉。
    // RAII 覆盖所有 return 路径（send 错误、EPOLLOUT 注册失败）。
    struct SendBytesScope {
        Connection* self;
        std::size_t before;
        ~SendBytesScope() {
            const std::size_t after = self->send_buf_.readable_bytes();
            if(after < before)
                self->add_send_bytes(-static_cast<long long>(before - after));
        }
    };

    void handle_read();
    void handle_write();
    void handle_close();
    void flush_send_buf();
    // 解析 recv_buf_ 里的完整帧；true = 帧预算用尽且续读已排队
    bool process_frames();
    void touch() { last_active_ = std::chrono::steady_clock::now(); }

    UniqueFd fd_;
    EventLoop* loop_ = nullptr;            // 读预算用尽时把续读任务排到本批事件之后
    std::unique_ptr<Channel> channel_;
    FrameCodec codec_;
    Buffer send_buf_;
    Buffer recv_buf_;
    MessageCallback msg_cb_;
    CloseCallback close_cb_;
    std::chrono::steady_clock::time_point last_active_ = std::chrono::steady_clock::now();
    bool closed_ = false;
    // 对端已半关闭：发送缓冲排空后立即收尾（避免丢掉最后一批回显）
    bool close_after_flush_ = false;
    // 发送缓冲高水位（字节），0 = 关闭；由 ServerConfig 注入
    std::size_t send_high_water_ = kDefaultSendHighWater;
    // 单次读事件帧预算，0 = 不限
    std::size_t read_budget_ = 256;
    // 全局待发字节计数器（Server 持有），nullptr = 不统计
    std::size_t* global_send_total_ = nullptr;
    // 全局待发字节上限，0 = 关闭
    std::size_t global_send_budget_ = 0;

    void add_send_bytes(long long delta) {
        if(!global_send_total_) return;
        if(delta >= 0) {
            *global_send_total_ += static_cast<std::size_t>(delta);
        } else {
            const std::size_t dec = static_cast<std::size_t>(-delta);
            *global_send_total_ = *global_send_total_ >= dec ? *global_send_total_ - dec : 0;
        }
    }
};

} // namespace net
