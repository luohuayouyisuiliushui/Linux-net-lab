#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""echo 服务器测试客户端（Python 版）

与 test/test_client.cpp 等价，四模式覆盖功能与边界。
所有回帧都逐字段校验 protocol/type/seq/payload，不只看"收到没收到"。

用法:
    python3 test_client.py [host] [port] [mode] [参数...]

    seq        顺序请求响应        [count]
    pipeline   连发后统一收        [count]
    concurrent 多连接并发          [conns] [loops] [batch]
    edge       边界行为用例        （无参数）

示例:
    python3 test_client.py 127.0.0.1 2222 seq 1000
    python3 test_client.py 127.0.0.1 2222 concurrent 20 10 10
    python3 test_client.py 127.0.0.1 2222 edge
"""
import socket
import struct
import sys
import threading
import time

HEADER = struct.Struct('!BBHI')      # protocol, type, length(body), seq_id
HEADER_SIZE = HEADER.size
PROTO = 1
TYPE_ECHO = 1


def pack(seq, payload, proto=PROTO, typ=TYPE_ECHO, length=None):
    """组帧；length 可显式指定以构造非法帧"""
    body = payload.encode() if isinstance(payload, str) else payload
    return HEADER.pack(proto, typ, len(body) if length is None else length, seq) + body


def recv_exact(sock, n):
    buf = b''
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            return None
        buf += chunk
    return buf


def recv_frame(sock, timeout=5.0):
    """收一帧，返回 (proto, type, length, seq, body)；连接断开返回 None"""
    sock.settimeout(timeout)
    head = recv_exact(sock, HEADER_SIZE)
    if head is None:
        return None
    proto, typ, length, seq = HEADER.unpack(head)
    body = recv_exact(sock, length)
    if body is None:
        return None
    return proto, typ, length, seq, body


def check(frame, exp_seq, exp_payload, exp_type=TYPE_ECHO):
    """校验回显头与载荷，返回 None 表示通过，否则返回错误描述"""
    if frame is None:
        return '连接被断开'
    proto, typ, _, seq, body = frame
    if proto != PROTO:
        return f'protocol={proto} 期望 {PROTO}'
    if typ != exp_type:
        return f'type={typ} 期望 {exp_type}'
    if seq != exp_seq:
        return f'seq={seq} 期望 {exp_seq}'
    if exp_payload is not None:
        want = exp_payload.encode() if isinstance(exp_payload, str) else exp_payload
        if body != want:
            return f'payload 不符: {body[:40]!r}'
    return None


def pct(values, p):
    if not values:
        return 0.0
    s = sorted(values)
    k = min(len(s) - 1, int(len(s) * p / 100.0))
    return s[k]


def report(name, total, ok, elapsed, rtts=None, extra=''):
    """失败数由 total-ok 推导，不用独立计数器。

    判定只有一条：ok == total。旧版返回 fail == 0，连接全失败时
    ok=0、fail=0，会把"一条都没跑成"报成成功。
    """
    print(f'\n[{name}] 计划 {total}  成功 {ok}  失败 {total - ok}' + (f'  {extra}' if extra else ''))
    print(f'[{name}] 总耗时 {elapsed:.3f} s')
    if elapsed > 0:
        print(f'[{name}] 吞吐 {ok / elapsed:.0f} req/s')
    if rtts:
        avg = sum(rtts) / len(rtts)
        print(f'[{name}] RTT 平均 {avg:.2f}ms  p95 {pct(rtts, 95):.2f}  p99 {pct(rtts, 99):.2f}')
    return ok == total


# ---------------------------------------------------------------- 模式实现

def run_seq(host, port, count):
    ok = 0
    rtts = []
    start = time.time()
    with socket.create_connection((host, port), timeout=5) as s:
        for i in range(1, count + 1):
            payload = f'seq #{i}'
            t0 = time.time()
            s.sendall(pack(i, payload))
            err = check(recv_frame(s), i, payload)
            if err:
                print(f'  seq={i} 失败: {err}')
                break
            rtts.append((time.time() - t0) * 1000)
            ok += 1
    return report('seq', count, ok, time.time() - start, rtts)


def run_pipeline(host, port, count):
    ok = 0
    start = time.time()
    with socket.create_connection((host, port), timeout=5) as s:
        payloads = [f'pipeline #{i}' for i in range(1, count + 1)]
        s.sendall(b''.join(pack(i, payloads[i - 1]) for i in range(1, count + 1)))
        for i in range(1, count + 1):
            err = check(recv_frame(s), i, payloads[i - 1])
            if err:
                print(f'  seq={i} 失败: {err}')
                break
            ok += 1
    return report('pipeline', count, ok, time.time() - start)


def run_concurrent(host, port, conns, loops, batch):
    ok = 0
    errors = []
    rtts = []
    lock = threading.Lock()
    start_evt = threading.Event()

    def worker(tid):
        nonlocal ok
        try:
            s = socket.create_connection((host, port), timeout=5)
        except OSError as e:
            with lock:
                errors.append(f'tid={tid} 连接失败: {e}')
            return
        start_evt.wait()
        local_ok = 0
        try:
            for loop in range(loops):
                seqs, payloads, blob = [], [], b''
                for j in range(batch):
                    seq = tid * 10_000_000 + loop * batch + j + 1
                    payload = f'c{tid} #{loop * batch + j + 1}'
                    seqs.append(seq)
                    payloads.append(payload)
                    blob += pack(seq, payload)
                t0 = time.time()
                s.sendall(blob)
                for j in range(batch):
                    err = check(recv_frame(s), seqs[j], payloads[j])
                    if err:
                        raise RuntimeError(f'seq={seqs[j]} {err}')
                with lock:
                    rtts.append((time.time() - t0) * 1000)
                local_ok += batch
        except Exception as e:
            with lock:
                errors.append(f'tid={tid}: {e}')
        finally:
            s.close()
            with lock:
                ok += local_ok

    total = conns * loops * batch
    threads = [threading.Thread(target=worker, args=(t,), daemon=True) for t in range(conns)]
    for t in threads:
        t.start()
    time.sleep(0.2)
    t_start = time.time()
    start_evt.set()
    for t in threads:
        t.join()

    if errors:
        for e in errors[:5]:
            print(f'  {e}')
        if len(errors) > 5:
            print(f'  ... 另有 {len(errors) - 5} 条错误')
    return report('concurrent', total, ok, time.time() - t_start, rtts,
                  extra=f'RTT 为每批 {batch} 帧的往返')


def run_edge(host, port):
    results = []

    def case(name, fn):
        try:
            desc, ok = fn()
        except Exception as e:
            desc, ok = f'异常 {e!r}', False
        results.append(ok)
        print(f'[edge] {name}: {"PASS" if ok else "FAIL"}  ({desc})')

    def half_close():
        with socket.create_connection((host, port), timeout=5) as s:
            payload = 'half-close-last-frame'
            s.sendall(pack(1, payload))
            s.shutdown(socket.SHUT_WR)
            err = check(recv_frame(s), 1, payload)
            return ('完整回显' if err is None else err), err is None

    def bad_proto():
        with socket.create_connection((host, port), timeout=5) as s:
            s.sendall(pack(7, 'xx', proto=9))
            frame = recv_frame(s, timeout=2)
            return ('服务端已断开' if frame is None else '仍回显'), frame is None

    def bad_type():
        with socket.create_connection((host, port), timeout=5) as s:
            s.sendall(pack(7, 'xx', typ=99))
            frame = recv_frame(s, timeout=2)
            return ('服务端已断开' if frame is None else '仍回显'), frame is None

    def oversize():
        with socket.create_connection((host, port), timeout=5) as s:
            s.sendall(pack(8, '', length=3000))
            frame = recv_frame(s, timeout=2)
            return ('服务端已断开' if frame is None else '仍回显'), frame is None

    def half_packet():
        with socket.create_connection((host, port), timeout=5) as s:
            payload = 'split-header-and-body'
            pkt = pack(9, payload)
            s.sendall(pkt[:4])          # 半个头
            time.sleep(0.1)
            s.sendall(pkt[4:8])         # 补齐头
            time.sleep(0.1)
            s.sendall(pkt[8:])          # body
            err = check(recv_frame(s), 9, payload)
            return ('拼帧成功' if err is None else err), err is None

    def burst():
        n = 200
        done = 0
        for i in range(n):
            try:
                with socket.create_connection((host, port), timeout=5) as s:
                    s.sendall(pack(i + 1, 'burst'))
                done += 1
            except OSError:
                break
        return f'{done}/{n} 次建连即关', done == n

    case('半关闭尾包不丢', half_close)
    case('非法 protocol 断开', bad_proto)
    case('非法 type 断开', bad_type)
    case('超长 length 断开', oversize)
    case('半包拼帧', half_packet)
    case('突发建连', burst)

    passed = sum(1 for r in results if r)
    print(f'\n[edge] {passed}/{len(results)} 通过')
    return passed == len(results)


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else '127.0.0.1'
    port = int(sys.argv[2]) if len(sys.argv) > 2 else 2222
    mode = sys.argv[3] if len(sys.argv) > 3 else 'seq'
    args = sys.argv[4:]

    print(f'[*] 目标 {host}:{port}  mode={mode}')

    if mode == 'seq':
        ok = run_seq(host, port, int(args[0]) if args else 1000)
    elif mode == 'pipeline':
        ok = run_pipeline(host, port, int(args[0]) if args else 1000)
    elif mode == 'concurrent':
        conns = int(args[0]) if len(args) > 0 else 20
        loops = int(args[1]) if len(args) > 1 else 10
        batch = int(args[2]) if len(args) > 2 else 10
        ok = run_concurrent(host, port, conns, loops, batch)
    elif mode == 'edge':
        ok = run_edge(host, port)
    else:
        print(f'未知模式 {mode}，可选: seq | pipeline | concurrent | edge')
        return 2

    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
