#pragma once
#include "config.hpp"
#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace net {

// 与 C 版 proto.h / proto.c 对齐：8 字节定长头，length 是 **body 长度**（不是整帧长度）。
// 偏移：0 protocol(1B) | 1 type(1B) | 2 length(2B, htons) | 4 seq_id(4B, htonl)
// 职责：只做"解析/序列化"，绝不修改或消费底层缓冲区；消费由 Connection 用 Buffer::retrieve 完成。
class FrameCodec {
public:
    struct Header {
        uint8_t  protocol = 0;
        uint8_t  type     = 0;
        uint16_t length   = 0;   // body 长度（主机序，解析后填充）
        uint32_t seq_id   = 0;   // 主机序
    };
    struct ParsedMessage {
        Header hdr;
        std::string payload;
    };

    static constexpr uint8_t  PROTO_VERSION = 1;
    static constexpr uint8_t  TYPE_ECHO     = 1;
    static constexpr uint16_t MAX_BODY_LEN  = static_cast<uint16_t>(kMaxBodyLen);   // 见 config.hpp
    static constexpr size_t   HEADER_SIZE   = 8;   // protocol(1) + type(1) + length(2) + seq(4)

    // 把 Header 写进调用方给的 8 字节缓冲区（热路径用栈数组，避免每帧一次堆分配）
    static void write_header(const Header& hdr, char* out) {
        out[0] = static_cast<char>(hdr.protocol);
        out[1] = static_cast<char>(hdr.type);
        uint16_t net_len = htons(hdr.length);
        uint32_t net_seq = htonl(hdr.seq_id);
        std::memcpy(out + 2, &net_len, sizeof(net_len));
        std::memcpy(out + 4, &net_seq, sizeof(net_seq));
    }

    // 便利版：需要 std::string 的场合（测试拼包）用这个，与 write_header 同一份实现
    static std::string serialize_header(const Header& hdr) {
        std::string out(HEADER_SIZE, '\0');
        write_header(hdr, out.data());
        return out;
    }

    bool failed() const noexcept { return bad_frame_; }

    // 纯解析：若 data 中含完整帧则返回消息（含 payload 副本），但不消费任何字节。
    // 调用方解析成功后必须用 retrieve(HEADER_SIZE + payload.size()) 自行消费。
    std::optional<ParsedMessage> parse_frame(const char* data, size_t len) {
        if(bad_frame_) return std::nullopt;
        auto hdr = parse_header(data, len);
        if(!hdr.has_value()) return std::nullopt;
        size_t body = hdr->length;
        if(len < HEADER_SIZE + body) return std::nullopt;   // 半包

        ParsedMessage msg;
        msg.hdr = hdr.value();
        msg.payload.assign(data + HEADER_SIZE, body);
        return msg;
    }

private:
    bool bad_frame_ = false;   // 头部非法：置位后整条连接应断开

    // 从 data[0..len) 逐字段解析头（不依赖结构体内存布局）；不足返回 nullopt；非法置 bad_frame_
    std::optional<Header> parse_header(const char* data, size_t len) {
        if(len < HEADER_SIZE) return std::nullopt;
        Header hdr;
        hdr.protocol = static_cast<uint8_t>(data[0]);
        hdr.type     = static_cast<uint8_t>(data[1]);
        uint16_t net_len = 0;
        uint32_t net_seq = 0;
        std::memcpy(&net_len, data + 2, sizeof(net_len));
        std::memcpy(&net_seq, data + 4, sizeof(net_seq));
        hdr.length = ntohs(net_len);
        hdr.seq_id = ntohl(net_seq);
        // 只接受已知类型：未知 type 视为非法帧，避免回显语义不明的数据。
        // 注意用 > 而不是 >=：MAX_BODY_LEN 是"允许的最大 body 长度"，
        // 写成 >= 会让上限实际少 1 字节（1024 的配置只能收 1023）。
        if(hdr.protocol != PROTO_VERSION || hdr.type != TYPE_ECHO ||
           hdr.length == 0 || hdr.length > MAX_BODY_LEN) {
            bad_frame_ = true;
            return std::nullopt;
        }
        return hdr;
    }
};

} // namespace net
