#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

// ============================================================================
// 配置分两层，判据是「改它会不会改变内存布局或协议边界」
//
//   ① 编译期常量  net::kXxx
//        进数组大小 / 协议上限 / static_assert。改它必须重编译。
//        仍可用 -D 覆盖（例：CI 拿两种上限各编一遍做边界测试），
//        但宏只出现在本文件，其它翻译单元一律写 net::kXxx。
//
//   ② 运行期配置  net::ServerConfig
//        只影响策略，不影响布局。命令行填充，进程启动时定死。
//        一个对象就是「当前生效配置」的全集，可用 --dump-config 打印。
//
// 经验规则：能在运行时调的绝不编译期；每个值只有一个来源。
// ============================================================================

// ---- ① 编译期常量（-D 可覆盖，宏只在本文件出现）----

// 单帧 body 上限：进协议校验，改了帧边界就变
#ifndef NET_MAX_BODY_LEN
#define NET_MAX_BODY_LEN 1024
#endif
static_assert(NET_MAX_BODY_LEN > 0 && NET_MAX_BODY_LEN <= 65535,
              "NET_MAX_BODY_LEN 必须在 1..65535（帧头 length 为 uint16_t）");

// epoll_wait 单次最多取出的就绪事件数：决定栈数组大小
#ifndef NET_EVENTS_MAX
#define NET_EVENTS_MAX 64
#endif
static_assert(NET_EVENTS_MAX > 0 && NET_EVENTS_MAX <= 4096,
              "NET_EVENTS_MAX 过大将占用过多栈空间");

// 单次 recv 的临时缓冲：决定栈数组大小
#ifndef NET_READ_BUF_SIZE
#define NET_READ_BUF_SIZE 4096
#endif
static_assert(NET_READ_BUF_SIZE >= 64, "NET_READ_BUF_SIZE 过小会显著降低吞吐");

namespace net {

inline constexpr std::size_t kMaxBodyLen     = NET_MAX_BODY_LEN;
inline constexpr std::size_t kEventsMax      = NET_EVENTS_MAX;
inline constexpr std::size_t kReadBufSize    = NET_READ_BUF_SIZE;

// 每连接收发缓冲区的初始容量：只影响首次分配，不影响布局
inline constexpr std::size_t kBufferInitSize = 1024;

inline constexpr const char* kVersion = "1.1.0";

// ---- ② 运行期配置的默认值（唯一来源，ServerConfig 从这里取初值）----
// 监听地址：点分十进制 IPv4。"0.0.0.0" 即 INADDR_ANY（全部网卡），
// 只监听本机回环写 "127.0.0.1"。绑哪个地址是部署策略，不该埋在 server.cpp 里。
inline constexpr const char*   kDefaultBindAddr        = "0.0.0.0";
inline constexpr std::uint16_t kDefaultPort            = 2222;
inline constexpr std::size_t   kDefaultBacklog         = 128;
inline constexpr std::size_t   kDefaultSendHighWater   = 1024 * 1024;   // 0 = 关闭
inline constexpr std::size_t   kDefaultMaxConnections  = 10000;         // 0 = 不限制
inline constexpr int           kDefaultIdleTimeoutSec  = 300;           // 0 = 关闭
inline constexpr int           kDefaultTimerTickSec    = 10;

// 进程自身固定占用的描述符预留：stdin/out/err(3) + epoll + eventfd + listen
// + timerfd + 预留 fd，再留几个给瞬时 accept。--max-conn 与 RLIMIT_NOFILE 比较时扣掉它。
inline constexpr std::size_t   kFdReserve              = 16;

// 内存量级：用户态最坏 ≈ max_connections × 2 × send_high_water（Buffer 几何扩容），
// 另有每条连接的内核发送队列。实测（--high-water 1032、对端 SO_RCVBUF=1024）：
// 用户态高水位触发前，内核先吸收了 2390 × 1008 B ≈ 2.4 MB。
// 默认 10000 × (2 MiB + 4 MiB) ≈ 58 GiB 理论最坏，不是常驻；启动时会打印这条提示。
// 压内存就调 max_connections / send_high_water；合计内存再用 --global-send-budget 封顶。
inline constexpr std::size_t kKernelSendBufEstimate = 4 * 1024 * 1024;   // 每连接内核发送队列上界估算

// ============================================================================
// 运行期配置：进程启动时由命令行填好，之后只读。
// 每个字段的 0 语义都在注释里写死，不允许靠调用方猜。
// ============================================================================
struct ServerConfig {
    std::string   bind_addr       = kDefaultBindAddr;        // 点分十进制 IPv4，bind 前由 inet_pton 校验
    std::uint16_t port            = kDefaultPort;
    std::size_t   backlog         = kDefaultBacklog;
    std::size_t   send_high_water = kDefaultSendHighWater;   // 0 = 关闭背压保护
    // 所有连接用户态待发字节总和的上限（字节），0 = 关闭。
    // 单连接高水位管不住「很多条连接同时慢」的合计内存：max_connections × high_water
    // 的理论最坏可能超过物理内存；这个值给合计一个天花板。
    std::size_t   global_send_budget = 0;
    // 0 = 不限制；非 0 时启动会按 RLIMIT_NOFILE - kFdReserve 收敛，超了自动下调并告警
    std::size_t   max_connections = kDefaultMaxConnections;
    int           idle_timeout    = kDefaultIdleTimeoutSec;  // 秒，0 = 关闭空闲回收
    int           timer_tick      = kDefaultTimerTickSec;    // 秒，必须 > 0
    // 停机时全体连接共享的排空总预算（毫秒）：0 = 不排空，立即关闭所有连接
    int           drain_ms        = 200;
    bool          verbose         = false;                   // 逐包日志
    // 单次读事件最多处理多少帧，0 = 不限。限制单连接占住事件循环的时长（默认 256 帧）。
    std::size_t   read_budget     = 256;
    // 每 N 秒打印一行连接/丢弃/发送缓冲统计，0 = 关闭
    int           stats_interval  = 0;
    // 对每条新连接设置 TCP_NODELAY（关闭 Nagle）。默认关，跨机延迟测试时打开。
    bool          tcp_nodelay     = false;
};

} // namespace net
