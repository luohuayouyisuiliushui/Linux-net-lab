#include "proto.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "proto.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
static ssize_t send_all(int fd, const void* buf, size_t len) {
    if(!buf) return -1;
    const char* p = (const char*)buf;
    size_t total_sent = 0;
    while(total_sent < len) {
        ssize_t s = send(fd, p + total_sent, len - total_sent, MSG_NOSIGNAL);
        if(s < 0) {
            if(errno == EINTR) continue;
            perror("send");
            return -1;
        }
        total_sent += (size_t)s;
    }
    return 1;
}
static ssize_t recv_all(int fd, void* buf, size_t len) {
    if(!buf) return -1;
    char* p = (char*)buf;
    size_t total_recv = 0; 
    while(total_recv < len) {
        ssize_t r = recv(fd, p + total_recv, len - total_recv, 0);
        if(r < 0) {
            if(errno == EINTR) continue;
            perror("recv");
            return -1;
        } else if(r == 0) break;
        total_recv += (size_t)r;
    }
    return (ssize_t)total_recv;
}
int send_msg(int fd, const char* data, size_t len) {
    if(len == 0 || len >= MAX_MSG_LEN) return -1;
    uint32_t net_len = htonl((uint32_t)len);
    if(send_all(fd, &net_len, sizeof(net_len)) < 0) return -1;
    if(send_all(fd, data, len) < 0) return -1;
    return 0;
}
int recv_msg(int fd, char* buf, size_t max_len) {
    uint32_t net_len = 0;
    ssize_t ret = recv_all(fd, &net_len, sizeof(net_len));
    if(ret == 0) return 0;
    if(ret != (ssize_t)sizeof(net_len)) return -1;
    uint32_t host_len = ntohl(net_len);
    if(host_len == 0 || host_len > max_len || host_len >= MAX_MSG_LEN) {
        fprintf(stderr, "非法长度: %u\n", host_len);
        return -1;
    }
    ret = recv_all(fd, buf, (size_t)host_len);
    if(ret != (ssize_t)host_len) return -1;
    buf[ret - 1] = '\0';
    return (int)host_len;
}