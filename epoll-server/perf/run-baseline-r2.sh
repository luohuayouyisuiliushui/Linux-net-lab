#!/bin/bash
# 基线补跑：修正 concurrent 参数 + pipeline 拉长测量窗口
# 上一轮两个问题：
#   1. concurrent 100 50 4 -> per_conn=2, loops=max(1, 2/4)=1, planned=50*1*4=200（应为 20000）
#      正确传法：concurrent <total> <conns> <batch>，且 total/conns/batch 要能整除
#   2. pipeline 10000 帧耗时仅 0.011s，WSL 调度抖动放大成 4-5 倍差异（199,938 vs 930,294）
#      改用 --high-water 0 + 200000 帧，把窗口拉到 0.2s 量级
set -u
cd /mnt/c/VMs/Shared/work/Linux-net-lab/epoll-server || exit 1

OUT=perf/baseline-20261209-r2.txt
PORT=19189

{
echo "================================================================"
echo " epoll-server 基线补跑（修正参数 + 拉长窗口）"
echo " 日期      $(date '+%Y-%m-%d %H:%M:%S')"
echo " 版本      $(git -C /mnt/c/VMs/Shared/work/Linux-net-lab rev-parse --short HEAD)"
echo " 内核      $(uname -sr) / $(g++ --version | head -1) / $(nproc) 核"
echo "================================================================"
} > "$OUT"

mkdir -p logs
# high-water 0：pipeline 大批量时关闭慢客户端断开保护，否则 4MB 积压会被主动断连
./build/epoll_server -p "$PORT" --high-water 0 > logs/baseline-r2-server.log 2>&1 &
SRV=$!
sleep 2
if ! kill -0 "$SRV" 2>/dev/null; then
  echo "服务端启动失败" >> "$OUT"
  exit 1
fi

echo "" >> "$OUT"
echo "--- A. concurrent：total=20000 conns=50 batch=4 -> planned=50*100*4=20000 ---" >> "$OUT"
echo "    （上一轮误传 100 50 4，loops 被截成 1，只跑了 200 请求）" >> "$OUT"
for r in 1 2 3 4 5; do
  echo "" >> "$OUT"
  echo "### concurrent 第 $r 轮" >> "$OUT"
  ./build/test_client 127.0.0.1 "$PORT" concurrent 20000 50 4 >> "$OUT" 2>&1
done

echo "" >> "$OUT"
echo "--- B. pipeline：200000 帧 × 5 轮（--high-water 0，窗口约 0.2s）---" >> "$OUT"
for r in 1 2 3 4 5; do
  echo "" >> "$OUT"
  echo "### pipeline 第 $r 轮" >> "$OUT"
  ./build/test_client 127.0.0.1 "$PORT" pipeline 200000 >> "$OUT" 2>&1
done

echo "" >> "$OUT"
echo "--- C. 服务端内存峰值 ---" >> "$OUT"
grep -E 'VmHWM|VmRSS' "/proc/$SRV/status" >> "$OUT" 2>&1 || echo "（取不到）" >> "$OUT"

kill -TERM "$SRV" 2>/dev/null
wait "$SRV" 2>/dev/null

echo "" >> "$OUT"
echo "--- D. sanitizer / 高水位检查 ---" >> "$OUT"
# 普通 build 的日志里不会有 sanitizer 字符串，grep 它等于假闸门；ASan 走 make test-asan。
echo "sanitizer 检查 = 跳过（普通 build；用 make test-asan 跑 ASan/UBSan/LSan）" >> "$OUT"
echo "高水位告警   = $(grep -c '高水位' logs/baseline-r2-server.log)" >> "$OUT"

echo "" >> "$OUT"
echo "DONE $(date '+%H:%M:%S')" >> "$OUT"
echo "DONE"
