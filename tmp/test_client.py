import socket
import struct
import time

FMT = '!BBHI'
PROTO = 1
TYPE_ECHO = 1

def pack_frame(seq_id, payload_str, typ=TYPE_ECHO, proto=PROTO):
    """
    按照 C++ 的 FrameCodec 规则封包：
    0 protocol(1B) | 1 type(1B) | 2 length(2B, htons) | 4 seq_id(4B, htonl)
    """
    payload_bytes = payload_str.encode('utf-8')
    length = len(payload_bytes)
    header = struct.pack(FMT, proto, typ, length, seq_id)
    return header + payload_bytes

def recv_exact(sock, n):
    """从 socket 精确读取 n 字节，读不满返回 None（连接断开）"""
    buf = b''
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            return None
        buf += chunk
    return buf

def recv_frame(sock):
    """收一帧并校验头完整性；返回 (proto, type, length, seq, body) 或 None"""
    header = recv_exact(sock, 8)
    if header is None:
        return None
    proto, typ, length, seq = struct.unpack(FMT, header)
    body = recv_exact(sock, length)
    if body is None:
        return None
    return proto, typ, length, seq, body

def run_client(host='127.0.0.1', port=8888, total=100):
    print(f"[*] 准备连接到 {host}:{port}，计划发送 {total} 个包...")

    try:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
            s.connect((host, port))
            print("[+] 连接成功！开始压测...\n")

            ok, fail = 0, 0
            rtt_list = []
            start_all = time.time()

            for i in range(1, total + 1):
                msg = f"压测消息 #{i} - Reactor Test"
                packet = pack_frame(seq_id=i, payload_str=msg)

                t0 = time.time()
                try:
                    s.sendall(packet)

                    frame = recv_frame(s)
                    if frame is None:
                        print(f"[-] Seq={i}: 连接被服务器断开")
                        fail += 1
                        break
                    proto, typ, length, seq, body = frame

                    # 校验：回显必须原样带回 seq/type/payload（echo 修复后应全部一致）
                    bad = []
                    if proto != PROTO:
                        bad.append(f"proto={proto}")
                    if typ != TYPE_ECHO:
                        bad.append(f"type={typ}")
                    if seq != i:
                        bad.append(f"seq={seq}≠{i}")
                    if body != msg.encode('utf-8'):
                        bad.append(f"body 不符: {body[:40]!r}")
                    if bad:
                        print(f"[-] Seq={i}: 校验失败 {', '.join(bad)}")
                        fail += 1
                        break

                    rtt = (time.time() - t0) * 1000
                    rtt_list.append(rtt)
                    ok += 1

                    if i % 10 == 0 or i == total:
                        print(f"[<- 收包] Seq={seq}, type={typ}, len={length}, "
                              f"RTT={rtt:.2f}ms, 内容='{body.decode('utf-8')}' [校验 PASS]")

                except Exception as e:
                    fail += 1
                    print(f"[-] Seq={i}: 异常 {e}")
                    break

            elapsed = time.time() - start_all

            print("\n" + "=" * 50)
            print(f"[压测结果] 总发送尝试: {total}")
            print(f"[压测结果] 成功: {ok}  失败: {fail}")
            print(f"[压测结果] 总耗时: {elapsed:.3f} s")
            if rtt_list:
                print(f"[压测结果] 平均 RTT: {sum(rtt_list)/len(rtt_list):.2f} ms")
                print(f"[压测结果] 最小 RTT: {min(rtt_list):.2f} ms")
                print(f"[压测结果] 最大 RTT: {max(rtt_list):.2f} ms")
                print(f"[压测结果] QPS(顺序): {ok/elapsed:.1f} req/s")
            print("=" * 50)

    except ConnectionRefusedError:
        print("[-] 连接被拒绝，请确认你的 C++ Server 已经启动，并且端口正确。")
    except Exception as e:
        print(f"[-] 发生错误: {e}")

if __name__ == "__main__":
    import sys
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 2222
    run_client('127.0.0.1', port)
