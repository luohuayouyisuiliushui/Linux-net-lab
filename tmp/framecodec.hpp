#pragma once
#include <string>
#include <cstring>
#include <cstdint>
#include <arpa/inet.h>
#include <optional>
#include <iostream>
using namespace std;
// 与 C 版 proto.h / proto.c 对齐：8 字节定长头，length 是 **body 长度**（不是整帧长度）。
// 偏移：0 protocol(1B) | 1 type(1B) | 2 length(2B, htons) | 4 seq_id(4B, htonl)
class FrameCodec {
public:
    struct Header {
        uint8_t  protocol;
        uint8_t  type;
        uint16_t length;   // body 长度，网络字节序
        uint32_t seq_id;
    };
    struct ParsedMessage {
        Header hdr;
        string payload;
    };
    static constexpr uint8_t  PROTO_VERSION = 1;
    static constexpr uint8_t  TYPE_ECHO     = 1;
    static constexpr uint16_t MAX_BODY_LEN  = 1024;   // 对齐 proto.h MAX_MSG_LEN
    static_assert(sizeof(Header) == 8, "Header 必须是 8 字节，否则与 proto.c 的偏移对不上");
private:
    static constexpr size_t HEADER_SIZE = sizeof(Header);
    bool bad_frame_ = false;      // 头部非法（版本错 / 长度越界）：置位后整条连接应断开
    uint32_t seq_ = 1;
    // 返回 body 长度；头部不足返回 nullopt；头部非法置 bad_frame_ 并返回 nullopt
    optional<size_t> get_body_length(const string& data) const {
        if(data.size() < HEADER_SIZE)
            return nullopt;
        Header hdr;
        memcpy(&hdr, data.data(), HEADER_SIZE);
        uint16_t body_len = ntohs(hdr.length);
        if(hdr.protocol != PROTO_VERSION || body_len == 0 || body_len >= MAX_BODY_LEN) {
            const_cast<FrameCodec*>(this)->bad_frame_ = true;
            return nullopt;
        }
        return static_cast<size_t>(body_len);
    }
    bool has_complete_frame(string& recv_buf_) const {
        auto body = get_body_length(recv_buf_);
        if(!body.has_value()) return false;
        return recv_buf_.size() >= HEADER_SIZE + body.value();
    }
public:
    bool failed() const noexcept { return bad_frame_; }
    optional<ParsedMessage> extract_frame(string& recv_buf_) {
        if(bad_frame_) return nullopt;
        if(!has_complete_frame(recv_buf_)) return nullopt;
        size_t body_len = get_body_length(recv_buf_).value();
        ParsedMessage msg;
        memcpy(&msg.hdr, recv_buf_.data(), HEADER_SIZE);
        msg.payload = recv_buf_.substr(HEADER_SIZE, body_len);
        recv_buf_.erase(0, HEADER_SIZE + body_len);
        return msg;
    }
    // 超长载荷直接拒绝（返回空串），由调用方决定是否断开；不做截断，避免破坏帧边界
    string pack(const string& payload) {
        if(payload.empty() || payload.size() >= MAX_BODY_LEN) {
            cerr << "[FrameCodec] payload 长度非法: " << payload.size() << endl;
            return {};
        }
        Header hdr{};
        hdr.protocol = PROTO_VERSION;
        hdr.type     = TYPE_ECHO;
        hdr.length   = htons(static_cast<uint16_t>(payload.size()));
        hdr.seq_id   = htonl(seq_++);
        string packet;
        packet.append(reinterpret_cast<const char*>(&hdr), HEADER_SIZE);
        packet.append(payload);
        return packet;
    }
};
