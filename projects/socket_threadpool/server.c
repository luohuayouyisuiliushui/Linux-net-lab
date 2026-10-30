#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "threadpool.h"
#include "proto.h"
#define PORT        8888
#define MAX_THREADS 4
#define QUEUE_SIZE  32
#define BACKLOGS    128
static volatile sig_atomic_t shut_down = 0;
static int listen_fd = -1;
static threadpool_t* pool = NULL;
#define MAX_TRACKED (QUEUE_SIZE + MAX_THREADS)
static int clients[MAX_TRACKED];
static pthread_mutex_t clients_lock = PTHREAD_MUTEX_INITIALIZER;
static int track_client(int fd) {
    int ok = -1;
    pthread_mutex_lock(&(clients_lock));
    for(int i = 0; i < MAX_TRACKED; i++) 
        if(clients[i] < 0) {
            clients[i] = fd;
            ok = 0;
            break;
        }
    pthread_mutex_unlock(&clients_lock);
    return ok;
}
static void untrack_client(int fd) {
    pthread_mutex_lock(&(clients_lock));
    for(int i = 0; i < MAX_TRACKED; i++)
        if(clients[i] == fd) {
            clients[i] = -1;
            break;
        }
    pthread_mutex_unlock(&(clients_lock));
}
static void shutdown_all_clients(void) {
    pthread_mutex_lock(&(clients_lock));
    for(int i = 0; i < MAX_TRACKED; i++)
        if(clients[i] >= 0)
            shutdown(clients[i], SHUT_RDWR);
    pthread_mutex_unlock(&(clients_lock));
}
static void on_sigint(int signo) {
    (void)signo;
    shut_down = 1;
}
void handle_client(void* arg) {
    int client_fd = *(int*)arg;
    free(arg);
    char buf[MAX_MSG_LEN + 1];
    while(1) {
        int n = recv_msg(client_fd, buf, sizeof(buf));
        if(n < 0) {
            fprintf(stderr, "[worker %lu | fd=%d] proto error\n", (unsigned long)pthread_self(), client_fd);
            break;
        } else if(n == 0){
            printf("[worker %lu | fd=%d] opposite closed\n", (unsigned long)pthread_self(), client_fd);
            break;
        }
        printf("[Worker %lu | fd=%d] 收到 %d 字节: %s\n", (unsigned long)pthread_self(), client_fd, n, buf);
        char reply[MAX_MSG_LEN + 64];
        int reply_len = snprintf(reply, sizeof(reply), "[server echo] %s", buf);
        if(send_msg(client_fd, reply, (size_t)reply_len) < 0) {
            perror("send_msg");
            break;
        }
    }
    untrack_client(client_fd);
    close(client_fd);
}
int main(void) {
    for(int i = 0; i < MAX_TRACKED; i++)
        clients[i] = -1;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    pthread_sigmask(SIG_BLOCK, &block, &old);
    pool = threadpool_create(MAX_THREADS, QUEUE_SIZE);
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    if(!pool) {
        fprintf(stderr, "failed to create threadpool.\n");
        return 1;
    }
    listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(listen_fd < 0) {
        perror("socket");
        return 1;
    }
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(PORT);
    if(bind(listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }
    if(listen(listen_fd, BACKLOGS) < 0) {
        perror("listen");
        return 1;
    }
    printf("listen %d, %d workers , queue %d\n", PORT, MAX_THREADS, QUEUE_SIZE);
    while(shut_down == 0) {
        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int fd = accept(listen_fd, (struct sockaddr*)&cli_addr, &cli_len);
        if(fd < 0) {
            if(errno == EINTR) continue;
            perror("accept");
            continue;
        }
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &cli_addr.sin_addr, ip, sizeof(ip));
        printf("[main]%s:%d connected fd=%d\n", ip, ntohs(cli_addr.sin_port), fd);
        int* arg = malloc(sizeof(int));
        if(!arg) {
            close(fd);
            continue;
        }
        *arg = fd;
        if(track_client(fd) != 0) {
            fprintf(stderr, "table is full, refuse fd=%d\n", fd);
            free(arg);
            close(fd);
            continue;
        }
        if(threadpool_add(pool, handle_client, arg) != 0) {
            printf("pool is closed or queue is full, refuse fd=%d\n", fd);
            untrack_client(fd);
            free(arg);
            close(fd);
        }
    }
    close(listen_fd);
    shutdown_all_clients();
    threadpool_destroy(pool);
    printf("exited\n");
    return 0;
}