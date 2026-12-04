#pragma once
#include <cstddef>
#include <cstdint>

// 与单线程版保持同一套协议常量：帧边界一致，客户端才能复用。
#ifndef NET_MAX_BODY_LEN
#define NET_MAX_BODY_LEN 1024
#endif
#ifndef NET_EVENTS_MAX
#define NET_EVENTS_MAX 64
#endif
#ifndef NET_READ_BUF_SIZE
#define NET_READ_BUF_SIZE 4096
#endif

namespace net {

inline constexpr std::size_t kMaxBodyLen  = NET_MAX_BODY_LEN;
inline constexpr std::size_t kEventsMax   = NET_EVENTS_MAX;
inline constexpr std::size_t kReadBufSize = NET_READ_BUF_SIZE;

inline constexpr std::uint16_t kDefaultPort  = 2223;
inline constexpr int           kDefaultThreads = 2;
inline constexpr std::size_t   kDefaultBacklog = 128;

} // namespace net
