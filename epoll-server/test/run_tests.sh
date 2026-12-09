#!/bin/sh
# 端到端测试：启动服务端 -> 跑 C++ 与 Python 两个客户端 -> 停止
# 用法: sh test/run_tests.sh [-p PORT] [BUILD_DIR]
#
# 三条硬约束（2026-12-09 修假绿）：
#   1. 端口被占时直接失败，绝不在别人的服务端上跑测试；
#   2. 自己启动的进程死掉就失败，并打印它的 stderr；
#   3. 结束时断言服务端 SIGTERM 后 exit 0，且等待有上限（不会挂死）。
set -u

PORT=""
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
SRV_EXIT=""
SERVER_STOPPED=0

if [ ! -x "$BIN" ] || [ ! -x "$CLIENT" ]; then
    echo "未找到 $BIN 或 $CLIENT，请先执行 make" >&2
    exit 1
fi

HAVE_PY=0
command -v python3 >/dev/null 2>&1 && HAVE_PY=1

# 没指定端口就随机挑一个空闲端口：固定 2222 时，上一轮没关干净的实例
# 会让这一轮静默测到旧二进制。
if [ -z "$PORT" ]; then
    if [ $HAVE_PY -eq 1 ]; then
        PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
    else
        PORT=2222
    fi
fi

port_is_free() {
    python3 - "$1" <<'PY'
import socket, sys
s = socket.socket()
s.settimeout(0.3)
try:
    rc = s.connect_ex(("127.0.0.1", int(sys.argv[1])))
finally:
    s.close()
sys.exit(0 if rc != 0 else 1)
PY
}

if [ $HAVE_PY -eq 1 ] && ! port_is_free "$PORT"; then
    echo "端口 $PORT 已被占用：拒绝在别人的服务端上跑测试（换 -p，或先关掉占用者）" >&2
    exit 1
fi

stop_server() {
    [ "$SERVER_STOPPED" -eq 1 ] && return 0
    SERVER_STOPPED=1
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    i=0
    while kill -0 "$SERVER_PID" 2>/dev/null; do
        i=$((i + 1))
        if [ $i -ge 50 ]; then
            echo "服务端 5 秒内未退出，强制 KILL" >&2
            kill -KILL "$SERVER_PID" 2>/dev/null || true
            break
        fi
        sleep 0.1
    done
    wait "$SERVER_PID" 2>/dev/null
    SRV_EXIT=$?
}

mkdir -p "$LOG_DIR"
"$BIN" -a 127.0.0.1 -p "$PORT" > "$LOG_DIR/server.log" 2> "$LOG_DIR/server.err.log" &
SERVER_PID=$!
trap 'stop_server' EXIT INT TERM

# 等待端口就绪；每一轮都先确认自己启动的进程还活着。
i=0
while [ $i -lt 50 ]; do
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        echo "服务端启动失败（PID $SERVER_PID 已退出）：" >&2
        cat "$LOG_DIR/server.err.log" >&2
        exit 1
    fi
    if "$CLIENT" 127.0.0.1 "$PORT" ping >/dev/null 2>&1; then break; fi
    i=$((i + 1))
    sleep 0.1
done
if [ $i -ge 50 ]; then
    echo "服务端未在 5 秒内就绪，日志见 $LOG_DIR/server.err.log" >&2
    exit 1
fi
# 双保险：日志里的监听行必须是本次目标，防止端口上其实是别的实例。
if ! grep -q "监听 127.0.0.1:$PORT" "$LOG_DIR/server.log"; then
    echo "服务端日志未出现 127.0.0.1:$PORT 的监听行，测试对象不明，拒绝继续" >&2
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
expect_exit 0 "$BIN" --tcp-nodelay --stats-interval 1 --read-budget 64 --drain-ms 0 --global-send-budget 2000000 --dump-config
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
# 高水位下限 = 一帧大小（8 + kMaxBodyLen）。编译期上限可被 -D 覆盖，
# 所以从 --dump-config 读当前值，不把 1031 写死。
MAXBODY=$("$BIN" --dump-config 2>/dev/null | awk -F' = ' '/^kMaxBodyLen/{print $2}')
if [ -n "$MAXBODY" ]; then
    expect_exit 2 "$BIN" --high-water $((MAXBODY + 7))
fi
expect_exit 2 "$BIN" --bogus
expect_exit 2 "$BIN" --port
expect_exit 2 "$BIN" 2222 128

# --dump-config 打印的必须是启动时会生效的 max_connections（已按 RLIMIT 收敛）
if [ "$(ulimit -n)" != "unlimited" ]; then
    UL=$(ulimit -n)
    if [ "$UL" -lt 1000016 ]; then
        WANT=$((UL - 16))
        GOT=$("$BIN" --max-conn 1000000 --dump-config 2>/dev/null | awk -F' = ' '/^max_connections/{print $2}')
        if [ "$GOT" != "$WANT" ]; then
            echo "  FAIL: --dump-config max_connections=$GOT，期望 $WANT（RLIMIT_NOFILE=$UL - 16）" >&2
            fail=1
        else
            echo "  ok: --dump-config max_connections 按 RLIMIT 收敛为 $GOT"
        fi
    fi
fi

# --dump-config 必须把 drain-ms 的当前值打印出来（0 = 停机不排空）
DRAIN=$("$BIN" --drain-ms 0 --dump-config 2>/dev/null | awk -F' = ' '/^drain_ms/{print $2}')
if [ "$DRAIN" != "0" ]; then
    echo "  FAIL: --dump-config drain_ms=$DRAIN，期望 0" >&2
    fail=1
else
    echo "  ok: --dump-config drain_ms 随 --drain-ms 变化"
fi
GBUDGET=$("$BIN" --global-send-budget 2000000 --dump-config 2>/dev/null | awk -F' = ' '/^global_send_budget/{print $2}')
if [ "$GBUDGET" != "2000000" ]; then
    echo "  FAIL: --dump-config global_send_budget=$GBUDGET，期望 2000000" >&2
    fail=1
else
    echo "  ok: --dump-config global_send_budget 随 --global-send-budget 变化"
fi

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

# 只有 ASan 构建的日志里才可能出现 sanitizer 字符串；普通构建做这项检查是假闸门。
case "$BUILD" in
    *asan*)
        if grep -q "AddressSanitizer\|LeakSanitizer\|runtime error" "$LOG_DIR/server.err.log" "$LOG_DIR/server.log" 2>/dev/null; then
            echo "服务端日志发现 sanitizer 报错：" >&2
            grep -A5 "AddressSanitizer\|LeakSanitizer\|runtime error" "$LOG_DIR/server.err.log" "$LOG_DIR/server.log" >&2
            fail=1
        fi
        ;;
    *)
        echo "跳过 sanitizer 日志检查：$BUILD 不是 ASan 构建（用 make test-asan）"
        ;;
esac

stop_server
if [ -n "$SRV_EXIT" ] && [ "$SRV_EXIT" -ne 0 ]; then
    echo "服务端退出码 $SRV_EXIT（期望 0）" >&2
    fail=1
fi

if [ $fail -ne 0 ]; then
    echo "测试失败，服务端日志: $LOG_DIR/server.log" >&2
    exit 1
fi
echo "全部用例通过"
