#include "connection.hpp"

#include <sys/socket.h>

#include <cerrno>
#include <cstddef>
#include <string>

#include "config.hpp"
#include "eventloop.hpp"
#include "framecodec.hpp"

namespace net {

Connection::Connection(EventLoop* loop, int fd, CloseCallback on_close)
    : loop_(loop), fd_(fd), on_close_(std::move(on_close)) {}

Connection::~Connection() = default;

void Connection::start() {
    channel_ = std::make_unique<Channel>(loop_, fd_.get());
    // tie 到自身：Channel 只弱引用，真正的所有权在 Server 的连接表里。
    channel_->tie(shared_from_this());
    channel_->set_read_cb([this] { handle_read(); });
    channel_->set_write_cb([this] { handle_write(); });
    channel_->set_close_cb([this] { handle_close(); });
    channel_->set_error_cb([this] { handle_error(); });
    channel_->enable_reading();
}

void Connection::send(const char* data, std::size_t n) {
    out_.append(data, n);
    do_write();
}

void Connection::handle_read() {
    char buf[kReadBufSize];

    // ET：必须循环到 EAGAIN，否则边缘事件不会再投递。
    while(true) {
        ssize_t n = ::recv(fd_.get(), buf, sizeof(buf), 0);
        if(n > 0) {
            in_.append(buf, static_cast<std::size_t>(n));
            continue;
        }
        if(n == 0) {          // 对端 FIN
            close();
            return;
        }
        if(errno == EINTR) continue;
        if(errno == EAGAIN || errno == EWOULDBLOCK) break;
        close();
        return;
    }

    // 缓冲区里可能有多帧，也可能只有半帧：半帧留在 in_ 里等下一批。
    while(in_.size() >= FrameCodec::kHeaderSize) {
        FrameHeader h = FrameCodec::decode_header(in_.data());
        if(!FrameCodec::valid(h)) {   // 非法帧直接断开，不做容错
            close();
            return;
        }
        const std::size_t total = FrameCodec::kHeaderSize + h.length;
        if(in_.size() < total) break;

        std::string frame = FrameCodec::encode(
            h.seq_id, in_.data() + FrameCodec::kHeaderSize, h.length);
        in_.retrieve(total);
        out_.append(frame.data(), frame.size());
    }

    do_write();
}

void Connection::handle_write() {
    if(closed_) return;
    do_write();
}

void Connection::do_write() {
    // ET：同样循环到 EAGAIN；发不完就挂 EPOLLOUT，等下一次可写事件。
    while(out_.size() > 0) {
        ssize_t n = ::send(fd_.get(), out_.data(), out_.size(), MSG_NOSIGNAL);
        if(n > 0) {
            out_.retrieve(static_cast<std::size_t>(n));
            continue;
        }
        if(n < 0 && errno == EINTR) continue;
        if(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            channel_->enable_writing();
            return;
        }
        close();
        return;
    }
    // 发空了立刻摘 EPOLLOUT：常驻关注会让 ET 下产生无意义的事件投递。
    channel_->disable_writing();
}

void Connection::handle_close() {
    close();
}

void Connection::handle_error() {
    close();
}

void Connection::close() {
    if(closed_) return;
    closed_ = true;
    if(channel_) {
        channel_->disable_all();
        channel_->remove();
    }
    if(on_close_) on_close_(fd_.get());
}

} // namespace net
