#include <stdio.h>
#include <stdlib.h>
#include "threadpool.h"
static void* worker_thread(void* arg) {
    threadpool_t* pool = (threadpool_t*)arg;
    while(1) {
        pthread_mutex_lock(&(pool->lock));
        while(pool->count == 0 && pool->shutdown == 0)
            pthread_cond_wait(&(pool->notify), &(pool->lock));
        if(pool->shutdown == 1 && pool->count == 0) {
            pthread_mutex_unlock(&(pool->lock));
            pthread_exit(NULL);
        }
        task_t task = pool->queue[pool->head];
        pool->head = (pool->head + 1) % pool->queue_capacity;
        pool->count--;
        pthread_mutex_unlock(&(pool->lock));
        (*(task.function))(task.arg);
    }
    return NULL;
}
threadpool_t* threadpool_create(int thread_count, int queue_capacity) {
    threadpool_t* pool = (threadpool_t*)calloc(1, sizeof(threadpool_t));
    if(!pool) {
        printf("分配空间失败\n");
        return NULL;
    }
    pool->thread_count = thread_count;
    pool->queue_capacity = queue_capacity;
    pool->threads = (pthread_t*)malloc(sizeof(pthread_t) * thread_count);
    pool->queue = (task_t*)malloc(sizeof(task_t) * queue_capacity);
    pthread_mutex_init(&(pool->lock), NULL);
    pthread_cond_init(&(pool->notify), NULL);
    for(int i = 0; i < thread_count; i++)
        pthread_create(&(pool->threads[i]), NULL, worker_thread, (void*)pool);
    return pool;
}
int threadpool_add(threadpool_t* pool, void (*function)(void* arg), void* arg) {
    pthread_mutex_lock(&(pool->lock));
    if(pool->count == pool->queue_capacity) {
        pthread_mutex_unlock(&(pool->lock));
        return -1;
    }
    pool->queue[pool->tail].function = function;
    pool->queue[pool->tail].arg = arg;
    pool->tail = (pool->tail + 1) % pool->queue_capacity;
    pool->count++;
    pthread_cond_signal(&(pool->notify));
    pthread_mutex_unlock(&(pool->lock));
    return 0;
}
int threadpool_destroy(threadpool_t* pool) {
    if(!pool) {  
        printf("线程池为空\n");
        return -1;
    }
    pthread_mutex_lock(&(pool->lock));
    if(pool->shutdown) {
        pthread_mutex_unlock(&(pool->lock));
        return -1;
    }
    pool->shutdown = 1;
    pthread_cond_broadcast(&(pool->notify));
    pthread_mutex_unlock(&(pool->lock));
    for(int i = 0; i < pool->thread_count; i++) 
        pthread_join(pool->threads[i], NULL);
    pthread_mutex_destroy(&(pool->lock));
    pthread_cond_destroy(&(pool->notify));
    free(pool->threads);
    free(pool->queue);
    free(pool);
    return 0;
}