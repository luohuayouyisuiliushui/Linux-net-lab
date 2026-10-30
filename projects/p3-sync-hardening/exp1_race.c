/* 实验 1：不用锁造丢更新，用 TSan 抓出来
 *
 * 现象：8 个线程各 +100 万次，最后 counter 小于 800 万。
 * 原因：counter++ 是"读-改-写"三步，两步之间别人也读了旧值。
 *
 * 编译：
 *   普通（看数值变少）:  gcc -Wall -Wextra -g -O1 exp1_race.c -o exp1 -lpthread
 *   抓竞态:              gcc -fsanitize=thread -g -O1 exp1_race.c -o exp1_tsan -lpthread
 *   修复版:              gcc -DFIX -Wall -Wextra -g -O1 exp1_race.c -o exp1_fix -lpthread
 */
#include <pthread.h>
#include <stdio.h>

#define NTHREADS 8
#define NITERS   1000000L

static long counter = 0;            /* 共享变量，无保护 */

#ifdef FIX
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
#endif

static void* worker(void* arg) {
    (void)arg;
    for(long i = 0; i < NITERS; i++) {
#ifdef FIX
        pthread_mutex_lock(&lock);
        counter++;
        pthread_mutex_unlock(&lock);
#else
        counter++;                  /* ← 竞态点：这一行不是原子的 */
#endif
    }
    return NULL;
}

int main(void) {
    pthread_t t[NTHREADS];
    for(int i = 0; i < NTHREADS; i++)
        pthread_create(&t[i], NULL, worker, NULL);
    for(int i = 0; i < NTHREADS; i++)
        pthread_join(t[i], NULL);

    long expect = NTHREADS * NITERS;
    printf("expect = %ld\n", expect);
    printf("actual = %ld\n", counter);
    printf("lost   = %ld\n", expect - counter);
    printf("%s\n", counter == expect ? "PASS" : "FAIL: 丢了更新");
    return 0;
}
