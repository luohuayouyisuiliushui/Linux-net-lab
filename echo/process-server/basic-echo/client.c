/*
 * 单进程单线程 TCP echo 客户端
 *
 * 流程: socket() → connect() → fgets + send + recv → close
 * 用途: 配合 basic_echo_server.c 使用，理解阻塞 IO
 *
 * 注意: 单线程下，发一条等一条(串行)，不能同时读写
 */

#include <stdio.h>       /* printf, perror, fgets */
#include <stdlib.h>      /* exit */
#include <string.h>      /* memset, strlen */
#include <unistd.h>      /* close */
#include <sys/socket.h>  /* socket, connect, send, recv */
#include <netinet/in.h>  /* struct sockaddr_in, htons */
#include <arpa/inet.h>   /* inet_pton */

#define BUF_SIZE 1024

int main(void) {
    /* 1. 创建 socket */
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd < 0) {
        perror("socket");
        exit(EXIT_FAILURE);
    }

    /* 2. connect —— 连接服务端 */
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(8080);
    inet_pton(AF_INET, "127.0.0.1", &server_addr.sin_addr);

    if (connect(sockfd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("connect");
        close(sockfd);
        exit(EXIT_FAILURE);
    }
    printf("Connected to echo server at 127.0.0.1:8080\n");
    printf("Type something and press Enter (Ctrl+D to quit):\n");

    /* 3. 交互循环: 从键盘读一行 → 发给服务器 → 收回声 */
    char send_buf[BUF_SIZE];
    char recv_buf[BUF_SIZE];

    while (fgets(send_buf, sizeof(send_buf), stdin) != NULL) {
        /* 发送给服务器 */
        ssize_t sent = send(sockfd, send_buf, strlen(send_buf), 0);
        if (sent < 0) {
            perror("send");
            break;
        }

        /* 接收服务器回声 */
        ssize_t n = recv(sockfd, recv_buf, sizeof(recv_buf) - 1, 0);
        if (n <= 0) {
            if (n == 0)
                printf("Server closed connection.\n");
            else
                perror("recv");
            break;
        }

        recv_buf[n] = '\0';
        printf("Echo: %s", recv_buf);
    }

    /* 4. 清理关闭 */
    close(sockfd);
    return 0;
}
