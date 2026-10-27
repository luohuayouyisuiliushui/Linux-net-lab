#include <stdio.h>
#include <arpa/inet.h> /* inet_pton, htonl, ntohs */
#include <sys/socket.h> /* socket, bind, listen, accept, send, recv */
#include <netinet/in.h> /* struct sockaddr_in */
#include <unistd.h> /* close */
#include <string.h> /* memset */
#include <stdlib.h> /* exit */
#include <errno.h>
#include <signal.h> /* sigaction, sig_atomic_t */
#include <sys/wait.h> /* waitpid */
#define PORT 18084
#define IP "127.0.0.1"
#define BACKLOG 188
#define BUF_SIZE 4096
static volatile sig_atomic_t shutdown_flag = 0;
void sigchld_handler(int sig) {
    int save_errno = errno;
    while(waitpid(-1, NULL, WNOHANG) > 0);
    errno = save_errno;
}
void sigint_handler(int sig) {
    shutdown_flag = 1;
}
int main(void) {
    signal(SIGPIPE, SIG_IGN);
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(listen_fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(PORT);
    inet_pton(AF_INET, IP, &server_addr.sin_addr);

    int opt = 1;
    if(setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt");
        return 1;
    }
    if(bind(listen_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        perror("listen");
        close(listen_fd);
        return 1;
    }
    if(listen(listen_fd, BACKLOG) < 0) {
        perror("listen"); 
        close(listen_fd);
        return 1;
    }
    struct sigaction sa, sa1;
    sa.sa_handler = sigchld_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);

    sa1.sa_handler = sigint_handler;
    sigemptyset(&sa1.sa_mask);
    sa1.sa_flags = 0;
    sigaction(SIGINT, &sa1, NULL);
    while(shutdown_flag == 0) {
        int connect_fd = accept(listen_fd, NULL, NULL);
        if(connect_fd < 0) {
            if(errno == EINTR) continue;
            perror("accept");
            break;
        }
        pid_t pid = fork();
        if(pid == -1) {
            perror("fork");
            close(connect_fd);
            continue;
        } else if(pid == 0) {
            close(listen_fd);
            signal(SIGINT, SIG_IGN);
            char buf[BUF_SIZE];
            ssize_t n;
            while((n = read(connect_fd, buf, sizeof(buf) - 1)) != 0){
                if(n < 0) {
                    if(errno == EINTR) continue;
                    perror("read");
                    break;
                }
                buf[n] = '\0';
                ssize_t sent = 0;
                while(sent < n) {
                    ssize_t w = write(connect_fd, buf + sent, n - sent);
                    if(w < 0) {
                        if(errno == EINTR) continue;
                        perror("write");
                        break;
                    }
                    sent += w;
                }
            } else {
                close(connect_fd);
                _exit(0);
            }
        } else {
            close(connect_fd);
        }
    }
    close(listen_fd);
    while(waitpid(-1, NULL, WNOHANG) > 0);
    return 0;
}