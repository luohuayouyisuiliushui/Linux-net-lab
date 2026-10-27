#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
static void *work(void *arg) {
    int *value = arg;
    sleep(1);
    printf("work reads value : %d.\n", *value);
    return NULL;
}
static pthread_t start_bad(void) {
    pthread_t tid;
    int value = 42;
    pthread_create(&tid, NULL, work, &value);
    return tid;
}

int main(void) {
    pthread_t tid = start_bad();
    pthread_join(tid, NULL);
    return 0;
}