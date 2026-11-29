#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""边界行为验证：半关闭、非法帧、半包、连接抖动、FD 泄漏"""
import socket
import struct
import time
import sys

HOST, PORT = '127.0.0.1', 2222
FMT = '!BBHI'


def pack(seq, payload, proto=1, length=None):
    b = payload.encode()
    return struct.pack(FMT, proto, 1, len(b) if length is None else length, seq) + b


def recv_one(s, timeout=1.0):
    s.settimeout(timeout)
    buf = b''
    try:
        while len(buf) < 8:
            c = s.recv(8 - len(buf))
            if not c:
                return None
            buf += c
        _, _, ln, seq = struct.unpack(FMT, buf)
        body = b''
        while len(body) < ln:
            c = s.recv(ln - len(body))
            if not c:
                return None
            body += c
        return seq, body
    except socket.timeout:
        return 'TIMEOUT'


def case_half_close():
    s = socket.create_connection((HOST, PORT))
    s.sendall(pack(1, 'half-close-last-frame'))
    s.shutdown(socket.SHUT_WR)          # 发完 FIN，但还想读回显
    r = recv_one(s, 2.0)
    s.close()
    print(f'[half-close] 回显结果 = {r}')


def case_bad_proto():
    s = socket.create_connection((HOST, PORT))
    s.sendall(pack(7, 'xx', proto=9))
    r = recv_one(s, 1.0)
    s.close()
    print(f'[bad-proto] 期望服务端断开(recv=b"")，结果 = {r}')


def case_oversize():
    s = socket.create_connection((HOST, PORT))
    s.sendall(pack(8, '', length=2000))
    r = recv_one(s, 1.0)
    s.close()
    print(f'[oversize] 期望服务端断开，结果 = {r}')


def case_half_packet():
    s = socket.create_connection((HOST, PORT))
    pkt = pack(9, 'split-header-and-body')
    s.sendall(pkt[:4])
    time.sleep(0.10)
    s.sendall(pkt[4:8])
    time.sleep(0.10)
    s.sendall(pkt[8:])
    r = recv_one(s, 2.0)
    s.close()
    print(f'[half-packet] 回显结果 = {r}')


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


for fn in (case_half_close, case_bad_proto, case_oversize, case_half_packet, case_burst):
    try:
        fn()
    except Exception as e:
        print(f'[{fn.__name__}] 异常: {e!r}')
    time.sleep(0.2)
print('EDGE-DONE')
