// #include <stdlib.h>
// #include <stdio.h>
// int main (void) {
//     int *arr;
//     arr = (int *)malloc(10 * sizeof(int));
//     for(int i = 0; i < 10; i++) {
//         arr[i] = i;
//         printf("第%d个值是%d\n", i + 1, arr[i]);
//     }
//     free(arr);
//     return 0;
// }

#include <stdlib.h>
#include <stdio.h>
int main (void) {
    int *arr;
    arr = (int *)malloc(5 * sizeof(int)); // 申请了 20 字节
    for(int i = 0; i < 10; i++) {
        arr[i] = i;        // i 从 0 写到 9
        printf("第%d个值是%d\n", i + 1, arr[i]);
    }
    return 0;
}