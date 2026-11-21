#pragma once
#include <unistd.h>
class UniqueFd {
public:
    UniqueFd() noexcept = default;
    explicit UniqueFd(int fd) noexcept {
        fd_ = fd;
    }
    ~UniqueFd() {
        if(fd_ != -1) {
            close(fd_);
            fd_ = -1;
        }
    }
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;
    UniqueFd(UniqueFd&& other) noexcept {
        fd_ = other.fd_;
        other.fd_ = -1;
    }
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if(this != &other) {
            if(fd_ != -1) close(fd_);
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }
    int get() const noexcept {
        return fd_;
    }
    int release() noexcept {
        if(fd_ != -1) {
            int old = fd_;
            fd_ = -1;
            return old;
        }
        return fd_;
    }
    void reset(int fd = -1) noexcept {
        if(fd_ != -1) close(fd_);
        fd_ = fd;
    }
    explicit operator bool() const noexcept {
        return fd_ != -1;
    }
private:
    int fd_ = -1;
};
