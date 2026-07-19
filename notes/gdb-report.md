# gdb 调试记录：空指针崩溃

## 现象
id=3 时程序段错误

## 定位过程
1. gdb run → 崩溃在 null_deref.c:40
2. 行内可见 cfg->ip，cfg 为空
3. print cfg → (struct conn_cfg *) 0x0
4. list 确认 find_cfg(3) 循环结束返回 NULL

## 修复
在 establish_conn 中加 if (cfg == NULL) return -1;

## 验证
修复后 gcc 重新编译运行，三个 id 均正常退出
