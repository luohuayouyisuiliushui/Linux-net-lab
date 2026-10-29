#include <errno.h>
#include <stdlib.h>
#include <time.h>
#include "threadpool.h"

static void* worker_thread(void* arg) {
    threadpool_t* pool = (threadpool_t*)arg;
    while(1) {
        pthread_mutex_lock(&(pool->lock));
        while(pool->count == 0 && !pool->shutdown)
            pthread_cond_wait(&(pool->notify), &(pool->lock));
        if(pool->shutdown == 1 && pool->count == 0) {
            pool->live--;                          /* 告诉销毁方：少了一个 */
            pthread_cond_signal(&(pool->done));
            pthread_mutex_unlock(&(pool->lock));
            break;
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
    if(thread_count <= 0 || queue_capacity <= 0)
        return NULL;
    threadpool_t* pool = (threadpool_t*)calloc(1, sizeof(threadpool_t));
    if(!pool)
        return NULL;
    pool->thread_count = 0;
    pool->queue_capacity = queue_capacity;
    pool->threads = (pthread_t*)calloc((size_t)thread_count, sizeof(pthread_t));
    pool->queue = (task_t*)calloc((size_t)queue_capacity, sizeof(task_t));
    if(!pool->threads || !pool->queue) {
        free(pool->threads);
        free(pool->queue);
        free(pool);
        return NULL;
    }
    if(pthread_mutex_init(&(pool->lock), NULL) != 0) {
        free(pool->threads);
        free(pool->queue);
        free(pool);
        return NULL;
    }
    if(pthread_cond_init(&(pool->notify), NULL) != 0) {
        pthread_mutex_destroy(&(pool->lock));
        free(pool->threads);
        free(pool->queue);
        free(pool);
        return NULL;
    }
    if(pthread_cond_init(&(pool->done), NULL) != 0) {
        pthread_cond_destroy(&(pool->notify));
        pthread_mutex_destroy(&(pool->lock));
        free(pool->threads);
        free(pool->queue);
        free(pool);
        return NULL;
    }
    pthread_mutex_lock(&(pool->lock));
    for(int i = 0; i < thread_count; i++) {
        if(pthread_create(&(pool->threads[i]), NULL, worker_thread, (void*)pool) != 0) {
            pthread_mutex_unlock(&(pool->lock));
            threadpool_destroy(pool);     /* 只会 join 已经成功的那些 */
            return NULL;
        }
        pool->thread_count++;
        pool->live++;
    }
    pthread_mutex_unlock(&(pool->lock));
    return pool;
}
int threadpool_add(threadpool_t* pool, void (*function)(void* arg), void* arg) {
    if(!pool || !function)
        return -1;
    pthread_mutex_lock(&(pool->lock));
    if(pool->shutdown || pool->count == pool->queue_capacity) {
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
int threadpool_is_closing(threadpool_t* pool) {
    if(!pool)
        return 1;
    pthread_mutex_lock(&(pool->lock));
    int closing = pool->shutdown;
    pthread_mutex_unlock(&(pool->lock));
    return closing;
}
int threadpool_destroy_timeout(threadpool_t* pool, int timeout_ms) {
    if(!pool)
        return -1;
    pthread_mutex_lock(&(pool->lock));
    /* 从 worker 内部销毁自己的池：join 自己非法，直接拒绝 */
    for(int i = 0; i < pool->thread_count; i++)
        if(pthread_equal(pthread_self(), pool->threads[i])) {
            pthread_mutex_unlock(&(pool->lock));
            return -1;
        }
    if(!pool->shutdown) {           /* 第一次进来才发通知；超时后重试时不再重复发 */
        pool->shutdown = 1;
        pthread_cond_broadcast(&(pool->notify));
    }
    struct timespec deadline;
    if(timeout_ms >= 0) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += timeout_ms / 1000;
        deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if(deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec += 1;
            deadline.tv_nsec -= 1000000000L;
        }
    }
    while(pool->live > 0) {
        if(timeout_ms < 0) {
            pthread_cond_wait(&(pool->done), &(pool->lock));
        } else if(pthread_cond_timedwait(&(pool->done), &(pool->lock), &deadline) == ETIMEDOUT) {
            break;
        }
    }
    if(pool->live > 0) {            /* 还有任务没返回：池不能释放 */
        pthread_mutex_unlock(&(pool->lock));
        return -2;
    }
    pthread_mutex_unlock(&(pool->lock));
    for(int i = 0; i < pool->thread_count; i++)
        pthread_join(pool->threads[i], NULL);
    pthread_cond_destroy(&(pool->done));
    pthread_cond_destroy(&(pool->notify));
    pthread_mutex_destroy(&(pool->lock));
    free(pool->threads);
    free(pool->queue);
    free(pool);
    return 0;
}
int threadpool_destroy(threadpool_t* pool) {
    return threadpool_destroy_timeout(pool, -1);
}
