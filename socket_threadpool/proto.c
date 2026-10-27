#include "proto.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
ssize_t send_all(int fd, const void* buf, size_t len) {
    const char* p = (const char*)buf;
    size_t total_sent = 0;
    while(total_sent < len) {
        ssize_t s = send(fd, p + total_sent, len - total_sent, MSG_NOSIGNAL);
        if(s < 0) {
            if(errno == EINTR) continue;
            return -1;
        } 
        if(s == 0)  break;
        total_sent += (size_t)s;
    }
    return (ssize_t) total_sent;
}
ssize_t recv_all(int fd, void* buf, size_t len) {
    char* p = (char*)buf;
    size_t total_recv = 0;
    while(total_recv < len) {
        ssize_t r = recv(fd, p + total_recv, len - total_recv, 0);
        if(r < 0) {
            if(errno == EINTR)  continue;
            return -1;
        }
        if(r == 0) return (ssize_t)total_recv;
        total_recv += (size_t)r;
    }
    return (ssize_t)total_recv;
}
int send_msg(int fd, const char* data, size_t len) {
    if(len > MAX_MSG_LEN) return -1;
    uint32_t net_len = htonl((uint32_t)len);
    if(send_all(fd, &net_len, sizeof(net_len)) != (ssize_t)sizeof(net_len)) return -1;
    if(send_all(fd, data, len) != (ssize_t)len) return -1;
    return 0;
}
int recv_msg(int fd, char* out_buf, size_t max_len) {
    uint32_t net_len = 0;
    ssize_t r = recv_all(fd, &net_len, sizeof(net_len));
    if(r == 0) return 0;
    if(r != (ssize_t)sizeof(net_len))   return -1;
    uint32_t host_len = ntohl(net_len);
    if(host_len == 0 || host_len >= max_len || host_len > MAX_MSG_LEN) {
        fprintf(stderr, "error", host_len);
        return -1;
    }
    r = recv_all(fd, out_buf, host_len);
    if(r != (ssize_t)host_len) return -1;
    out_buf[r] = '\0';
    return (int)host_len;
}
