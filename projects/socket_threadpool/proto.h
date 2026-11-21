#ifndef PROTO_H
#define PROTO_H
#include <stddef.h>
#include <sys/types.h>
#define MAX_MSG_LEN 4096
int send_msg(int fd, const char* data, size_t len);
int recv_msg(int fd, char* out_buf, size_t max_len);
#endif 