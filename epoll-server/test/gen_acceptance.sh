#!/bin/bash
# 封板验收产物生成：对应当前 HEAD，一次跑完 unit/matrix/test/overload/asan/coverage
# 用 make 目标串起，避免直接调 build-asan/test_client 时目录尚未生成
set -u
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1

OUT=test/acceptance-20261209.log
VERSION=$(git -C "$(dirname "$ROOT")" rev-parse --short HEAD)
TAG=$(git -C "$(dirname "$ROOT")" describe --tags --always 2>/dev/null)

{
echo "================================================================"
echo " epoll-server 封板验收记录"
echo " 日期      $(date '+%Y-%m-%d %H:%M:%S %Z')"
echo " 版本      $VERSION ($TAG)"
echo " 环境      $(uname -sr) / $(g++ --version | head -1) / $(nproc) 核 / ulimit -n $(ulimit -n)"
echo " 说明      以下为本次实际执行输出；覆盖 unit / unit-matrix / test / test-overload / test-asan / coverage"
echo "================================================================"
echo

echo "--- 1. 构建（清零后全量重建）---"
make clean >/dev/null 2>&1
make -j8 2>&1 | tee /tmp/acc-build.log | tail -3
echo "warning=$(grep -ci warning /tmp/acc-build.log) error=$(grep -ci error /tmp/acc-build.log)"

echo; echo "--- 2. 单元测试 ---"
make unit 2>&1 | tail -3

echo; echo "--- 3. 编译期上限矩阵 64 / 1024 / 65535 ---"
make unit-matrix 2>&1 | grep -E '^===|断言|UNIT-TEST|SKIP'

echo; echo "--- 4. 端到端（C++ + Python 四模式 + 命令行边界）---"
make test 2>&1 | tail -6

echo; echo "--- 5. 过载 / 背压 / 停机 / EMFILE / 全局预算 ---"
make test-overload 2>&1 | tail -8

echo; echo "--- 6. ASan + UBSan + LSan ---"
make test-asan 2>&1 | tail -4

echo; echo "--- 7. 覆盖率门槛 ---"
make coverage 2>&1 | tail -8
} > "$OUT" 2>&1

echo "ACCEPTANCE=$ROOT/$OUT"
