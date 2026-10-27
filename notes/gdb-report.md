# 调试实验报告：四种 Bug 类型与对应工具分工

> 基于 linux-net-labs/bug-lab 四个实验，记录不同 Bug 类型适合用什么工具定位和验证。

---

## 一、空指针崩溃 — gdb 一站式定位

**代码：** `null_deref.c`

**现象：** 程序处理到 id=3 时段错误。

**定位过程：**

```
$ gdb ./null_deref
(gdb) run
=== Network Service Starting ===
Processing id=1
Connection to 10.0.0.1:8080 (timeout=3000)...
Processing id=2
Connection to 10.0.0.2:8081 (timeout=5000)...
Processing id=3

Program received signal SIGSEGV, Segmentation fault.
0x0000555555555209 in establish_conn (id=3) at null_deref.c:40
40	    printf("Connection to %s:%d (timeout=%d)...\n", cfg->ip, cfg->port, cfg->timeout_ms);
```

`cfg->ip` 出现在错误行，说明 cfg 指针有问题。查调用栈和变量：

```
(gdb) bt
#0  0x0000555555555209 in establish_conn (id=3) at null_deref.c:40
#1  0x000055555555529f in start_service () at null_deref.c:47
#2  0x00005555555552e4 in main () at null_deref.c:53

(gdb) print cfg
$1 = (struct conn_cfg *) 0x0
```

**根因：** `find_cfg(3)` 找不到配置，返回 NULL，调用者没检查就直接解引用。

**修复：** `establish_conn` 入口加 `if (cfg == NULL) return -1;`

**验证：** 重新编译运行，三个 id 均正常退出。

**总结：** 段错误是 gdb 最擅长的场景——`run → 自动停在崩溃处 → bt → print` 一条龙。

---

## 二、无限循环导致 CPU 占满 — top + gdb attach 定位

**代码：** `infinite_loop.c`

**现象：** 程序跑起来后 CPU 占用率 100%，但没有崩溃，程序还在运行。

**定位过程：**

真实场景中不知道是哪个进程导致的，先用 top 按 CPU 使用率排序找到 pid：

```
$ top
```

实验环境已知进程名，可以直接：

```
$ top -p $(pgrep infinite_loop)
```

拿到 pid 后，用 gdb attach 到运行中的进程：

> **注意：** Linux 的 `ptrace_scope` 默认值为 1（只允许进程 ptrace 自己的子进程），直接 `gdb -p` 会被拦住。最简单的方法是 sudo 提权。

```
$ sudo gdb -p <pid>
(gdb) bt
#0  0x00005e97a8bdc13c in main () at infinite_loop.c:4

(gdb) frame
#0  0x00005e97a8bdc13c in main () at infinite_loop.c:4
4	        i++;

(gdb) info locals
i = -229981148

(gdb) print i
$1 = -229981148
```

i 是一个极大的负数，说明发生了整数回绕。结合源码看：

```
(gdb) list
1	int main(void) {
2	    int i = 0;
3	    while(1) {
4	        i++;
5	    }
6	    return 0;
7	}
```

`while(1)` 没有退出条件，i 自增到 `INT_MAX` 后回绕到负数，继续死循环。

**根因：** 循环缺少退出条件。

**修复：** 改成正常循环（加终止条件或用 `for` 控制次数）。

**总结：** 不崩溃的问题不能 `gdb run` 直接等——需要先靠 top 发现异常进程，再 gdb attach 进去看卡在哪。

---

## 三、堆越界写入 — ASan 定位，gdb 验证后果

**代码：** `heap_overflow.c`

```c
int *arr;
arr = (int *)malloc(5 * sizeof(int));   // 分配 20 字节
for(int i = 0; i < 10; i++) {
    arr[i] = i;                          // 写 40 字节，后半部分越界
    printf("第%d个值是%d\n", i + 1, arr[i]);
}
```

**现象：** 程序正常跑完，输出了 10 个值，没有崩溃，没有报错。

这和空指针崩溃完全不同——堆越界不会立即触发 SIGSEGV，因为 malloc 返回的块实际占用的内存页可能大于 20 字节（glibc 按对齐粒度分配），越界写入没有触及未映射的页面。这就是未定义行为：看起来能跑，但堆元数据已被破坏。

### 尝试 gdb run

```
$ gdb ./heap_overflow
(gdb) run
第1个值是0
第2个值是1
...
第10个值是9
[Inferior 1 (process XXX) exited normally]
```

完全正常退出。**gdb run 对堆越界无效。**

### 使用 ASan 定位

AddressSanitizer 在编译期插桩，自动检测越界访问：

```
$ gcc -fsanitize=address -g heap_overflow.c -o heap_overflow_asan
$ ./heap_overflow_asan
```

ASan 输出（见实验记录中的完整报告），明确报告：
- 错误类型：heap-buffer-overflow
- 源文件行号：heap_overflow.c 第 9 行（arr[i] = i）

### 使用 gdb watchpoint 验证后果

虽然 gdb 不能从零定位堆越界，但**已知 bug 位置后**，可以用 watchpoint 验证越界写入的范围和值。

思路：arr 分配了 20 字节，但 for 循环写到了 arr[9]（偏移 36 字节）。手动算 arr[5]（第一个越界位置）的地址，设 watchpoint，看它何时被写入。

偏移推导：

```
arr 是 int*，每个 int 占 4 字节
分配了 5 * 4 = 20 字节（arr[0] ~ arr[4] 的合法范围）

arr[5] 的地址 = (char *)arr + 5 * 4 = arr + 0x14（偏移 20，第一个越界位置）
arr[9] 的地址 = (char *)arr + 9 * 4 = arr + 0x24（偏移 36，最后一次写入的位置）
```

设 watchpoint 监视 arr[5]：

```
(gdb) break main
(gdb) run
(gdb) next 2                       # 执行完 arr = malloc(5 * sizeof(int))
(gdb) print arr
$1 = (int *) 0x5555555592a0         # 记下堆地址
(gdb) watch *(int *)((char *)arr + 0x14)
Hardware watchpoint 2: *(int *)((char *)arr + 0x14)
(gdb) continue
Continuing.
Hardware watchpoint 2: *(int *)((char *)arr + 0x14)

Old value = 0
New value = 5
main () at heap_overflow.c:9
9           arr[i] = i;
```

watchpoint 在第 5 次循环时触发，Old value = 0，New value = 5。证明 arr[5] 被越界写入了。

再用 arr[9] 验证最远写入位置：

```
(gdb) watch *(int *)((char *)arr + 0x24)
Hardware watchpoint 3: *(int *)((char *)arr + 0x24)
(gdb) continue
Continuing.
Hardware watchpoint 3: *(int *)((char *)arr + 0x24)

Old value = 0
New value = 9
main () at heap_overflow.c:9
```

程序确实写到了 arr[9]，越界了 20 字节。通过 watchpoint 的 Old/New 值，可以精确知道越界写入的内容（值 9）和位置（偏移 36 字节处的 4 字节）。

**修复：** 统一分配容量和访问范围：
- 改 `malloc(10 * sizeof(int))` 配合 `i < 10` 循环
- 或固定 `i < 5` 只写合法范围

**总结（堆越界的工具分工）：**

| 工具 | 角色 | 为什么 |
|------|------|--------|
| gdb run | ❌ 无效 | 程序不崩溃，无错误信号 |
| ASan | ✅ 定位 | 编译期插桩，自动报告越界位置和类型 |
| gdb watchpoint | ✅ 验证后果 | 已知地址后，可以验证写入了什么值、破坏了哪块内存 |
| valgrind | ✅ 内存泄漏检测 | `valgrind ./heap_overflow` 检查是否遗漏 free（不需要重新编译，但比 ASan 慢） |

---

## 四、Use-After-Free — ASan 定位，原理与堆越界类似

**代码：** `use_after_free.c`

```c
int *p = (int *)malloc(sizeof(int) * 3);
// ... 读入 p[0]~p[2] ...
printf("%d\n", p[1]);   // 合法使用
free(p);
printf("%d\n", p[2]);   // 释放后读取，use-after-free
```

**现象：** 程序输出 4 个值，正常退出，没有报错。

用 ASan 编译运行：

```
$ gcc -g -fsanitize=address use_after_free.c -o use_after_free_asan
$ ./use_after_free_asan
1
2
3
2
=================================================================
==23575==ERROR: AddressSanitizer: heap-use-after-free on address 0x7c02395e0018
READ of size 4 at 0x7c02395e0018 thread T0
    #0 0x5cefe9a93342 in main /home/ubuntu/work/linux-net-labs/bug-lab/use_after_free.c:9
    ...
freed by thread T0 here:
    #0 0x7fe23a72a3ff in free
    #1 0x5cefe9a93303 in main /home/ubuntu/work/linux-net-labs/bug-lab/use_after_free.c:8
    ...
previously allocated by thread T0 here:
    #0 0x7fe23a72b60f in malloc
    #1 0x5cefe9a9325e in main /home/ubuntu/work/linux-net-labs/bug-lab/use_after_free.c:4
```

ASan 同时给出了三部分信息：
1. **错误位置**：第 9 行 `printf("%d\n", p[2])`（读取了已释放的内存）
2. **释放位置**：第 8 行 `free(p)`
3. **分配位置**：第 4 行 `malloc`

在 Shadow bytes 中，freed 区域标记为 `fd`，`[fd]` 标出的就是被读的地址。

**修复：** free 之后置 NULL，后续使用前检查：

```c
free(p);
p = NULL;
// 后续 if (p) 再访问
```

**验证：** ASan 编译运行不再报错。

---

## 五、横向对比总结

| Bug 类型 | 程序表现 | 定位工具 | gdb 是否有用 |
|----------|----------|----------|-------------|
| 空指针解引用 | 立即 SIGSEGV | gdb run → bt → print | ✅ 一站式解决 |
| 无限循环 / CPU 100% | 不崩溃，CPU 占满 | top + gdb attach | ✅ 配合 top 使用 |
| 堆越界写入 | 可能不崩溃，正常退出 | ASan（首选）或 valgrind | ⚠️ 不能定位，但可验证后果 |
| Use-after-free | 可能不崩溃，正常退出 | ASan（首选） | ❌ 不适用 |

**核心经验：**

1. **先看现象，再选工具。** 段错误找 gdb，CPU 占满先 top 再 gdb，看不出来的内存问题上 ASan。
2. **ASan 和 valgrind 是互补的。** ASan 需要重新编译，定位精确；valgrind 不需要重新编译，运行慢但覆盖更多运行时错误。建议开发阶段开 ASan，CI 阶段加上 valgrind。
3. **没有银弹。** 每个工具有自己的适用边界——知道什么场景用什么工具，比熟练背诵某个工具的所有命令更重要。
