#ifndef QUEUE_H
#define QUEUE_H
#include <pthread.h>

/* 有界队列：P3 五个实验共用的底座。
 * 和 P2 线程池里的队列是同一个东西，只是剥到只剩队列本身，
 * 好让每个实验都能单独盯着一种故障看。
 *
 * 契约：
 * 1. push 在队列满时阻塞等待，close 之后返回 -1（调用方自己释放数据）。
 * 2. pop 在队列空时阻塞等待；close 之后若还有残留数据，继续取，
 *    取空了才返回 -1。也就是"排空再退出"。
 * 3. close 可以重复调用。
 * 4. queue_destroy 要求没有线程还在用这个队列。 */

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t  not_empty;
    pthread_cond_t  not_full;
    int* slots;
    int  cap;
    int  head;
    int  tail;
    int  count;
    int  closed;
} queue_t;

int  queue_init(queue_t* q, int cap);
void queue_destroy(queue_t* q);

int  queue_push(queue_t* q, int value);   /* 0 = 入队，-1 = 已关闭 */
int  queue_pop(queue_t* q, int* out);     /* 0 = 取到，-1 = 已关闭且空 */

void queue_close(queue_t* q);
int  queue_count(queue_t* q);

#endif
