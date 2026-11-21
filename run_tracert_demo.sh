#!/bin/bash
# ============================================================
# 一键：建拓扑 + 编译 + 跑 tracert 演示
#   sudo ./run_tracert_demo.sh            默认每跳 3 条时间记录
#   sudo ./run_tracert_demo.sh -n 5       每跳 5 条
# ============================================================
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
N=${1:-}
if [ "$N" = "-n" ]; then N=$2; else N=3; fi

echo "----- 1. 编译 -----"
gcc -O2 -Wall -o /tmp/te "$HERE/tracert_epoll_mini.c"
echo "编译完成"

echo "----- 2. 搭建多跳拓扑 -----"
"$HERE/setup_multi_hop_lab.sh" >/dev/null
echo "拓扑就绪: ns_a -> r1 -> r2 -> ns_tgt"

echo "----- 3. 运行 tracert -----"
echo
ip netns exec ns_a /tmp/te -n "$N" 10.0.3.2
echo
echo "提示：清理拓扑用 sudo $HERE/setup_multi_hop_lab.sh clean"
