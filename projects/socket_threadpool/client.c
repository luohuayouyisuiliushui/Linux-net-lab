#include "proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
int connect_to(const char* ip, int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) {
        perror("socket");
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if(inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
        close(fd);
        perror("inet_pton");
        return -1;
    }
    if(connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        perror("connect");
        return -1;
    }
    return fd;
}
int echo_line(int fd, const char* line) {
    if(!line) return -1;
    size_t len = strlen(line);
    if(send_msg(fd, line, len) < 0)
        return -1;
    char buf[MAX_MSG_LEN + 1];
    int n = recv_msg(fd, buf, sizeof(buf));
    if(n < 0) return -1;
    else if(n == 0) return 0;
    printf("%s\n",buf);
    return n;
} 
int burst(int fd, int n) {
    if(n <= 0)  return -1;
    char msg[128];
    for(int i = 1; i <= n; i++) {
        int len = snprintf(msg, sizeof(msg), "burst-%d/%d", (int)getpid(), i);
        if(len < 0 || len > (int)sizeof(msg)) return -1;
        if(send_msg(fd, msg, (size_t)len) < 0)  return -1;
    }
    char buf[MAX_MSG_LEN + 1];
    for(int i = 0; i < n; i++) {
        int r = recv_msg(fd, buf, sizeof(buf));
        if(r < 0) 
            return -1;
        else if(r == 0) return i;
        printf("%d/%d, %s\n", i + 1, n, buf);
    }
    return 0;
}
int main(int argc, char** argv) {
    if(argc < 4) {   
        fprintf(stderr, "用法: %s <ip> <port> <echo|burst> [n]\n", argv[0]);  
        return 1;
    }
    char* end = NULL;
    errno = 0;
    long port = strtol(argv[2], &end, 10);
    if(*end != '\0' || errno == ERANGE || port < 1 || port > 65535) {
        fprintf(stderr, "端口非法: %s\n", argv[2]);
        return 1;
    }
    int fd = connect_to(argv[1], (int)port);
    if(fd < 0) {
        fprintf(stderr, "连接 %s:%ld 失败\n", argv[1], port);
        return 1;
    }
    int ret = 0;
    if(strcmp(argv[3], "echo") == 0) {
        char line[MAX_MSG_LEN + 1];
        while(fgets(line, sizeof(line), stdin)) {
            line[strcspn(line, "\n")] = '\0';
            if(line[0]=='\0') continue;
            int n = echo_line(fd, line);
            if(n < 0) {
                fprintf(stderr, "echo_line failed\n");
                ret = 1;
                break;
            } else if(n == 0) {
                printf("server close connection\n");
                break;
            }
        }
    } else if(strcmp(argv[3], "burst") == 0) {
        if(argc < 5) {
            fprintf(stderr, "burst mode needs nums\n");
            close(fd);
            return 1;
        }
        char* end2 = NULL;
        errno = 0;
        long cnt = strtol(argv[4], &end2, 10);
        if(*end2 != '\0' || errno == ERANGE || cnt <= 0 || cnt > 100000) {
            fprintf(stderr, "invalid nums:%s\n", argv[4]);
            close(fd);
            return 1;
        }
        if(burst(fd, (int)cnt) < 0) ret = 1;
    } else {
        fprintf(stderr, "unknown mode:%s\n", argv[3]);
        close(fd);
        return 1;
    }
    close(fd);
    return ret;
}