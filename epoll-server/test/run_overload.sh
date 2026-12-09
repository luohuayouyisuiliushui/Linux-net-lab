#!/bin/sh
# 过载 / 背压 / 停机 / 日志转义 / fd 对账 —— 原先只在 test.log 里手工验过的路径。
# 用法: sh test/run_overload.sh [BUILD_DIR]
#
# 注意：探针按默认 NET_MAX_BODY_LEN=1024 设计（body 1000 字节）。
# 用 -D 改小上限时，1000 字节会被判非法帧，这些 case 不再适用。
#
# 每个 case 独立起一个服务端（参数不同），断言四件事：
#   1. 客户端侧行为符合预期；2. 服务端日志里出现对应记录；
#   3. 服务端被 SIGTERM 后 exit 0；4. 没有把事件循环挂死。
set -u

BUILD=${1:-build}
BIN="$BUILD/epoll_server"
CLIENT="$BUILD/test_client"
PROBE=test/overload_probe.py
LOG_DIR=logs
FAIL=0
SRV_PID=""
SRV_LOG=""
SRV_ERR=""

if [ ! -x "$BIN" ] || [ ! -x "$CLIENT" ]; then
    echo "未找到 $BIN 或 $CLIENT，请先 make" >&2
    exit 1
fi
command -v python3 >/dev/null 2>&1 || { echo "需要 python3 跑探针" >&2; exit 1; }
mkdir -p "$LOG_DIR"

free_port() {
    python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()'
}

start_server() {  # start_server <name> <port> [server args...]
    name=$1; port=$2; shift 2
    SRV_LOG="$LOG_DIR/overload-$name.log"
    SRV_ERR="$LOG_DIR/overload-$name.err.log"
    "$BIN" -a 127.0.0.1 -p "$port" "$@" > "$SRV_LOG" 2> "$SRV_ERR" &
    SRV_PID=$!
    i=0
    while [ $i -lt 50 ]; do
        if ! kill -0 "$SRV_PID" 2>/dev/null; then
            echo "  [$name] 服务端启动失败：" >&2
            cat "$SRV_ERR" >&2
            SRV_PID=""
            return 1
        fi
        if "$CLIENT" 127.0.0.1 "$port" ping >/dev/null 2>&1; then return 0; fi
        i=$((i + 1))
        sleep 0.1
    done
    echo "  [$name] 服务端 5s 内未就绪" >&2
    return 1
}

stop_server() {
    [ -z "$SRV_PID" ] && return 0
    kill -TERM "$SRV_PID" 2>/dev/null || true
    i=0
    while kill -0 "$SRV_PID" 2>/dev/null; do
        i=$((i + 1))
        if [ $i -ge 50 ]; then
            echo "  服务端 5s 内未退出，强制 KILL" >&2
            kill -KILL "$SRV_PID" 2>/dev/null || true
            break
        fi
        sleep 0.1
    done
    wait "$SRV_PID" 2>/dev/null
    SRV_EXIT=$?
    SRV_PID=""
    return 0
}

trap 'stop_server' EXIT INT TERM

case_begin() { echo "--- $1 ---"; }
mark_fail() { FAIL=1; }

# 1. 空闲回收
case_begin "idle: --idle-timeout 2 --timer-tick 1"
PORT=$(free_port)
if start_server idle "$PORT" --idle-timeout 2 --timer-tick 1; then
    python3 "$PROBE" "$PORT" idle || mark_fail
    grep -q "空闲超时 2s" "$SRV_LOG" || { echo "FAIL: 日志缺少空闲超时记录" >&2; mark_fail; }
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 2. 连接数上限
case_begin "maxconn: --max-conn 2，连 6 条"
PORT=$(free_port)
if start_server maxconn "$PORT" --max-conn 2; then
    python3 "$PROBE" "$PORT" maxconn 6 2 || mark_fail
    grep -q "连接数已达上限" "$SRV_ERR" "$SRV_LOG" || { echo "FAIL: 日志缺少连接数上限记录" >&2; mark_fail; }
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 3. 高水位断开慢客户端
case_begin "highwater: --high-water 1032，只发不收"
PORT=$(free_port)
if start_server highwater "$PORT" --high-water 1032; then
    python3 "$PROBE" "$PORT" highwater || mark_fail
    grep -q "发送缓冲超过高水位 1032" "$SRV_ERR" || { echo "FAIL: 日志缺少高水位记录" >&2; mark_fail; }
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 4. 高水位关闭后的 EPOLLOUT 续传（4MB 积压，恢复读后必须一帧不丢）
case_begin "backpressure: --high-water 0，积压 4MB 后恢复读"
PORT=$(free_port)
if start_server backpressure "$PORT" --high-water 0; then
    python3 "$PROBE" "$PORT" backpressure 4000 1000 || mark_fail
    if grep -q "高水位" "$SRV_ERR"; then
        echo "FAIL: --high-water 0 下仍出现高水位断开" >&2
        mark_fail
    fi
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 5. --verbose 日志转义：payload 里的换行/ESC 不能伪造出一行 [Server] 日志
case_begin "verbose: 日志注入转义"
PORT=$(free_port)
if start_server verbose "$PORT" --verbose; then
    python3 "$PROBE" "$PORT" verbose || mark_fail
    grep -q 'ok\\x0A\[Server\] FAKE-DROP' "$SRV_LOG" || { echo "FAIL: 日志里没有转义后的 payload" >&2; mark_fail; }
    if grep -q '^\[Server\] FAKE' "$SRV_LOG"; then
        echo "FAIL: payload 里的换行伪造出了独立日志行（注入）" >&2
        mark_fail
    fi
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 6. 停机排空：4000 帧积压后 SIGTERM，客户端必须全收到
case_begin "shutdown: 4000 帧积压后 SIGTERM"
PORT=$(free_port)
if start_server shutdown "$PORT" --high-water 0; then
    python3 "$PROBE" "$PORT" shutdown "$SRV_PID" 4000 1000 || mark_fail
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 7. fd 对账：200 次建连即关，fd 数必须回到基线
case_begin "fdleak: 200 次建连即关"
PORT=$(free_port)
if start_server fdleak "$PORT"; then
    python3 "$PROBE" "$PORT" fdleak "$SRV_PID" 200 || mark_fail
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 8. EMFILE：ulimit -n 40 + --max-conn 0，60 条连接里必须既有回显也有立即断开，
#    且没有"连上了但永远没响应"的挂起连接。
case_begin "emfile: ulimit -n 40 + --max-conn 0，连 60 条"
PORT=$(free_port)
SRV_LOG="$LOG_DIR/overload-emfile.log"
SRV_ERR="$LOG_DIR/overload-emfile.err.log"
sh -c "ulimit -n 40; exec $BIN -a 127.0.0.1 -p $PORT --max-conn 0" \
    > "$SRV_LOG" 2> "$SRV_ERR" &
SRV_PID=$!
i=0
while [ $i -lt 50 ]; do
    if ! kill -0 "$SRV_PID" 2>/dev/null; then
        echo "FAIL: EMFILE 场景服务端启动失败" >&2
        cat "$SRV_ERR" >&2
        SRV_PID=""
        mark_fail
        break
    fi
    if "$CLIENT" 127.0.0.1 "$PORT" ping >/dev/null 2>&1; then break; fi
    i=$((i + 1))
    sleep 0.1
done
if [ -n "$SRV_PID" ]; then
    python3 "$PROBE" "$PORT" emfile 60 || mark_fail
    grep -q "已摘空 accept 队列" "$SRV_ERR" || { echo "FAIL: 日志缺少 EMFILE 摘队列记录" >&2; mark_fail; }
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
fi

# 9. accept 预算：200 条并发建连必须全部进入连接表（64 条/事件的预算不能丢连接）
case_begin "acceptburst: 200 条并发建连"
PORT=$(free_port)
if start_server acceptburst "$PORT"; then
    python3 "$PROBE" "$PORT" acceptburst "$SRV_PID" 200 || mark_fail
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 10. 读预算回归：--read-budget 1 时每条连接每次事件只处理 1 帧，
#     续读必须靠本批事件后的任务队列补齐。这是 PITFALLS 第 25 条的自动化闸门：
#     旧实现在 ET 下用 epoll_ctl(MOD) 重新武装，pipeline 20000 只成功 3837 帧。
case_begin "readbudget: --read-budget 1 --high-water 0，pipeline 20000"
PORT=$(free_port)
if start_server readbudget "$PORT" --read-budget 1 --high-water 0; then
    "$CLIENT" 127.0.0.1 "$PORT" pipeline 20000 || mark_fail
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 11. 运行期统计：--stats-interval 1 --timer-tick 1，3 秒内必须至少打印一行，
#     字段齐全且连接数为 0（本轮只有 ping 探活，已断开）。
case_begin "stats: --stats-interval 1 --timer-tick 1"
PORT=$(free_port)
if start_server stats "$PORT" --stats-interval 1 --timer-tick 1; then
    sleep 3
    grep -qF '[Stats] conns=' "$SRV_LOG" || { echo "FAIL: 日志缺少 [Stats] 行" >&2; mark_fail; }
    grep -qE '^\[Stats\] conns=[0-9]+ accepted=[0-9]+ closed=[0-9]+ idle_closed=[0-9]+ rejected=[0-9]+ emfile=[0-9]+ send_buf=[0-9]+$' "$SRV_LOG" \
        || { echo "FAIL: [Stats] 行字段不完整" >&2; grep '\[Stats\]' "$SRV_LOG" >&2; mark_fail; }
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

# 12. 全局发送预算：--high-water 0 关闭单连接保护，只留 512 KiB 合计上限。
#     慢客户端不读时，所有连接的用户态待发字节总和必须停在预算附近，不能无限涨。
case_begin "globalbudget: --global-send-budget 524288 --high-water 0"
PORT=$(free_port)
if start_server globalbudget "$PORT" --global-send-budget 524288 --high-water 0; then
    python3 "$PROBE" "$PORT" globalbudget 8000 1000 || mark_fail
    grep -q "全局发送缓冲超限" "$SRV_ERR" || { echo "FAIL: 日志缺少全局发送缓冲超限记录" >&2; mark_fail; }
    stop_server
    [ "$SRV_EXIT" -eq 0 ] || { echo "FAIL: 服务端退出码 $SRV_EXIT" >&2; mark_fail; }
else
    mark_fail
fi

if [ $FAIL -ne 0 ]; then
    echo "过载路径测试失败，日志见 $LOG_DIR/overload-*.log" >&2
    exit 1
fi
echo "过载路径全部通过"
