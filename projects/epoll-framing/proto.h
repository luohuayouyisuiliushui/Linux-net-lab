#ifndef PROTO_H
#define PROTO_H
#include <stddef.h>
#include <sys/types.h>
#define MAX_MSG_LEN     1024
#define HEADER_LEN      8
#define PROTO_VERSION   1
#define TYPE_ECHO       1
int send_msg(int fd, const char* data, size_t len);
int recv_msg(int fd, char* out_buf, size_t max_len);
int peek_frame_len(const char* buf, size_t used);
#endif 