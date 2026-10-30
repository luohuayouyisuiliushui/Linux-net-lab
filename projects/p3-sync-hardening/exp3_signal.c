/* 实验 3：条件变量不保存通知 —— while 不是 if
 *
 * 三个版本，靠宏选：
 *   默认            正确版：两个 cond + while 复查 + 关闭时 broadcast
 *   -DSPURIOUS      虚假唤醒版：while 换成 if，醒来不复查条件
 *   -DCLOSE_SIGNAL  丢唤醒版：关闭时用 signal 而不是 broadcast
 *
 * 编译：
 *   gcc -Wall -Wextra -g -O1 exp3_signal.c -o exp3      -lpthread
 *   gcc -Wall -Wextra -g -O1 -DSPURIOUS     exp3_signal.c -o exp3_if  -lpthread
 *   gcc -Wall -Wextra -g -O1 -DCLOSE_SIGNAL exp3_signal.c -o exp3_lost -lpthread
 *
 * 预期：
 *   默认版          稳定 PASS
 *   -DSPURIOUS      noise 线程乱广播，消费者用 if 不复查 → 反复"空手而归"，
 *                   统计到 spurious 次数 > 0 → FAIL
 *   -DCLOSE_SIGNAL  两个消费者都在等，关闭时只叫醒一个 → 另一个永久睡死，
 *                   3 秒看守线程报 FAIL
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define CAP     4
#define NITEM   20000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  not_empty = PTHREAD_COND_INITIALIZER;
static pthread_cond_t  not_full  = PTHREAD_COND_INITIALIZER;

static int slots[CAP];
static int head, tail, count, closed;
static long spurious_hits;

static void push(int v) {
    pthread_mutex_lock(&lock);
    while(count == CAP && !closed)
        pthread_cond_wait(&not_full, &lock);
    if(closed) { pthread_mutex_unlock(&lock); return; }
    slots[tail] = v;
    tail = (tail + 1) % CAP;
    count++;
    pthread_cond_signal(&not_empty);
    pthread_mutex_unlock(&lock);
}

/* 返回 0=取到一条，1=被虚假唤醒（空手），-1=已关闭且空 */
static int pop(int* out) {
    pthread_mutex_lock(&lock);
#ifdef SPURIOUS
    if(count == 0 && !closed)                  /* ← 错：醒来不复查条件 */
        pthread_cond_wait(&not_empty, &lock);
    if(count == 0 && !closed) {                /* 醒来才发现条件压根不成立 */
        spurious_hits++;
        pthread_mutex_unlock(&lock);
        return 1;
    }
#else
    while(count == 0 && !closed)               /* ← 对：醒来必须重新检查 */
        pthread_cond_wait(&not_empty, &lock);
#endif
    if(count == 0) {                           /* 只剩"已关闭且空" */
        pthread_mutex_unlock(&lock);
        return -1;
    }
    *out = slots[head];
    head = (head + 1) % CAP;
    count--;
    pthread_cond_signal(&not_full);
    pthread_mutex_unlock(&lock);
    return 0;
}

static void* producer(void* arg) {
    long base = (long)arg * NITEM;
    for(int i = 0; i < NITEM; i++) push((int)(base + i));
    return NULL;
}

static long total;
static pthread_mutex_t total_lock = PTHREAD_MUTEX_INITIALIZER;

static void* consumer(void* arg) {
    (void)arg;
    int v, r;
    while((r = pop(&v)) != -1) {
        if(r == 1) continue;                   /* 虚假唤醒，不算消费 */
        pthread_mutex_lock(&total_lock);
        total++;
        pthread_mutex_unlock(&total_lock);
    }
    return NULL;
}

#ifdef SPURIOUS
/* 假通知制造者：不管队列有没有数据，周期性广播 not_empty */
static void* noise(void* arg) {
    (void)arg;
    for(int i = 0; i < 3000; i++) {
        pthread_mutex_lock(&lock);
        pthread_cond_broadcast(&not_empty);
        pthread_mutex_unlock(&lock);
        usleep(200);
    }
    return NULL;
}
#endif

#ifdef CLOSE_SIGNAL
/* 看守：3 秒还没结束 = 有消费者永久睡死 */
static void* watchdog(void* arg) {
    (void)arg;
    sleep(3);
    printf("FAIL: 有消费者没被唤醒（关闭只用 signal，另一个永远睡下去）\n");
    fflush(NULL);
    _exit(2);
    return NULL;
}
#endif

int main(void) {
    pthread_t p1, p2, c1, c2;
    pthread_create(&p1, NULL, producer, (void*)0L);
    pthread_create(&p2, NULL, producer, (void*)1L);
    pthread_create(&c1, NULL, consumer, NULL);
    pthread_create(&c2, NULL, consumer, NULL);
#ifdef SPURIOUS
    pthread_t nz;
    pthread_create(&nz, NULL, noise, NULL);
#endif
#ifdef CLOSE_SIGNAL
    pthread_t wd;
    pthread_create(&wd, NULL, watchdog, NULL);
#endif

    pthread_join(p1, NULL);
    pthread_join(p2, NULL);
    usleep(200000);                 /* 让消费者都回到 wait 上，关闭路径才看得出差别 */

    pthread_mutex_lock(&lock);
    closed = 1;
#ifdef CLOSE_SIGNAL
    pthread_cond_signal(&not_empty);        /* ← 错：两个消费者只叫醒一个 */
#else
    pthread_cond_broadcast(&not_empty);     /* ← 对：所有等待者都要醒 */
#endif
    pthread_cond_broadcast(&not_full);
    pthread_mutex_unlock(&lock);

    pthread_join(c1, NULL);
    pthread_join(c2, NULL);

    long expect = 2L * NITEM;
    printf("expect = %ld\nactual = %ld\n", expect, total);
    printf("spurious wakeups = %ld\n", spurious_hits);
    int ok = (total == expect) && (spurious_hits == 0);
    if(total != expect)     printf("FAIL: 丢条/多条\n");
    else if(spurious_hits)  printf("FAIL: 出现虚假唤醒，说明 if 不复查条件\n");
    else                    printf("PASS\n");
    return ok ? 0 : 1;
}
