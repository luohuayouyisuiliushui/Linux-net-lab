# 进程管理和 fd 生命周期
## 一、fork 和 进程树
- fork一次调用返回两个fd，在子进程中这个fd=0，而在父进程中则是一个大于零的数（就是负进程的pid）。（另外，失败的话会返回一个负数）
     - 这一点通常在代码中是这样运用的
     ~~~c
        pid_t pid = fork()；
        if(pid == 0) {
            # 子进程——执行子进程的指令
            ...
        } else if(pid < 0) {
            perror("fork");
            # fork失败，创建子进程失败了
        } else {    # pid > 0
            # 父进程——执行父进程的代码
            ...
        }
     ~~~~
     - 在实际代码中的体现——server.c 第 67 行 `pid_t pid = fork();`
- 子进程是父进程的副本（代码段共享COW， 数据/栈/堆 拷贝）

## 二、僵尸进程
### 成因：子进程先exit但是父进程并没有wait为子进程回收资源会导致子进程的部分PCB（进程表条目等）没被回收，导致它用ps命令能看到（进程表上有他），但是不能用kill命令回收（进程已经结束了）

### 避免：父进程在结束前要调用wait，waitpid等方法来回收子进程
    - waitpid(-1, NULL, WNOHANG);  #非阻塞轮询
    - SIGCHLD 信号处理函数中回收（注册信号处理函数自动处理————server.c 第 21-25 行 sigchld_handler）
    - 父进程先exit——》init进程收养孤儿进程
### 实验验证：
    zombie_process.c → 父进程 sleep(100) 期间 `ps aux | grep Z` 能看到 Z+

## 三、fd（firedescription——文件描述符）
socket返回的是用于监听的socketfd
accept返回的是属于服务端的标识连接的socketfd
fork后子进程继承父进程所有的fd（计数+1）
- **必须 close 的对称操作：**
  - 子进程：close(listen_fd) — 它不需要监听
  - 父进程：close(connfd) — 它不处理具体连接，引用计数减 1
  - 子进程处理完：close(connfd) 然后 exit
  - 父进程退出前：close(listen_fd)
- 不 close 的后果：fd 泄漏（`lsof -p <pid>` 可观察）
- 实验证据：server.c 第 73 行 `close(listen_fd)` + 第 93 行 `close(connfd)`

## 四、strace 观察
- strace -f跟踪观察所有的子进程
- strace -e trace=accept,read,write,close  # 只关心指定的系统调用
- 观察流程：
  1. 启动服务端，拿到 PID
  2. `strace -f -e trace=accept,read,write,close -o log.txt -p <PID>`
  3. 启动客户端 connect 并发送数据
  4. 查看 log.txt：父进程 accept → fork → 子进程 read/write → close
- 关键观察点：
  - accept 返回的 fd 号
  - 子进程 read 到的数据内容
  - close 时 fd 号与 accept 返回的一致（生命周期闭合）
- ss 命令辅助定位：
  - `ss -lntp | grep 8080` → 监听进程 PID
  - `ss -ntp | grep 8080` → 连接进程 PID 和 fd 号

## 五、Ctrl+C 安全退出
- SIGINT 处理：设 shutdown_flag = 1
- 主循环检测 flag 退出，然后 close(listen_fd)
- 最后 while(waitpid) 回收所有残存子进程
- 实验：server.c 第 26-28 行 + 第 96-98 行