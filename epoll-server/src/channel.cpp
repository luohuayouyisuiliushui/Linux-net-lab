#include "channel.hpp"
#include "eventloop.hpp"

namespace net {

void Channel::enable_reading() {
    events_ |= EPOLLIN;
    loop_->update_channel(this);
}

void Channel::enable_writing() {
    events_ |= EPOLLOUT;
    loop_->update_channel(this);
}

void Channel::disable_reading() {
    events_ &= ~static_cast<uint32_t>(EPOLLIN);
    loop_->update_channel(this);
}

void Channel::disable_writing() {
    events_ &= ~static_cast<uint32_t>(EPOLLOUT);
    loop_->update_channel(this);
}

void Channel::disable_all() {
    events_ = 0;
    loop_->update_channel(this);
}

void Channel::handle_events() {
    // 回调里可能触发 Connection 析构（进而销毁本 Channel）：
    // 先锁住 owner，保证本函数执行期间 this 不会被释放
    auto guard = tie_.lock();

    // 出错/挂断时缓冲区可能还有残留数据：优先交给读回调处理干净，
    // 由它读到错误或 0 之后再收尾。直接 close 会丢掉数据并向对端发 RST。
    // 没有 read_cb 的 Channel（如 wakeup fd）才是直接收尾。
    if(revents_ & (EPOLLERR | EPOLLIN | EPOLLRDHUP | EPOLLHUP)) {
        if(read_cb_) {
            read_cb_();
            // 兜底：EPOLLERR/EPOLLHUP 下 recv 理论上可能只返回 EAGAIN（错误已被别处消费），
            // 读回调没收尾时这条连接会一直挂到空闲超时。不含 EPOLLRDHUP：
            // 半关闭是正常路径，close_after_flush_ 还要靠 EPOLLOUT 把积压发完。
            if((revents_ & (EPOLLERR | EPOLLHUP)) && !is_none_event()) {
                // 读回调因帧预算提前返回时，recv_buf_ 里可能还有已收未解析的帧。
                // 此时先不关，让下一轮把缓冲解析完（EPOLLHUP/EPOLLERR 会持续上报）；
                // 缓冲区已空才真正收尾，避免在读预算边界上丢数据。
                if(has_pending_cb_ && has_pending_cb_()) return;
                if(close_cb_) close_cb_();
                return;
            }
        } else if(revents_ & (EPOLLERR | EPOLLRDHUP | EPOLLHUP)) {
            if(close_cb_) close_cb_();
            return;
        }
    }
    if(revents_ & EPOLLOUT) {
        // read_cb 里可能已 handle_close -> disable_all 把 events_ 清零，
        // revents_ 里残留的 EPOLLOUT 此时不能再触发 send
        if((events_ & EPOLLOUT) && write_cb_) write_cb_();
    }
}

} // namespace net
