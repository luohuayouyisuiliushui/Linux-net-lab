# PITFALLS — 踩坑日志

记录本项目在开发、调试、验证过程中**真实踩过**的坑。每条都要求可复现、可验证，不接受"感觉有问题"。

**书写约定**

| 字段 | 含义 |
|---|---|
| 现象 | 当时看到的客观输出（报错、数值、行为） |
| 发现方式 | 怎么定位到的（ASan、对照实验、读代码…） |
| 根因 | 代码层面为什么错，尽量给 `文件:行` |
| 修法 | 改了什么 |
| 证据 | 修复前后的可复算对比，没复现过的标 **未复现** |

状态：`已修` / `存疑` / `未修（已规避）`

> 行号以 `2026-12-01` 的代码为准，后续改动可能漂移，请以函数名/宏名为主索引。
>
> **2026-12-09 注**：第 9 条（`sigwait` 线程）、第 17/18 条（`NET_LOG_PER_PACKET` 编译期开关）、
> 第 19 条（`stress_client.py` / `_edge_test.py`）描述的是当时的实现，这些符号已从代码中移除，
> 保留原文作为历史记录，不要按它们去找现行入口。现行测试入口见 README 的 `make test` /
> `make test-overload` / `make test-asan`。

---

## 索引

| # | 主题 | 一句话 | 状态 |
|---|---|---|---|
| 1 | 生命周期 | 删掉 `tie_.lock()` 后 `Channel::handle_events` 访问已释放的 `this` | 已修 |
| 2 | 生命周期 | `read_cb_` 分支没有 `return`，"关闭后直接返回"的假设是错的 | 已修 |
| 3 | 事件分发 | `read_cb` 里已关闭连接，残留 `EPOLLOUT` 仍触发写回调 | 已修 |
| 4 | 协议 | echo 重封包导致 `seq_id`/`type` 与请求不一致 | 已修 |
| 5 | 协议 | 服务端不校验 `type`，任意类型都被当合法帧回显 | 已修 |
| 6 | 半关闭 | `recv()==0` 直接 close，丢掉 `send_buf_` 里未发出的回显 | 已修 |
| 7 | 半关闭 | ET 模式下读到 EOF 不禁读会反复触发 `EPOLLIN` | 已修 |
| 8 | 阻塞 | `send()` 返回 0 时 `flush_send_buf` 死循环 | 已修 |
| 9 | 停机 | `run()` 非信号返回时 `sigwait` 线程永久阻塞 | 已修 |
| 10 | 并发 | `epoll_wait` 阻塞中无法被其它线程叫停，必须 eventfd 唤醒 | 已修 |
| 11 | accept | ET 模式下 `EMFILE` 后连接饥饿 | 已修 |
| 12 | 构建 | `server.cpp` 与 `main.cpp` 各有一个 `main` | 已修 |
| 13 | 构建 | 编译命令不含 `main.cpp` 时链接通过，加进就冲突 | 已修 |
| 14 | 构建 | `std::sort` 未 `#include <algorithm>` | 已修 |
| 15 | 工程 | CRLF/LF 混用导致文本匹配与 diff 失效 | 已修 |
| 16 | 工程 | `-fanalyzer` 报的 leak 是 `operator[]` 误报 | 已核实 |
| 17 | 性能 | 每包 `cout` 拖慢单线程事件循环 | 已修 |
| 18 | 配置 | 魔法数字散落各处，扩容要改源码 | 已修 |
| 19 | 测试 | Python 客户端只解包不校验，掩盖了 seq bug | 已修 |
| 20 | 测试 | 对照实验没造出目标条件，两边都"通过" | 已规避 |
| 21 | 环境 | WSL 中后台进程随父 shell 退出 | 已规避 |
| 22 | 工程 | 参考实现的搬移逻辑依赖隐含前提 | 已修 |
| 23 | 安全 | 发送缓冲无上限，慢客户端可吃光内存 | 已修 |
| 24 | 配置 | `--max-conn` 与 `RLIMIT_NOFILE` 脱节，连接被静默丢弃 | 已修 |
| 25 | 公平性 | ET 下用 `epoll_ctl(MOD)` 重新武装会静默丢数据 | 已修 |

---

## 1. 删掉 `tie_.lock()` 后 `Channel::handle_events` 访问已释放的 `this`

**现象**：ASan 报 `heap-use-after-free`，崩溃点在 `Channel::handle_events()` 读 `revents_`。

```
==2084==ERROR: AddressSanitizer: heap-use-after-free
READ of size 4 at 0x... thread T0
    #0 Channel::handle_events() channel.cpp:41
    #1 EventLoop::loop() eventloop.cpp:24
freed by thread T0 here:
    #1 std::default_delete<Channel>::operator()
    #3 Connection::~Connection() connection.cpp:23
    #13 Connection::handle_read() connection.cpp:114
```

**发现方式**：为验证"UAF 风险是不是真的"，把 `tie_.lock()` 单独删掉做对照编译（其它保护全保留），用"合法帧塞满 `send_buf_` + 紧跟一个非法帧"触发读回调内置 `handle_close()`。

**根因**：`handle_read()` 第一行 `auto guard = shared_from_this()` 只在**自己这一帧**持有 `Connection`。它 `return` 后引用计数归零 → `Connection` 析构 → `unique_ptr<Channel>` 析构 → `Channel::handle_events()` 里的 `this` 悬空，但函数体还在继续跑。

**修法**：`Channel` 持有 `weak_ptr<void> tie_`（`channel.hpp`），`handle_events()` 开头 `auto guard = tie_.lock();`（`channel.cpp:32`），把 owner 钉住整个函数周期。

**证据**：删 guard → ASan 必崩；加回 guard → 全量压测 0 报告。

---

## 2. `read_cb_` 分支没有 `return`，"关闭后直接返回"的假设是错的

**现象**：人工审查时认为"`EPOLLERR` 分支都 `close_cb_(); return;` 了，关闭后不会继续访问内存"。

**发现方式**：逐行核对 `handle_events` 的四个分支，发现只有 `error_cb_`/`close_cb_` 路径 `return`，`read_cb_()` 之后**直接落到** `EPOLLOUT` 判断。

**根因**：

```cpp
if(revents_ & (EPOLLIN | ...)) {
    if(read_cb_) {
        read_cb_();        // ← 没有 return，回调里可能已经 handle_close()
    } else if(...) { ... return; }
}
if(revents_ & EPOLLOUT) { ... }   // ← 继续执行，此时 this 可能已死
```

`Connection::handle_read()` 里的 `return` 只回到 `handle_events()`，不是跳过它。

**修法**：见 #1（`tie_` 保证对象活着）+ #3（`events_` 守卫阻止逻辑上已关闭的连接再写）。

**证据**：`tie_` 对照实验崩溃栈落在 `handle_events` 的 `EPOLLOUT` 判断行。

---

## 3. `read_cb` 里已关闭连接，残留 `EPOLLOUT` 仍触发写回调

**现象**：同一批 `EPOLLIN|EPOLLOUT` 到达时，读回调可能因非法帧/EOF 关闭连接，随后仍执行 `write_cb_()` 向已关闭 fd 发数据。

**发现方式**：读 `channel.cpp` 分支顺序，构造"非法帧 + 同时可写"场景。

**根因**：判断只看 `revents_ & EPOLLOUT`。`revents_` 是**本轮内核交付的位图**，不会因为 `disable_all()` 清零 `events_` 而改变。

**修法**：`channel.cpp:49` 加"订阅表"校验：

```cpp
if((events_ & EPOLLOUT) && write_cb_) write_cb_();
```

**证据**：修复后全量压测与 edge 用例 0 异常。

---

## 4. echo 重封包导致 `seq_id`/`type` 与请求不一致

**现象**：

```
SEQ test: sent seq=4242, got seq=1, type=1, body=b'hello-seq'
TYPE test: sent type=99, got type=1, seq=1, body=b'type-test'
```

**发现方式**：手写探针按字段比对（不是只看"收没收到"）。

**根因**：`FrameCodec::pack()` 用 codec 自己的 `seq_`（每连接从 1 递增）重新封包、`type` 固定 `TYPE_ECHO`，完全没使用请求头。而 C 版参考实现 `projects/epoll-framing/server.c` 是 `memcpy` 整帧原样回显。

**修法**：新增 `Connection::echo_message(const ParsedMessage&)`，用解析出的头字段经 `FrameCodec::serialize_header()` 重新序列化（保持原 `seq/type/length`），再拼 payload。同时删掉已无调用方的 `send_message()` 与 `pack()`，避免以后有人误用重新引入同一 bug。

**证据**：

```
SEQ:  sent=4242 got=4242
TYPE: sent=99  got=99
```
Python 压测 1000/1000、pipeline 2000/2000 全绿（带逐帧校验）。

---

## 5. 服务端不校验 `type`，任意类型都被当合法帧回显

**现象**：客户端发 `type=99`，服务端照样回显 `type=99`。

**发现方式**：写 bad-type 用例时读 `parse_header` 的校验条件。

**根因**：`framecodec.hpp` 只校验 `protocol` 与 `length`，`type` 完全没管。协议只有一个合法类型 `TYPE_ECHO`，不校验等于接受语义不明的帧。

**修法**：`framecodec.hpp:62`

```cpp
if(hdr.protocol != PROTO_VERSION || hdr.type != TYPE_ECHO ||
   hdr.length == 0 || hdr.length >= MAX_BODY_LEN) {
    bad_frame_ = true;
    return nullopt;
}
```

**证据**：新增 `case_bad_type`（Python）与 `非法 type 断开`（C++）两处用例均 PASS —— 服务端读到非法 type 即断开。

---

## 6. `recv()==0` 直接 close，丢掉 `send_buf_` 里未发出的回显

**现象**：客户端只发不读、让服务端回显积压，再发 FIN：大批回显直接消失。

**发现方式**：对照实验。先按"发完就 shutdown"测，两边都全收（**没能造出积压，实验无效**，见 #20）；改成"先不读 1 秒制造积压、再 shutdown"，差异立刻出现。

**根因**：`handle_read()` 的 `n == 0` 分支直接 `handle_close()`，而 `send_buf_` 里可能还有没被 `send` 出去的数据；`Connection` 一旦析构，缓冲连同 fd 一起消失，对端只看到 EOF。

**修法**：`connection.cpp:91` 起

```cpp
} else if(n == 0) {
    channel_->disable_reading();     // 先禁读，见 #7
    flush_send_buf();
    if(closed_) break;               // flush 中因 EPIPE 已收尾
    if(!send_buf_.empty()) {
        close_after_flush_ = true;   // 交给 EPOLLOUT 排空后再关
        return;
    }
    handle_close();
    break;
}
```

并在 `flush_send_buf()` 排空分支里检查 `close_after_flush_` 再收尾（`connection.cpp:69`）。

**证据**（3000 帧 × 1000B，客户端只发不读 1s 后 FIN）：

```
旧逻辑 close-immediately: 2661/3000 帧  完整=False
新逻辑 close_after_flush: 3000/3000 帧  完整=True
```

---

## 7. ET 模式下读到 EOF 不禁读会反复触发 `EPOLLIN`

**现象**：半关闭后若只标记"待关闭"而不摘掉读事件，ET 边沿语义下 fd 已经永远就绪，`epoll_wait` 会不停地把它吐出来 → 空转占满 CPU。

**发现方式**：设计 #6 的延迟关闭时意识到：关闭被推迟到 `EPOLLOUT`，这段窗口里读事件仍然注册着。

**根因**：`Channel` 原本只有 `disable_writing()`/`disable_all()`，没有单独的 `disable_reading()`。

**修法**：`channel.hpp`/`channel.cpp` 新增 `disable_reading()`，在 `n == 0` 分支第一时间调用。

**证据**：半关闭积压场景 3000/3000 帧收全，进程 CPU 无异常；随后正常退出。

---

## 8. `send()` 返回 0 时 `flush_send_buf` 死循环

**现象**：理论上 `send` 对流式 socket 返回 0 极罕见，但一旦发生，`while(!send_buf_.empty())` 里 `n > 0` 不成立、`n < 0` 也不成立，循环既不消费也不退出 → 卡死整个事件循环（单线程下 = 全站不可用）。

**发现方式**：审查 `flush_send_buf` 的 `if/else if` 分支覆盖。

**根因**：只处理了 `n > 0` 与 `n < 0`，漏了 `n == 0`。

**修法**：`connection.cpp` 加显式分支

```cpp
} else if(n == 0) {
    break;
} else { ... }
```

**证据**：**未复现**（真实环境难以让 `send` 返回 0），属防御性修复。编译零警告，全量回归通过。

---

## 9. `run()` 非信号返回时 `sigwait` 线程永久阻塞

**现象**：若 `server.run()` 因 `epoll_wait` 失败等原因返回（不是因为收到信号），`signal_thread.join()` 永等不到 `sigwait` 返回 → 进程卡在退出路径。

**发现方式**：读 `main.cpp` 的停机顺序，追问"如果没有信号，`sigwait` 怎么出来"。

**根因**：`sigwait` 只会被信号唤出，而停机信号只在收到 SIGINT/SIGTERM 时才发。

**修法**：`main.cpp`

```cpp
server.run();
if(signal_thread.joinable()) {
    pthread_kill(signal_thread.native_handle(), SIGTERM);  // 定向唤出
    signal_thread.join();
}
```

**证据**：SIGTERM 路径 `[Main] 收到信号 15，优雅停机... / [Main] 已退出。`；`--help` 路径正常返回不卡死。

---

## 10. `epoll_wait` 阻塞中无法被其它线程叫停，必须 eventfd 唤醒

**现象**：在中断处理里调 `stop()` 把停止标志置为 true，但阻塞在 `epoll_wait(..., -1)` 上的线程不会因此返回，进程退不掉。

**发现方式**：实现 `quit()` 时发现只置 `atomic` 标志无法打断阻塞的系统调用。

**根因**：`epoll_wait` 的阻塞点在内核，用户态标志对它不可见。

**修法**：`EventLoop` 建一个 `eventfd(0, EFD_NONBLOCK|EFD_CLOEXEC)` 并注册进 epoll；`quit()` 置标志后 `write(eventfd, 1)` 唤醒。唤醒后先 `read` 把计数读掉，否则 eventfd 一直是可读的，ET 模式下会反复触发。

**证据**：服务端收到 SIGTERM 后 `epoll_wait` 立即返回、循环退出；`ASan` 无泄漏。

---

## 11. ET 模式下 `EMFILE` 后连接饥饿

**现象**：fd 耗尽时 `accept` 返回 `EMFILE`。由于 listen fd 是 `EPOLLET`，未 accept 的连接不会再触发 `EPOLLIN` —— 这些客户端永久挂起，且新连接也进不来。

**发现方式**：审查 `handle_new_connection` 的错误分支，`perror` 后直接 `return`。

**根因**：没有为"fd 耗尽"预留恢复手段。

**修法**：启动时预留一个 `idle_fd_ = open("/dev/null")`；遇 `EMFILE/ENFILE` 先 `close(idle_fd_)` 腾出描述符 → 重试 `accept` → 再重新打开预留 fd。

**证据**：代码路径存在，**未在真实 fd 耗尽环境下复现**（需要 `ulimit -n` 压到很低再灌连接）。标为防御性修复。

---

## 12. `server.cpp` 与 `main.cpp` 各有一个 `main`

**现象**：`main.cpp` 原本 `#include "server.cpp"`，而 `server.cpp` 自带 `int main(...)`。

**发现方式**：审查编译单元构成时发现同一份源码被包含两次。

**根因**：类定义与 `main` 混在同一个 `.cpp`，靠 `#include .cpp` 复用，是典型的"能编译但结构错"。

**修法**：拆成 `server.hpp`（类声明）+ `server.cpp`（实现，无 `main`）+ `main.cpp`（唯一入口）。

**证据**：`g++ ... channel.cpp connection.cpp eventloop.cpp server.cpp main.cpp -o main` 通过。

---

## 13. 编译命令不含 `main.cpp` 时链接通过，加进就冲突

**现象**：用户原命令

```sh
g++ -g -Wall -Wextra -std=c++17 -fsanitize=address \
    channel.cpp connection.cpp eventloop.cpp server.cpp -o main
```

一直能编过（因为 `main` 在 `server.cpp` 里）；拆出 `main.cpp` 后不改命令会 `undefined reference to main`。

**发现方式**：拆分后第一次编译失败。

**根因**：入口位置变了，编译单元列表没跟着变。

**修法**：文档与脚本统一为含 `main.cpp` 的命令。

**证据**：新命令 `exit=0`，零警告。

---

## 14. `std::sort` 未 `#include <algorithm>`

**现象**：

```
error: 'sort' is not a member of 'std'; did you mean 'qsort'?
```

**发现方式**：编译 `test_client.cpp`（写 RTT 分位数统计时）。

**根因**：只 include 了 `<vector>`/`<chrono>` 等，漏了 `<algorithm>`。

**修法**：补 `#include <algorithm>`。

**证据**：`client build=0`，零警告。

---

## 15. CRLF/LF 混用导致文本匹配与 diff 失效

**现象**：同一目录下两套行尾并存：

```
connection.cpp  CRLF count=135  bare LF=0
channel.cpp     CRLF count=0    bare LF=47
```

后果有三类，都不报错，只是"静默不生效"：

- 按行匹配的替换（sed / 脚本里的字符串替换）报 `pattern not found`，而代码肉眼可见地存在
- `git diff` 把整文件标成变更，掩盖真正改动的几行
- CRLF 的 shell 脚本在 Linux 下报 `bad interpreter: /bin/sh^M`

**发现方式**：替换脚本报 `pattern not found`，但打开文件能看到目标代码；逐文件统计行尾才发现两套并存。

**根因**：文件由不同平台/编辑器创建，Windows 侧写 CRLF、Linux 侧写 LF，仓库没有统一约束。

**修法**：

1. 用 `.gitattributes` 锁定行尾：

```
epoll-server/**  text eol=lf
*.sh            text eol=lf
*.o             binary
```

2. 脚本处理文本前先把行尾归一化，不要假定是 LF
3. 改完核对行尾没被破坏

**证据**：加入 `.gitattributes` 后 `git check-attr eol` 对全部源码文件返回 `lf`；此后 diff 不再出现整文件变更。

---

## 16. `-fanalyzer` 报的 leak 是 `operator[]` 误报

**现象**：

```
warning: leak of '__alloc.std::__new_allocator<...>::allocate(__n, 0)'
         [CWE-401] [-Wanalyzer-malloc-leak]
路径经过 server.cpp:83 → server.cpp:91-92（unordered_map::operator[]）
```

**发现方式**：GCC 静态分析报警后，用 ASan `detect_leaks=1` 跑完整压测 + 优雅退出，读泄漏报告。

**根因**：`-fanalyzer` 对 `std::unordered_map::operator[]`（可能插入新节点）的路径建模不完整，把"可能插入"当作"必然泄漏"。

**结论**：ASan 实测 0 泄漏（`LeakSanitizer` 无输出），判定为编译器误报。**不要据此改代码。**

**证据**：全量压测后 `grep -c LeakSanitizer` = 0；进程 `FD=16` 稳定。

---

## 17. 每包 `cout` 拖慢单线程事件循环

**现象**：压测吞吐只有 ~1900 req/s，且 stdout 被刷屏。

**发现方式**：审查 `msg_cb_` 回调，发现每个包都 `cout <<`。单线程 Reactor 里，同步 stdout 写在事件循环线程上。

**根因**：`std::cout` 默认与 C stdio 同步、带锁、可能阻塞，在热路径上是灾难。

**修法**：加编译期开关 `NET_LOG_PER_PACKET`（`config.hpp`，默认 0），逐包日志默认关闭。

**证据**（同一台机器、同一份客户端）：

```
开日志: seq ~1900 req/s
关日志: seq 10802 req/s，pipeline 156151 req/s
```

---

## 18. 魔法数字散落各处，扩容要改源码

**现象**：`backlog`、`events[64]`、`buf[4096]`、`Buffer(1024)`、`MAX_BODY_LEN 1024` 分散在多个文件里，想调大帧上限或线程数必须改源码。

**发现方式**：调整帧上限时逐个文件找硬编码，发现同一个数字在多处重复定义。

**修法**：新增 `config.hpp` 集中收口，**编译期用 `-D` 覆盖，运行期用命令行参数**：

| 参数 | 宏 | 默认 | 运行期 |
|---|---|---|---|
| 单帧 body 上限 | `NET_MAX_BODY_LEN` | 1024 | — |
| listen backlog | `NET_BACKLOG` | 128 | 第 3 个参数 |
| epoll 事件数组 | `NET_EVENTS_MAX` | 64 | — |
| recv 缓冲 | `NET_READ_BUF_SIZE` | 4096 | — |
| Buffer 初始容量 | `NET_BUFFER_INIT_SIZE` | 1024 | — |
| 逐包日志 | `NET_LOG_PER_PACKET` | 0 | — |

加了 `static_assert` 校验范围（如 `MAX_BODY_LEN` 必须落在 `1..65535`，因为帧头 `length` 是 `uint16_t`）。

**证据**：

```
-DNET_WORKER_COUNT=7 -DNET_BACKLOG=333 -DNET_MAX_BODY_LEN=4096 ...
--help 输出: workers=7 backlog=333 max_body=4096 ...
2048B payload: seq=123 len=2048 match=True   # 默认上限会拒绝，覆盖后通过
```

---

## 19. Python 客户端只解包不校验，掩盖了 seq bug

**现象**：`test_client.py` 打印 `Seq=... 内容=...`，压测 10000 包全"成功"，但服务端 echo 的 `seq_id` 从头到尾都是错的（见 #4）。

**发现方式**：用 C++ 探针按字段比对后，回看 Python 脚本 —— 它 `struct.unpack` 出 `seq_id` 后**只打印，从不比较**。

**根因**：把"收到一个长度正确的帧"等同于"协议正确"。

**修法**：三套脚本全部逐帧校验 `proto/type/seq/payload`：

- `test_client.py`：`recv_frame()` 返回全字段，主循环逐项比对
- `stress_client.py`：`recv_one(sock, exp_seq, exp_payload)` 三模式都传期望值
- `_edge_test.py`：返回 `BAD-PROTO/BAD-TYPE/BAD-SEQ/BAD-BODY` 区分失败原因

**证据**：带校验后 seq 1000/1000、pipeline 2000/2000、concurrent 400/400 全绿 —— 且这些脚本现在**能**发现 #4 那类 bug。

---

## 20. 对照实验没造出目标条件，两边都"通过"

**现象**：为证明"半关闭丢数据"#6，第一次做的对照实验：

| 版本 | 结果 |
|---|---|
| 旧逻辑（立即 close） | 300/300 帧，完整=True |
| 新逻辑（延迟 close） | 300/300 帧，完整=True |

两边都通过，看起来"这个 bug 不存在"。

**发现方式**：反向追问"如果旧逻辑真的丢数据，为什么这里没丢？" → 检查实验步骤：客户端 `sendall` 后**立刻** `shutdown`，此时服务端还没读，`send_buf_` 是空的，自然没数据可丢。

**根因**：没有制造出 `send_buf_` 积压这个**前提条件**。缺了前提，对照组是无效的。

**修法**：改成"客户端只发不读，`sleep(1.0)` 等服务端回显写不出去而积压，再 `shutdown(SHUT_WR)`"，并把数据量提到 3000 帧。

**证据**（改后）：

```
旧逻辑: 2661/3000 帧  完整=False    ← 丢 339 帧
新逻辑: 3000/3000 帧  完整=True
```

**教训**：对照实验里"对照组没复现问题"有两种解释 —— 代码没问题，或者实验没造出条件。**必须先证明对照组能红，再去信实验组的绿。**

---

## 21. WSL 中后台进程随父 shell 退出

**现象**：`./main 2222 &` 之后立刻测连接：

```
ConnectionRefusedError: [Errno 111] Connection refused
```

**发现方式**：`pgrep` 查不到进程，服务的 `.err` 日志为空。

**根因**：父 shell 退出时会给作业控制下的子进程发 `SIGHUP`。在 WSL 里用非交互式方式执行命令（`sh -c '...'`）时，每条命令是独立会话，命令一结束就收尾，后台子进程跟着被挂断。

**修法**：`setsid` 脱离会话 + `nohup` 忽略挂断，并显式重定向三个标准流：

```sh
setsid nohup ./main 2222 >server.log 2>server.err < /dev/null &
```

**证据**：之后所有测试均能稳定连上；`pgrep -f "./main 2222"` 可查到 pid。

---

## 22. 参考实现的搬移逻辑依赖隐含前提

**现象**：照抄来的 `make_space` 里，搬移后是这么写游标的：

```cpp
read_index_ = 0;
write_index_ = read_index_ + readable;   // 此时 read_index_ 已是 0
```

当前这个顺序碰巧是对的，但表达的是"`read_index_` 此刻一定是 0"这个隐含前提。

**发现方式**：实现时逐行推演搬移前后的游标值，而不是直接把参考代码抄过来。

**根因**：用"已经清零的变量"去表达"搬移后的写入位置"，语义上是错的。任何后续改动（比如为了保留偏移把清零挪到后面、或改成 `memmove` 到非零偏移）都会静默错位，表现为写入覆盖或数据丢失，而且编译器不会报错。

**修法**：先保存可读长度，再显式赋值，不依赖任何中间状态：

```cpp
size_t readable = readable_bytes();
copy(begin() + read_index_, begin() + write_index_, begin());
read_index_ = 0;
write_index_ = readable;
```

**证据**：全量压测（含 2000 帧 pipeline、变长 payload）无数据错位；`pipeline 2000/2000` 逐帧校验通过。单元测试 `buffer: 尾部不足时搬移，数据顺序不能乱` 覆盖该路径。

---

---

## 23. 发送缓冲无上限，慢客户端可吃光内存

**现象**：服务端能稳定跑压测，但只要有一个客户端"只发不收"，`send_buf_` 就会一直增长。
压测客户端都是收得快的，所以这个问题在功能测试里完全看不出来。

**发现方式**：审查 `echo_message` 时注意到 `send_buf_.append()` 之后没有任何大小判断，
再看 `Buffer::make_space`，尾部不够时直接 `buffer_.resize(write_index_ + len)`，
也没有上限。也就是说一个连接能吃掉多少内存只取决于客户端发多少。

**根因**：`recv_buf_` 被 `MAX_BODY_LEN` 隐式限制了（合法帧最多攒到上限就凑齐），
但 `send_buf_` 的增速取决于对端读取速度，协议层管不到。经典的 slow-read 攻击面。

**修法**：`Connection::send_frame` 在 append 前检查高水位：

```cpp
if(NET_SEND_HIGH_WATER > 0 &&
   send_buf_.readable_bytes() + packet.size() > static_cast<size_t>(NET_SEND_HIGH_WATER)) {
    cerr << "[Connection] 发送缓冲超过高水位，断开慢客户端 FD=" << fd_.get() << endl;
    handle_close();
    return;
}
```

配套加了连接数上限与空闲连接超时，见 README 的"过载保护"一节。

**证据**：`make NET_SEND_HIGH_WATER=8192` 编译，客户端用 `SO_RCVBUF=2048` 只发不收，
服务端在第 4403 帧时判定超限并断开，日志出现"超过高水位"。
把阈值设成 0 时同样代码不再触发，说明是这条判断起的作用。


## 24. `--max-conn` 与 `RLIMIT_NOFILE` 脱节，连接被静默丢弃

**现象**：`ulimit -n 64` 下用 `--max-conn 1000` 启动，100 条连接全部 connect 成功，
但 45 条立刻收到 EOF/RST，55 条连上后永远没有任何事件；服务端日志除启动行外一个字都没有。
比"拒绝连接"更难查：客户端认为连上了，只是服务端永远不回。

**根因**：`--max-conn` 只是连接表上限，真正的天花板是进程 fd 上限。accept 在 EMFILE 时
会走"摘空 accept 队列、丢弃新连接"的兜底路径，但这条路原来完全不打日志；同时配置里
仍然写着 `max_conn=1000`，配置值与实际能力完全脱节。

**修法**：
1) 启动时 `getrlimit(RLIMIT_NOFILE)`，`max_conn > rlim_cur - kFdReserve` 时收敛到 fd 能
   支撑的值并告警；`--max-conn 0`（不限制）也打印真实天花板。预留 16 个描述符给
   epoll/eventfd/监听/定时器/预留 fd。
2) 丢弃新连接统一走 `note_accept_dropped()`，按秒聚合。刷连接时每条一行同步 stderr 会
   变成事件循环里的 I/O 放大。

**证据**：同样 `ulimit -n 64` + `--max-conn 1000`，现在启动即打印
"`--max-conn 1000 超过 fd 上限，按 RLIMIT_NOFILE=64 收敛为 48`"；100 条连接变成 48 条存活、
52 条立刻 EOF，并出现"连接数已达上限，约 1s 内丢弃 N 条新连接"。
`--max-conn 0` 下耗尽 fd 时打印"fd 耗尽（EMFILE/ENFILE），已摘空 accept 队列"。


## 25. ET 下用 `epoll_ctl(MOD)` "重新武装" 会静默丢数据

**现象**：给单连接加"每次读事件最多处理 256 帧"的预算后，`pipeline 200000` 只成功 3837 帧，
客户端 `send` 阻塞 5 秒后超时，服务端既不报错也不关闭连接。

**发现方式**：加 `--read-budget` 后跑 `pipeline 200000 --high-water 0`，成功数远小于计划；
把预算改成 1 跑 20000 帧同样复现。关掉预算（`--read-budget 0`）立即 100%。

**根因**：两层叠加。

1. 预算用尽时停止读取，指望 `epoll_ctl(EPOLL_CTL_MOD)` 重新投递边沿。但该 fd 的数据已经在本批
   `events[]` 里被消费过，MOD 在"fd 仍就绪、事件已在本批"时并不保证再投递；
2. 续读如果只调 `handle_read()`，函数会先 `recv()`；此时内核缓冲可能已空，`recv` 返回 EAGAIN
   直接 break，而 `recv_buf_` 里尚未解析的帧永远不会再被处理。

**修法**：

- `EventLoop` 增加 `queue_after_batch()`：预算用尽时把续读排到本批事件派发完之后，
  其它 fd 先得到服务，不用 MOD 重新武装；
- 把"解析 `recv_buf_`"（`process_frames`）与"从内核读"（`handle_read`）拆开：
  续读先解析完缓冲区，再决定是否继续 `recv`；有待跑任务时 `epoll_wait` 用 0 超时，
  保证 I/O 不被任务队列饿住。

**证据**：

```
修前（--read-budget 64）：pipeline 200000  成功 3837
修后（--read-budget 1）： pipeline 20000   成功 20000
修后（--read-budget 64）：pipeline 200000  成功 200000，652k req/s
```

---

## 附：尚未修复的已知隐患

| 隐患 | 位置 | 触发条件 | 影响 |
|---|---|---|---|
| `Buffer::retrieve(len)` 超长时静默全清 | `buffer.hpp` | 调用方算错长度 | 静默丢数据（当前调用方长度均来自解析结果，安全） |
| `epoll_wait` 批量事件的 `data.ptr` 是裸指针 | `eventloop.cpp` `loop()` | 同批事件中前者销毁了后者对应的 Channel | 当前架构下连接之间不互相销毁，且 `handle_events` 全程有 `tie_` 钉住，走不到；若将来加"连接间联动"则必须先修 |
| `recv_buf_` 理论上无上限 | `connection.cpp` | — | 实测被 `MAX_BODY_LEN` 隐式限制（合法头最多攒上限字节即凑齐），**未发现问题** |
| 停机不执行 `pending_tasks_` | `server.cpp` `run()` | SIGTERM 时恰有 `--read-budget` 续读任务排队 | 客户端已发、未解析的帧不会回显；只保证已生成的回显排空 |
| `EPOLLERR`/`EPOLLHUP` 兜底强关 | `channel.cpp` `handle_events()` | 同批 `revents` 含 ERR/HUP 且读回调因帧预算提前返回 | 丢弃 `recv_buf_` 未解析帧；对端已 RST/FIN 时回显本就发不出去，实际难触发 |

已修复（原先列在此表，本轮处理）：`EMFILE` 时预留 fd 重建失败现在会告警；停机与 accept 的竞态由 `run_in_loop` 返回 bool 解决；`epoll_ctl` 注册失败由 `Channel::registered()` 检测并关闭连接。
