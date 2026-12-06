#pragma once
#include <unistd.h>

namespace net {

// fd 的 RAII 包装：唯一持有者，析构即 close。
// 只支持移动，不支持拷贝——同一个 fd 被两个对象 close 是最常见的 fd 复用 bug 来源。
class UniqueFd {
public:
    explicit UniqueFd(int fd = -1) : fd_(fd) {}
    ~UniqueFd() { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if(this != &other) {
            reset(other.fd_);
            other.fd_ = -1;
        }
        return *this;
    }

    int get() const { return fd_; }

    // 换成另一个 fd（默认 -1 = 只释放当前持有的）。传入同一个值时什么都不做，
    // 避免「先 close 再 close 同一个 fd」把刚被复用成别的对象的 fd 关掉。
    void reset(int fd = -1) noexcept {
        if(fd_ == fd) return;
        if(fd_ >= 0) ::close(fd_);
        fd_ = fd;
    }

private:
    int fd_;
};

} // namespace net
