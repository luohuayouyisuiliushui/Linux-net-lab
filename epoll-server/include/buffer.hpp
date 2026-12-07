#pragma once
#include "config.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace net {

// 双游标缓冲区：read_index_ / write_index_ 只前进，避免 string::erase(0,n)
// 每次从头删除造成的 O(N) 内存搬移。只有尾部空间不足且头部无法腾出足够空间时
// 才做一次低频搬移（make_space），多数收发是纯指针推进。
class Buffer {
public:
    explicit Buffer(std::size_t initial_size = kBufferInitSize)
        : buffer_(initial_size), read_index_(0), write_index_(0) {}

    std::size_t readable_bytes() const { return write_index_ - read_index_; }
    bool empty() const { return readable_bytes() == 0; }

    // 指向还未被消费的数据起始位置
    const char* peek() const { return buffer_.data() + read_index_; }

    // 消费 len 字节：只移动读游标，不搬移内存。
    // len 超过可读长度时按"全部消费"处理（调用方长度都来自解析结果，不会越界）。
    void retrieve(std::size_t len) {
        if(len < readable_bytes()) {
            read_index_ += len;
        } else {
            retrieve_all();
        }
    }

    void append(const char* data, std::size_t len) {
        ensure_writable(len);
        std::copy(data, data + len, begin_write());
        write_index_ += len;
    }
    void append(const std::string& str) { append(str.data(), str.size()); }

private:
    std::size_t writable_bytes() const { return buffer_.size() - write_index_; }

    void retrieve_all() {
        read_index_ = 0;
        write_index_ = 0;
        // 只扩不缩会把峰值容量永久钉住：实测一条连接积压过 12 MB 后，
        // 排空后仍常驻约 9.5 MB RSS，直到连接断开。排空时换回初始容量，
        // 频次是"每次排空一次"，代价只有一次小分配。
        // 走到这里 readable 恒为 0（retrieve 全消费才调用），所以收缩不拷贝任何数据；
        // 反复"积压—读空"的连接每次只多一次 1KB 分配，再积压仍按 2 倍几何扩容，摊还线性。
        if(buffer_.size() > 8 * kBufferInitSize)
            std::vector<char>(kBufferInitSize).swap(buffer_);
    }

    char* begin_write() { return buffer_.data() + write_index_; }

    void ensure_writable(std::size_t len) {
        if(writable_bytes() < len) make_space(len);
    }

    void make_space(std::size_t len) {
        // 尾部不够时先看"尾部剩余 + 已被读掉的头部"能否容纳；能则把存活数据搬到 0 处
        if(writable_bytes() + read_index_ >= len) {
            std::size_t readable = readable_bytes();
            // 必须用 memmove：read_index_ < readable 时源区间与目标区间重叠，
            // std::copy 对重叠区间是 UB（libstdc++ 对 char* 恰好转发 memmove 才没出事）。
            std::memmove(buffer_.data(), buffer_.data() + read_index_, readable);
            read_index_ = 0;
            write_index_ = readable;
        } else {
            // 实在不够才扩容，且按几何倍数扩：线性扩容（每次只加 len）会让
            // 缓冲区在持续压力下反复整块拷贝，累积 O(n²) 的 memcpy。
            buffer_.resize(std::max(write_index_ + len, buffer_.size() * 2));
        }
    }

    std::vector<char> buffer_;
    std::size_t read_index_;
    std::size_t write_index_;
};

} // namespace net
