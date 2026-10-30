#include "queue.h"
#include <stdlib.h>

int queue_init(queue_t* q, int cap) {
    if(!q || cap <= 0) return -1;
    q->slots = (int*)malloc((size_t)cap * sizeof(int));
    if(!q->slots) return -1;
    q->cap = cap;
    q->head = q->tail = q->count = 0;
    q->closed = 0;
    if(pthread_mutex_init(&q->lock, NULL) != 0) {
        free(q->slots); q->slots = NULL; return -1;
    }
    if(pthread_cond_init(&q->not_empty, NULL) != 0) {
        pthread_mutex_destroy(&q->lock); free(q->slots); q->slots = NULL; return -1;
    }
    if(pthread_cond_init(&q->not_full, NULL) != 0) {
        pthread_cond_destroy(&q->not_empty);
        pthread_mutex_destroy(&q->lock);
        free(q->slots); q->slots = NULL;
        return -1;
    }
    return 0;
}

void queue_destroy(queue_t* q) {
    if(!q || !q->slots) return;
    pthread_cond_destroy(&q->not_full);
    pthread_cond_destroy(&q->not_empty);
    pthread_mutex_destroy(&q->lock);
    free(q->slots);
    q->slots = NULL;
}

int queue_push(queue_t* q, int value) {
    pthread_mutex_lock(&q->lock);
    while(!q->closed && q->count == q->cap)     /* 满：等别人腾位置 */
        pthread_cond_wait(&q->not_full, &q->lock);
    if(q->closed) {
        pthread_mutex_unlock(&q->lock);
        return -1;
    }
    q->slots[q->tail] = value;
    q->tail = (q->tail + 1) % q->cap;
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
    return 0;
}

int queue_pop(queue_t* q, int* out) {
    pthread_mutex_lock(&q->lock);
    while(q->count == 0 && !q->closed)          /* 空：等别人生产 */
        pthread_cond_wait(&q->not_empty, &q->lock);
    if(q->count == 0) {                         /* 只剩"已关闭且空"这一种可能 */
        pthread_mutex_unlock(&q->lock);
        return -1;
    }
    *out = q->slots[q->head];
    q->head = (q->head + 1) % q->cap;
    q->count--;
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->lock);
    return 0;
}

void queue_close(queue_t* q) {
    pthread_mutex_lock(&q->lock);
    q->closed = 1;
    pthread_cond_broadcast(&q->not_empty);
    pthread_cond_broadcast(&q->not_full);
    pthread_mutex_unlock(&q->lock);
}

int queue_count(queue_t* q) {
    pthread_mutex_lock(&q->lock);
    int c = q->count;
    pthread_mutex_unlock(&q->lock);
    return c;
}
