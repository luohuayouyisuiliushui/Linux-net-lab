/* fork_echo —— P1 多进程 echo（闭卷骨架，只留结构） */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define PORT     9001
#define BACKLOG  128
#define BUF_SIZE 4096

static volatile sig_atomic_t g_stop = 0;

static void sigchld_handler(int signo) {
    (void)signo;
    while(waitpid(-1, NULL, WNOHANG) > 0);
    /* TODO */
}

static void sigint_handler(int signo) {
    (void)signo;
    g_stop = 1;
    /* TODO */
}
static void client_handler(int fd) {
    char buf[BUF_SIZE];
    while(1) { 
        ssize_t r = recv(fd, buf, sizeof(buf), 0);
        if(r < 0) {
            if(errno == EINTR) {
                if(g_stop == 1) return;
                continue;
            }
            perror("recv");
            return;
        }
        if(r == 0)  return;
        size_t total_sent = 0;
        while(total_sent < (size_t)r) {
            ssize_t s = send(fd, buf + total_sent, r - total_sent, MSG_NOSIGNAL);
            if(s < 0) {
                if(errno == EINTR)  continue;
                perror("send");
                return;
            }
            if(s == 0)  return;
            total_sent += (size_t)s;
        }
    }
}

int main(void) {
    /* 1. listen_fd：socket → setsockopt(SO_REUSEADDR) → bind → listen */
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(listen_fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    server_addr.sin_port = htons(PORT);
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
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
    /* 2. 装 SIGCHLD / SIGINT，忽略 SIGPIPE */
    while(g_stop == 0) {
        int cli_fd = accept(listen_fd, NULL, NULL);
        if(cli_fd < 0) {
            if(errno == EINTR) continue;
            perror("accept");
            continue;
        }
        pid_t pid = fork();
        if(pid < 0) {
            perror("fork");
            break;
        } else if(pid == 0) {
            close(listen_fd);
            signal(SIGINT, SIG_DFL);
            client_handler(cli_fd);
            close(cli_fd);
            _exit(0);
        } else {
            close(cli_fd);
        }
    }
    /* 3. accept 循环 → fork 分发 */
    close(listen_fd);
    while(waitpid(-1, NULL, WNOHANG) > 0);
    /* 4. 收尾 */
    return 0;
}
