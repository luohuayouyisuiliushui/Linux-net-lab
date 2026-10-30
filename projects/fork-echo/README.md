# fork_echo —— P1 多进程 echo

## 目标

一个监听端口，每个连接 fork 一个子进程，裸字节回显（不分帧）。

## 验收

1. 两个客户端同时连，分别由不同子进程服务（`ps` 里能看到多个 `fork_echo`）；
2. 客户端断开后子进程退出，父进程 `waitpid` 回收，`ps` 里不留 `<defunct>`；
3. 父进程手里只有 `listen_fd`，子进程手里只有 `client_fd`；
4. Ctrl-C 能让 accept 循环退出（不是靠默认动作杀进程），退出后没有残留的 `fork_echo`，也没有 `<defunct>`。

## 文件

```
.
├── Makefile       # 你写
├── README.md
├── .gitignore
└── server.c       # 骨架：结构 + 问题，实现自己写
```

## 函数清单（闭卷时只看这个）

| 函数 | 一句话 |
|---|---|
| `sigchld_handler` | 回收已退出的子进程 |
| `sigint_handler` | 置停止标志 |
| `handle_client` | 单条连接的回显循环（子进程里跑） |
| `main` | 建监听、装信号、accept + fork 循环 |

## Makefile 要求（自己写）

- `make` 默认目标直接产出 `fork_echo`；
- `CFLAGS` 至少 `-Wall -Wextra -g`；
- `make clean` 删掉 `.o` 和 `fork_echo`；
- 默认目标上不要挂不存在的东西。

## 测试

```bash
./fork_echo
nc 127.0.0.1 9001            # 终端 2，敲几行看回显
nc 127.0.0.1 9001            # 终端 3，同时再连一个
ps -ef | grep fork_echo      # 1 个父 + N 个子，且没有 <defunct>
ss -tanp | grep 9001         # 每条连接归哪个 pid
kill <某个子进程 pid>        # 父进程应回收它，不堆积
```
