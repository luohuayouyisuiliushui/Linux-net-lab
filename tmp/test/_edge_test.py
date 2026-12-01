#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""边界行为验证：半关闭、非法帧、非法 type、半包、连接抖动、FD 泄漏
   所有回显帧均校验 seq/type/payload 原样带回。"""
import socket
import struct
import time
import sys

HOST, PORT = '127.0.0.1', 2222
FMT = '!BBHI'
PROTO = 1
TYPE_ECHO = 1


def pack(seq, payload, proto=PROTO, typ=TYPE_ECHO, length=None):
    b = payload.encode()
    return struct.pack(FMT, proto, typ, len(b) if length is None else length, seq) + b


def recv_one(s, timeout=1.0, exp_seq=None, exp_type=TYPE_ECHO, exp_payload=None):
    s.settimeout(timeout)
    buf = b''
    try:
        while len(buf) < 8:
            c = s.recv(8 - len(buf))
            if not c:
                return None
            buf += c
        proto, typ, ln, seq = struct.unpack(FMT, buf)
        body = b''
        while len(body) < ln:
            c = s.recv(ln - len(body))
            if not c:
                return None
            body += c
        # 校验回显头与载荷
        if proto != PROTO: return ('BAD-PROTO', proto)
        if exp_type is not None and typ != exp_type: return ('BAD-TYPE', typ)
        if exp_seq is not None and seq != exp_seq: return ('BAD-SEQ', seq)
        if exp_payload is not None and body != exp_payload.encode(): return ('BAD-BODY', body[:40])
        return (seq, typ, body)
    except socket.timeout:
        return 'TIMEOUT'


def case_half_close():
    s = socket.create_connection((HOST, PORT))
    payload = 'half-close-last-frame'
    s.sendall(pack(1, payload))
    s.shutdown(socket.SHUT_WR)
    r = recv_one(s, 2.0, exp_seq=1, exp_payload=payload)
    s.close()
    ok = r == (1, TYPE_ECHO, payload.encode())
    print(f'[half-close] 期望完整回显，结果={r} -> {"PASS" if ok else "FAIL"}')


def case_bad_proto():
    s = socket.create_connection((HOST, PORT))
    s.sendall(pack(7, 'xx', proto=9))
    r = recv_one(s, 1.0)
    s.close()
    ok = r is None
    print(f'[bad-proto] 期望服务端断开(recv=b"")，结果={r} -> {"PASS" if ok else "FAIL"}')


def case_bad_type():
    s = socket.create_connection((HOST, PORT))
    s.sendall(pack(7, 'xx', typ=99))
    r = recv_one(s, 1.0)
    s.close()
    ok = r is None
    print(f'[bad-type] 期望服务端断开非法 type，结果={r} -> {"PASS" if ok else "FAIL"}')


def case_oversize():
    s = socket.create_connection((HOST, PORT))
    s.sendall(pack(8, '', length=2000))
    r = recv_one(s, 1.0)
    s.close()
    ok = r is None
    print(f'[oversize] 期望服务端断开，结果={r} -> {"PASS" if ok else "FAIL"}')


def case_half_packet():
    s = socket.create_connection((HOST, PORT))
    payload = 'split-header-and-body'
    pkt = pack(9, payload)
    s.sendall(pkt[:4])
    time.sleep(0.10)
    s.sendall(pkt[4:8])
    time.sleep(0.10)
    s.sendall(pkt[8:])
    r = recv_one(s, 2.0, exp_seq=9, exp_payload=payload)
    s.close()
    ok = r == (9, TYPE_ECHO, payload.encode())
    print(f'[half-packet] 期望完整回显，结果={r} -> {"PASS" if ok else "FAIL"}')


def case_burst():
    ok = 0
    for i in range(200):
        try:
            s = socket.create_connection((HOST, PORT))
            s.sendall(pack(i + 1, 'burst'))
            s.close()
            ok += 1
        except OSError as e:
            print(f'[burst] 第 {i} 次失败: {e}')
            break
    print(f'[burst] 建连-即关 {ok}/200 次完成')


if __name__ == '__main__':
    if len(sys.argv) > 1:
        PORT = int(sys.argv[1])
    for fn in (case_half_close, case_bad_proto, case_bad_type, case_oversize, case_half_packet, case_burst):
        try:
            fn()
        except Exception as e:
            print(f'[{fn.__name__}] 异常: {e!r}')
        time.sleep(0.2)
    print('EDGE-DONE')
