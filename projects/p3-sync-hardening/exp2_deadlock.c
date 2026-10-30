/* 实验 2：两把锁反序获取 —— 必死锁
 *
 * 线程 A: lock(a) → sleep → lock(b)
 * 线程 B: lock(b) → sleep → lock(a)
 * 睡那一下是为了让两边都先拿到第一把，之后互相等对方手里那把。
 *
 * 跑起来会停在那里不动。这时候开另一个终端：
 *   gdb -p $(pgrep -n exp2)
 *   (gdb) info threads
 *   (gdb) thread apply all bt
 * 看两个线程各停在哪一行、各持有哪把锁、在等哪把锁。
 * 退出 gdb 后 Ctrl-C 结束进程。
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <time.h>

static pthread_mutex_t a = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t b = PTHREAD_MUTEX_INITIALIZER;

static void sleep_ms(long ms) {
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void* thread1(void* arg) {
    (void)arg;
    pthread_mutex_lock(&a);
    printf("[T1] 拿到 a\n");
    sleep_ms(200);                  /* 让 T2 有机会拿到 b */
    printf("[T1] 等 b ...\n");
    pthread_mutex_lock(&b);         /* ← 卡在这里 */
    printf("[T1] 拿到 b\n");
    pthread_mutex_unlock(&b);
    pthread_mutex_unlock(&a);
    return NULL;
}

static void* thread2(void* arg) {
    (void)arg;
    pthread_mutex_lock(&b);
    printf("[T2] 拿到 b\n");
    sleep_ms(200);
    printf("[T2] 等 a ...\n");
    pthread_mutex_lock(&a);         /* ← 卡在这里 */
    printf("[T2] 拿到 a\n");
    pthread_mutex_unlock(&a);
    pthread_mutex_unlock(&b);
    return NULL;
}

int main(void) {
    pthread_t t1, t2;
    pthread_create(&t1, NULL, thread1, NULL);
    pthread_create(&t2, NULL, thread2, NULL);
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
    printf("不可能打印这一行\n");
    return 0;
}
