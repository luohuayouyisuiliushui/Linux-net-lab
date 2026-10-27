#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
void *start(void *arg) {
    pthread_t tid_child = pthread_self();
    pthread_t tid_parent = *(pthread_t *)arg;
    printf("子线程-主线程ID（验证create函数传参功能）：%lu\n", (unsigned long)tid_parent);
    printf("子线程-子线程ID（验证两个线程是否分离）：%lu\n", (unsigned long)tid_child);
    void *retval = malloc(sizeof(pthread_t));
    *(pthread_t *)retval = tid_child;
    pthread_exit(retval);
//  return retval; #上面一行也可以写成这样
}
int main(void) {
    pthread_t tid = pthread_self(), tid_child;
    printf("主线程-主线程ID：%lu\n", (unsigned long)tid);
    printf("准备create\n");
    if(pthread_create(&tid_child, NULL, start, &tid) != 0) {
        perror("pthread_create");
        exit(EXIT_FAILURE);
    }
//  TODO: 线程创建失败的异常处理（根据create函数使用的第一个参数*pthread）
    void *retval;
    printf("准备join\n");
    if(pthread_join(tid_child, &retval) != 0) {
        perror("pthread_join");
        exit(EXIT_FAILURE);
    }
    free(retval);
    return 0;
}