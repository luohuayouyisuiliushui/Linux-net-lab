#pragma once
#include "config.hpp"
#include <vector>
#include <string>
#include <algorithm>
#include <cstddef>

// 双游标缓冲区：read_index_ / write_index_ 只前进，避免 std::string::erase(0,n)
// 每次从头删除造成的 O(N) 内存搬移。只有尾部空间不足且头部无法腾出足够空间时
// 才做一次低频搬移（make_space），多数收发是纯指针推进。
class Buffer {
public:
    explicit Buffer(size_t initial_size = NET_BUFFER_INIT_SIZE)
        : buffer_(initial_size), read_index_(0), write_index_(0) {}

    size_t readable_bytes() const { return write_index_ - read_index_; }
    size_t writable_bytes() const { return buffer_.size() - write_index_; }
    bool empty() const { return readable_bytes() == 0; }

    // 指向还未被消费的数据起始位置
    const char* peek() const { return buffer_.data() + read_index_; }

    // 消费 len 字节：只移动读游标，不搬移内存
    void retrieve(size_t len) {
        if(len < readable_bytes()) {
            read_index_ += len;
        } else {
            retrieve_all();
        }
    }
    void retrieve_all() { read_index_ = 0; write_index_ = 0; }

    void append(const char* data, size_t len) {
        ensure_writable(len);
        std::copy(data, data + len, begin_write());
        write_index_ += len;
    }
    void append(const std::string& str) { append(str.data(), str.size()); }

private:
    char* begin_write() { return buffer_.data() + write_index_; }
    char* begin() { return buffer_.data(); }

    void ensure_writable(size_t len) {
        if(writable_bytes() < len) make_space(len);
    }
    void make_space(size_t len) {
        // 尾部不够时先看"尾部剩余 + 已被读掉的头部"能否容纳；能则把存活数据搬到 0 处
        if(writable_bytes() + read_index_ >= len) {
            size_t readable = readable_bytes();
            std::copy(begin() + read_index_, begin() + write_index_, begin());
            read_index_ = 0;
            write_index_ = readable;
        } else {
            // 实在不够才扩容
            buffer_.resize(write_index_ + len);
        }
    }

    std::vector<char> buffer_;
    size_t read_index_;
    size_t write_index_;
};
