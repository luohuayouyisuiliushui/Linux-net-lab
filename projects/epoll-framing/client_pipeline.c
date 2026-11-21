// client_pipeline.c —— 粘包连发用例
// 场景：单连接连续组 3 帧，拼成一块一次 send 吐出，逼服务端在一次/少数 read 里拿到多帧。
// 验收：3 帧按序全部回显、逐字节相等、无丢帧串台；退出码 0=全过，1=有失配。
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "proto.h"

#define PIPE_FRAMES 3

int main(int argc, char *argv[]) {
    if(argc < 2) {
        fprintf(stderr, "usage error\n");
        return 1;
    }
    char* end = NULL;
    int port = strtol(argv[1], &end, 10);
    if(port <= 0 || port > 65535 || end != '\0') {
        fprintf(stderr, "invalid port:%s\n", argv[1]);
        return 1;
    }
    // TODO 1: 参数校验——argc<2 打印 usage 并返回 1
    // TODO 2: 建一条 TCP 连接到 127.0.0.1:argv[1]（注意：粘包是同一连接多帧，不要建多条）
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(listen_fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(IPADDR_ANY);
    if(bind(listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0)  {
        perror("bind");
        return 1;
    }
    int cli_fd = connect(listen_fd, NULL, NULL);
    if(cli_fd < 0) {
        perror("connect");
        return 1;
    }
    // TODO 3: 准备 3 条可区分 payload（例如 "pipe-A" / "pipe-B" / "pipe-C"）
    const char* payload[PIPE_FRAMES] = {"pipe-A", "pipe-B", "pipe-C"};
    uint8_t hdr[HEADER_LEN];
    hdr[0] = PROTO_VERSION, hdr[1] = TYPE_ECHO;
    int req_id = 1;
    for(int i = 0; i < PIPE_FRAMES; i++) {
        size_t len = strlen(payload[i]);
        uint16_t net_len = htons((uint16_t)len);
        uint32_t net_req = htonl((uint32_t)req_id);
        req_id++;
        memcpy(hdr + 2, &net_len, sizeof(net_len));
        memcpy(hdr + 4, &net_req, sizeof(net_req));
        if(send_msg(cli_fd, hdr, HEADER_LEN) < 0) {
            // 这里的错误处理方式是不是可以在proto.c里面封装处理好，就不需要在这个客户端程序里面调用了？或者说客户端的错误处理方式还可以更细致？
            continue;
        }
        if(send_msg(cli_fd, payload[i], len) < 0) {
            // 同上
            continue;
        }
        char buf[len];
        if(recv_msg(cli_fd, buf, len) < 0) {
            perror("recv_msg");
        }
        if(strcmp(buf, payload[i]) != 0) {
            printf("Echo error(req_id:%u): send and recv is not the same.\n", req_id - 1);
        }
    }
   

    // TODO 4: 把 3 帧连续拼进一个帧数组，每帧 8B 头 + payload：
    //         hdr[0]=PROTO_VERSION, hdr[1]=TYPE_ECHO
    //         hdr[2..3]=htons((uint16_t)len)，hdr[4..7]=htonl(req_id)
    //         再把 payload 拷到头之后；记录每帧在数组里的偏移与长度

    // TODO 5: 一次 send 把整块拼好的字节发出去（对照 send 返回值是否等于总长度）

    // TODO 6: 循环 PIPE_FRAMES 次，用 recv_msg 收 3 个应答，逐帧与原 payload 比对

    // TODO 7: 每帧打印 PASS/FAIL，汇总退出码；close(fd)
    return 0;
}
