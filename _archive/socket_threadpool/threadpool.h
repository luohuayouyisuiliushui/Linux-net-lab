#ifndef THREADPOOL_H
#define THREADPOOL_H

#include <pthread.h>

// 1. 单个任务结构体：函数指针 + 参数指针
typedef struct {
    void (*function)(void *arg); // 任务要执行的函数
    void *arg;                   // 传给该函数的参数
} task_t;

// 2. 线程池核心结构体（本质是一个“线程安全的生产者-消费者环形队列”）
typedef struct {
    pthread_mutex_t lock;        // 互斥锁：保护下面所有队列和状态变量
    pthread_cond_t  notify;      // 条件变量：队列有新任务或要销毁时，唤醒睡眠的工作线程

    pthread_t *threads;          // 线程 ID 数组
    task_t    *queue;            // 任务环形队列（数组实现）

    int thread_count;            // 线程总数
    int queue_capacity;          // 队列最大容量
    int head;                    // 队头索引（消费者取任务的位置）
    int tail;                    // 队尾索引（生产者放任务的位置）
    int count;                   // 当前队列里排队中的任务数

    int shutdown;                // 退出标志：0 运行中，1 准备优雅退出
} threadpool_t;

// 对外暴露的 3 个核心 API
threadpool_t *threadpool_create(int thread_count, int queue_capacity);
int threadpool_add(threadpool_t *pool, void (*function)(void *), void *arg);
int threadpool_destroy(threadpool_t *pool);

#endif