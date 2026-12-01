#!/usr/bin/env python3
# -*- coding: utf-8 -*-
import socket
import struct
import time
import threading
import argparse

HEADER_FMT = '!BBHI'
HEADER_SIZE = 8
PROTO = 1
TYPE_ECHO = 1
RECV_TIMEOUT = 10.0

def pack_frame(seq_id, payload_str):
    payload = payload_str.encode('utf-8')
    return struct.pack(HEADER_FMT, 1, 1, len(payload), seq_id) + payload

def recv_exact(sock, n):
    buf = b''
    while len(buf) < n:
        try:
            chunk = sock.recv(n - len(buf))
        except socket.timeout:
            return None
        if not chunk:
            return None
        buf += chunk
    return buf

def recv_one(sock, exp_seq=None, exp_payload=None):
    """收一帧并校验 seq/type/payload；返回 (seq, length, body) 或 None（断开/校验失败）"""
    h = recv_exact(sock, HEADER_SIZE)
    if h is None: return None
    proto, typ, length, seq = struct.unpack(HEADER_FMT, h)
    body = recv_exact(sock, length)
    if body is None: return None
    # 校验：echo 必须原样带回 proto/type/seq/payload
    if proto != PROTO or typ != TYPE_ECHO:
        return None
    if exp_seq is not None and seq != exp_seq:
        return None
    if exp_payload is not None and body != exp_payload.encode('utf-8'):
        return None
    return seq, length, body

def new_conn(host, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(RECV_TIMEOUT)
    s.connect((host, port))
    return s

def report(name, total, ok, elapsed, rtts):
    print("\n" + "=" * 60)
    print(f"[{name}] 计划 {total}  成功 {ok}  失败 {total - ok}")
    print(f"[{name}] 总耗时 {elapsed:.3f} s")
    if ok and elapsed > 0:
        print(f"[{name}] 吞吐   {ok / elapsed:.0f} req/s")
    if rtts:
        rs = sorted(rtts)
        n = len(rs)
        p = lambda q: rs[min(n - 1, int(n * q))]
        print(f"[{name}] RTT 平均 {sum(rs)/n:.2f}ms  p95 {p(0.95):.2f}  p99 {p(0.99):.2f}")
    print("=" * 60)

# ---------------- 模式 1：顺序收发 ----------------
def run_seq(host, port, total):
    s = new_conn(host, port)
    print(f"[+] 连接成功，seq 模式，共 {total} 包\n")
    ok, rtts = 0, []
    t_all = time.time()
    try:
        for i in range(1, total + 1):
            payload = f"seq #{i}"
            pkt = pack_frame(i, payload)
            t0 = time.time()
            s.sendall(pkt)
            r = recv_one(s, exp_seq=i, exp_payload=payload)
            if r is None: break
            rtts.append((time.time() - t0) * 1000)
            ok += 1
    finally:
        s.close()
    report("seq", total, ok, time.time() - t_all, rtts)

# ---------------- 模式 2：单连接 Pipeline ----------------
def run_pipeline(host, port, total):
    s = new_conn(host, port)
    print(f"[+] 连接成功，pipeline 模式，连发 {total} 包后统一收\n")
    blob = b''.join(pack_frame(i, f"pipeline #{i}") for i in range(1, total + 1))
    t0 = time.time()
    s.sendall(blob)
    ok = 0
    try:
        for i in range(1, total + 1):
            if recv_one(s, exp_seq=i, exp_payload=f"pipeline #{i}") is None: break
            ok += 1
    finally:
        s.close()
    report("pipeline", total, ok, time.time() - t0, [])

# ---------------- 模式 3：多线程并发 + Pipeline Batch ----------------
def run_concurrent(host, port, conns, total, batch):
    per_conn = max(1, total // conns)
    loops = max(1, per_conn // batch)
    actual_total = conns * loops * batch

    print(f"[+] concurrent 模式：{conns} 连接 × 每连接 {per_conn} 包 (每次连发 {batch} 包)")
    print(f"[+] 实际计划发送总量: {actual_total} 包\n")

    start_evt = threading.Event()
    lock = threading.Lock()
    all_ok = 0
    all_rtts = []
    errors = []

    def worker(tid):
        nonlocal all_ok
        try:
            s = new_conn(host, port)
        except Exception as e:
            with lock: errors.append((tid, f"connect: {e}"))
            return
        start_evt.wait()
        local_ok, local_rtts = 0, []
        try:
            for loop in range(loops):
                # 1. 拼装这一批次的包
                seqs = []
                payloads = []
                blob = b''
                for j in range(batch):
                    seq = tid * 10_000_000 + loop * batch + j + 1
                    payload = f"c{tid} #{loop*batch+j+1}"
                    seqs.append(seq)
                    payloads.append(payload)
                    blob += pack_frame(seq, payload)
                
                # 2. 一口气发出去
                t0 = time.time()
                s.sendall(blob)
                
                # 3. 一口气收回来，逐个校验 seq/type/payload
                for j in range(batch):
                    r = recv_one(s, exp_seq=seqs[j], exp_payload=payloads[j])
                    if r is None: raise Exception(f"recv/校验失败 seq={seqs[j]}")
                local_rtts.append((time.time() - t0) * 1000) # 记录整批的 RTT
                local_ok += batch
        except Exception as e:
            with lock: errors.append((tid, str(e)))
        finally:
            s.close()
        with lock:
            all_ok += local_ok
            all_rtts.extend(local_rtts)

    threads = [threading.Thread(target=worker, args=(t,), daemon=True) for t in range(conns)]
    for t in threads: t.start()

    time.sleep(0.2)
    t0 = time.time()
    start_evt.set()
    for t in threads: t.join()
    elapsed = time.time() - t0

    if errors: print(f"[!] 有 {len(errors)} 个连接出错，示例：{errors[:3]}")
    report("concurrent", actual_total, all_ok, elapsed, all_rtts)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=2222)
    ap.add_argument("--mode", choices=["seq", "pipeline", "concurrent"], default="seq")
    ap.add_argument("--count", type=int, default=100)
    ap.add_argument("--conns", type=int, default=20)
    ap.add_argument("--batch", type=int, default=1, help="每次连发的包数 (仅concurrent生效)")
    args = ap.parse_args()

    print(f"[*] 目标 {args.host}:{args.port}  mode={args.mode}")
    try:
        if args.mode == "seq":
            run_seq(args.host, args.port, args.count)
        elif args.mode == "pipeline":
            run_pipeline(args.host, args.port, args.count)
        else:
            run_concurrent(args.host, args.port, args.conns, args.count, args.batch)
    except Exception as e:
        print(f"[-] 错误: {e}")

if __name__ == "__main__":
    main()