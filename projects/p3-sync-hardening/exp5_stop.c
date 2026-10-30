/* 实验 5：停止路径的四种情形，行为必须确定
 *
 *   A. 队列非空时 close  —— 排空再退出，已入队的一条都不能丢
 *   B. 队列空时 close    —— 阻塞中的消费者必须被唤醒并返回
 *   C. close 之后 push   —— 立刻返回 -1，不阻塞、不悄悄入队
 *   D. 队列满、生产者阻塞时 close —— 阻塞中的 push 也必须被唤醒并返回 -1
 *
 * 编译：
 *   gcc -Wall -Wextra -g -O1 exp5_stop.c queue.c -o exp5 -lpthread
 */
#include "queue.h"
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

#define CAP 4

static void* drain(void* arg) {
    queue_t* q = (queue_t*)arg;
    int v, got = 0;
    while(queue_pop(q, &v) == 0) got++;
    return (void*)(long)got;
}

typedef struct { queue_t* q; int value; int ret; } push_ctx_t;

static void* push_worker(void* arg) {
    push_ctx_t* c = (push_ctx_t*)arg;
    c->ret = queue_push(c->q, c->value);
    return NULL;
}

int main(void) {
    /* ---- A：非空时关闭，要求排空 ---- */
    {
        printf("A. 队列非空时 close\n");
        queue_t q;
        queue_init(&q, CAP);
        for(int i = 0; i < 3; i++) queue_push(&q, i);   /* 3 条残留 */

        pthread_t t;
        pthread_create(&t, NULL, drain, &q);
        usleep(100000);                                  /* 让它先进 pop 阻塞 */
        queue_close(&q);                                 /* 队列还有数据，但已关闭 */

        void* ret = NULL;
        pthread_join(t, &ret);
        long got = (long)ret;
        printf("  期望取到 3 条，实际 %ld —— %s\n\n", got, got == 3 ? "PASS" : "FAIL");
        queue_destroy(&q);
    }

    /* ---- B：空队列时关闭，消费者必须被唤醒 ---- */
    {
        printf("B. 队列空时 close\n");
        queue_t q;
        queue_init(&q, CAP);

        pthread_t t;
        pthread_create(&t, NULL, drain, &q);
        usleep(100000);
        queue_close(&q);

        void* ret = NULL;
        pthread_join(t, &ret);                           /* close 没唤醒就在这里永远卡住 */
        long got = (long)ret;
        printf("  消费者已退出（取到 %ld 条）—— %s\n\n", got, got == 0 ? "PASS" : "FAIL");
        queue_destroy(&q);
    }

    /* ---- C：关闭后 push 必须立刻失败 ---- */
    {
        printf("C. close 之后 push\n");
        queue_t q;
        queue_init(&q, CAP);
        queue_close(&q);

        int r = queue_push(&q, 42);                      /* 不能阻塞 */
        printf("  返回值 %d（期望 -1）—— %s\n", r, r == -1 ? "PASS" : "FAIL");
        int cnt = queue_count(&q);
        printf("  队列里应剩 0 条，实际 %d —— %s\n\n", cnt, cnt == 0 ? "PASS" : "FAIL");
        queue_destroy(&q);
    }

    /* ---- D：满队列时 close，阻塞中的 push 必须被唤醒 ---- */
    {
        printf("D. 队列满、生产者阻塞时 close\n");
        queue_t q;
        queue_init(&q, 2);
        queue_push(&q, 1);
        queue_push(&q, 2);                               /* 满了 */

        push_ctx_t ctx = { &q, 3, 123 };
        pthread_t pt;
        pthread_create(&pt, NULL, push_worker, &ctx);
        usleep(100000);                                  /* 让它阻塞在 not_full 上 */
        queue_close(&q);
        pthread_join(pt, NULL);                          /* close 没唤醒就永远卡住 */

        printf("  阻塞中的生产者返回值 %d（期望 -1）—— %s\n\n",
               ctx.ret, ctx.ret == -1 ? "PASS" : "FAIL");
        queue_destroy(&q);
    }

    return 0;
}
