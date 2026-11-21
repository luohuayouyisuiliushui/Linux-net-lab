/* ============================================================
 * 206. 反转链表 —— 15 分钟闹钟盲敲
 * 规则：不看题解、不查以前代码。15 分钟到就停，没写完记"次日重来"。
 *
 * 开工第一行写本題最易错边界（写完再动脑）：
 *   最易错边界：________________________________________
 * ============================================================ */

#include <stdio.h>

struct ListNode {
    int val;
    struct ListNode *next;
};

/* 空文件盲敲区：不给提示，从零写 */
struct ListNode *reverseList(struct ListNode *head)
{
}

/* ---------- 验收区（不用改） ---------- */
static void print_list(struct ListNode *head)
{
    for (struct ListNode *p = head; p; p = p->next)
        printf("%d -> ", p->val);
    printf("NULL\n");
}

int main(void)
{
    struct ListNode n3 = {3, NULL}, n2 = {2, &n3}, n1 = {1, &n2};
    print_list(reverseList(&n1));
    print_list(reverseList(NULL));
    print_list(reverseList(&n3));
    return 0;
}
