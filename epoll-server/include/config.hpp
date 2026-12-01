#pragma once
#include <cstddef>
#include <cstdint>

// ============================================================================
// 服务端可调参数集中表
//   - 编译期参数：用 -D 覆盖，例如
//       g++ ... -DNET_MAX_BODY_LEN=4096 -DNET_EVENTS_MAX=128 ...
//   - 运行期参数：main 的命令行参数（端口 / worker 数 / backlog）优先于此处的默认值
// ============================================================================

// ---- 协议上限：单帧 body 最大字节数（帧头 length 是 uint16_t，硬上限 65535）----
#ifndef NET_MAX_BODY_LEN
#define NET_MAX_BODY_LEN 1024
#endif
static_assert(NET_MAX_BODY_LEN > 0 && NET_MAX_BODY_LEN <= 65535,
              "NET_MAX_BODY_LEN 必须在 1..65535 之间（帧头 length 为 uint16_t）");

// ---- listen backlog：未 accept 的连接队列长度 ----
#ifndef NET_BACKLOG
#define NET_BACKLOG 128
#endif

// ---- epoll_wait 单次最多取出的事件数（栈数组大小）----
#ifndef NET_EVENTS_MAX
#define NET_EVENTS_MAX 64
#endif
static_assert(NET_EVENTS_MAX > 0 && NET_EVENTS_MAX <= 4096,
              "NET_EVENTS_MAX 过大将占用过多栈空间");

// ---- 单次 recv 的临时缓冲大小（栈数组大小）----
#ifndef NET_READ_BUF_SIZE
#define NET_READ_BUF_SIZE 4096
#endif
static_assert(NET_READ_BUF_SIZE >= 64, "NET_READ_BUF_SIZE 过小会显著降低吞吐");

// ---- 每个连接收发缓冲区的初始容量 ----
#ifndef NET_BUFFER_INIT_SIZE
#define NET_BUFFER_INIT_SIZE 1024
#endif

// ---- 是否逐包打印收包日志：高并发下同步 stdout 会拖慢事件循环，默认关闭 ----
#ifndef NET_LOG_PER_PACKET
#define NET_LOG_PER_PACKET 0
#endif

// ============================================================================
// 过载保护
// ============================================================================

// ---- 单连接发送缓冲区高水位（字节）----
// 对端只发不收时，send_buf_ 会持续增长。超过此值判定为慢客户端并断开，
// 避免一个连接把服务端内存吃光。0 表示关闭该保护。
#ifndef NET_SEND_HIGH_WATER
#define NET_SEND_HIGH_WATER (1024 * 1024)
#endif
static_assert(NET_SEND_HIGH_WATER >= 0, "NET_SEND_HIGH_WATER 不能为负");

// ---- 同时在线连接数上限：超过后拒绝新连接。0 表示不限制 ----
#ifndef NET_MAX_CONNECTIONS
#define NET_MAX_CONNECTIONS 10000
#endif
static_assert(NET_MAX_CONNECTIONS >= 0, "NET_MAX_CONNECTIONS 不能为负");

// ---- 空闲连接超时（秒）：超过此时长无任何读写的连接会被关闭。0 表示不启用 ----
#ifndef NET_IDLE_TIMEOUT_SEC
#define NET_IDLE_TIMEOUT_SEC 300
#endif
static_assert(NET_IDLE_TIMEOUT_SEC >= 0, "NET_IDLE_TIMEOUT_SEC 不能为负");

// ---- 定时扫描周期（秒）：多久检查一次空闲连接 ----
#ifndef NET_TIMER_TICK_SEC
#define NET_TIMER_TICK_SEC 10
#endif
static_assert(NET_TIMER_TICK_SEC > 0, "NET_TIMER_TICK_SEC 必须大于 0");

namespace net {
// 版本号：main.cpp 的 -v/--version 从此读取，避免多处硬编码
inline constexpr const char* kVersion = "1.0.0";

// 运行期可调参数的默认值（命令行未指定时使用）
inline constexpr uint16_t kDefaultPort       = 2222;
inline constexpr size_t   kDefaultBacklog    = NET_BACKLOG;
inline constexpr size_t   kSendHighWater     = NET_SEND_HIGH_WATER;
inline constexpr size_t   kMaxConnections    = NET_MAX_CONNECTIONS;
inline constexpr int      kIdleTimeoutSec    = NET_IDLE_TIMEOUT_SEC;
inline constexpr int      kTimerTickSec      = NET_TIMER_TICK_SEC;
}
