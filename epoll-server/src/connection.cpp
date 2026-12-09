#include "connection.hpp"
#include "eventloop.hpp"
#include <cerrno>
#include <cstdio>
#include <iostream>
#include <poll.h>
#include <sys/socket.h>
#include <utility>

namespace net {

Connection::Connection(EventLoop* loop, UniqueFd&& fd, MessageCallback msg_cb,
                       CloseCallback close_cb, std::size_t send_high_water,
                       std::size_t read_budget, std::size_t* global_send_total,
                       std::size_t global_send_budget)
    : fd_(std::move(fd)), loop_(loop),
      channel_(std::make_unique<Channel>(loop, fd_.get())),
      msg_cb_(std::move(msg_cb)), close_cb_(std::move(close_cb)),
      send_high_water_(send_high_water), read_budget_(read_budget),
      global_send_total_(global_send_total), global_send_budget_(global_send_budget)
{
    channel_->set_read_callback([this]() { this->handle_read(); });
    channel_->set_write_callback([this]() { this->handle_write(); });
    channel_->set_close_callback([this]() { this->handle_close(); });
    channel_->set_pending_callback([this]() { return !recv_buf_.empty(); });
}

Connection::~Connection() {
    // 连接销毁时 send_buf_ 里剩下的字节还没有经过 flush 扣减，必须在这里回报，
    // 否则全局计数会随连接关闭不断虚高，最终把所有新连接误杀。
    if(global_send_total_ && !send_buf_.empty())
        add_send_bytes(-static_cast<long long>(send_buf_.readable_bytes()));
    // 兜底：对象销毁前若还挂在 epoll 上，必须摘掉，否则 data.ptr 悬空
    if(channel_ && !channel_->is_none_event())
        channel_->disable_all();
}

void Connection::connect_established() {
    channel_->enable_reading();
    // epoll_ctl 注册失败时内核根本没在监听这个 fd，留着就是"假活"连接：
    // 客户端能 connect 成功但永远收不到回显。直接关掉，让对端立刻感知。
    if(!channel_->registered()) {
        std::cerr << "[Connection] epoll 注册失败，关闭连接 FD=" << fd_.get() << std::endl;
        handle_close();
    }
}

void Connection::send_frame(const FrameCodec::Header& hdr, const std::string& payload) {
    if(closed_) return;

    // 帧头长度以 payload 为准，不信任调用方填的 hdr.length：
    // 两者不一致时会把「自己解析器都判非法的帧」发出去，对端按 header 里的
    // length 等数据，帧边界直接错位（实测：hdr.length=3 + 2 字节 body）。
    // 空 body 同样要拦：codec 的 parse_header 拒绝 length == 0，
    // 这里若放行，换个 handler 发空帧就会发出一个自己都判非法的帧，严格对端直接断连。
    if(payload.empty() || payload.size() > kMaxBodyLen) {
        std::cerr << "[Connection] 请求发送 " << payload.size() << " 字节 body，超出协议允许的 1~"
                  << kMaxBodyLen << "，拒绝并断开 FD=" << fd_.get() << std::endl;
        handle_close();
        return;
    }
    FrameCodec::Header hdr_out = hdr;
    hdr_out.length = static_cast<uint16_t>(payload.size());

    // 高水位：对端只发不收时 send_buf_ 会一直涨，超过阈值判定为慢客户端，
    // 直接断开，避免单连接耗尽服务端内存。阈值来自 ServerConfig，0 表示关闭。
    // 注意阈值约束的是"待发数据量"，不是容量：Buffer 按 2 倍几何扩容，
    // 极端情况下单连接常驻内存约为阈值的两倍。
    const std::size_t framelen = FrameCodec::HEADER_SIZE + payload.size();
    if(send_high_water_ > 0 && send_buf_.readable_bytes() + framelen > send_high_water_) {
        std::cerr << "[Connection] 发送缓冲超过高水位 " << send_high_water_
                  << " 字节，断开慢客户端 FD=" << fd_.get() << std::endl;
        handle_close();
        return;
    }

    // 全局预算：单连接高水位只保护一条连接，合计内存还要有天花板。
    // 超限时断开当前这条（它是压垮预算的那一条），日志带当前合计便于定位。
    if(global_send_budget_ > 0 && global_send_total_ &&
       *global_send_total_ + framelen > global_send_budget_) {
        std::cerr << "[Connection] 全局发送缓冲超限（当前 " << *global_send_total_
                  << " + 本帧 " << framelen << " > 上限 " << global_send_budget_
                  << " 字节），断开 FD=" << fd_.get() << std::endl;
        handle_close();
        return;
    }

    // 头与 body 直接进发送缓冲：不拼中间 packet 字符串，少一次分配与一次整包拷贝。
    // 头写进栈数组而不是 serialize_header 返回的 string，热路径每帧零堆分配。
    char hdr_bytes[FrameCodec::HEADER_SIZE];
    FrameCodec::write_header(hdr_out, hdr_bytes);
    bool was_empty = send_buf_.empty();
    send_buf_.append(hdr_bytes, FrameCodec::HEADER_SIZE);
    send_buf_.append(payload);
    add_send_bytes(static_cast<long long>(framelen));
    if(was_empty)
        flush_send_buf();
}

bool Connection::drain_until(std::chrono::steady_clock::time_point deadline) {
    // 停机前把用户态发送缓冲排空：stop() 只是跳出 loop，缓冲里的数据会随对象销毁丢掉。
    // 只等 deadline 这么久，对端停读时不会把退出流程挂住。
    while(!closed_ && !send_buf_.empty()) {
        auto now = std::chrono::steady_clock::now();
        if(now >= deadline) break;
        int ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if(ms > 10) ms = 10;
        struct pollfd pfd{fd_.get(), POLLOUT, 0};
        int r = ::poll(&pfd, 1, ms);
        if(r < 0) { if(errno == EINTR) continue; break; }
        if(r == 0) continue;              // 这一片没可写，回到循环再判 deadline
        flush_send_buf();
    }
    if(!closed_ && send_buf_.empty())
        ::shutdown(fd_.get(), SHUT_WR);   // 干净 FIN，而不是让对端看 RST
    return closed_ || send_buf_.empty();
}

long Connection::idle_seconds() const {
    auto now = std::chrono::steady_clock::now();
    return static_cast<long>(
        std::chrono::duration_cast<std::chrono::seconds>(now - last_active_).count());
}

void Connection::force_close() {
    // 与"排空后再关"（对端 FIN 时走的 close_after_flush_ 路径）的区别：
    // 这里不关心 send_buf_ 是否为空。对端停读时接收窗口为 0，内核发送队列排不空，
    // EPOLLOUT 永远不会就绪，等排空等于把关闭无限期推迟。资源保护路径必须立即收尾：
    // 内核随后会对未发完的数据发 RST，对端立刻感知终止。
    handle_close();
}

void Connection::flush_send_buf() {
    // 本次 flush 实际发出多少字节，收尾时从全局计数里扣掉（含提前 return 的路径）
    const SendBytesScope send_scope{this, send_buf_.readable_bytes()};
    while(!send_buf_.empty()) {
        ssize_t n = ::send(fd_.get(), send_buf_.peek(), send_buf_.readable_bytes(), MSG_NOSIGNAL);
        if(n > 0) {
            send_buf_.retrieve(static_cast<std::size_t>(n));   // O(1) 前移读游标，不搬移内存
            touch();   // 写成功同样算连接活跃：主动推送的场景下不会有读事件
            continue;
        }
        if(n == 0) {
            // send 返回 0 对流式 socket 极少见，但若不处理会在这里死循环卡死整个 loop
            break;
        }
        if(errno == EINTR) continue;
        if(errno == EAGAIN || errno == EWOULDBLOCK) break;
        // 其余错误（EPIPE / ECONNRESET / ENOTCONN / EACCES ...）都属于"这条连接
        // 已经发不出去了"：只 break 不关闭的话，缓冲非空 + EPOLLOUT 已挂，ET 下
        // 内核不会再报可写，连接会僵死到空闲超时才被回收，白占一个 fd。
        std::perror("[Connection] send failed，关闭连接");
        handle_close();
        return;
    }
    if(!send_buf_.empty()) {
        if(!channel_->is_writing()) {
            channel_->enable_writing();
            // epoll_ctl 失败（ENOMEM/ENOSPC 等）时内核不会给 EPOLLOUT，
            // 这条连接会永远卡在"有数据发不出"的状态：静默降级不如直接断开。
            if(!channel_->registered()) {
                std::cerr << "[Connection] 挂 EPOLLOUT 失败，断开 FD=" << fd_.get() << std::endl;
                handle_close();
                return;
            }
        }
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

// 解析 recv_buf_ 里的完整帧。
// 返回 true = 帧预算用尽，续读任务已排到本批事件之后；false = 缓冲区里的帧已解析完
// （或连接已关闭 / 坏帧已断开）。
bool Connection::process_frames() {
    std::size_t frames = 0;
    while(!closed_) {
        // Codec 只解析不消费；Connection 负责挪动缓冲区游标
        auto msg = codec_.parse_frame(recv_buf_.peek(), recv_buf_.readable_bytes());
        if(!msg) break;
        if(msg_cb_) msg_cb_(*this, msg.value());
        recv_buf_.retrieve(FrameCodec::HEADER_SIZE + msg.value().payload.size());

        // 单连接帧预算：一条快速发送的连接不能无限占住事件循环，
        // 否则定时器与其它连接会被饿住。不能停在"只解析不 recv"的状态等边沿：
        // 内核缓冲里可能还有数据，停读后 ET 不会再投递事件；也不能靠
        // epoll_ctl(MOD) 重新武装（实测会丢数据）。所以把续读排到本批事件之后。
        if(!closed_ && read_budget_ > 0 && ++frames >= read_budget_) {
            if(loop_) {
                loop_->queue_after_batch([self = shared_from_this()]() {
                    if(self->process_frames()) return;        // 又用完预算，已再次排队
                    if(!self->closed_) self->handle_read();   // 缓冲已空，继续从内核读
                });
                return true;
            }
            // loop_ 为空只可能出现在裸构造的单元测试里：继续解析，绝不半途停下
        }
    }
    if(codec_.failed()) {
        std::cerr << "[Connection] 非法帧头，断开连接 FD=" << fd_.get() << std::endl;
        handle_close();
    }
    return false;
}

void Connection::handle_read() {
    // 与 handle_write 同理：只由 Channel::handle_events 派发，那里已持有 tie_.lock()，
    // 这里再锁一次 shared_from_this 是每次读事件白付一对原子加减。
    char buf[kReadBufSize];
    while(!closed_) {
        ssize_t n = ::recv(fd_.get(), buf, sizeof(buf), 0);
        if(n < 0) {
            if(errno == EINTR) continue;
            if(errno == EWOULDBLOCK || errno == EAGAIN) break;
            if(errno == ECONNRESET) {   // 对端 RST 属正常断连，不是服务端错误
                handle_close();
                break;
            }
            std::perror("[Connection] recv failed");
            handle_close();
            break;
        }
        if(n == 0) {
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
        }

        touch();   // 有数据到达即视为活跃，重置空闲计时
        recv_buf_.append(buf, static_cast<std::size_t>(n));
        if(process_frames()) return;   // 预算用尽，续读已排队
        if(closed_) return;
    }
}

void Connection::handle_write() {
    // 不在这里锁 shared_from_this：本函数只由 Channel::handle_events 派发，
    // 那里已经持有 owner 的弱引用锁，回调全程对象不会析构。
    flush_send_buf();
}

void Connection::handle_close() {
    if(closed_) return;
    closed_ = true;
    auto guard = shared_from_this();
    channel_->disable_all();
    // 顺序是硬约束：必须先让 Server 把 fd 从连接表里 erase（close_cb_ 里做），
    // fd 本身要等 shared_ptr 归零（retire 到本批事件派发完）才真正 close。
    // 反过来的话，fd 号会在旧连接还在收尾时就被新连接复用，
    // 旧连接的 erase 会把新连接从表里误删。
    if(close_cb_) {
        auto cb = std::move(close_cb_);
        close_cb_ = nullptr;
        cb(fd_.get());
    }
}

} // namespace net
