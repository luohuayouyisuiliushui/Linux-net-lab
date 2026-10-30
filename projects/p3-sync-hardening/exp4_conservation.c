/* 实验 4：多生产者多消费者守恒
 *
 * 4 个生产者 x 5000 条，3 个消费者，队列容量 8。
 * 跑 100 轮，每一轮都必须满足：生产总数 == 消费总数 == 收到的和。
 * 另外校验"每条消息恰好被消费一次"：生产者发的是全局递增序号，
 * 消费者把收到的序号打点进位图，最后一格都不能少、不能重。
 *
 * 编译：
 *   gcc -Wall -Wextra -g -O1 exp4_conservation.c queue.c -o exp4 -lpthread
 *   gcc -fsanitize=thread -g -O1 exp4_conservation.c queue.c -o exp4_tsan -lpthread
 */
#include "queue.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NPROD   4
#define NCONS   3
#define PER     5000
#define TOTAL   (NPROD * PER)
#define ROUNDS  100

static queue_t q;
static unsigned char seen[TOTAL];        /* 只被 main 在最后读，consumer 写不同下标 */
static pthread_mutex_t seen_lock = PTHREAD_MUTEX_INITIALIZER;

static void* producer(void* arg) {
    long base = (long)arg * PER;
    for(long i = 0; i < PER; i++) {
        if(queue_push(&q, (int)(base + i)) != 0) {
            fprintf(stderr, "push 失败\n");
            return (void*)1;
        }
    }
    return NULL;
}

static long consumed;

static void* consumer(void* arg) {
    (void)arg;
    int v;
    long local = 0;
    while(queue_pop(&q, &v) == 0) {
        if(v < 0 || v >= TOTAL) {
            fprintf(stderr, "越界值 %d\n", v);
            return (void*)1;
        }
        pthread_mutex_lock(&seen_lock);
        if(seen[v]) fprintf(stderr, "重复消费 %d\n", v);
        seen[v] = 1;
        pthread_mutex_unlock(&seen_lock);
        local++;
    }
    pthread_mutex_lock(&seen_lock);
    consumed += local;
    pthread_mutex_unlock(&seen_lock);
    return NULL;
}

int main(void) {
    for(int r = 0; r < ROUNDS; r++) {
        memset(seen, 0, sizeof(seen));
        consumed = 0;
        if(queue_init(&q, 8) != 0) { perror("queue_init"); return 1; }

        pthread_t p[NPROD], c[NCONS];
        for(long i = 0; i < NPROD; i++) pthread_create(&p[i], NULL, producer, (void*)i);
        for(int i = 0; i < NCONS; i++) pthread_create(&c[i], NULL, consumer, NULL);

        for(int i = 0; i < NPROD; i++) pthread_join(p[i], NULL);
        queue_close(&q);                     /* 生产完了才关，消费者排空 */
        for(int i = 0; i < NCONS; i++) pthread_join(c[i], NULL);

        int missing = 0;
        for(int i = 0; i < TOTAL; i++) if(!seen[i]) missing++;

        if(consumed != TOTAL || missing != 0) {
            printf("round %d FAIL: consumed=%ld missing=%d\n", r, consumed, missing);
            queue_destroy(&q);
            return 1;
        }
        queue_destroy(&q);
    }
    printf("100 轮全过：%d 条 x 100 轮，不差一\n", TOTAL);
    return 0;
}
