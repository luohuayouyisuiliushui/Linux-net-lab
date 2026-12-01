# epoll ET reactor server

基于 Linux `epoll` 边缘触发（ET）的多线程 echo 服务器，C++17 实现。定长帧协议，逐帧校验回显。

## 特性

- **Reactor 架构**：单 `epoll` 实例驱动全部 fd，`epoll_wait` 阻塞在事件循环线程
- **多线程 one-loop-per-thread**：主线程只 `accept`，N 个 worker 线程各自持有 `EventLoop` 与连接表，互不共享、无锁
- **ET + 非阻塞**：所有 fd 设为 `O_NONBLOCK`，读写循环到 `EAGAIN` 为止
- **RAII 生命周期**：`UniqueFd` 管 fd，`shared_ptr` + `enable_shared_from_this` 管连接，`weak_ptr` 钉住回调期间的对象
- **双游标缓冲区**：`read_index_`/`write_index_` 只前进，避免 `erase(0,n)` 的 O(N) 搬移
- **优雅停机**：`SIGINT`/`SIGTERM` 触发有序退出，不丢未发出的回显
- **参数可调**：编译期 `-D` 宏 + 运行期命令行，见 [配置](#配置)

## 目录结构

```
.
├── Makefile              构建入口（make / make asan / make test / make run）
├── README.md             本文件
├── include/              头文件
│   ├── config.hpp          可调参数（编译期宏 + 默认值常量）
│   ├── uniquefd.hpp        fd 的 RAII 包装
│   ├── buffer.hpp          双游标缓冲区
│   ├── framecodec.hpp      定长帧解析与序列化
│   ├── channel.hpp         fd + 事件掩码 + 回调的适配层
│   ├── eventloop.hpp       epoll 循环 + 跨线程任务队列
│   ├── connection.hpp      单条连接的读写/关闭状态机
│   └── server.hpp          accept 与 worker 分派
├── src/                  实现
│   ├── channel.cpp
│   ├── connection.cpp
│   ├── eventloop.cpp
│   ├── server.cpp
│   └── main.cpp            唯一入口：命令行解析 + 信号处理
├── test/                 测试
│   ├── test_client.cpp     C++ 客户端（seq / pipeline / concurrent / edge / unit）
│   ├── test_client.py      Python 客户端（同四模式，逐字段校验）
│   └── run_tests.sh        end-to-end 测试脚本
├── logs/                 运行日志（不入库）
└── build/                构建产物（不入库）
```

## 构建

依赖：`g++`（C++17）、`make`、`pthread`。

```sh
make            # 编译服务端与测试客户端到 build/
make server     # 只编服务端 -> build/epoll_server
make client     # 只编测试客户端 -> build/test_client
make unit       # 单元测试（Buffer / FrameCodec，不需要服务端）
make asan       # ASan+UBSan 版本 -> build-asan/
make clean      # 清理 build/ 与 build-asan/
make help       # 显示可调参数当前值
```

## 运行

```sh
./build/epoll_server -p 2222 -w 4 -b 128
```

或用 `make run`，日志自动写入 `logs/server.log`：

```sh
make run ARGS="-p 2222 -w 4"
```

命令行参数：

| 参数 | 说明 | 默认 |
|---|---|---|
| `-p, --port <n>` | 监听端口 1..65535 | 2222 |
| `-w, --workers <n>` | 事件循环线程数 1..256 | 4 |
| `-b, --backlog <n>` | listen 队列长度 1..65535 | 128 |
| `-h, --help` | 帮助 | — |
| `-v, --version` | 版本 | — |

同时兼容位置参数写法 `./build/epoll_server 2222 4 128`，但与选项混用会报错（无法判断归属）。

退出码：`0` 正常，`2` 命令行用法错误，`1` 运行期异常。

## 测试

```sh
make test      # 单元测试 + 端到端全量
make unit      # 只跑单元测试（毫秒级，不需要服务端）
```

`make unit` 覆盖 `Buffer` 的游标推进、搬移、扩容、长循环，以及 `FrameCodec` 的字节序、半包、非法 protocol/type/length、粘性失败、多帧连续解析，共 2000+ 断言。

`make test` 先跑单元测试（`test_client unit`），再启动服务端、等待端口就绪、
依次跑 C++ 与 Python 的四种网络模式，最后检查日志中是否有 sanitizer 报错。

单元测试与网络用例在同一个可执行文件里，用模式区分：`test_client unit` 只跑内部断言，
不需要地址与端口。

单独跑某个用例：

```sh
./build/test_client 127.0.0.1 2222 edge
./build/test_client 127.0.0.1 2222 concurrent 300 30 10
python3 test/test_client.py 127.0.0.1 2222 edge
python3 test/test_client.py 127.0.0.1 2222 concurrent 20 10 10
```

所有客户端都**逐帧校验**回显的 `protocol`/`type`/`seq_id`/`payload`，不只看"收到没收到"。

## 配置

两个层面，都是 `include/config.hpp` 中的 `#ifndef` 默认值：

**编译期**（`make` 时传变量，或 `g++ -D`）：

```sh
make NET_MAX_BODY_LEN=4096 NET_WORKER_COUNT=8
```

| 宏 | 含义 | 默认 |
|---|---|---|
| `NET_MAX_BODY_LEN` | 单帧 body 上限（帧头 length 为 uint16，上限 65535） | 1024 |
| `NET_BACKLOG` | listen 队列长度默认值 | 128 |
| `NET_EVENTS_MAX` | `epoll_wait` 单次取出的最大事件数 | 64 |
| `NET_READ_BUF_SIZE` | 单次 `recv` 的栈缓冲大小 | 4096 |
| `NET_BUFFER_INIT_SIZE` | 每连接收发缓冲初始容量 | 1024 |
| `NET_WORKER_COUNT` | worker 线程数默认值 | 4 |
| `NET_LOG_PER_PACKET` | 是否逐包打印（高并发下关闭） | 0 |

**运行期**：命令行参数优先于上表默认值。

## 协议

8 字节定长头 + body，全部网络字节序：

```
 0        1        2        3        4                7
+--------+--------+--------+--------+----------------+
| protocol|  type |  length (2B)    |  seq_id (4B)   |  body ...
+--------+--------+--------+--------+----------------+
```

| 字段 | 宽度 | 说明 |
|---|---|---|
| `protocol` | 1B | 固定 `0x01` |
| `type` | 1B | 固定 `0x01`（echo），其它值视为非法帧断开 |
| `length` | 2B | **body** 长度，不含头 |
| `seq_id` | 4B | 请求序号，回显时原样带回 |

非法 `protocol` / 非法 `type` / `length == 0` / `length >= NET_MAX_BODY_LEN` 都会判为坏帧并断开连接。回显原样保留请求头字段，不重新编号。

## 日志

服务端把逐包日志与生命周期事件写到 stdout/stderr，由 `make run` 或 `test/run_tests.sh` 重定向到 `logs/`：

```
logs/server.log       正常输出（启动、收包、停机）
logs/server.err.log   错误输出（非法帧、accept 失败等）
```

`NET_LOG_PER_PACKET=1` 时每包打印一行；默认关闭，因为同步 stdout 在单线程事件循环里是主要瓶颈（实测关闭后 pipeline 吞吐从约 1900 提升到 15 万 req/s）。

## 已知问题

开发过程中踩过的坑与未修复隐患记录在仓库根的 [PITFALLS.md](../PITFALLS.md)。

## 相关版本

同仓库的 `tmp-single/` 是**单线程版**（无 worker，主线程同时跑 accept 与读写），结构与构建方式相同，协议一致，便于对照。
