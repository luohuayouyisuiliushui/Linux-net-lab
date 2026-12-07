# epoll ET reactor server

基于 Linux `epoll` 边缘触发（ET）的 echo 服务器，C++17 实现。单线程 Reactor，
一个 `epoll` 实例同时管理 listen fd 与全部连接 fd。定长帧协议，逐帧校验回显。

## 特性

- **Reactor 架构**：单 `epoll` 实例驱动 listen fd 与全部连接 fd
- **ET + 非阻塞**：所有 fd 设为 `O_NONBLOCK`，读写循环到 `EAGAIN` 为止
- **RAII 生命周期**：`UniqueFd` 管 fd，`shared_ptr` + `enable_shared_from_this` 管连接，`weak_ptr` 钉住回调期间的对象
- **双游标缓冲区**：`read_index_`/`write_index_` 只前进，避免 `erase(0,n)` 的 O(N) 搬移
- **优雅停机**：`SIGINT`/`SIGTERM` 触发有序退出，不丢未发出的回显
- **过载保护**：发送缓冲高水位断开慢客户端、连接数上限、空闲连接超时回收
- **业务可替换**：Server 只做网络接入，收到帧后交给注入的 handler；
  换 echo / 广播 / 别的协议只需换 handler，不动网络层
- **参数可调**：编译期 `-D` 宏 + 运行期命令行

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
│   ├── eventloop.hpp       epoll 循环 + eventfd 唤醒
│   ├── connection.hpp      单条连接的读写/关闭状态机
│   ├── handlers.hpp        业务处理器（EchoHandler），Server 通过它解耦业务
│   └── server.hpp          accept 与连接表
├── src/                  实现
│   ├── channel.cpp
│   ├── connection.cpp
│   ├── eventloop.cpp
│   ├── server.cpp
│   └── main.cpp            唯一入口：命令行解析 + 信号处理
├── test/                 测试
│   ├── test_client.cpp     C++ 客户端（ping / seq / pipeline / concurrent / edge / unit）
│   ├── test_client.py      Python 客户端（seq / pipeline / concurrent / edge，逐字段校验）
│   └── run_tests.sh        end-to-end 测试脚本
├── logs/                 运行日志（不入库）
└── build/                构建产物（不入库）
```

## 构建

依赖：`g++`（C++17）、`make`、`pthread`。

```sh
make            # 编译服务端与测试客户端到 build/
make unit       # 单元测试（Buffer / FrameCodec，不需要服务端）
make asan       # ASan+UBSan 版本 -> build-asan/
make clean      # 清理构建产物
make help       # 显示可调参数当前值
```

## 运行

```sh
./build/epoll_server -p 2222 -b 128
```

或用 `make run`，日志自动写入 `logs/server.log`：

```sh
make run ARGS="-p 2222"
```

命令行参数（全部运行期生效，不需要重新编译）：

| 参数 | 说明 | 默认 |
|---|---|---|
| `-a, --bind-addr <ip>` | 监听地址，点分十进制 IPv4（`0.0.0.0` = 全部网卡，`127.0.0.1` = 仅本机） | 0.0.0.0 |
| `-p, --port <n>` | 监听端口 1..65535 | 2222 |
| `-b, --backlog <n>` | listen 队列长度 1..65535 | 128 |
| `--high-water <n>` | 单连接发送缓冲高水位（字节），0 = 关闭 | 1048576 |
| `--max-conn <n>` | 并发连接上限，0 = 不限制；非 0 时按 `RLIMIT_NOFILE` 收敛 | 10000 |
| `--idle-timeout <n>` | 空闲连接超时（秒），0 = 关闭 | 300 |
| `--timer-tick <n>` | 空闲扫描周期（秒），必须 ≥ 1 | 10 |
| `--verbose` | 打印逐包日志 | 关 |
| `--dump-config` | 打印当前生效配置后退出，不启动服务 | — |
| `-h, --help` | 帮助 | — |
| `-v, --version` | 版本 | — |

只接受选项形式；位置参数（如 `./build/epoll_server 2222 128`）会报错并返回 2。

退出码：`0` 正常，`2` 命令行用法错误，`1` 运行期异常。

## 测试

```sh
make test      # 单元测试 + 端到端全量
make unit      # 只跑单元测试（毫秒级，不需要服务端）
```

`make unit` 覆盖 `Buffer` 的游标推进、搬移、扩容、长循环，以及 `FrameCodec` 的字节序、半包、非法 protocol/type/length、粘性失败、多帧连续解析，共 2000+ 断言。

`make test` 先跑单元测试（`test_client unit`），再启动服务端、等待端口就绪、
依次跑 C++ 与 Python 的四种网络模式，最后检查日志中是否有 sanitizer 报错。

最近一次完整验收的原始读数（构建、单测、端到端、ASan、fd 对账、背压两条路径）
记录在 [test.log](test.log)。

单元测试与网络用例在同一个可执行文件里，用模式区分：`test_client unit` 只跑内部断言，
不需要地址与端口。

单独跑：

```sh
./build/test_client 127.0.0.1 2222 edge
./build/test_client 127.0.0.1 2222 concurrent 300 30 10
python3 test/test_client.py 127.0.0.1 2222 edge
python3 test/test_client.py 127.0.0.1 2222 concurrent 20 10 10
```

所有客户端都**逐帧校验**回显的 `protocol`/`type`/`seq_id`/`payload`。

## 配置

配置分两层，判据是「改它会不会改变内存布局或协议边界」。

编译期常量只有三个，改了一定要重新编译，可在 `make` 时用同名变量覆盖：

```sh
make NET_MAX_BODY_LEN=4096
```

| 宏 | 含义 | 默认 |
|---|---|---|
| `NET_MAX_BODY_LEN` | 单帧 body 上限（进协议校验，1..65535） | 1024 |
| `NET_EVENTS_MAX` | `epoll_wait` 单次取出的最大事件数（决定栈数组） | 64 |
| `NET_READ_BUF_SIZE` | 单次 `recv` 的栈缓冲大小 | 4096 |

其余全部是运行期配置（`ServerConfig`，命令行填充，进程内只读），
默认值集中在 `config.hpp` 的 `net::kDefault*`。

选项表只有一份：`src/main.cpp` 的 `kOpts[]`。解析、`--help` 文案、`--dump-config`
输出全部由它生成，默认值直接从 `ServerConfig` 的当前值读，加参数只改这一张表。

## 业务接入

`EpollServer` 只负责 accept、fd 管理、连接生命周期与过载保护，不知道任何业务语义。
收到完整一帧后调用注入的 `BusinessHandler`：

```cpp
// include/server.hpp（网络层类型都在 namespace net 里）
using BusinessHandler = std::function<void(Connection&, const FrameCodec::ParsedMessage&)>;
```

`main.cpp` 里注入具体实现（`cfg` 是 `ServerConfig`，由命令行填好后按值传入）：

```cpp
EpollServer server(cfg, EchoHandler{});
```

`EchoHandler` 在 `include/handlers.hpp`，只有一行：

```cpp
void operator()(Connection& conn, const FrameCodec::ParsedMessage& msg) const {
    conn.send_frame(msg.hdr, msg.payload);
}
```

换 handler 即可换回显策略、mock 或分发逻辑，`server.cpp` 不用动。
**唯一的例外是新增帧类型**：合法 `type` 集合写死在 `FrameCodec::parse_header`
（`framecodec.hpp`），新增 type 必须同时改 codec 与 `test_client` 的用例，
否则新帧会被当非法帧断开。这是当前设计的真实边界，不是"只改 handler"。

## 过载保护

三个机制，都由运行期参数控制，设为 0 可关闭：

| 机制 | 参数 | 默认 | 触发后行为 |
|---|---|---|---|
| 发送缓冲高水位 | `--high-water` | 1 MiB | 对端只发不收导致积压超限时，判为慢客户端并断开 |
| 连接数上限 | `--max-conn` | 10000 | 超限时直接 `close` 新连接，不进入连接表 |
| fd 上限 | `RLIMIT_NOFILE` | 系统 | 启动时把 `--max-conn` 收敛到 fd 能支撑的范围并告警；运行期 `EMFILE` 时摘空 accept 队列、丢弃新连接 |
| 空闲连接超时 | `--idle-timeout` | 300 秒 | 由 `timerfd` 周期扫描，超时连接直接关闭 |

丢弃新连接的日志按 1 秒聚合（`[Server] ... 约 1s 内丢弃 N 条新连接`），
刷连接时不会因为每条一行同步 stderr 把事件循环拖慢。

`timerfd` 周期为 `--timer-tick`（默认 10 秒）。选它而不是时间轮，是因为
扫描一万条连接只需几十微秒，而时间轮的槽位维护与级联在连接数不到十万级时
没有收益。

验证方式（用较小的阈值便于复现）：

```sh
./build/epoll_server --high-water 0            # 关闭高水位，观察 Send-Q 与 CPU
./build/epoll_server --idle-timeout 2 --timer-tick 1   # 空闲超时
./build/epoll_server --max-conn 3              # 连接数上限
```

两条背压路径的实测读数见 [test.log](test.log)。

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

非法 `protocol` / 非法 `type` / `length == 0` / `length > NET_MAX_BODY_LEN` 都会判为坏帧并断开连接（上限本身合法）。

## 日志

服务端把逐包日志与生命周期事件写到 stdout/stderr，由 `make run` 或 `test/run_tests.sh` 重定向到 `logs/`：

```
logs/server.log       正常输出（启动、收包、停机、空闲回收）
logs/server.err.log   错误输出（非法帧、accept 失败、高水位断开等）
```

逐包日志由 `--verbose` 打开，默认关闭。单线程下同步 stdout 会拖慢整个事件循环，
压测时不要开：实测 `pipeline 500` 的吞吐从 670k req/s 掉到 390k req/s（-42%），
`seq 300` 从 14.9k 掉到 13.3k，同时日志按包数线性增长。

## 已知问题

开发过程中踩过的坑与未修复隐患记录在仓库根的 [PITFALLS.md](../PITFALLS.md)。


