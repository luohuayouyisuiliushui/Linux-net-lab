#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
void *print(void *arg) {
    printf("工作线程：开始执行\n");
    printf("工作线程：即将返回\n");
    printf("主线程的ID（验证启动函数传参）：%lu\n", *(unsigned long *)arg);
    pthread_t tid2 = pthread_self();
    printf("子线程的ID（验证是否分离）：%lu\n", (unsigned long)tid2);
    pthread_t *ret = malloc(sizeof(*ret));
    *ret = tid2;
    pthread_exit(ret);
}
int main(void) {
    pthread_t tid = pthread_self();
    printf("主线程的ID：%lu\n", (unsigned long)tid);
    pthread_t tid1;
    if(pthread_create(&tid1, NULL, print, &tid) != 0) {
        exit(EXIT_FAILURE);
    }
    void *res;
    printf("主线程：准备 join\n");
    if(pthread_join(tid1, &res) != 0) {
        exit(EXIT_FAILURE);
    } 
    printf("主线程：join 已返回\n");
    printf("子线程ID（用来验证子进程结束返回参数）：%lu\n", *(unsigned long *)res);
    free(res);
    return 0;
}