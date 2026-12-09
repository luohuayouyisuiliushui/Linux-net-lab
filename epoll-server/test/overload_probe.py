#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""过载 / 背压 / 停机路径探针（由 test/run_overload.sh 调用）。

这些场景原先只在 test.log 里用手工命令验过，脚本 slow_client.py 也不在仓库，
所以每次改代码都无法回归。本文件把它们变成可重复执行的断言。

用法: python3 test/overload_probe.py <port> <mode> [args...]
      mode = idle | maxconn | highwater | backpressure | verbose | shutdown | fdleak | emfile
            | acceptburst | globalbudget
"""
import os
import signal
import socket
import struct
import sys
import time

HOST = "127.0.0.1"
HEADER = struct.Struct("!BBHI")
FAILS = []


def check(name, cond, detail=""):
    print(("PASS" if cond else "FAIL") + f"  [{name}]" + (f"  {detail}" if detail else ""))
    if not cond:
        FAILS.append(name)


def frame(seq, payload, proto=1, typ=1):
    body = payload.encode() if isinstance(payload, str) else payload
    return HEADER.pack(proto, typ, len(body), seq) + body


def recv_exact(s, n):
    buf = b""
    while len(buf) < n:
        try:
            chunk = s.recv(n - len(buf))
        except socket.timeout:
            return None
        except (ConnectionResetError, OSError):
            return None
        if not chunk:
            return None
        buf += chunk
    return buf


def recv_frame(s, timeout=3.0):
    s.settimeout(timeout)
    head = recv_exact(s, HEADER.size)
    if head is None:
        return None
    proto, typ, length, seq = HEADER.unpack(head)
    body = recv_exact(s, length)
    if body is None:
        return None
    return proto, typ, seq, body


def is_closed(s, timeout=1.0):
    s.settimeout(timeout)
    try:
        return s.recv(1) == b""
    except socket.timeout:
        return False
    except OSError:
        # RST 之后 recv 可能抛 ConnectionResetError / ConnectionAbortedError /
        # BrokenPipeError，都是"连接已死"的不同表现，不能只认第一个。
        return True


def connect(timeout=3.0):
    s = socket.create_connection((HOST, PORT), timeout=timeout)
    s.settimeout(timeout)
    return s


def mode_idle():
    s = connect()
    s.sendall(frame(1, b"x"))
    r = recv_frame(s)
    check("idle/首帧回显", r is not None)
    t0 = time.time()
    closed = is_closed(s, timeout=6.0)
    cost = time.time() - t0
    check("idle/空闲后被断开", closed, f"{cost:.1f}s")
    s.close()


def mode_maxconn(total=6, expect_alive=2):
    socks = []
    for i in range(total):
        try:
            socks.append(connect(timeout=2))
        except OSError as e:
            print(f"  connect 第 {i + 1} 条失败: {e}")
            break
        time.sleep(0.03)
    alive = 0
    for i, s in enumerate(socks):
        try:
            s.sendall(frame(i + 1, b"ping"))
        except OSError:
            continue
        if recv_frame(s, timeout=1.5) is not None:
            alive += 1
    dropped = sum(1 for s in socks if is_closed(s, timeout=0.3))
    check("maxconn/存活条数", alive == expect_alive, f"alive={alive} 期望 {expect_alive}")
    check("maxconn/被拒条数", dropped == total - expect_alive,
          f"dropped={dropped} 期望 {total - expect_alive}")
    for s in socks:
        s.close()


def mode_highwater(max_frames=4000, body=1000):
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
    s.connect((HOST, PORT))
    sent = 0
    send_failed = False
    try:
        for i in range(1, max_frames + 1):
            s.sendall(frame(i, b"A" * body))
            sent += 1
    except OSError as e:
        send_failed = True
        print(f"  发送端在第 {sent} 帧中断: {e}")
    time.sleep(0.3)
    # send 收到 ECONNRESET/EPIPE 本身就是服务端已关连接的证据；
    # 此时 recv 可能还返回内核里残留的回显数据，不能只看 recv 是否 EOF。
    closed = send_failed or is_closed(s, timeout=2.0)
    check("highwater/慢客户端被断开", closed, f"已发 {sent} 帧")
    check("highwater/断开发生在阈值附近而非 0 帧", 100 < sent < max_frames, f"sent={sent}")
    s.close()


def mode_backpressure(frames=4000, body=1000):
    s = connect(timeout=5)
    s.settimeout(10)
    for i in range(1, frames + 1):
        s.sendall(frame(i, b"B" * body))
    print(f"  已发 {frames} 帧，先不读，等服务端积压")
    time.sleep(0.8)
    got = 0
    bad = 0
    for i in range(1, frames + 1):
        r = recv_frame(s, timeout=5)
        if r is None:
            break
        proto, typ, seq, payload = r
        if seq != i or payload != b"B" * body:
            bad += 1
        got += 1
    check("backpressure/积压后全部送达", got == frames, f"{got}/{frames}")
    check("backpressure/逐帧校验", bad == 0, f"bad={bad}")
    s.close()


def mode_verbose():
    s = connect()
    payload = b"ok\n[Server] FAKE-DROP 10000\n\x1b[2J"
    s.sendall(frame(7, payload))
    r = recv_frame(s)
    check("verbose/回显不被改写", r is not None and r[3] == payload)
    s.close()


def mode_shutdown(pid, frames=4000, body=1000):
    s = connect(timeout=5)
    s.settimeout(10)
    for i in range(1, frames + 1):
        s.sendall(frame(i, b"C" * body))
    print(f"  已发 {frames} 帧，先不读，1s 后发 SIGTERM")
    time.sleep(1.0)
    os.kill(pid, signal.SIGTERM)
    got = 0
    bad = 0
    for i in range(1, frames + 1):
        r = recv_frame(s, timeout=5)
        if r is None:
            break
        if r[2] != i or r[3] != b"C" * body:
            bad += 1
        got += 1
    check("shutdown/排空后全部送达", got == frames, f"{got}/{frames}")
    check("shutdown/逐帧校验", bad == 0, f"bad={bad}")
    s.close()


def mode_fdleak(pid, rounds=200):
    base = len(os.listdir(f"/proc/{pid}/fd"))
    for _ in range(rounds):
        s = connect()
        s.close()
    time.sleep(0.5)
    after = len(os.listdir(f"/proc/{pid}/fd"))
    check("fdleak/建连即关后 fd 回到基线", base == after, f"{base} -> {after}")


def mode_globalbudget(max_frames=8000, body=1000):
    """全局发送预算：--high-water 0 关闭单连接保护，只留 --global-send-budget。
    慢客户端不读，用户态总积压到预算附近必须断开，而不是无限涨。
    客户端 send 超时不算断开：那说明服务端没在预算内收尾，是真失败。"""
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024)
    s.connect((HOST, PORT))
    sent = 0
    send_failed = False
    timed_out = False
    try:
        for i in range(1, max_frames + 1):
            s.sendall(frame(i, b"D" * body))
            sent += 1
    except socket.timeout:
        timed_out = True
        print(f"  发送端在第 {sent} 帧超时（服务端未在预算内断开）")
    except OSError as e:
        send_failed = True
        print(f"  发送端在第 {sent} 帧中断: {e}")
    time.sleep(0.3)
    closed = (send_failed and not timed_out) or is_closed(s, timeout=2.0)
    check("globalbudget/总预算超限后断开", closed, f"已发 {sent} 帧")
    check("globalbudget/断开发生在预算生效后而非 0 帧", 100 < sent < max_frames, f"sent={sent}")
    s.close()


def mode_acceptburst(pid, n=200):
    """连接风暴：accept 预算（64 条/事件）不能丢连接。"""
    base = len(os.listdir(f"/proc/{pid}/fd"))
    socks = [connect() for _ in range(n)]
    time.sleep(0.5)
    during = len(os.listdir(f"/proc/{pid}/fd"))
    check("acceptburst/全部进入连接表", during - base >= n - 5, f"{base} -> {during}，期望 +{n}")
    for s in socks:
        s.close()
    time.sleep(0.5)
    after = len(os.listdir(f"/proc/{pid}/fd"))
    check("acceptburst/关闭后回到基线", after == base, f"{base} -> {after}")


def mode_emfile(total=60):
    socks = []
    for i in range(total):
        try:
            socks.append(connect(timeout=2))
        except OSError as e:
            print(f"  connect 第 {i + 1} 条失败: {e}")
            break
    echoed = dropped = hung = 0
    for i, s in enumerate(socks):
        try:
            s.sendall(frame(i + 1, b"ping"))
        except OSError:
            dropped += 1
            s.close()
            continue
        r = recv_frame(s, timeout=2.0)
        if r is not None:
            echoed += 1
        elif is_closed(s, timeout=0.5):
            dropped += 1
        else:
            hung += 1
        s.close()
    check("emfile/没有挂住的连接", hung == 0, f"hung={hung}")
    check("emfile/既接受了连接也丢弃了连接", echoed > 0 and dropped > 0,
          f"echoed={echoed} dropped={dropped}")
    print(f"  echoed={echoed} dropped={dropped} hung={hung}")


def main():
    global PORT
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    PORT = int(sys.argv[1])
    mode = sys.argv[2]
    args = sys.argv[3:]
    if mode == "idle":
        mode_idle()
    elif mode == "maxconn":
        mode_maxconn(*(int(x) for x in args))
    elif mode == "highwater":
        mode_highwater(*(int(x) for x in args))
    elif mode == "backpressure":
        mode_backpressure(*(int(x) for x in args))
    elif mode == "verbose":
        mode_verbose()
    elif mode == "shutdown":
        mode_shutdown(int(args[0]), *(int(x) for x in args[1:]))
    elif mode == "fdleak":
        mode_fdleak(int(args[0]), *(int(x) for x in args[1:]))
    elif mode == "acceptburst":
        mode_acceptburst(int(args[0]), *(int(x) for x in args[1:]))
    elif mode == "globalbudget":
        mode_globalbudget(*(int(x) for x in args))
    elif mode == "emfile":
        mode_emfile(*(int(x) for x in args))
    else:
        print(f"未知 mode: {mode}")
        return 2
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
