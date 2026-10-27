#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "threadpool.h"
#include "proto.h"

#define PORT        8888
#define MAX_THREADS 4
#define QUEUE_SIZE  32
#define BACKLOGS    128

/* 放文件作用域：SIGINT 处理函数只能看到全局 */
static volatile sig_atomic_t g_stop = 0;
static int g_listen_fd = -1;
static threadpool_t* g_pool = NULL;

static void on_sigint(int signo) {
    (void)signo;
    g_stop = 1;              /* 信号处理函数里只做置标志这一件事 */
}

void handle_client(void* arg) {
    int client_fd = *(int*)arg;
    free(arg);               /* 参数归 worker 所有，取完就还 */
    char buf[MAX_MSG_LEN + 1];   /* 多留一格：4096 字节的合法 payload 也要能过 max_len 检查 */
    while(1) {
        int n = recv_msg(client_fd, buf, sizeof(buf));
        if(n < 0) {          /* 协议错：非法长度、头读不全 */
            fprintf(stderr, "[Worker %lu | fd=%d] 协议错误，断开。\n",
                    (unsigned long)pthread_self(), client_fd);
            break;
        }
        if(n == 0) {         /* 对端正常关闭 */
            printf("[Worker %lu | fd=%d] 对端关闭。\n",
                   (unsigned long)pthread_self(), client_fd);
            break;
        }
        printf("[Worker %lu | fd=%d] 收到 %d 字节: %s\n",
               (unsigned long)pthread_self(), client_fd, n, buf);
        char reply[MAX_MSG_LEN + 64];
        int reply_len = snprintf(reply, sizeof(reply), "[Server Echo] %s", buf);
        if(send_msg(client_fd, reply, (size_t)reply_len) < 0) {
            perror("send_msg");
            break;
        }
    }
    close(client_fd);        /* 连接生命周期只归当前 worker */
}

int main(void) {
    g_pool = threadpool_create(MAX_THREADS, QUEUE_SIZE);
    if(!g_pool) {
        fprintf(stderr, "线程池创建失败\n");
        return 1;
    }
    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(g_listen_fd < 0) {
        perror("socket");
        return 1;
    }
    int opt = 1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));  /* 重启不被 TIME_WAIT 挡住 */
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(PORT);
    if(bind(g_listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }
    if(listen(g_listen_fd, BACKLOGS) < 0) {
        perror("listen");
        return 1;
    }
    printf("监听 %d，%d 个 worker，队列 %d\n", PORT, MAX_THREADS, QUEUE_SIZE);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;         /* 不带 SA_RESTART：accept 才能被 SIGINT 打断并返回 EINTR */
    sigaction(SIGINT, &sa, NULL);

    while(!g_stop) {
        struct sockaddr_in cli;
        socklen_t cli_len = sizeof(cli);
        int fd = accept(g_listen_fd, (struct sockaddr*)&cli, &cli_len);
        if(fd < 0) {
            if(errno == EINTR) continue;   /* 被 SIGINT 打断，回上去看 g_stop */
            perror("accept");
            continue;                      /* 单个连接失败不该拖垮整个服务 */
        }
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &cli.sin_addr, ip, sizeof(ip));
        printf("[Main] %s:%d 接入 fd=%d\n", ip, ntohs(cli.sin_port), fd);

        int* arg = malloc(sizeof(int));
        if(!arg) { close(fd); continue; }
        *arg = fd;
        if(threadpool_add(g_pool, handle_client, arg) != 0) {
            printf("队列满，拒绝 fd=%d\n", fd);
            free(arg);       /* 入队失败 = 池没收，所有权还在调用方 */
            close(fd);
        }
    }
    close(g_listen_fd);
    threadpool_destroy(g_pool);   /* 置 shutdown → broadcast → join；队列里没跑完的连接会被处理完 */
    printf("已退出\n");
    return 0;
}
