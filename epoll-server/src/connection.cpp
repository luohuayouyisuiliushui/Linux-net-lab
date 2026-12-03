#include "connection.hpp"
#include "eventloop.hpp"
#include <iostream>
#include <sys/socket.h>
#include <cerrno>
#include <cstdio>    
#include <utility>   
using namespace std;

Connection::Connection(EventLoop* loop, UniqueFd&& fd, MessageCallback msg_cb, CloseCallback close_cb,
                       size_t send_high_water)
    : fd_(move(fd)), channel_(make_unique<Channel>(loop, fd_.get())), msg_cb_(move(msg_cb)),
      close_cb_(move(close_cb)), send_high_water_(send_high_water)
{
    channel_->set_read_callback([this]() { this->handle_read(); });
    channel_->set_write_callback([this]() { this->handle_write(); });
    channel_->set_close_callback([this]() { this->handle_close(); });
    channel_->set_error_callback([this]() { this->handle_error(); });
}

Connection::~Connection() {
    // 兜底：对象销毁前若还挂在 epoll 上，必须摘掉，否则 data.ptr 悬空
    if(channel_ && !channel_->is_none_event())
        channel_->disable_all();
}

void Connection::connect_established() {
    channel_->enable_reading();
    // epoll_ctl 注册失败时内核根本没在监听这个 fd，留着就是"假活"连接：
    // 客户端能 connect 成功但永远收不到回显。直接关掉，让对端立刻感知。
    if(!channel_->registered()) {
        cerr << "[Connection] epoll 注册失败，关闭连接 FD=" << fd_.get() << endl;
        handle_close();
    }
}

void Connection::send_frame(const FrameCodec::Header& hdr, const string& payload) {
    if(closed_) return;
    auto guard = shared_from_this();
    // hdr 已解析为主机序的字段，逐字段序列化回网络序
    string packet = FrameCodec::serialize_header(hdr);
    packet.append(payload);

    // 高水位：对端只发不收时 send_buf_ 会一直涨，超过阈值判定为慢客户端，
    // 直接断开，避免单连接耗尽服务端内存。阈值来自 ServerConfig，0 表示关闭。
    if(send_high_water_ > 0 &&
       send_buf_.readable_bytes() + packet.size() > send_high_water_) {
        cerr << "[Connection] 发送缓冲超过高水位 " << send_high_water_
             << " 字节，断开慢客户端 FD=" << fd_.get() << endl;
        handle_close();
        return;
    }

    bool was_empty = send_buf_.empty();
    send_buf_.append(packet);
    if(was_empty)
        flush_send_buf();
}

void Connection::echo_message(const FrameCodec::ParsedMessage& msg) {
    send_frame(msg.hdr, msg.payload);
}

long Connection::idle_seconds() const {
    auto now = chrono::steady_clock::now();
    return chrono::duration_cast<chrono::seconds>(now - last_active_).count();
}

void Connection::graceful_close() {
    if(closed_) return;
    // 还有数据没发完就先标记，等 EPOLLOUT 排空后再真正关闭
    if(!send_buf_.empty()) {
        close_after_flush_ = true;
        if(!channel_->is_writing()) channel_->enable_writing();
        return;
    }
    handle_close();
}

void Connection::force_close() {
    // 与 graceful_close 的区别：这里不关心 send_buf_ 是否为空。
    // 对端停读时接收窗口为 0，内核发送队列排不空，EPOLLOUT 永远不会就绪，
    // 走 graceful 路径只会把关闭无限期推迟。资源保护路径必须立即收尾：
    // 内核随后会对未发完的数据发 RST，对端立刻感知终止。
    handle_close();
}

void Connection::flush_send_buf() {
    while(!send_buf_.empty()) {
        ssize_t n = send(fd_.get(), send_buf_.peek(), send_buf_.readable_bytes(), MSG_NOSIGNAL);
        if(n > 0) {
            send_buf_.retrieve(static_cast<size_t>(n));   // O(1) 前移读游标，不搬移内存
            touch();   // 写成功同样算连接活跃：主动推送的场景下不会有读事件
        } else if(n == 0) {
            // send 返回 0 对流式 socket 极少见，但若不处理会在这里死循环卡死整个 loop
            break;
        } else {
            if(errno == EINTR) continue;
            if(errno == EAGAIN || errno == EWOULDBLOCK) break;
            if(errno == EPIPE || errno == ECONNRESET) {
                handle_close();
                return;
            }
            perror("send failed");
            break;
        }
    }
    if(!send_buf_.empty()) {
        if(!channel_->is_writing())
            channel_->enable_writing();
    } else {
        if(channel_->is_writing())
            channel_->disable_writing();
        // 对端已半关闭且积压数据已发完：现在才是真正收尾的时机
        if(close_after_flush_) {
            handle_close();
            return;
        }
    }
}

void Connection::handle_read() {
    auto guard = shared_from_this();
    char buf[net::kReadBufSize];
    while(!closed_) {
        ssize_t n = recv(fd_.get(), buf, sizeof(buf), 0);
        if(n < 0) {
            if(errno == EINTR) continue;
            if(errno == EWOULDBLOCK || errno == EAGAIN) break;
            if(errno == ECONNRESET) {   // 对端 RST 属正常断连，不是服务端错误
                handle_close();
                break;
            }
            perror("recv failed");
            handle_close();
            break;
        } else if(n == 0) {
            // 对端已发 FIN（半关闭）：先禁读，避免 ET 模式下反复触发 EPOLLIN；
            // 然后把积压的回显发完再收尾，直接 close 会把最后一批数据丢掉
            channel_->disable_reading();
            flush_send_buf();
            if(closed_) break;              // flush 过程中因 EPIPE 等已收尾
            if(!send_buf_.empty()) {
                close_after_flush_ = true;  // 交给 EPOLLOUT 排空后再关闭
                return;
            }
            handle_close();
            break;
        } else {
            touch();   // 有数据到达即视为活跃，重置空闲计时
            recv_buf_.append(buf, static_cast<size_t>(n));
            while(!closed_) {
                // Codec 只解析不消费；Connection 负责挪动缓冲区游标
                auto msg = codec_.parse_frame(recv_buf_.peek(), recv_buf_.readable_bytes());
                if(!msg) break;
                if(msg_cb_) msg_cb_(fd_.get(), msg.value());
                recv_buf_.retrieve(FrameCodec::HEADER_SIZE + msg.value().payload.size());
            }
            if(codec_.failed()) {
                cerr << "[Connection] 非法帧头，断开连接 FD=" << fd_.get() << endl;
                handle_close();
                return;
            }
        }
    }
}

void Connection::handle_write() {
    auto guard = shared_from_this();
    flush_send_buf();
}

void Connection::handle_close() {
    if(closed_) return;
    closed_ = true;
    auto guard = shared_from_this();
    channel_->disable_all();
    if(close_cb_) {
        auto cb = move(close_cb_);
        close_cb_ = nullptr;
        cb(fd_.get());
    }
}

void Connection::handle_error() {
    handle_close();
}