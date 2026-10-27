#include <stdlib.h>
#include <stdio.h>
int main(void) {
    int *p = (int *)malloc(sizeof(int) * 3);
    for(int i = 0; i < 3; i++)
        scanf("%d", &p[i]);
    printf("%d\n", p[1]);
    free(p);
    printf("%d\n", p[2]);
    return 0;
}