/* poll_server.c —— P4 最小版：单线程 poll 多路复用 echo 服务端
 *
 * 与 select 版唯一的结构性差别：struct pollfd 数组可以跨轮复用。
 * poll 只往 revents 里写结果，不动 fd/events —— 所以不用每轮重建集合，
 * 只维护"数组里有几个有效成员"。代价没变：返回后仍然要线性扫一遍 revents。
 *
 * 块顺序：
 *   1. 头文件 + 常量
 *   2. 全局：pollfd 数组 + 有效个数
 *   3. handle_new_connection()  accept 一个，追加到数组尾部
 *   4. handle_client()          recv + 回显；断了就摘掉
 *   5. main()                   建监听 socket，进 poll 主循环
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <poll.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>

#define MAX_CLIENTS 64          /* 客户端上限；pfds 要额外留一格给 listen fd */
#define BUF_SIZE    4096
#define BACKLOG     8

/* [0] 固定是监听 fd，[1..nfds-1] 是客户端。
 * 为什么这套数组能跨轮复用：poll 不修改 fd 和 events，只把结果写进 revents，
 * 而 revents 每轮由内核重写，我们不读旧值。 */
static struct pollfd pfds[MAX_CLIENTS + 1];
static int nfds = 0;            /* 实际有效成员个数，就是 poll 的第二个参数 */

/* accept 一个新连接，追加到数组尾部；满了就直接 close 掉，不让它进主循环。
 * 返回 void：三条出口（EINTR / 真错误 / 表满）都没留下半成品状态。 */
static void handle_new_connection(int listen_fd) {
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    int fd = accept(listen_fd, (struct sockaddr*)&peer, &peer_len);
    if(fd < 0) {
        if(errno == EINTR) return;      /* 被信号打断不算错，下一轮再来 */
        perror("accept");
        return;
    }
    if(nfds >= MAX_CLIENTS + 1) {
        fprintf(stderr, "[accept] table full, reject fd=%d\n", fd);
        close(fd);
        return;
    }
    pfds[nfds].fd = fd;
    pfds[nfds].events = POLLIN;         /* 只关心可读；events 此后不再改 */
    pfds[nfds].revents = 0;
    nfds++;
    printf("[accept] fd=%d slot=%d peer=%s:%d\n", fd, nfds - 1, inet_ntoa(peer.sin_addr), ntohs(peer.sin_port));
}

/* 读一条连接：>0 回显，==0 对端关了，<0 要分 EINTR 和真错误。
 * 返回 1 = 连接还活着（含被信号打断），0 = 已关闭并从数组里摘掉。
 * 摘表纪律：先搬尾部元素填坑、个数减一，最后 close。 */
static int handle_client(int idx) {
    int fd = pfds[idx].fd;
    char buf[BUF_SIZE];
    int dead = 0;
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if(n < 0) {
        if(errno == EINTR) return 1;    /* 什么都没读到，下一轮再读 */
        perror("recv");
        dead = 1;                       /* 真错误：和"对端关闭"共用同一套清理 */
    } else if(n == 0) dead = 1;         /* recv 返回 0 = 对端发了 FIN */
    else {
        ssize_t total_sent = 0;
        while(total_sent < n) {         /* send 可能只发出去一部分，必须循环补发 */
            /* MSG_NOSIGNAL：对端已关时只让 send 返回 -1 + EPIPE，
             * 不让内核发 SIGPIPE 把整个进程带走 */
            ssize_t s = send(fd, buf + total_sent, n - total_sent, MSG_NOSIGNAL);
            if(s < 0) {
                if(errno == EINTR) continue;
                perror("send");
                dead = 1;
                break;
            }
            total_sent += s;
        }
    }
    if(dead == 0) return 1;
    close(fd);
    /* 把最后一个有效成员搬到这一格：数组顺序无意义，O(1) 就能删掉一条连接 */
    pfds[idx] = pfds[nfds - 1];
    nfds--;
    printf("[close] fd=%d (now %d clients)\n", fd, nfds - 1);
    return 0;
}

int main(int argc, char** argv) {
    /* A：解析端口 */
    if(argc != 2) {
        fprintf(stderr, "usage: %s <port>\n", argv[0]);
        return 1;
    }
    char* end = NULL;
    long port = strtol(argv[1], &end, 10);
    if(*end != '\0' || port <= 0 || port > 65535) {
        fprintf(stderr, "invalid port %s\n", argv[1]);
        return 1;
    }

    /* B：建监听 socket */
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(listen_fd < 0) {
        perror("socket");
        return 1;
    }
    int opt = 1;
    if(setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt");
        close(listen_fd);
        return 1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);   /* 显式收窄到 16 位 */
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if(bind(listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(listen_fd);
        return 1;
    }
    if(listen(listen_fd, BACKLOG) < 0) {
        perror("listen");
        close(listen_fd);
        return 1;
    }

    /* C：数组第 0 格放监听 fd，之后不再动它 */
    pfds[0].fd = listen_fd;
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;
    nfds = 1;
    printf("poll server listening on %ld\n", port);

    /* D：主循环 —— 阻塞在 poll 上，timeout 传 -1 表示永久阻塞 */
    while(1) {
        int nready = poll(pfds, (nfds_t)nfds, -1);
        if(nready < 0) {
            if(errno == EINTR) continue;    /* 信号打断不算错 */
            perror("poll");
            break;                          /* 多路复用本身坏了才退出 */
        }
        if(nready == 0) continue;           /* 超时；传 -1 时实际不会发生 */

        if(pfds[0].revents & POLLIN)
            handle_new_connection(listen_fd);

        /* 客户端循环与 accept 平级：不能塞进上面那个 if 里，
         * 否则只有"这一轮来了新连接"时才会处理老客户端。
         * 遍历只看 revents —— 这就是 poll 的线性扫描。
         * 循环体不无条件 i++：handle_client 返回 0 时这一格已被尾部元素顶替，
         * 得重新检查同一格（而 nfds 已经减一，所以一定会终止）。 */
        for(int i = 1; i < nfds; ) {
            if(pfds[i].revents == 0) {
                i++;
                continue;
            }
            /* POLLERR/POLLHUP 也交给 handle_client：先 recv，
             * 读到 0 才是真正的对端关闭，可能还有残留数据可读 */
            if(handle_client(i) == 0) continue;
            i++;
        }
    }

    close(listen_fd);
    return 0;
}
