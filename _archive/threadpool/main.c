#include "threadpool.h"
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
void process_client_request(void* arg) {
    int client_fd = *(int*)arg;
    // we can send and recv messages here
    printf("[工作线程 %lu] 正在处理客户端请求 fd = %d ...\n", 
           (unsigned long)pthread_self() % 10000, client_fd);
    usleep(100000);
    
    free(arg);
}
int main(void) {
    threadpool_t* pool = threadpool_create(4, 32);
    for(int i = 1; i <= 16; i++) {
        int* client_fd = (int*)malloc(sizeof(int));
        *client_fd = i;
        if(threadpool_add(pool, process_client_request, (void*)client_fd) != 0) {
            printf("Task failed.\n");
            free(client_fd);
        }
    }
    threadpool_destroy(pool);
    return 0;
}