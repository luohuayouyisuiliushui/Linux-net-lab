/* fork_echo —— P1 多进程 echo 骨架
 *
 * 用法：cp server.skeleton.c server.c，然后在 server.c 里填空。
 *       旧实现留在 git 里（b708293），要对照用 git show。
 *
 * 目标：README 里的验收四条。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define PORT     9001
#define BACKLOG  128
#define BUF_SIZE 4096

static volatile sig_atomic_t g_stop = 0;

/* 收到 SIGCHLD：把已经退出的子进程收干净。 */
static void sigchld_handler(int signo) {
    (void)signo;
    while(waitpid(-1, NULL, WNOHANG) > 0);
}

/* 收到 SIGINT：只置停止标志，让 accept 循环自己退。 */
static void sigint_handler(int signo) {
    /* TODO */
    (void)signo;
    g_stop = 1;
}

/* 子进程里跑：把 fd 上的字节原样回写，直到对端关闭。 */
static void client_handler(int fd) {
    /* TODO */
    char buf[BUF_SIZE];
    //这里好像没有对recv循环处理
    ssize_t n;
    while(1) {
        n = recv(fd, buf, sizeof(buf), 0);
        if(n == 0) break;
        if(n < 0) {
            if(errno == EINTR) {
                if(g_stop == 1)
                    break;
                continue;
            }
            perror("recv");
            break;
        }
        ssize_t total_sent = 0;
        while(total_sent < n) {
            ssize_t s = send(fd, buf + total_sent, n - total_sent, MSG_NOSIGNAL);
            if(s < 0) {
                if(errno == EINTR) {
                    if(g_stop == 1) {
                        close(fd);
                        return;
                    }
                    continue;
                }
                perror("send");
                close(fd);
                return;
            } else if(s == 0) {
                close(fd);
                return;
            }
            total_sent += s;
        }
    }
    close(fd);
}
int main(void) {
    /* 1. 注册信号：SIGINT / SIGCHLD，并处理 SIGPIPE */
    struct sigaction sa, sa1;
    memset(&sa, 0, sizeof(sa));
    memset(&sa1, 0, sizeof(sa1));
    sa.sa_handler = sigchld_handler;
    sa1.sa_handler = sigint_handler;
    sigemptyset(&sa.sa_mask);
    sigemptyset(&sa1.sa_mask);
    sa.sa_flags = SA_RESTART;
    sa1.sa_flags = 0;
    sigaction(SIGCHLD, &sa, NULL);
    sigaction(SIGINT, &sa1, NULL);
    signal(SIGPIPE, SIG_IGN);
    /* 2. 建监听 socket：socket → setsockopt → bind → listen */
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(listen_fd < 0) {
        perror("socket");
        return 1;
    }
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(PORT);
    if(bind(listen_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind");
        close(listen_fd);
        return 1;
    }
    if(listen(listen_fd, BACKLOG) < 0) {
        perror("listen");
        close(listen_fd);
        return 1;
    }
    while(g_stop == 0) {
        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int cli_fd = accept(listen_fd, (struct sockaddr*)&cli_addr, &cli_len);
        if(cli_fd < 0) {
            if(errno == EINTR) continue;
            if(errno == EMFILE || errno == ENFILE || errno == ENOBUFS) {
                sleep(1); //简化退避处理的逻辑，没有递进了
                perror("accept");
                continue;
            }
            perror("accept");
            break;
            // 问题：这里该是continue还是break，如果是continue那出错了不会循环导致一直出错吗？如果是break，那是不是又有点过于严格了？
        }
        printf("%d connected.\n", cli_fd);
        pid_t pid = fork();
        if(pid < 0) {
            perror("fork");
            break;
        } else if(pid == 0) {
            close(listen_fd);
            client_handler(cli_fd);
            _exit(0);
        } else {
            close(cli_fd);
        }
    }
    close(listen_fd);
    return 0;
}
