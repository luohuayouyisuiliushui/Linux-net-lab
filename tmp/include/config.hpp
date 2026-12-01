#pragma once
#include <cstddef>
#include <cstdint>

// ============================================================================
// 服务端可调参数集中表
//   - 编译期参数：用 -D 覆盖，例如
//       g++ ... -DNET_MAX_BODY_LEN=4096 -DNET_WORKER_COUNT=8 ...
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

// ---- worker 线程数默认值（可被命令行参数覆盖）----
#ifndef NET_WORKER_COUNT
#define NET_WORKER_COUNT 4
#endif
static_assert(NET_WORKER_COUNT >= 1 && NET_WORKER_COUNT <= 256,
              "NET_WORKER_COUNT 必须在 1..256 之间");

// ---- 是否逐包打印收包日志：高并发下同步 stdout 会拖慢事件循环，默认关闭 ----
#ifndef NET_LOG_PER_PACKET
#define NET_LOG_PER_PACKET 0
#endif

namespace net {
// 版本号：main.cpp 的 -v/--version 从此读取，避免多处硬编码
inline constexpr const char* kVersion = "1.0.0";

// 运行期可调参数的默认值（命令行未指定时使用）
inline constexpr uint16_t kDefaultPort       = 2222;
inline constexpr size_t   kDefaultBacklog    = NET_BACKLOG;
inline constexpr size_t   kDefaultWorkerCount = NET_WORKER_COUNT;
}
