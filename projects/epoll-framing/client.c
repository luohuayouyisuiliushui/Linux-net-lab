#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>

#define CONN_NUM 3

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s port\n", argv[0]);
        return 1;
    }

    int fds[CONN_NUM];
    const char *msgs[CONN_NUM] = {
        "[Client-0: Hello_Epoll_ET_World!]",
        "[Client-1: Nonblock_Buffer_Test!]",
        "[Client-2: Fragment_Byte_By_Byte]"
    };
    char rbufs[CONN_NUM][128] = {{0}};
    size_t slen = strlen(msgs[0]); // 3 条消息长度均为 33 字节

    // 1. 同时建立 3 个客户端连接
    for (int i = 0; i < CONN_NUM; i++) {
        fds[i] = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port   = htons((uint16_t)atoi(argv[1]));
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

        if (connect(fds[i], (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            perror("connect");
            return 1;
        }
    }

    // 2. 3 个连接轮流交错，每次故意只发 1 个字节
    for (size_t pos = 0; pos < slen; pos++) {
        for (int i = 0; i < CONN_NUM; i++) {
            send(fds[i], &msgs[i][pos], 1, 0);
        }
        usleep(1000); // 停顿 1ms，让服务端每一轮 epoll_wait 分批触发
    }

    // 3. 接收各自回显并验证是否串台或丢字节
    for (int i = 0; i < CONN_NUM; i++) {
        size_t recvd = 0;
        while (recvd < slen) {
            ssize_t r = recv(fds[i], rbufs[i] + recvd, slen - recvd, 0);
            if (r <= 0) break;
            recvd += (size_t)r;
        }
        printf("Conn %d -> Recvd: %s | Match: %s\n", i, rbufs[i],
               (strcmp(msgs[i], rbufs[i]) == 0) ? "PASS" : "FAIL");
        close(fds[i]);
    }
    return 0;
}
