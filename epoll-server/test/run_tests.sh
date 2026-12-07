#!/bin/sh
# 端到端测试：启动服务端 -> 跑 C++ 与 Python 两个客户端 -> 停止
# 用法: sh test/run_tests.sh [-p PORT] [BUILD_DIR]
set -u

PORT=2222
BUILD=build
while [ $# -gt 0 ]; do
    case "$1" in
        -p) PORT=$2; shift 2 ;;
        *)  BUILD=$1; shift ;;
    esac
done

BIN="$BUILD/epoll_server"
CLIENT="$BUILD/test_client"
PYCLIENT=test/test_client.py
LOG_DIR=logs

if [ ! -x "$BIN" ] || [ ! -x "$CLIENT" ]; then
    echo "未找到 $BIN 或 $CLIENT，请先执行 make" >&2
    exit 1
fi

HAVE_PY=0
command -v python3 >/dev/null 2>&1 && HAVE_PY=1

mkdir -p "$LOG_DIR"
"$BIN" -p "$PORT" > "$LOG_DIR/server.log" 2> "$LOG_DIR/server.err.log" &
SERVER_PID=$!
trap 'kill -TERM "$SERVER_PID" 2>/dev/null || true; wait "$SERVER_PID" 2>/dev/null || true' EXIT INT TERM

# 等待端口就绪
i=0
while [ $i -lt 50 ]; do
    if "$CLIENT" 127.0.0.1 "$PORT" ping >/dev/null 2>&1; then break; fi
    i=$((i + 1))
    sleep 0.1
done
if [ $i -ge 50 ]; then
    echo "服务端未在 5 秒内就绪，日志见 $LOG_DIR/server.err.log" >&2
    exit 1
fi

fail=0
run() {
    echo "=== $* ==="
    if ! "$@"; then
        echo "  -> 失败" >&2
        fail=1
    fi
}

# 命令行边界：选项表是解析 / --help / --dump-config 的唯一来源，这里防它退化
expect_exit() {
    want=$1; shift
    "$@" >/dev/null 2>&1
    got=$?
    if [ "$got" -ne "$want" ]; then
        echo "  FAIL: $* 期望 exit=$want 实得 $got" >&2
        fail=1
    else
        echo "  ok: $* -> $got"
    fi
}

echo "--- 命令行边界 ---"
expect_exit 0 "$BIN" --help
expect_exit 0 "$BIN" --version
expect_exit 0 "$BIN" --port 2401 --dump-config
expect_exit 0 "$BIN" --bind-addr 127.0.0.1 --dump-config
expect_exit 0 "$BIN" --verbose --high-water 0 --idle-timeout 0 --dump-config
expect_exit 2 "$BIN" --bind-addr 999.1.1.1
expect_exit 2 "$BIN" --bind-addr localhost
expect_exit 2 "$BIN" --bind-addr
expect_exit 1 "$BIN" --port 2402 --bind-addr 192.0.2.1   # TEST-NET-1，本机没有这个地址，bind 必须失败
expect_exit 2 "$BIN" --port 0
expect_exit 2 "$BIN" --port abc
expect_exit 2 "$BIN" --port 70000
expect_exit 2 "$BIN" --port -5
expect_exit 2 "$BIN" --max-conn 1000001
expect_exit 2 "$BIN" --timer-tick 0
expect_exit 2 "$BIN" --bogus
expect_exit 2 "$BIN" --port
expect_exit 2 "$BIN" 2222 128

echo "--- C++ 客户端 ---"
run "$CLIENT" 127.0.0.1 "$PORT" edge
run "$CLIENT" 127.0.0.1 "$PORT" seq 300
run "$CLIENT" 127.0.0.1 "$PORT" pipeline 500
run "$CLIENT" 127.0.0.1 "$PORT" concurrent 300 10 10

if [ $HAVE_PY -eq 1 ]; then
    echo "--- Python 客户端 ---"
    run python3 "$PYCLIENT" 127.0.0.1 "$PORT" edge
    run python3 "$PYCLIENT" 127.0.0.1 "$PORT" seq 300
    run python3 "$PYCLIENT" 127.0.0.1 "$PORT" pipeline 500
    run python3 "$PYCLIENT" 127.0.0.1 "$PORT" concurrent 20 10 10
else
    echo "跳过 Python 用例（未安装 python3）"
fi

# 检查服务端日志里是否有非预期错误
if grep -q "AddressSanitizer\|runtime error" "$LOG_DIR/server.err.log" 2>/dev/null; then
    echo "服务端日志发现 sanitizer 报错：" >&2
    grep -A5 "AddressSanitizer\|runtime error" "$LOG_DIR/server.err.log" >&2
    fail=1
fi

if [ $fail -ne 0 ]; then
    echo "测试失败，服务端日志: $LOG_DIR/server.log" >&2
    exit 1
fi
echo "全部用例通过"
