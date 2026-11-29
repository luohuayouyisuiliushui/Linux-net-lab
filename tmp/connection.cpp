#include "connection.hpp"
#include "eventloop.hpp"
#include <iostream>
#include <sys/socket.h>
#include <cerrno>
#include <cstdio>    
#include <utility>   
using namespace std;

Connection::Connection(EventLoop* loop, UniqueFd&& fd, MessageCallback msg_cb, CloseCallback close_cb)
    : fd_(move(fd)), channel_(make_unique<Channel>(loop, fd_.get())), msg_cb_(move(msg_cb)), close_cb_(move(close_cb))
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
}

void Connection::send_message(const string& payload) {
    if(closed_) return;
    auto guard = shared_from_this();
    string packet = codec_.pack(payload);
    if(packet.empty()) return;
    bool was_empty = send_buf_.empty();
    send_buf_.append(packet);
    if(was_empty) {
        flush_send_buf();
        return;
    }
}

void Connection::flush_send_buf() {
    while(!send_buf_.empty()) {
        ssize_t n = send(fd_.get(), send_buf_.data(), send_buf_.size(), MSG_NOSIGNAL);
        if(n > 0) {
            send_buf_.erase(0, n);
        } else if(n < 0) {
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
    }
}

void Connection::handle_read() {
    auto guard = shared_from_this();
    char buf[4096];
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
            handle_close();
            break;
        } else {
            recv_buf_.append(buf, static_cast<size_t>(n));
            while(!closed_) {
                auto msg = codec_.extract_frame(recv_buf_);
                if(!msg) break;
                if(msg_cb_) msg_cb_(fd_.get(), msg.value());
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