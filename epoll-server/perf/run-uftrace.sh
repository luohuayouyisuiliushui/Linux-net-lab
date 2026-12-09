#!/usr/bin/env bash
# 在 WSL 原生盘复现 epoll-server 的 uftrace 调用层级与性能数据
# 用法:
#   bash perf/run-uftrace.sh                 # 默认 -O2，看真实性能
#   MODE=o0 bash perf/run-uftrace.sh         # -O0，看完整调用层级
# 说明: uftrace 的输出目录不能放在 /mnt/c（DrvFs 不支持 unix socket，
#       record 会报 "cannot create a communication channel"），所以先复制到 $HOME。
set -euo pipefail

SRC=${1:-/mnt/c/VMs/Shared/work/Linux-net-lab/epoll-server}
WORK=${WORK:-$HOME/work/epoll-server}
MODE=${MODE:-o2}
PORT=${PORT:-19100}

rm -rf "$WORK"
mkdir -p "$(dirname "$WORK")"
cp -a "$SRC" "$WORK"
cd "$WORK"
rm -rf build-prof build-dbg uftrace.data perf
mkdir -p perf

if [ "$MODE" = o0 ]; then
  FLAGS="-std=c++17 -g -O0 -pg -fno-omit-frame-pointer"
else
  FLAGS="-std=c++17 -g -O2 -pg -fno-omit-frame-pointer"
fi
make BUILD_DIR=build-prof CXXFLAGS="$FLAGS" LDFLAGS="-pg" all -j"$(nproc)" >/tmp/uftrace-build.log 2>&1

timeout -s INT 12 uftrace record -d uftrace.data --no-libcall \
        ./build-prof/epoll_server -p "$PORT" --idle-timeout 3 --timer-tick 2 \
        >/tmp/uftrace-server.log 2>&1 &
SRV=$!
sleep 2
./build-prof/test_client 127.0.0.1 "$PORT" seq 100 || true
./build-prof/test_client 127.0.0.1 "$PORT" pipeline 200 1 10 || true
wait "$SRV" || true

uftrace replay -d uftrace.data > perf/replay.txt
uftrace graph  -d uftrace.data > perf/graph.txt
uftrace report -d uftrace.data > perf/report.txt
uftrace dump --chrome -d uftrace.data > perf/trace.json
python3 "$SRC/perf/simplify_calltree.py" perf/replay.txt > "perf/call-tree-$MODE.txt"

cp -f perf/*.txt perf/trace.json "$SRC/perf/" 2>/dev/null || true
echo "done: $WORK/perf  ->  $SRC/perf"
