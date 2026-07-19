/*
 * null_deref.c — 空指针崩溃实验
 *
 * 场景：模拟"根据 ID 查找配置"，查找函数在找不到时返回 NULL，
 *       调用者未检查就直接解引用。
 *
 * 练习目标：
 *   1. gcc -g -O0 编译
 *   2. gdb 运行 → 崩溃 → bt → frame N → print 定位根因
 *   3. 修复后重新测试
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct conn_cfg {
    int id;
    char ip[16];
    int port;
    int timeout_ms;
};

static struct conn_cfg *find_cfg(int id) {
    static struct conn_cfg cfgs[] = {
        {1, "10.0.0.1", 8080, 3000},
        {2, "10.0.0.2", 8081, 5000},
    };
    if(id == 0) {
        return NULL;
    }
    for(int i = 0; i < 2; i++) {
        if(cfgs[i].id == id) {
            return &cfgs[i];
        }
    }
    return NULL;
}
static int establish_conn(int id) {
    struct conn_cfg *cfg = find_cfg(id);
    if (cfg == NULL) {
        fprintf(stderr, "Error: no config for id=%d\n", id);
        return -1;
    }
    if (cfg == NULL) {
        fprintf(stderr, "Error: no config for id=%d\n", id);
        return -1;
    }
    printf("Connection to %s:%d (timeout=%d)...\n", cfg->ip, cfg->port, cfg->timeout_ms);
    return 0;
}
static int start_service(void) {
    int ids[] = {1, 2, 3};
    for (int i = 0;i < 3;i++) {
        printf("Processing id=%d\n", ids[i]);
        establish_conn(ids[i]);
    }
    return 0;
}
int main(void) {
    printf("=== Network Service Starting ===\n");
    int ret = start_service();
    printf("=== Service Started (ret=%d) ===\n", ret);
    return 0;
}