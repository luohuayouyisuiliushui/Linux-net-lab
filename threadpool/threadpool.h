#ifndef THREADPOOL_H
#define THREADPOOL_H
#include <pthread.h>
typedef struct{
    void (*function)(void* arg);
    void* arg;
} task_t;
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t notify;
    pthread_t* threads;
    task_t* queue;
    int thread_count;
    int queue_capacity;
    int head;
    int tail;
    int count;
    int shutdown;
} threadpool_t;
threadpool_t* threadpool_create(int thread_count, int queue_capacity);
int threadpool_add(threadpool_t* pool, void (*function)(void* arg), void* arg);
int threadpool_destroy(threadpool_t* pool);
#endif