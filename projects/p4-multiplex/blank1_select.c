/* blank1_select.c —— select_server.c 挖空版（5 空）
 *
 * 规则：
 *   1. 只填标着「空 N」的那 5 行，别的一律不动（就是那些单独一行或行内的短注释）
 *   2. 卡住就看一眼原文件 select_server.c 的同一处，合上屏幕再填
 *   3. 填完 make 编译、两条 nc 验收（见文末）
 *   4. 填错的那几行，合上屏幕重填一遍 —— 那才是这一份的重点
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>

#define MAX_CLIENTS 64
#define BUF_SIZE    4096
#define BACKLOG     8

static int clients[MAX_CLIENTS];

static void init_clients(void) {
    for(int i = 0; i < MAX_CLIENTS; i++)
        clients[i] = -1;
}

static int build_fd_sets(int listen_fd, fd_set* rfds) {
    int max_fd = listen_fd;
    FD_ZERO(rfds);
    FD_SET(listen_fd, rfds);
    for(int i = 0; i < MAX_CLIENTS; i++) {
        int fd = clients[i];
        if(fd < 0)  continue;
        FD_SET(fd, rfds);
        if(fd > max_fd) max_fd = fd;
    }
    return max_fd + 1;
}

static void handle_new_connection(int listen_fd) {
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    int fd = accept(listen_fd, (struct sockaddr*)&peer, &peer_len);
    if(fd < 0) {
        if(errno == EINTR) return;
        perror("accept");
        return;
    }
    for(int i = 0; i < MAX_CLIENTS; i++) {
        if(clients[i] < 0) {
            clients[i] = fd;
            printf("[accept] fd=%d slot=%d peer=%s:%d\n", fd, i, inet_ntoa(peer.sin_addr), ntohs(peer.sin_port));
            return;
        }
    }
    fprintf(stderr, "[accept] table full, reject fd=%d\n", fd);
    close(fd);
}

static void handle_client_read(int fd) {
    char buf[BUF_SIZE];
    int dead = 0;
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if(n < 0) {
        if(errno == EINTR) return;
        perror("recv");
        dead = 1;
    } else if(n == 0) dead = 1;
    else {
        ssize_t total_sent = 0;
        while(total_sent < n) {
            /* 空 4：本行 send 的第四个参数，填错会怎样 */
            ssize_t s = send(fd, buf + total_sent, n - total_sent, MSG_NOSIGNAL);
            if(s < 0) {
                if(errno == EINTR)  continue;
                perror("send");
                break;
            }
            total_sent += s;
        }
        if(total_sent < n) dead = 1;
    }
    if(dead == 0) return;
    for(int i = 0; i < MAX_CLIENTS; i++)
        if(clients[i] == fd) {
            clients[i] == -1;
            break;
        }
    printf("[close] fd=%d\n", fd);
    close(fd);
}

int main(int argc, char** argv) {
    if(argc != 2) {
        fprintf(stderr, "usage: %s <port>\n", argv[0]);
        return 1;
    }
    char* end = NULL;
    long port = strtol(argv[1], &end, 10);
    if(*end != '\0' || port <= 0 || port > 65535) {
        fprintf(stderr, "invalid port %s", argv[1]);
        return 1;
    }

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
    addr.sin_port = htons((uint16_t) port);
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

    init_clients();
    printf("select server listening on %ld\n", port);
    while(1) {
        fd_set rfds;
        int nfds = build_fd_sets(listen_fd, &rfds);
        if(select(nfds, &rfds, NULL, NULL, NULL) < 0) {
            if(errno == EINTR) continue;
            perror("select");
            break;
        }
        if(FD_ISSET(listen_fd, &rfds))
            handle_new_connection(listen_fd);
        for(int i = 0; i < MAX_CLIENTS; i++) {
            int fd = clients[i];
            if(fd < 0) continue;
            if(FD_ISSET(fd, &rfds))
                handle_client_read(fd);
        }
    }
    close(listen_fd);
    return 0;
}