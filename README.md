# Linux-net-lab

Linux 网络编程的练习与项目实现。语言以 C / C++ 为主，运行环境为 WSL 或 Ubuntu。

## 目录结构

```
Linux-net-lab/
├── epoll-server/      epoll ET echo 服务器（C++17，含单元测试与端到端测试）
├── projects/          分阶段练习，从阻塞 echo 逐步演进到 epoll + 线程池
│   ├── echo/              process-server（多进程）/ pthread-server（多线程）
│   ├── fork-echo/         P1 多进程 echo
│   ├── p3-sync-hardening/ P3 同步加固：竞态复现、死锁、TSan 验证
│   ├── p4-multiplex/      select / poll 多路复用对比
│   ├── epoll-framing/     epoll + 长度前缀分帧
│   └── socket_threadpool/ 线程池 + 定长协议头
├── bug-lab/           典型缺陷复现，每个都配 ASan 版本
│   ├── null_deref/        空指针访问
│   ├── heap_overflow/     堆越界写
│   ├── use_after_free/    释放后使用
│   ├── infinite_loop/     死循环
│   └── zombie_process/    僵尸进程
└── PITFALLS.md        开发全程踩过的坑，按"现象 → 发现方式 → 根因 → 修法 → 证据"记录
```

## epoll-server

单线程 Reactor：一个 `epoll` 实例同时管理 listen fd 与全部连接 fd，ET 模式，
所有 fd 非阻塞，读写循环到 `EAGAIN`。8 字节定长帧，逐帧校验回显。

```
include/    config.hpp uniquefd.hpp buffer.hpp framecodec.hpp
            channel.hpp eventloop.hpp connection.hpp server.hpp
src/        channel.cpp connection.cpp eventloop.cpp server.cpp main.cpp
test/       test_client.cpp test_client.py run_tests.sh run_overload.sh
            overload_probe.py check_coverage.sh
perf/       性能脚本、5 轮基线读数、uftrace/gprof 报告与跨机结果
logs/       运行日志（内容不入库）
```

```sh
cd epoll-server
make            # 编译服务端与测试客户端
make unit       # 单元测试（Buffer / FrameCodec / UniqueFd，2087 条断言，无需服务端）
make unit-matrix # 66/1024/65535 三档编译期上限
make test       # 单元测试 + 端到端全量
make test-overload # 过载/背压/停机 12 个场景
make test-asan  # ASan+UBSan+LSan 下跑单测与端到端
make coverage   # 行覆盖率（-O0 --coverage，门槛 70%）
make check      # test + test-overload + test-asan
make run ARGS="-p 2222"
```

`make unit` 只测 Buffer / FrameCodec / UniqueFd；`make test` 用 C++ 与 Python 两套客户端
跑 seq / pipeline / concurrent / edge 四种模式，逐帧校验 protocol/type/seq_id/payload。
`make test-overload` 覆盖 idle 回收、max-conn、high-water、4MB 积压续传、SIGTERM 排空、
fd 泄漏、EMFILE、200 条 acceptburst、read-budget 回归、stats 行、global-send-budget。
CI（`.github/workflows/epoll-server.yml`）在每次 push 跑构建、unit、三档矩阵、e2e、
overload、ASan 与覆盖率门槛。

详细说明见 [epoll-server/README.md](epoll-server/README.md)。

## 协议

8 字节定长头 + body，网络字节序：

```
protocol(1B) | type(1B) | length(2B) | seq_id(4B) | body
```

`length` 是 body 长度。`protocol` 固定 `0x01`，`type` 固定 `0x01`（echo）。
回显原样保留请求头字段。

## 构建

每个子目录自带 Makefile，进入目录执行即可。`projects/` 与 `bug-lab/` 下的
小项目同样各自带 Makefile 或 makefile。

## 文档

- [PITFALLS.md](PITFALLS.md) —— 踩坑手册，25 条，含未修复隐患清单
- [epoll-server/README.md](epoll-server/README.md) —— 服务器的架构、配置、测试说明
- `projects/fork-echo/README.md`、`projects/p3-sync-hardening/README.md` —— 阶段练习说明
