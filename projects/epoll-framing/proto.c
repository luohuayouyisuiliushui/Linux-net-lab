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
    static uint32_t s_req_id = 1;
    uint8_t hdr[HEADER_LEN];
    hdr[0] = PROTO_VERSION;
    hdr[1] = TYPE_ECHO;
    uint16_t net_len = htons((uint16_t)len);
    uint32_t net_req = htonl(s_req_id++);
    memcpy(hdr + 2, &net_len, sizeof(net_len));
    memcpy(hdr + 4, &net_req, sizeof(net_req));

    if(send_all(fd, hdr, HEADER_LEN) < 0) return -1;
    if(send_all(fd, data, len) < 0) return -1;
    return 0;
}
int recv_msg(int fd, char* buf, size_t max_len) {
    uint8_t hdr[HEADER_LEN];
    ssize_t ret = recv_all(fd, hdr, HEADER_LEN);
    if(ret == 0) return 0;
    if(ret != (ssize_t)HEADER_LEN) return -1;
    if(hdr[0] != PROTO_VERSION) {
        fprintf(stderr, "invalid version:%u\n", hdr[0]);
        return -1;
    }
    uint16_t net_len = 0;
    uint32_t net_req = 0;
    memcpy(&net_len, hdr + 2, sizeof(net_len));
    memcpy(&net_req, hdr + 4, sizeof(net_req));
    uint16_t host_len = ntohs(net_len);
    uint32_t host_req = ntohl(net_req);
    (void)host_req;
    if(host_len == 0 || host_len >= max_len || host_len >= MAX_MSG_LEN) {
        fprintf(stderr, "非法长度: %u\n", host_len);
        return -1;
    }
    ret = recv_all(fd, buf, (size_t)host_len);
    if(ret != (ssize_t)host_len) return -1;
    buf[ret] = '\0';
    return (int)host_len;
}
int peek_frame_len(const char* buf, size_t used) {
    if(used < HEADER_LEN) return 0;
    uint8_t version = (uint8_t)buf[0];
    if(version != PROTO_VERSION) {
        fprintf(stderr, "version error:%u", version);
        return -1;
    }
    uint16_t net_len;
    memcpy(&net_len, buf + 2, 2);
    uint16_t host_len = ntohs(net_len);
    if(host_len == 0 || host_len >= MAX_MSG_LEN) {
        fprintf(stderr, "invalid length:%u", host_len);
        return -1;
    }
    size_t frame_len = HEADER_LEN + (size_t)host_len;
    if(used < frame_len) {
        return 0;
    }
    return (int)frame_len;
}