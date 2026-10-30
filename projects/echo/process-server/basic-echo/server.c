/*
 * 单进程单线程 TCP echo 服务器
 *
 * 流程: socket() → bind() → listen() → accept() → recv → send → close
 * 用途: 理解阻塞 IO 和 socket 编程四步曲的基础
 */

#include <stdio.h>       /* printf, perror */
#include <stdlib.h>      /* exit */
#include <string.h>      /* memset */
#include <unistd.h>      /* close */
#include <sys/socket.h>  /* socket, bind, listen, accept, recv, send */
#include <netinet/in.h>  /* struct sockaddr_in, htons, htonl, INADDR_ANY */
#include <arpa/inet.h>   /* inet_ntoa */

#define BUF_SIZE 1024

int main(void) {
    /* 1. 创建 socket —— 返回一个文件描述符 */
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        exit(EXIT_FAILURE);
    }

    /* 2. bind —— 绑定地址和端口 */
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = htonl(INADDR_ANY);  /* 监听所有网络接口 */
    server_addr.sin_port = htons(8080);

    if (bind(server_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind");
        close(server_fd);
        exit(EXIT_FAILURE);
    }

    /* 3. listen —— 进入监听状态，backlog = 5 */
    if (listen(server_fd, 5) < 0) {
        perror("listen");
        close(server_fd);
        exit(EXIT_FAILURE);
    }
    printf("Echo server listening on 0.0.0.0:8080 ...\n");

    /* 4. accept —— 阻塞等待客户端连接 */
    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);

    int client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_len);
    if (client_fd < 0) {
        perror("accept");
        close(server_fd);
        exit(EXIT_FAILURE);
    }

    printf("Client connected: %s:%d\n",
           inet_ntoa(client_addr.sin_addr),
           ntohs(client_addr.sin_port));

    /* 5. echo 循环 —— 在同一线程中 recv 然后 send 回去 */
    char buf[BUF_SIZE];
    ssize_t n;
    while ((n = recv(client_fd, buf, sizeof(buf) - 1, 0)) > 0) {
        buf[n] = '\0';                     /* 加字符串结束符，方便打印 */
        printf("Received %zd bytes: %s", n, buf);
        send(client_fd, buf, n, 0);        /* 原样发回 */
    }

    if (n == 0) {
        printf("Client closed connection.\n");
    } else {
        perror("recv");
    }

    /* 6. 清理关闭 */
    close(client_fd);
    close(server_fd);
    return 0;
}
