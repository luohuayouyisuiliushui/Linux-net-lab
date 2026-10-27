~~~bash
strace -f -e trace=accept,read,close -o log.txt -p [pid]
~~~
以上是strace观察连接的常见用法
其中各选项的含义如下：

选项 | 用法 | 作用
:---: | :---: | :---: |
-f | 不接对象 | 连子进程/子线程一起跟踪
-e | -e trace=xxx(xxx一般是函数)|只关心特定操作
-o | -o 文件名 | 内容输出重定向到这个文件里
-p | -p pid | 观察指定pid的进程

因此，要实现使用strace -f观察连接的生命周期，我们启动完服务端和客户端之后，要使用
ss -lntp(查看监听的进程)、ss -ntp(查看连接的进程)(一般ss命令后面接一个管道符| grep 服务器端口号来过滤内容，不然内容太多了)

- ss -lntp | grep [port]：定位父进程（监听者） 的 PID。该条目在服务器存活期间恒定存在。
- ss -ntp | grep [port]：定位子进程（处理者） 的 PID 与连接 FD 编号。该条目随每次 accept 动态生成，随 close 动态消亡。

注：ss -ntp 输出中的 fd=N，必须与 strace 日志中该子进程 accept 返回的数字以及后续 close 的数字严格对应，此为连接生命周期追踪的唯一锚点。