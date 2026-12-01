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
test/       test_client.cpp test_client.py run_tests.sh
logs/       运行日志（内容不入库）
```

```sh
cd epoll-server
make            # 编译服务端与测试客户端
make unit       # 单元测试（Buffer / FrameCodec，2069 条断言，无需服务端）
make test       # 单元测试 + 端到端全量
make asan       # ASan+UBSan 版本
make run ARGS="-p 2222"
```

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

- [PITFALLS.md](PITFALLS.md) —— 踩坑手册，22 条，含未修复隐患清单
- [epoll-server/README.md](epoll-server/README.md) —— 服务器的架构、配置、测试说明
- `projects/fork-echo/README.md`、`projects/p3-sync-hardening/README.md` —— 阶段练习说明
