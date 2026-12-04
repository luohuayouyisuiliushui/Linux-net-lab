# epoll-server-mt — 多线程 Reactor（one loop per thread）

单线程版 [../epoll-server](../epoll-server) 的并发演进。同一套 8 字节定长帧协议，
因此单线程版的 Python 客户端可以直接拿来做端到端验证。

## 线程模型

```
                main thread                     sub threads
        ┌──────────────────────┐      ┌──────────────────────────┐
        │ EventLoop (main)     │      │ EventLoop #0             │
        │  ├ listen fd         │      │  ├ epoll fd              │
        │  ├ signalfd          │      │  ├ eventfd               │
        │  └ accept 循环       │      │  └ 连接表（本 loop 内）   │
        │      round-robin ────┼─────▶│                          │
        └──────────────────────┘      │ EventLoop #1  …          │
                                      └──────────────────────────┘
```

三条硬约束：

1. **连接归属唯一**：`accept` 拿到 fd 后立刻通过 `run_in_loop()` 移交给某个 sub loop，
   主线程此后不再对该 fd 做任何 I/O。
2. **跨线程只有一个入口**：投递闭包到目标 loop 的 `pending_` 队列 + 写 `eventfd` 唤醒。
   除此之外没有共享可变状态。
3. **连接表是唯一共享结构**：`Server::conns_` 由一把 `mutex` 保护，锁内只做 map 增删，
   不回调任何业务逻辑。

## 与单线程版的差异

| 维度 | 单线程版 | 多线程版 |
|---|---|---|
| epoll 实例 | 1 个 | 1 + N 个（main + sub） |
| accept | 自己处理并注册 | 只 accept，随后移交 |
| 连接生命周期 | 单线程内自洽 | `Channel::tie_` 钉住 + 连接表持有 `shared_ptr` |
| 信号 | `signalfd` 注册在主 loop | 同样，但必须在建线程前 `pthread_sigmask` 屏蔽 |

## 目录

```
include/  config uniquefd buffer framecodec channel eventloop connection server
src/      channel eventloop connection server main
```

## 构建与运行

```sh
make
./build/epoll_server_mt -p 2223 -t 4     # -t 为 sub loop 数量
```

## 验证

协议与单线程版一致，直接复用它的 Python 客户端：

```sh
python3 ../epoll-server/test/test_client.py 127.0.0.1 2223 seq 300
python3 ../epoll-server/test/test_client.py 127.0.0.1 2223 pipeline 500
python3 ../epoll-server/test/test_client.py 127.0.0.1 2223 concurrent 20 10 10
```

本轮读数（WSL2 / 8 vCPU，`-t 2`）：seq 300/300、7,636 req/s（RTT p99 0.18ms）；
concurrent 2000/2000、5,553 req/s。`-t 4`：pipeline 500/500、31,114 req/s。

## 本轮未做（第二切片）

- 空闲连接超时回收、发送缓冲高水位、`EMFILE` 预留 fd
- 1/2/4 线程扩展比压测（需要固定客户端并发与请求分布，否则数字不可比）
- 优雅停机的连接排空（当前 `quit` 后直接退出，未发送完的缓冲会丢）
