#pragma once
#include "config.hpp"
#include <vector>
#include <string>
#include <algorithm>
#include <cstddef>
using namespace std;

// 双游标缓冲区：read_index_ / write_index_ 只前进，避免 string::erase(0,n)
// 每次从头删除造成的 O(N) 内存搬移。只有尾部空间不足且头部无法腾出足够空间时
// 才做一次低频搬移（make_space），多数收发是纯指针推进。
class Buffer {
public:
    explicit Buffer(size_t initial_size = net::kBufferInitSize)
        : buffer_(initial_size), read_index_(0), write_index_(0) {}

    size_t readable_bytes() const { return write_index_ - read_index_; }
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

    void append(const char* data, size_t len) {
        ensure_writable(len);
        copy(data, data + len, begin_write());
        write_index_ += len;
    }
    void append(const string& str) { append(str.data(), str.size()); }

private:
    size_t writable_bytes() const { return buffer_.size() - write_index_; }
    void retrieve_all() {
        read_index_ = 0;
        write_index_ = 0;
        // 只扩不缩会把峰值容量永久钉住：实测一条连接积压过 12 MB 后，
        // 排空后仍常驻约 9.5 MB RSS，直到连接断开。排空时换回初始容量，
        // 频次是"每次排空一次"，代价只有一次小分配。
        if(buffer_.size() > 8 * net::kBufferInitSize)
            vector<char>(net::kBufferInitSize).swap(buffer_);
    }

    char* begin_write() { return buffer_.data() + write_index_; }

    void ensure_writable(size_t len) {
        if(writable_bytes() < len) make_space(len);
    }
    void make_space(size_t len) {
        // 尾部不够时先看"尾部剩余 + 已被读掉的头部"能否容纳；能则把存活数据搬到 0 处
        if(writable_bytes() + read_index_ >= len) {
            size_t readable = readable_bytes();
            copy(buffer_.data() + read_index_, buffer_.data() + write_index_, buffer_.data());
            read_index_ = 0;
            write_index_ = readable;
        } else {
            // 实在不够才扩容，且按几何倍数扩：线性扩容（每次只加 len）会让
            // 缓冲区在持续压力下反复整块拷贝，累积 O(n²) 的 memcpy。
            buffer_.resize(max(write_index_ + len, buffer_.size() * 2));
        }
    }

    vector<char> buffer_;
    size_t read_index_;
    size_t write_index_;
};
