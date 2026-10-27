# GDB 速查表（调试实战用）

## 启动与运行
| 命令 | 场景 | 示例 |
|------|------|------|
| gdb <program> | 启动调试 | `gdb ./null_deref` |
| gdb -p <pid> | 附加到运行中的进程 | `gdb -p $(pgrep infinite_loop)` |
| run / r | 运行程序 | r |
| run <args> | 带参数运行 | r arg1 arg2 |
| quit / q | 退出 | q |

## 崩溃定位
| 命令 | 场景 | 示例 |
|------|------|------|
| bt / backtrace | 查看调用栈 | bt |
| frame <N> | 切换到第 N 帧 | frame 0 |
| up / down | 上/下一帧 | up |
| list / l | 查看当前行附近源码 | list |
| list <file:line> | 查看指定行 | list null_deref.c:40 |
| info locals | 查看当前帧局部变量 | info locals |

## 变量与内存
| 命令 | 场景 | 示例 |
|------|------|------|
| print <var> / p | 打印变量值 | p cfg → (struct conn_cfg *) 0x0 |
| print /x <var> | 十六进制显示 | p/x i |
| print &<var> | 取变量地址 | p &arr |
| x/<n>wx <addr> | 查看内存（n 个 4 字节十六进制） | x/10wx arr |
| x/<n>s <addr> | 查看字符串 | x/s "hello" |

## 断点与观察点
| 命令 | 场景 | 示例 |
|------|------|------|
| break <line> / b | 在行号设断点 | b null_deref.c:40 |
| break <func> | 在函数入口设断点 | b establish_conn |
| info breakpoints | 列出所有断点 | info breakpoints |
| delete <N> | 删除断点 | delete 1 |
| watch <expr> | 监视变量变化 | watch arr[9] |
| watch *(int*)((char*)arr + 0x24) | 监视堆上偏移地址 | 用于 heap_overflow |

## 单步执行
| 命令 | 场景 | 示例 |
|------|------|------|
| next / n | 逐过程（不进入函数） | n |
| step / s | 逐语句（进入函数） | s |
| continue / c | 继续运行到下一个断点 | c |
| finish | 运行到当前函数返回 | finish |

## 进程与控制
| 命令 | 场景 | 示例 |
|------|------|------|
| info proc | 查看进程信息 | info proc |
| info proc mappings | 查看内存映射 | info proc mappings |
| call <func(args)> | 在调试中调用函数 | call close(3) |
| shell <cmd> | 不退出 gdb 执行 shell 命令 | shell ps aux \| grep Z |

## 实际排查流程（你的套路）
1. **段错误 →** `run` → 崩溃位置 + `bt` → `frame 0` → `print` 可疑变量
2. **栈上越界 →** `watch` 变量 → `continue` 看什么时候变化
3. **堆上越界 →** `print arr` 得地址 → 手动算偏移 → `watch *(int*)((char*)arr + 偏移)` → `continue`
4. **CPU 100% →** `top -p <pid>` → `gdb -p <pid>` → `bt` → `frame` → `info locals` 看循环变量
5. **程序已崩溃 →** `gdb <program> core` 或先 `ulimit -c unlimited` 再运行