#ifndef THREADPOOL_H
#define THREADPOOL_H
#include <pthread.h>

/* 契约：
 * 1. worker 只在"回到循环顶部"时才检查 shutdown，所以任务函数必须能返回。
 *    任务里如果有无界阻塞（recv/read/锁），由调用方负责让它可被打断；
 *    库不提供强制终止线程的手段。
 * 2. add 在进入关闭流程后返回 -1，任务交给调用方自己释放。
 * 3. 同一时刻只允许一个线程调用 destroy / destroy_timeout。
 */

typedef struct{
    void (*function)(void* arg);
    void* arg;
} task_t;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t notify;
    pthread_cond_t done;     /* live 归零时通知正在销毁的人 */
    pthread_t* threads;
    task_t* queue;
    int thread_count;        /* 创建成功的线程数，创建后不再变化 */
    int queue_capacity;
    int head;
    int tail;
    int count;               /* 排队中的任务数（不含正在执行的） */
    int shutdown;            /* 1 = 不再接受新任务，worker 排空后退出 */
    int live;                /* 还活着的 worker 数，归零才能释放池 */
} threadpool_t;

threadpool_t* threadpool_create(int thread_count, int queue_capacity);
int threadpool_add(threadpool_t* pool, void (*function)(void* arg), void* arg);

/* 返回 0  = 所有 worker 已退出，池已释放
 * 返回 -2 = 超时，还有任务没返回；池未释放，可以稍后再试
 * 返回 -1 = 参数错误，或从 worker 内部销毁自己的池
 * timeout_ms < 0 表示无限等（就是 threadpool_destroy 的行为） */
int threadpool_destroy_timeout(threadpool_t* pool, int timeout_ms);
int threadpool_destroy(threadpool_t* pool);

/* 任务里可以轮询：非 0 表示池正在关闭，该尽快收工返回 */
int threadpool_is_closing(threadpool_t* pool);

#endif
