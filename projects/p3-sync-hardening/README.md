# P3 同步加固

P2 写"能跑"，P3 写"跑坏了能定位"。

载体是 P2 里同一个有界队列（`queue.c`，剥掉网络和线程池，只留队列本身），
五个实验每个只盯一种故障。

## 文件

| 文件 | 作用 |
|---|---|
| `queue.h` / `queue.c` | 有界队列底座：两把锁外两个条件变量，满/空阻塞，close 排空退出 |
| `exp1_race.c` | 不用 mutex 制造丢更新；`-DFIX` 是加锁的正确版 |
| `exp2_deadlock.c` | 两把锁反序获取，必死锁，用来练 gdb |
| `exp3_signal.c` | 条件变量三种版本：正确 / `if` 不复查（虚假唤醒）/ 关闭只 signal（丢唤醒） |
| `exp4_conservation.c` | 多生产者多消费者守恒，100 轮，逐条查重查漏 |
| `exp5_stop.c` | 停止路径四种情形，行为必须确定 |

## 编译

```bash
make all          # 全部
make clean
```

TSan 和 ASan 不能一起开。这个项目里的 `exp1_tsan` / `exp4_tsan` 是单独的 TSan 构建。

## 五个实验

### 1. 竞态：丢更新

```bash
./exp1_race     # 8 线程 x 100 万，实际远小于 800 万
./exp1_fix      # 加锁后正好 800 万
./exp1_tsan     # TSan 指出 exp1_race.c:25 是数据竞争
```

要点：`counter++` 是读-改-写三步，两步之间别的线程也读了旧值。
TSan 的输出会给出 `Location is global 'counter'` 和两个线程各自的调用栈。

### 2. 死锁：两把锁反序

```bash
./exp2_deadlock       # 卡住不动
```

开另一个终端看谁在等谁：

```bash
gdb -p $(pgrep -n exp2_deadlock)
(gdb) info threads
(gdb) thread apply all bt
```

在 `info threads` 里能看到两个线程都停在 `futex_wait`，`bt` 往上翻能看到
`pthread_mutex_lock` 的参数分别是 `<a>` 和 `<b>` —— 一个持 a 等 b，一个持 b 等 a。
这就是死锁的完整证据链。

**ptrace 权限**：容器/WSL 里 `kernel.yama.ptrace_scope=1` 时 `gdb -p` 会拒绝，
改用 `gdb -batch -ex run -ex "info threads" -ex "thread apply all bt" ./exp2_deadlock`
然后在 gdb 里 Ctrl-C 打断。或者 `sudo sysctl -w kernel.yama.ptrace_scope=0`。

### 3. 条件变量：不保存通知

```bash
./exp3        # 正确版，PASS
./exp3_if     # while 换成 if，spurious wakeups > 0，FAIL
./exp3_one    # 关闭时只 signal，另一个消费者永久睡死，3 秒后被看守线程判 FAIL
```

三条要能说清：

1. 条件变量**不保存通知次数**。signal 时没人等，通知就丢了。
2. 所以醒来之后必须**重新检查条件**，这就是 `while` 而不是 `if` 的原因。
3. 唤醒多个等待者必须用 `broadcast`，`signal` 只叫一个。

### 4. 守恒：一条不多一条不少

```bash
./exp4        # 100 轮 x 20000 条，每轮都查 consumed 总数 + 逐条查重查漏
./exp4_tsan   # TSan 版，应该零报告
```

### 5. 停止路径：四种情形

```bash
./exp5
```

| 情形 | 期望 |
|---|---|
| A. 队列非空时 close | 排空退出，残留 3 条全部取到 |
| B. 队列空时 close | 阻塞中的消费者被唤醒并返回 |
| C. close 之后 push | 立刻返回 -1，不阻塞、不入队 |
| D. 队列满、生产者阻塞时 close | 阻塞中的 push 被唤醒并返回 -1 |

## 做完能说清

1. 不看资料写出"必死锁"的两线程代码；
2. 用 gdb 指出两个线程各自持有哪把锁、在等哪把锁；
3. 解释条件变量为什么不保存通知、判断条件为什么必须重新检查；
4. 说清 `detach` 与 `join` 各自的风险。

## 和 P2 的关系

`queue.c` 跟 `projects/socket_threadpool/threadpool.c` 里的队列是同一个结构。
P3 的所有结论可以直接搬回去看那份实现：

- `worker_thread` 里 `while(count == 0 && !shutdown)` 的 `while` 是第 3 个实验的正确版；
- `threadpool_add` 里 `count == queue_capacity` 返回 -1 而不是阻塞，是第 5 个实验情形的另一种取舍；
- `threadpool_destroy_timeout` 里 `live` 归零才释放，对应"排空再退出"。
