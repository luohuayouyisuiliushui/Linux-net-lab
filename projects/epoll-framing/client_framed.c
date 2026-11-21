#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "proto.h"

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
    unsigned char frames[CONN_NUM][HEADER_LEN + 128];
    size_t flens[CONN_NUM];
    size_t max_flen = 0;

    // 组帧：8 字节网络序长度头 + payload
    for (int i = 0; i < CONN_NUM; i++) {
        size_t len = strlen(msgs[i]);
        uint16_t net_len = htons((uint16_t)len);
        uint32_t net_req = htonl((uint32_t)(i + 1));
        frames[i][0] = PROTO_VERSION;
        frames[i][1] = TYPE_ECHO;
        memcpy(frames[i] + 2, &net_len, sizeof(net_len));
        memcpy(frames[i] + 4, &net_req, sizeof(net_req));
        memcpy(frames[i] + HEADER_LEN, msgs[i], len);
        flens[i] = HEADER_LEN + len;
        if (flens[i] > max_flen) max_flen = flens[i];
    }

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

    // 2. 3 个连接轮流交错，每次故意只发 1 个字节（连长度头也拆散）
    for (size_t pos = 0; pos < max_flen; pos++) {
        for (int i = 0; i < CONN_NUM; i++) {
            if (pos < flens[i])
                send(fds[i], &frames[i][pos], 1, 0);
        }
        usleep(1000); // 停顿 1ms，让服务端每一轮 epoll_wait 分批触发
    }

    // 3. 用 recv_msg 解帧收回应答并验证是否串台或丢字节
    int fail = 0;
    for (int i = 0; i < CONN_NUM; i++) {
        int n = recv_msg(fds[i], rbufs[i], sizeof(rbufs[i]));
        if (n < 0) {
            printf("Conn %d -> recv_msg 失败\n", i);
            fail = 1;
        } else {
            int ok = (n == (int)strlen(msgs[i])) && (strcmp(msgs[i], rbufs[i]) == 0);
            printf("Conn %d -> Recvd(%d): %s | Match: %s\n",
                   i, n, rbufs[i], ok ? "PASS" : "FAIL");
            if (!ok) fail = 1;
        }
        close(fds[i]);
    }
    return fail;
}
