# epoll ET reactor server

基于 Linux `epoll` 边缘触发（ET）的 echo 服务器，C++17 实现。单线程 Reactor，
一个 `epoll` 实例同时管理 listen fd 与全部连接 fd。定长帧协议，逐帧校验回显。

## 特性

- **Reactor 架构**：单 `epoll` 实例驱动 listen fd 与全部连接 fd
- **ET + 非阻塞**：所有 fd 设为 `O_NONBLOCK`，读写循环到 `EAGAIN` 为止
- **RAII 生命周期**：`UniqueFd` 管 fd，`shared_ptr` + `enable_shared_from_this` 管连接，`weak_ptr` 钉住回调期间的对象
- **双游标缓冲区**：`read_index_`/`write_index_` 只前进，避免 `erase(0,n)` 的 O(N) 搬移
- **优雅停机**：`SIGINT`/`SIGTERM` 触发有序退出，所有连接共享 `--drain-ms` 排空预算（默认 200ms）、按 5ms 切片轮转，
  未排完的连接数会写进停机日志
- **过载保护**：发送缓冲高水位断开慢客户端、连接数上限、空闲连接超时回收
- **全局内存闸**：`--global-send-budget` 给所有连接的待发字节总和设上限（默认关），
  管住 `max-connections × high-water` 的理论最坏
- **公平性**：`--read-budget` 限制单次读事件处理的帧数（默认 256），
  一条快速发送的连接不会把事件循环和定时器饿住；accept 同样有 64 条/事件的预算
- **可观测性**：`--stats-interval` 周期打印连接数/接受/关闭/丢弃/EMFILE/待发字节
- **跨机延迟可测**：`--tcp-nodelay` 对新连接关闭 Nagle（默认关，保持既有吞吐读数可比）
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
│   ├── run_tests.sh        端到端：随机空闲端口、进程存活/退出码断言
│   ├── run_overload.sh     过载与停机路径：idle/max-conn/high-water/EMFILE/排空/fd 对账
│   ├── overload_probe.py   上面这些场景的客户端探针
│   ├── check_coverage.sh   行覆盖率门槛（gcov，CI 用）
│   ├── gen_acceptance.sh   一次跑完 unit/matrix/e2e/overload/asan/coverage，生成封板验收记录
│   ├── acceptance-20261209.log  最近一次封板验收的原始输出
│   └── coverage-20261209.txt    最近一次覆盖率明细
├── perf/                 性能基线与 uftrace 产物
├── dist/lan-client/      跨机压测客户端分发包（对端只需这一份，不依赖服务端源码）
├── logs/                 运行日志（不入库）
├── build/                构建产物（不入库）
└── build-asan/           ASan+UBSan 构建产物（不入库）
```

## 构建

依赖：`g++`（C++17）、`make`、`pthread`。

```sh
make            # 编译服务端与测试客户端到 build/
make unit       # 单元测试（Buffer / FrameCodec / UniqueFd，不需要服务端）
make unit-matrix # 同一套单测在 MAX_BODY_LEN=64/1024/65535 下各跑一遍
make asan       # ASan+UBSan 版本 -> build-asan/
make config     # 打印当前生效配置（编译期常量 + 运行期默认值，max-conn 已按 RLIMIT 收敛）
make test       # 单元测试 + 端到端（随机空闲端口）
make test-overload # 过载 / 背压 / 停机 / 日志转义 / fd 对账
make test-asan  # ASan+UBSan+LSan 下跑单测与端到端（sanitizer 闸门只在这里生效）
make coverage   # -O0 --coverage 跑单测+e2e+过载，实现层行覆盖率低于 70% 直接失败
make check      # test + test-overload + test-asan
make clean      # 清理构建产物
make help       # 列出全部 make 目标与三个编译期常量的当前值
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
| `--global-send-budget <n>` | 所有连接待发字节总和上限（字节），0 = 关闭 | 0 |
| `--max-conn <n>` | 并发连接上限，0 = 不限制；非 0 时按 `RLIMIT_NOFILE` 收敛 | 10000 |
| `--idle-timeout <n>` | 空闲连接超时（秒），0 = 关闭 | 300 |
| `--timer-tick <n>` | 空闲扫描 / 统计周期（秒），必须 ≥ 1 | 10 |
| `--drain-ms <n>` | 停机时全体连接的排空总预算（毫秒），0 = 不排空 | 200 |
| `--read-budget <n>` | 单次读事件最多处理帧数，0 = 不限；防单连接饿死其它连接 | 256 |
| `--stats-interval <n>` | 每 N 秒打印一行运行期统计，0 = 关闭；精度受 `--timer-tick` 限制 | 0 |
| `--tcp-nodelay` | 对新连接设置 `TCP_NODELAY`（关闭 Nagle），跨机延迟测试时打开 | 关 |
| `--verbose` | 打印逐包日志 | 关 |
| `--dump-config` | 打印启动时会生效的配置后退出（`max-conn` 已按 `RLIMIT_NOFILE` 收敛） | — |
| `-h, --help` | 帮助 | — |

只接受选项形式；位置参数（如 `./build/epoll_server 2222 128`）会报错并返回 2。

`--tcp-nodelay` 的实测差异（同机 loopback，`concurrent 20000 50 4`）：
关闭 4,585 req/s / RTT 43.6 ms；打开 81,052 req/s / RTT 2.45 ms。
43 ms 是 Nagle + delayed ACK 的典型值，不是网络延迟；跨机测试建议打开。

退出码：`0` 正常，`2` 命令行用法错误，`1` 运行期异常。

## 测试

```sh
make test          # 单元测试 + 端到端：随机空闲端口 + 进程存活/退出码断言
make unit          # 只跑单元测试（毫秒级，不需要服务端）
make test-overload # 过载/背压/停机/EMFILE/fd 对账
make test-asan     # ASan+UBSan+LSan 下跑单测与端到端
make check         # 上面三项全跑
```

`make unit` 覆盖 `Buffer` 的游标推进、搬移、扩容、长循环，`FrameCodec` 的字节序、半包、非法 protocol/type/length、粘性失败、多帧连续解析，
以及 `UniqueFd` 的接管、自身 reset、移动构造/移动赋值与旧 fd 关闭，共 2000+ 断言。`MAX_BODY_LEN=65535` 时 `uint16_t` 表达不了 `MAX+1`，超限用例会显式 SKIP 而不是退化成 `length==0`（`make unit-matrix` 会跑 64/1024/65535 三档）。

`make test` 有三条硬约束，防止"假绿"：
- 没指定 `-p` 时随机挑空闲端口；端口被占直接失败，不会在别人的服务端上跑；
- 每轮等待都先 `kill -0` 自己启动的进程，进程死了立刻失败并打印它的 stderr；
- 结束断言服务端收到 SIGTERM 后 `exit 0`；整轮用 `timeout` 包住，挂死算失败而不是永久等待。

sanitizer 检查只在 `make test-asan` 生效：普通 build 的日志里永远不会出现 sanitizer 字符串，在普通 build 上 grep 是假闸门。

`make coverage` 用 `-O0 --coverage` 单独构建到 `build-cov/`，跑单测、端到端与过载后由
`test/check_coverage.sh` 统计 `src/*.cpp` 的行覆盖率；低于 70% 直接失败，CI 里单独一个 job 跑它。
最近一次记录见 [test/coverage-20261209.txt](test/coverage-20261209.txt)。

`make test-overload` 把原先只存在于 `test.log` 的手工探针脚本化：idle 回收、`--max-conn`、高水位断开、
`--high-water 0` 下的 EPOLLOUT 续传（4MB 积压一帧不丢）、`--verbose` 日志转义、
4000 帧积压后 SIGTERM 排空、`--read-budget 1` 的 pipeline 20000 帧回归、`--stats-interval` 统计行、
200 次建连 fd 对账、`ulimit -n 40` + `--max-conn 0` 的 EMFILE 摘队列。

历史验收记录 [test.log](test.log) 对应 `ca3b10f`，只作历史参照；当前 HEAD 的原始读数见
[test/acceptance-20261209.log](test/acceptance-20261209.log)。

**口径**：`make test` 里打印的吞吐/RTT 只用于判断用例是否跑通，不作为性能读数——
它们用的是短窗口（如 pipeline 500 约 1ms），受调度抖动影响可达数倍。性能只认
[perf/baseline-20261209-r2.txt](perf/baseline-20261209-r2.txt)（5 轮中位数）。
多机测试仍然需要第二台机器：`perf/setup-lan-test.ps1`（Windows 侧端口转发）+
`test/lan_test.bat`（对端双击）是当前的手工入口，尚未自动化，且经 portproxy 转发时
服务端看到的源 IP 全是网关，不能用来测 per-IP 行为。
对端是 WSL 时直接用 `dist/lan-client/`：自带 `lan-client-20261209.tar.gz`、`setup-wsl.sh` 与 `run.sh`，
只需要 g++，不依赖服务端源码，跑完把 `lan-result-*.txt` 发回即可（口径见 [dist/lan-client/README.md](dist/lan-client/README.md)）。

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

## CI

`.github/workflows/epoll-server.yml` 在 `epoll-server/**` 或该 workflow 自身变更时触发（push 与 pull_request），三个 job：

| job | 内容 |
|---|---|
| `test` | 构建（`-Wall -Wextra`）→ `make unit` → `make test` → `make test-overload` → `make test-asan` |
| `unit-matrix` | `make unit-matrix`（编译期上限 64 / 1024 / 65535） |
| `coverage` | `make coverage`（实现层行覆盖率门槛 70%） |

封板验收记录由 `test/gen_acceptance.sh` 生成（一次跑完 unit / matrix / e2e / overload / asan / coverage）；
入库那份对应实现层 `35ce220`（`v1.1-2-g35ce220`，当前封板标签 `v1.2`），实现层行覆盖率 83.99% / 743 行。
动了 `src/` 或 `include/` 就要重跑它，否则验收记录与 HEAD 对不上。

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
| 全局发送缓冲 | `--global-send-budget` | 0（关闭） | 所有连接待发字节总和超过上限时，断开当次写入的连接 |
| 连接数上限 | `--max-conn` | 10000 | 超限时直接 `close` 新连接，不进入连接表 |
| fd 上限 | `RLIMIT_NOFILE` | 系统 | 启动时把 `--max-conn` 收敛到 fd 能支撑的范围并告警；运行期 `EMFILE` 时摘空 accept 队列、丢弃新连接 |
| 空闲连接超时 | `--idle-timeout` | 300 秒 | 由 `timerfd` 周期扫描，超时连接直接关闭 |

丢弃新连接的日志按 1 秒聚合（`[Server] ... 约 1s 内丢弃 N 条新连接`），
刷连接时不会因为每条一行同步 stderr 把事件循环拖慢。

**内存量级**：单连接最坏 = 用户态 `2 × high-water`（`Buffer` 几何扩容）+ 内核发送队列。
实测 `--high-water 1032`、对端 `SO_RCVBUF=1024` 时，用户态阈值触发前内核先吸收了
2390 × 1008 B ≈ 2.39 MB。默认配置 `10000 × (2 MiB + ~4 MiB) ≈ 58 GiB` 是理论最坏、
不是常驻；启动时会打印这条提示。压内存就调 `--max-conn` / `--high-water`，
或直接设 `--global-send-budget` 给所有连接的待发总和封顶（默认关，超限时断开当次写入的连接）。
全局预算是最后一道闸：它先被占满说明慢连接已经很多，先把 `--high-water` 调低更平滑。

**公平性**：`--read-budget`（默认 256 帧）限制单次读事件的处理量，用完把续读排到本批事件之后，
其它连接与定时器先得到服务；accept 也有 64 条/事件的预算，连接风暴不会把已有连接饿住。

**运行期统计**：`--stats-interval 1 --timer-tick 1` 会每秒输出一行：

```
[Stats] conns=42 accepted=1000 closed=958 idle_closed=3 rejected=12 emfile=0 send_buf=0
```

`idle_closed` 是空闲回收数，`rejected` 是超过 `--max-conn` 被拒数，`emfile` 是 fd 耗尽时摘掉的新连接数，
`send_buf` 是当前所有连接的用户态待发字节总和。

`timerfd` 周期为 `--timer-tick`（默认 10 秒），统计精度也受它限制。选它而不是时间轮，是因为
扫描一万条连接只需几十微秒，而时间轮的槽位维护与级联在连接数不到十万级时没有收益。

**停机排空**：所有连接共享 `--drain-ms` 总预算（默认 200ms），按 5ms 切片轮转（不是"每条 200ms"）。
10000 条连接同时有积压时，未排完的连接数会写进 stderr，不会假装排空了。`--drain-ms 0` 表示停机时不做排空。
停机收尾分两步，各自使用一份 `--drain-ms` 预算：先执行 `--read-budget` 排队的续读任务（把 `recv_buf_` 里已收未解析的帧生成回显），再按轮转排空发送缓冲。

验证：

```sh
make test-overload    # 一条命令覆盖上面全部机制
```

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
压测时不要开：同一轮 `pipeline 200000`（`--high-water 0`，3 次取中位）实测
595k → 410k req/s（-31%），日志量 37.7 MB（约 189 B/包）。
旧 README 引用的 670k→390k 是 500 帧、7ms 窗口的读数，按
[perf/性能测试报告.md](perf/性能测试报告.md) §5.1.1 的口径已作废。

## 已知问题

开发过程中踩过的坑与未修复隐患记录在仓库根的 [PITFALLS.md](../PITFALLS.md)。


