#pragma once
#include <cstddef>
#include <cstring>
#include <vector>

namespace net {

// 双游标缓冲：read_idx_ 之前是已消费区，write_idx_ 之后是空闲区。
// 只在写满且前端有已消费数据时才 memmove，避免每次 retrieve 都搬移。
class Buffer {
public:
    explicit Buffer(std::size_t init = 1024) : buf_(init) {}

    const char* data() const { return buf_.data() + read_idx_; }
    std::size_t size() const { return write_idx_ - read_idx_; }

    void append(const char* p, std::size_t n) {
        ensure(n);
        std::memcpy(buf_.data() + write_idx_, p, n);
        write_idx_ += n;
    }

    void retrieve(std::size_t n) {
        read_idx_ += n;
        if(read_idx_ == write_idx_)
            read_idx_ = write_idx_ = 0;   // 全空时复位，下次从头写
    }

private:
    void ensure(std::size_t n) {
        if(buf_.size() - write_idx_ >= n) return;
        const std::size_t used = size();
        if(buf_.size() < used + n) buf_.resize(used + n);
        if(read_idx_ > 0) {
            std::memmove(buf_.data(), buf_.data() + read_idx_, used);
            read_idx_ = 0;
            write_idx_ = used;
        }
    }

    std::vector<char> buf_;
    std::size_t read_idx_ = 0;
    std::size_t write_idx_ = 0;
};

} // namespace net
