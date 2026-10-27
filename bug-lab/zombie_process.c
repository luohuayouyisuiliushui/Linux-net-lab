#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>
#include <stdlib.h>
int main(void) {
    pid_t pid = fork();
    if(pid == 0) {
        printf("Child process , exit.\n");
        return 0;
    } else if(pid < 0) {
        perror("fork");
        exit(EXIT_FAILURE);
    } else {
        printf("Parent process.\n");
        sleep(100);
        printf("Parent process exit, zombie was restored by init.\n");
    } 
    return 0;
}