#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#include <signal.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/epoll.h>
#include <netinet/in.h>
#include <fcntl.h>
#include "proto.h"

#define MAX_EVENTS 64
#define BUF_SIZE   4096
#define MAX_CONNS  1024

typedef struct {
    int    fd;
    char   rbuf[BUF_SIZE]; // 接收缓冲区：攒字节、等拼齐完整帧
    size_t r_used;         // rbuf 已用字节数
    char   wbuf[BUF_SIZE]; // 发送缓冲区：存放已切好、待发送的完整帧
    size_t w_used;         // wbuf 已用字节数
    int    flag;           // 是否已挂载 EPOLLOUT
} conn_t;

static conn_t conns[MAX_CONNS];
static int    listen_fd = -1;

static void close_conn(int epfd, conn_t* c) {
    if (!c) return;
    if (c->fd < 0) return;
    epoll_ctl(epfd, EPOLL_CTL_DEL, c->fd, NULL);
    close(c->fd);
    c->fd     = -1;
    c->r_used = 0;
    c->w_used = 0;
    c->flag   = 0;
}

// flush_echo 只管把发件箱 (wbuf) 里的 w_used 字节发出去
static int flush_echo(int epfd, conn_t* c) {
    size_t off = 0;
    while (off < c->w_used) {
        ssize_t s = send(c->fd, c->wbuf + off, c->w_used - off, MSG_NOSIGNAL);
        if (s < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            perror("send");
            return -1;
        } else if (s == 0) {
            break;
        }
        off += (size_t)s;
    }

    if (off > 0) {
        memmove(c->wbuf, c->wbuf + off, c->w_used - off);
        c->w_used -= off;
    }

    if (c->w_used > 0 && c->flag == 0) {
        struct epoll_event ev = { .events = EPOLLIN | EPOLLET | EPOLLOUT, .data.fd = c->fd };
        if (epoll_ctl(epfd, EPOLL_CTL_MOD, c->fd, &ev) < 0) return -1;
        c->flag = 1;
    }
    if (c->w_used == 0 && c->flag == 1) {
        struct epoll_event ev = { .events = EPOLLIN | EPOLLET, .data.fd = c->fd };
        if (epoll_ctl(epfd, EPOLL_CTL_MOD, c->fd, &ev) < 0) return -1;
        c->flag = 0;
    }
    return 0;
}

// 从收件箱 (rbuf) 切出完整帧，搬进发件箱 (wbuf)
static int process_frames(int epfd, conn_t* c) {
    while (c->r_used > 0) {
        int flen = peek_frame_len(c->rbuf, c->r_used);
        if (flen < 0) return -1; // 非法长度，报错关连接
        if (flen == 0) break;    // 半包，留在 rbuf 里等下次 recv

        // 如果 wbuf 剩余空间不够放这一帧，先暂停切包，等 flush_echo 腾出空间
        if (BUF_SIZE - c->w_used < (size_t)flen) {
            if(flush_echo(epfd, c) < 0) return -1;
            if(BUF_SIZE - c->w_used < (size_t)flen) break;
        }

        // 把这一整帧从 rbuf 拷进 wbuf，并从 rbuf 头部移除
        memcpy(c->wbuf + c->w_used, c->rbuf, (size_t)flen);
        c->w_used += (size_t)flen;

        memmove(c->rbuf, c->rbuf + flen, c->r_used - (size_t)flen);
        c->r_used -= (size_t)flen;
    }
    return 0;
}

static int set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void accept_all(int epfd) {
    for (;;) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int fd = accept(listen_fd, (struct sockaddr*)&peer, &peer_len);
        if (fd < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            perror("accept");
            break;
        }
        if (fd >= MAX_CONNS || set_nonblocking(fd) < 0) {
            close(fd);
            continue;
        }
        conn_t* c = &conns[fd];
        c->fd     = fd;
        c->r_used = 0;
        c->w_used = 0;
        c->flag   = 0;

        struct epoll_event ev = { .events = EPOLLIN | EPOLLET, .data.fd = fd };
        if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) < 0) {
            perror("epoll_ctl");
            c->fd = -1;
            close(fd);
        }
    }
}

static void handle_read(int epfd, conn_t* c) {
    while (1) {
        if (c->r_used == BUF_SIZE) {
            // 如果 rbuf 塞满了，先尝试切帧并把 wbuf 发出去腾地方
            if (process_frames(epfd, c) < 0 || flush_echo(epfd, c) < 0) {
                close_conn(epfd, c);
                return;
            }
            if (c->r_used == BUF_SIZE) break;
        }
        size_t cap = BUF_SIZE - c->r_used;
        ssize_t n = recv(c->fd, c->rbuf + c->r_used, cap, 0);
        if (n > 0) {
            c->r_used += (size_t)n;
            if (process_frames(epfd, c) < 0) { // 收到数据后尝试切帧放入 wbuf
                close_conn(epfd, c);
                return;
            }
        } else if (n == 0) {
            flush_echo(epfd, c);
            close_conn(epfd, c);
            return;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            perror("recv");
            close_conn(epfd, c);
            return;
        }
    }
    if (flush_echo(epfd, c) < 0)
        close_conn(epfd, c);
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s port\n", argv[0]);
        return 1;
    }
    for (int i = 0; i < MAX_CONNS; i++)
        conns[i].fd = -1;

    signal(SIGPIPE, SIG_IGN);

    listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) { perror("socket"); return 1; }
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons((uint16_t)atoi(argv[1]));
    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) { perror("bind"); return 1; }
    if (listen(listen_fd, SOMAXCONN) < 0) { perror("listen"); return 1; }
    if (set_nonblocking(listen_fd) < 0) {
        perror("nonblocking");
        close(listen_fd);
        return 1;
    }

    int epfd = epoll_create1(0);
    if (epfd < 0) {
        perror("epoll_create1");
        close(listen_fd);
        return 1;
    }

    struct epoll_event ev = { .events = EPOLLIN | EPOLLET, .data.fd = listen_fd };
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, listen_fd, &ev) < 0) {
        perror("epoll_ctl");
        close(listen_fd);
        close(epfd);
        return 1;
    }

    struct epoll_event events[MAX_EVENTS];
    for (;;) {
        int n = epoll_wait(epfd, events, MAX_EVENTS, -1);
        if (n < 0) {
            if (errno == EINTR) continue;
            perror("epoll_wait");
            close(listen_fd);
            close(epfd);
            return 1;
        }
        for (int i = 0; i < n; i++) {
            int      fd = events[i].data.fd;
            uint32_t e  = events[i].events;
            if (fd == listen_fd) {
                if (e & EPOLLIN)
                    accept_all(epfd);
                continue;
            }
            if (fd < 0 || fd >= MAX_CONNS) continue;
            conn_t* c = &conns[fd];
            if (c->fd != fd) continue;

            if (e & (EPOLLERR | EPOLLHUP)) {
                close_conn(epfd, c);
                continue;
            }
            if (e & EPOLLIN) {
                handle_read(epfd, c);
            }
            if (c->fd != -1 && (e & EPOLLOUT)) {
                if (flush_echo(epfd, c) < 0)
                    close_conn(epfd, c);
            }
        }
    }
    close(listen_fd);
    close(epfd);
    return 0;
}