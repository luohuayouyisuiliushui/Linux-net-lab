// client_badframe.c —— 非法帧拦截独立验证
// 场景：三类坏帧各走一条独立连接，观察服务端是否断开该连接、不崩、不连累别条。
// 坏帧类型：0=payload_len 为 0；1=payload_len 超 MAX_MSG_LEN；2=version != 1。
// 验收：三条坏帧连接都被服务端关闭（recv 返回 0 或 -1）；退出码 0=三条均被正确关闭，1=有遗漏。
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "proto.h"

// kind: 0=len=0  1=超长  2=version≠1
// 返回 1=对端已关闭本连接；0=连接仍挂着
static int connect_and_send_bad(int port, int kind) {
    // TODO 1: 建 socket 并 connect 127.0.0.1:port

    // TODO 2: 按 kind 直接拼 8B 坏帧字节（不要走 send_msg）：
    //         kind 0: hdr[0]=1, hdr[1]=TYPE_ECHO, len 字段=0, 无 payload
    //         kind 1: hdr[0]=1, hdr[1]=TYPE_ECHO, len=htons(MAX_MSG_LEN+1)
    //         kind 2: hdr[0]=2, hdr[1]=TYPE_ECHO, len=htons(一条正常短消息长度)

    // TODO 3: send 坏帧

    // TODO 4: recv 一次探测对端状态：返回 0（FIN）或 -1（错误/RST）=> 已被关闭；>0 => 仍挂着

    // TODO 5: close(fd)，按探测结果返回 1 或 0
    return 0;
}

int main(int argc, char *argv[]) {
    // TODO 1: 参数校验——argc<2 打印 usage 并返回 1

    // TODO 2: 依次对 kind 0/1/2 建连并发坏帧，记录每条是否被关闭

    // TODO 3: 汇总打印每条结果；三条都被关闭返回 0，否则返回 1
    return 0;
}
