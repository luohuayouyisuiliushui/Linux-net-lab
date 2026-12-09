#!/bin/bash
# 统一基线重跑：三种模式 × 5 轮，固定配置，输出全部留档
# 目的：替换仓库里互相矛盾的四套 pipeline 读数（69,408 / 683,159 / 670,132 / 230,488）
set -u
cd /mnt/c/VMs/Shared/work/Linux-net-lab/epoll-server || exit 1

OUT=perf/baseline-20261209.txt
PORT=19188

{
echo "================================================================"
echo " epoll-server 统一基线重跑"
echo " 日期      $(date '+%Y-%m-%d %H:%M:%S')"
echo " 版本      $(git -C /mnt/c/VMs/Shared/work/Linux-net-lab rev-parse --short HEAD)"
echo " 内核      $(uname -sr)"
echo " 编译器    $(g++ --version | head -1)"
echo " CPU       $(nproc) 核"
echo " 口径      服务端单线程；客户端同机 loopback；每模式连跑 5 轮，输出原样保留"
echo " 注意      C++ 与 Python 的 concurrent 参数顺序相反："
echo "           C++    concurrent <total> <conns> <batch>"
echo "           Python concurrent <conns> <loops> <batch>"
echo "================================================================"
} > "$OUT"

echo "" >> "$OUT"
echo "--- 1. 构建（-Wall -Wextra，统计 warning/error）---" >> "$OUT"
make clean >/dev/null 2>&1
BUILD_LOG=$(mktemp)
make -j4 > "$BUILD_LOG" 2>&1
echo "warning 计数 = $(grep -ci 'warning' "$BUILD_LOG")" >> "$OUT"
echo "error   计数 = $(grep -ci 'error'   "$BUILD_LOG")" >> "$OUT"
rm -f "$BUILD_LOG"

echo "" >> "$OUT"
echo "--- 2. 单元测试（Buffer / FrameCodec）---" >> "$OUT"
./build/test_client unit >> "$OUT" 2>&1

echo "" >> "$OUT"
echo "--- 3. 启动服务端 port=$PORT ---" >> "$OUT"
mkdir -p logs
./build/epoll_server -p "$PORT" > logs/baseline-server.log 2>&1 &
SRV=$!
sleep 2
if ! kill -0 "$SRV" 2>/dev/null; then
  echo "服务端启动失败，见 logs/baseline-server.log" >> "$OUT"
  exit 1
fi

echo "" >> "$OUT"
echo "--- 4. seq：单连接一问一答，5000 请求 × 5 轮 ---" >> "$OUT"
for r in 1 2 3 4 5; do
  echo "" >> "$OUT"
  echo "### seq 第 $r 轮" >> "$OUT"
  ./build/test_client 127.0.0.1 "$PORT" seq 5000 >> "$OUT" 2>&1
done

echo "" >> "$OUT"
echo "--- 5. pipeline：单连接连发后统一收，10000 请求 × 5 轮 ---" >> "$OUT"
for r in 1 2 3 4 5; do
  echo "" >> "$OUT"
  echo "### pipeline 第 $r 轮" >> "$OUT"
  ./build/test_client 127.0.0.1 "$PORT" pipeline 10000 >> "$OUT" 2>&1
done

echo "" >> "$OUT"
echo "--- 6. concurrent：50 连接 × 100 loops × 4 batch = 20000 请求 × 5 轮 ---" >> "$OUT"
for r in 1 2 3 4 5; do
  echo "" >> "$OUT"
  echo "### concurrent 第 $r 轮" >> "$OUT"
  ./build/test_client 127.0.0.1 "$PORT" concurrent 20000 50 4 >> "$OUT" 2>&1
done

echo "" >> "$OUT"
echo "--- 7. 服务端内存峰值（终止前采样）---" >> "$OUT"
grep -E 'VmHWM|VmRSS' "/proc/$SRV/status" >> "$OUT" 2>&1 || echo "（取不到 /proc 读数）" >> "$OUT"

kill -TERM "$SRV" 2>/dev/null
wait "$SRV" 2>/dev/null

echo "" >> "$OUT"
echo "--- 8. sanitizer 检查 ---" >> "$OUT"
# 基线脚本用的是普通 build，日志里永远不会出现 sanitizer 字符串；
# 在这里 grep 等于假闸门。ASan 走 make test-asan。
echo "sanitizer 检查   = 跳过（普通 build；用 make test-asan 跑 ASan/UBSan/LSan）" >> "$OUT"
echo "高水位告警计数 = $(grep -c '高水位' logs/baseline-server.log)" >> "$OUT"

echo "" >> "$OUT"
echo "DONE $(date '+%H:%M:%S')" >> "$OUT"
echo "DONE"
