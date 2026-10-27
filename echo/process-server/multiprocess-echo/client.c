#include <stdio.h> 
#include <string.h> 
#include <stdlib.h> 
#include <errno.h>
#include <arpa/inet.h> /* inet_pton, htonl, ntohs */
#include <sys/socket.h> /* socket, bind, read, recv */
#include <netinet/in.h> /* struct sockaddr_in */
#include <unistd.h> /* close */
#define PORT 18084
#define IP "127.0.0.1"
#define BUF_SIZE 4096
int main(void) {
    int sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if(sockfd < 0) {
        perror("socket");
        exit(1);
    }
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_port = htons(PORT);
    server_addr.sin_family = AF_INET;
    int ret;
    if((ret = inet_pton(AF_INET, IP, &server_addr.sin_addr)) <= 0) {
       fprintf(stderr, "inet_pton failed: %s\n", ret == 0 ? "Invalid address" : strerror(errno));
       close(sockfd);
       return 1;
    }
    if(connect(sockfd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("connect");
        close(sockfd);
        exit(EXIT_FAILURE);
    }
    char send_buf[BUF_SIZE];
    char recv_buf[BUF_SIZE];
    while(fgets(send_buf, sizeof(send_buf), stdin) != NULL) {
        size_t total = strlen(send_buf);
        if(total == 0) continue;
        size_t sent = 0;
        while(sent < total) {
            ssize_t w = send(sockfd, send_buf + sent, total - sent, MSG_NOSIGNAL);
            if(w < 0) {
                if(errno == EINTR) continue;
                perror("send");
                goto done;
            } else if(w == 0) goto done;
            sent += w;
        }
        size_t received = 0;
        while(received < total) {
            ssize_t n = recv(sockfd, recv_buf + received, total - received, 0);
            if(n < 0) {
                if(errno == EINTR) continue;
                perror("recv");
                goto done;
            } else if(n == 0) {
                printf("Server closed connection.\n");
                goto done;
            }
            received += n;
        }
        recv_buf[received] = '\0';
        printf("Echo:%s", recv_buf);
    }
    done:
    close(sockfd);
    return 0;
}