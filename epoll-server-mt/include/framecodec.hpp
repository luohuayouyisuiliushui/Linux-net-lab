#pragma once
#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

#include "config.hpp"

namespace net {

// 8 字节定长头：protocol(1) | type(1) | length(2, 网络序) | seq_id(4, 网络序)
struct FrameHeader {
    std::uint8_t  protocol = 1;
    std::uint8_t  type     = 1;
    std::uint16_t length   = 0;
    std::uint32_t seq_id   = 0;
};

// 只做编解码，不做粘包缓冲：缓冲区在 Connection 里，编解码保持无状态，
// 这样同一份逻辑可以被单测直接驱动，不依赖 socket。
class FrameCodec {
public:
    static constexpr std::size_t kHeaderSize = 8;
    static constexpr std::uint8_t kProto     = 1;
    static constexpr std::uint8_t kTypeEcho  = 1;

    static bool header_ready(std::size_t n) { return n >= kHeaderSize; }

    // 纯字节搬运，不做合法性判断；合法性由 valid() 负责。
    static FrameHeader decode_header(const char* d) {
        FrameHeader h;
        h.protocol = static_cast<std::uint8_t>(d[0]);
        h.type     = static_cast<std::uint8_t>(d[1]);
        std::uint16_t len = 0;
        std::uint32_t seq = 0;
        std::memcpy(&len, d + 2, sizeof(len));
        std::memcpy(&seq, d + 4, sizeof(seq));
        h.length = ntohs(len);
        h.seq_id = ntohl(seq);
        return h;
    }

    // 注意用 > 而不是 >=：kMaxBodyLen 是允许的最大 body 长度。
    static bool valid(const FrameHeader& h) {
        return h.protocol == kProto && h.type == kTypeEcho &&
               h.length != 0 && h.length <= kMaxBodyLen;
    }

    static std::string encode(std::uint32_t seq, const char* body, std::size_t n) {
        std::string out(kHeaderSize + n, '\0');
        out[0] = static_cast<char>(kProto);
        out[1] = static_cast<char>(kTypeEcho);
        std::uint16_t len = htons(static_cast<std::uint16_t>(n));
        std::uint32_t s   = htonl(seq);
        std::memcpy(&out[2], &len, sizeof(len));
        std::memcpy(&out[4], &s, sizeof(s));
        if(n > 0) std::memcpy(&out[kHeaderSize], body, n);
        return out;
    }
};

} // namespace net
