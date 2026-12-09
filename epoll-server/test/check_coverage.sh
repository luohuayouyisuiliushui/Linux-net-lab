#!/bin/sh
# 行覆盖率门槛：用 gcov 统计 src/*.cpp 的实现层行覆盖率，低于门槛直接退出 1。
# 用法: sh test/check_coverage.sh [BUILD_DIR] [MIN_PERCENT]
#
# 只统计 src/ 下的实现文件：头文件里的模板/内联代码会被多个 TU 重复计数，
# 混进来会让整体数字虚高，也不便定位"哪一块实现没被测到"。
set -u

BUILD=${1:-build-cov}
MIN=${2:-70}
cd "$(dirname "$0")/.." || exit 1

if [ ! -d "$BUILD" ]; then
    echo "缺少构建目录 $BUILD（先跑 make coverage）" >&2
    exit 1
fi

ROOT=$(pwd)
# gcov 会在当前目录生成几十个 .gcov 明细；放进临时目录，跑完即删，不污染源码树。
GCOV_DIR=$(mktemp -d) || { echo "mktemp 失败" >&2; exit 1; }
trap 'rm -rf "$GCOV_DIR"' EXIT INT TERM

( cd "$GCOV_DIR" && gcov -o "$ROOT/$BUILD" "$ROOT"/src/*.cpp ) 2>/dev/null | awk -v min="$MIN" '
/^File / {
    file = $0
    sub(/^File /, "", file)
    gsub(/'\''/, "", file)
    sub(/.*\/src\//, "src/", file)
}
/Lines executed:/ {
    if (file ~ /src\//) {
        pct = $0; sub(/.*executed:/, "", pct); sub(/%.*/, "", pct)
        n = $0;   sub(/.*% of /, "", n)
        hit += pct * n / 100.0
        total += n
        printf "  %-24s %6.2f%%  %d 行\n", file, pct, n
    }
}
END {
    if (total == 0) {
        print "没有采集到覆盖率数据" > "/dev/stderr"
        exit 1
    }
    got = hit * 100.0 / total
    printf "实现层行覆盖率合计: %.2f%%（共 %d 行），门槛 %.0f%%\n", got, total, min
    if (got < min) exit 1
    exit 0
}'
