#pragma once
#include <unistd.h>
#include <utility>
using namespace std;
class UniqueFd {
private:
    int fd_;
public:
    explicit UniqueFd(int fd = -1) : fd_(fd) {}    
    ~UniqueFd() {
        if(fd_ >= 0) {
            close(fd_);
        }
    }
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;
    UniqueFd(UniqueFd&& other) noexcept : fd_(other.fd_) {
        other.fd_ = -1;
    }
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if(this != &other) {
            if(fd_ >= 0) close(fd_);
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }
    int get() const { return fd_; }
    void reset(int fd = -1) noexcept {
        if(this->fd_ == fd) return;
        if(fd_ >= 0) close(fd_);
        this->fd_ = fd;
    }
};