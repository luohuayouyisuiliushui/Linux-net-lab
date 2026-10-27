/* =============================================================
 * main.c —— Linux 多线程并发 echo 服务器
 *           固定线程池 + 有界阻塞队列
 *
 * 编译：
 *   gcc -std=c11 -Wall -Wextra -O2 -pthread main.c -o echo_server
 *
 * 运行：
 *   ./echo_server            # 默认端口 8888，4 个 worker
 *   ./echo_server 9000       # 指定端口
 *   ./echo_server 9000 8     # 指定端口 + worker 数量
 *
 * 结构：
 *   主线程 : accept 新连接 -> 把 conn fd 塞进队列
 *   worker : 从队列取 fd -> echo 回显 -> 关闭 fd
 *   SIGINT : 只设置 g_stop = 1，剩下的收摊工作交给主线程
 * ============================================================= */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <poll.h>
#include <pthread.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* ----------------------- 可调参数 ----------------------- */
#define DEFAULT_PORT     8888     /* 默认监听端口 */
#define DEFAULT_WORKERS  4        /* 默认 worker 线程数 */
#define QUEUE_CAPACITY   1024     /* 有界队列容量 */
#define LISTEN_BACKLOG   128      /* listen 的 backlog */
#define POLL_TIMEOUT_MS  500      /* worker 等待可读的超时（毫秒） */
#define ECHO_BUF_SIZE    4096     /* 单次 echo 缓冲区大小 */

/* =============================================================
 * 1. 全局停止标志 + 信号处理
 * ============================================================= */

/* volatile : 防止编译器把 g_stop 缓存进寄存器，导致 while(!g_stop) 变死循环
 * sig_atomic_t : C 标准保证信号处理函数里读写它是原子的
 * 信号处理函数里只做“赋值”这一个动作，其它什么都不干，
 * 所以它是 async-signal-safe（异步信号安全）的。 */
static volatile sig_atomic_t g_stop = 0;

static void on_signal(int signo)
{
    (void)signo;
    g_stop = 1;
}

static void install_signal_handlers(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    /* 关键：flags = 0，故意不设 SA_RESTART。
     * 如果设了 SA_RESTART，accept() 被信号打断后会被内核自动重启，
     * 主线程就永远卡在 accept 里，Ctrl+C 也退不出来。 */
    sa.sa_flags = 0;

    if (sigaction(SIGINT, &sa, NULL) < 0) {
        perror("sigaction SIGINT");
        exit(EXIT_FAILURE);
    }
    if (sigaction(SIGTERM, &sa, NULL) < 0) {
        perror("sigaction SIGTERM");
        exit(EXIT_FAILURE);
    }

    /* 忽略 SIGPIPE：
     * 对端已经关闭，我们还 write()，内核默认会发 SIGPIPE 直接把进程干掉。
     * 忽略之后 write() 会返回 -1 并设 errno = EPIPE，我们按普通错误处理即可。 */
    struct sigaction sa_pipe;
    memset(&sa_pipe, 0, sizeof(sa_pipe));
    sa_pipe.sa_handler = SIG_IGN;
    sigemptyset(&sa_pipe.sa_mask);
    sa_pipe.sa_flags = 0;
    if (sigaction(SIGPIPE, &sa_pipe, NULL) < 0) {
        perror("sigaction SIGPIPE");
        exit(EXIT_FAILURE);
    }
}

/* =============================================================
 * 2. 有界阻塞队列（生产者-消费者模型）
 * ============================================================= */

typedef struct {
    int              *fds;        /* 环形数组，存放连接 fd */
    int               capacity;   /* 容量上限 */
    int               head;       /* 队头下标（取出位置） */
    int               tail;       /* 队尾下标（放入位置） */
    int               count;      /* 当前元素个数 */
    int               stopped;    /* 1 = 队列已停止，不再接受新元素 */
    pthread_mutex_t   mutex;      /* 保护以上所有字段 */
    pthread_cond_t    not_empty;  /* 队列从空变非空时通知消费者 */
    pthread_cond_t    not_full;   /* 队列从满变不满时通知生产者 */
} bounded_queue_t;

/* 全局唯一队列。主线程是生产者，worker 是消费者。 */
static bounded_queue_t g_queue;

static int queue_init(bounded_queue_t *q, int capacity)
{
    q->fds = (int *)malloc((size_t)capacity * sizeof(int));
    if (q->fds == NULL) {
        return -1;
    }
    q->capacity = capacity;
    q->head     = 0;
    q->tail     = 0;
    q->count    = 0;
    q->stopped  = 0;

    pthread_mutex_init(&q->mutex, NULL);
    pthread_cond_init(&q->not_empty, NULL);
    pthread_cond_init(&q->not_full, NULL);
    return 0;
}

static void queue_destroy(bounded_queue_t *q)
{
    pthread_mutex_destroy(&q->mutex);
    pthread_cond_destroy(&q->not_empty);
    pthread_cond_destroy(&q->not_full);
    free(q->fds);
    q->fds = NULL;
}

/* 入队。返回 0 成功；返回 -1 表示队列已停止（调用方应关闭 fd 并退出）。 */
static int queue_push(bounded_queue_t *q, int fd)
{
    pthread_mutex_lock(&q->mutex);

    /* 为什么用 while 而不是 if：
     * pthread_cond_wait 可能被“虚假唤醒”，醒来后必须重新检查条件，
     * 否则可能越过容量上限写越界，或者读到一个根本不存在的元素。 */
    while (q->count == q->capacity && !q->stopped && !g_stop) {
        pthread_cond_wait(&q->not_full, &q->mutex);
    }

    if (q->stopped || g_stop) {
        /* 正在退出：不再接收新连接 */
        pthread_mutex_unlock(&q->mutex);
        return -1;
    }

    q->fds[q->tail] = fd;
    q->tail = (q->tail + 1) % q->capacity;
    q->count += 1;

    /* 通知一个消费者：有数据了 */
    pthread_cond_signal(&q->not_empty);

    pthread_mutex_unlock(&q->mutex);
    return 0;
}

/* 出队。返回 0 成功；返回 -1 表示队列已停止且已排空（worker 应该退出）。 */
static int queue_pop(bounded_queue_t *q, int *fd_out)
{
    pthread_mutex_lock(&q->mutex);

    while (q->count == 0 && !q->stopped) {
        pthread_cond_wait(&q->not_empty, &q->mutex);
    }

    /* 注意这里是 && 而不是 ||：
     * 如果 stopped 了但队列里还有残留 fd，我们仍要把它们取出来关掉，
     * 避免 fd 泄漏。只有“停止了 且 空了”才是真正该退出的时候。 */
    if (q->count == 0 && q->stopped) {
        pthread_mutex_unlock(&q->mutex);
        return -1;
    }

    *fd_out = q->fds[q->head];
    q->head = (q->head + 1) % q->capacity;
    q->count -= 1;

    pthread_cond_signal(&q->not_full);

    pthread_mutex_unlock(&q->mutex);
    return 0;
}

/* 停止队列：唤醒所有等待中的线程 */
static void queue_stop(bounded_queue_t *q)
{
    pthread_mutex_lock(&q->mutex);
    q->stopped = 1;

    /* 用 broadcast 而不是 signal：
     * 可能有好几个 worker 都阻塞在 not_empty 上，必须全部唤醒，
     * 否则剩下的 worker 会永远卡在 pthread_cond_wait 里，
     * 主线程的 pthread_join 也就永远不返回。 */
    pthread_cond_broadcast(&q->not_empty);
    pthread_cond_broadcast(&q->not_full);
    pthread_mutex_unlock(&q->mutex);
}

/* =============================================================
 * 3. worker：处理一条连接的 echo 回显
 * ============================================================= */

static void handle_client(int fd)
{
    char buf[ECHO_BUF_SIZE];

    /* 为什么用 poll 而不是直接阻塞 read：
     * 如果 worker 卡在 read() 上等数据，主线程 join 它时就会一直等，
     * Ctrl+C 之后整个进程就卡死了。
     * poll 带 500ms 超时，超时后回到循环顶部检查 g_stop，
     * 这样 worker 最多 500ms 就能感知到退出信号。
     * （另一种做法是给 fd 设 SO_RCVTIMEO，让 read 返回 EAGAIN，
     *  原理类似；poll 的好处是同时能拿到 POLLHUP/POLLERR 事件，
     *  一次 poll 就把“超时”和“可读”两件事都处理了。） */
    for (;;) {
        if (g_stop) {
            break;   /* 收到退出信号，放弃这条连接 */
        }

        struct pollfd pfd;
        pfd.fd      = fd;
        pfd.events  = POLLIN;
        pfd.revents = 0;

        int pr = poll(&pfd, 1, POLL_TIMEOUT_MS);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;      /* 被信号打断，重来 */
            }
            break;             /* 真的出错了 */
        }
        if (pr == 0) {
            continue;          /* 超时，回顶部检查 g_stop */
        }

        /* 走到这里说明：有数据可读，或者对端关闭/出错 */

        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;      /* 被信号打断，重来 */
            }
            break;             /* 读错误，含 ECONNRESET */
        }
        if (n == 0) {
            break;             /* 对端正常关闭 */
        }

        /* 短写处理：write 可能只写出去一部分，必须循环写完 */
        ssize_t written = 0;
        while (written < n) {
            ssize_t w = write(fd, buf + written, (size_t)(n - written));
            if (w < 0) {
                if (errno == EINTR) {
                    continue;  /* 被信号打断，重试 */
                }
                /* EPIPE / ECONNRESET：对端已经关了。
                 * 因为已经忽略了 SIGPIPE，这里只是普通错误，直接返回。 */
                return;
            }
            written += w;
        }
    }
}

static void *worker_main(void *arg)
{
    (void)arg;   /* 这里不需要参数，所以用 (void) 消掉未使用警告 */

    for (;;) {
        int fd = -1;

        /* 从队列取一条连接；返回 -1 说明“队列停止且已排空”，可以下班了 */
        if (queue_pop(&g_queue, &fd) != 0) {
            break;
        }

        if (g_stop) {
            /* 正在退出：剩下的连接不再处理，直接关掉释放 fd */
            close(fd);
            continue;
        }

        handle_client(fd);   /* 这里会阻塞，但最多 500ms 就能感知 g_stop */
        close(fd);
    }

    return NULL;
}

/* =============================================================
 * 4. 监听套接字
 * ============================================================= */

static int create_listen_socket(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    /* SO_REUSEADDR：重启服务器时不用等 TIME_WAIT 过去，
     * 否则会出现 "Address already in use"。 */
    int opt = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt SO_REUSEADDR");
        close(fd);
        return -1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);       /* 监听本机所有网卡 */
    addr.sin_port        = htons((uint16_t)port);   /* 主机序 -> 网络序 */

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }

    if (listen(fd, LISTEN_BACKLOG) < 0) {
        perror("listen");
        close(fd);
        return -1;
    }

    return fd;
}

/* =============================================================
 * 5. main
 * ============================================================= */

int main(int argc, char *argv[])
{
    int port        = DEFAULT_PORT;
    int num_workers = DEFAULT_WORKERS;

    if (argc >= 2) {
        port = atoi(argv[1]);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "非法端口: %s\n", argv[1]);
            return 1;
        }
    }
    if (argc >= 3) {
        num_workers = atoi(argv[2]);
        if (num_workers <= 0 || num_workers > 256) {
            fprintf(stderr, "非法线程数: %s\n", argv[2]);
            return 1;
        }
    }

    /* --- 第一步：安装信号处理 --- */
    install_signal_handlers();

    /* --- 第二步：创建 worker 之前先屏蔽 SIGINT/SIGTERM ---
     * 这样 worker 线程会继承“屏蔽”状态，
     * 信号只会递送给唯一没屏蔽的主线程，
     * 保证 accept() 一定能被 EINTR 打断。
     * （如果信号被投递到某个 worker，主线程的 accept 就不会被中断，
     *   Ctrl+C 就只能干等着，这是个很隐蔽的坑。） */
    sigset_t sig_block;
    sigemptyset(&sig_block);
    sigaddset(&sig_block, SIGINT);
    sigaddset(&sig_block, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &sig_block, NULL);

    /* --- 第三步：初始化有界队列 --- */
    if (queue_init(&g_queue, QUEUE_CAPACITY) != 0) {
        fprintf(stderr, "queue_init 失败\n");
        return 1;
    }

    /* --- 第四步：创建监听套接字 --- */
    int listen_fd = create_listen_socket(port);
    if (listen_fd < 0) {
        queue_destroy(&g_queue);
        return 1;
    }

    /* --- 第五步：创建固定数量的 worker 线程 --- */
    pthread_t *threads = (pthread_t *)calloc((size_t)num_workers, sizeof(pthread_t));
    if (threads == NULL) {
        fprintf(stderr, "calloc 失败\n");
        close(listen_fd);
        queue_destroy(&g_queue);
        return 1;
    }

    int created = 0;
    for (int i = 0; i < num_workers; ++i) {
        int rc = pthread_create(&threads[i], NULL, worker_main, NULL);
        if (rc != 0) {
            fprintf(stderr, "pthread_create 失败: %s\n", strerror(rc));
            break;
        }
        created++;
    }

    if (created == 0) {
        fprintf(stderr, "没有创建任何 worker，退出\n");
        close(listen_fd);
        queue_destroy(&g_queue);
        free(threads);
        return 1;
    }

    /* --- 第六步：主线程解除屏蔽，恢复接收 SIGINT/SIGTERM --- */
    pthread_sigmask(SIG_UNBLOCK, &sig_block, NULL);

    printf("[main] echo 服务器已启动: 端口=%d, worker=%d, 队列容量=%d\n",
           port, created, QUEUE_CAPACITY);
    printf("[main] 按 Ctrl+C 优雅退出\n");

    /* ---------- 主循环：accept 新连接 ---------- */
    while (!g_stop) {
        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);

        int conn_fd = accept(listen_fd, (struct sockaddr *)&cli_addr, &cli_len);
        if (conn_fd < 0) {
            if (errno == EINTR) {
                /* 被信号打断：可能正是 Ctrl+C，
                 * continue 回到循环顶部检查 g_stop 即可。 */
                continue;
            }
            if (errno == ECONNABORTED) {
                /* 客户端在 accept 返回前就断了，忽略这次，继续 accept */
                continue;
            }
            perror("accept");
            break;   /* 其它错误（如 EMFILE/ENFILE）直接退出循环 */
        }

        /* accept 成功，但此刻已经收到停止信号：直接关掉，不再入队 */
        if (g_stop) {
            close(conn_fd);
            break;
        }

        /* 把连接 fd 交给 worker。
         * 注意：这里可能会因为队列满而阻塞，
         * 但持有的是队列内部锁，push 返回后锁已释放。 */
        if (queue_push(&g_queue, conn_fd) != 0) {
            /* 队列已停止，说明正在退出 */
            close(conn_fd);
            break;
        }
    }

    /* ---------- 退出清理流程 ---------- */
    printf("\n[main] 收到停止信号，开始优雅退出...\n");

    /* 1) 关闭 listen fd：不再接受新连接 */
    close(listen_fd);

    /* 2) 停止队列：唤醒所有阻塞在 pthread_cond_wait 上的 worker */
    queue_stop(&g_queue);

    /* 3) join 所有 worker：
     *    等它们把手里那条连接处理完（最多 POLL_TIMEOUT_MS），
     *    并把队列里残留的 fd 全部取出来关掉。 */
    for (int i = 0; i < created; ++i) {
        pthread_join(threads[i], NULL);
    }

    /* 4) 兜底：万一队列里还有残留 fd（正常情况 worker 已排空） */
    int leftover;
    while (queue_pop(&g_queue, &leftover) == 0) {
        close(leftover);
    }

    /* 5) 释放资源 */
    queue_destroy(&g_queue);
    free(threads);

    printf("[main] 已退出，所有连接关闭，资源释放完毕\n");
    return 0;
}