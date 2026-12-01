# Linux-net-lab

Linux 网络编程的练习与完整项目实现。语言以 C / C++ 为主，运行环境为 WSL 或 Ubuntu。

## 目录结构

```
Linux-net-lab/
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
├── tmp/               多线程 epoll ET 服务器（完整实现）
├── tmp-single/        单线程 epoll ET 服务器（完整实现）
└── PITFALLS.md        开发全程踩过的坑，按"现象 → 发现方式 → 根因 → 修法 → 证据"记录
```

## 两个完整版本

`tmp/` 与 `tmp-single/` 是同一个 echo 服务器的两种事件循环组织方式，协议、缓冲区、编解码、连接状态机完全相同，便于对照：

| 项目 | `tmp/` 多线程 | `tmp-single/` 单线程 |
|---|---|---|
| 事件循环 | 1 个 accept loop + N 个 worker loop | 1 个 loop 同时处理 accept 与读写 |
| 线程数 | 1 + N + 1 | 1 |
| 连接表 | 每个 worker 一张，无锁 | Server 内一张 |
| 跨线程投递 | `run_in_loop` + eventfd | 不需要 |
| 命令行 | `-p` `-w` `-b` | `-p` `-b` |

两者都有独立 README，说明架构、协议、配置项与测试方式：

- [tmp/README.md](tmp/README.md)
- [tmp-single/README.md](tmp-single/README.md)

## 构建与运行

每个子目录自带 Makefile，进入目录执行即可：

```sh
cd tmp && make && make test
cd tmp-single && make && make test
```

`projects/` 与 `bug-lab/` 下的每个小项目同样各自带 Makefile 或 makefile。

## 协议（tmp 与 tmp-single）

8 字节定长头 + body，网络字节序：

```
protocol(1B) | type(1B) | length(2B) | seq_id(4B) | body
```

`length` 是 body 长度。`protocol` 固定 `0x01`，`type` 固定 `0x01`（echo）。回显原样保留请求头字段。

## 文档

- [PITFALLS.md](PITFALLS.md) —— 踩坑手册，22 条，含未修复隐患清单
- `projects/fork-echo/README.md`、`projects/p3-sync-hardening/README.md` —— 阶段练习的说明
- `tmp/README.md`、`tmp-single/README.md` —— 两个完整版本的详细文档
