import socket
import struct
import time

def pack_frame(seq_id, payload_str):
    """
    按照 C++ 的 FrameCodec 规则封包：
    0 protocol(1B) | 1 type(1B) | 2 length(2B, htons) | 4 seq_id(4B, htonl)
    """
    payload_bytes = payload_str.encode('utf-8')
    length = len(payload_bytes)
    
    # '!BBHI' 的含义：
    # ! 代表网络字节序 (大端，相当于 C++ 的 htons/htonl)
    # B = unsigned char (1字节) -> protocol
    # B = unsigned char (1字节) -> type
    # H = unsigned short (2字节) -> length
    # I = unsigned int (4字节) -> seq_id
    header = struct.pack('!BBHI', 1, 1, length, seq_id)
    
    return header + payload_bytes

def run_client(host='127.0.0.1', port=8888):
    print(f"[*] 准备连接到 {host}:{port}...")
    
    try:
        # 创建 TCP Socket 并连接
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
            s.connect((host, port))
            print("[+] 连接成功！\n")
            
            messages = [
                "Hello Reactor!",
                "这是一条来自 Python 的测试消息",
                "C++ Epoll Server 真香！",
                "Goodbye!"
            ]
            
            for i, msg in enumerate(messages, 1):
                # 1. 封包并发送
                packet = pack_frame(seq_id=i, payload_str=msg)
                s.sendall(packet)
                print(f"[-> 发包] Seq={i}, Payload='{msg}' (总字节: {len(packet)})")
                
                # 2. 接收响应头部 (8字节)
                header_data = s.recv(8)
                if len(header_data) < 8:
                    print("[-] 连接被服务器断开或头部不完整")
                    break
                    
                # 解包头部
                protocol, msg_type, length, seq_id = struct.unpack('!BBHI', header_data)
                
                # 3. 根据头部长度接收 Body
                body_data = s.recv(length)
                print(f"[<- 收包] Seq={seq_id}, Payload='{body_data.decode('utf-8')}'\n")
                
                # 暂停 1 秒，方便你看 Server 端的打印输出
                time.sleep(1)
                
    except ConnectionRefusedError:
        print("[-] 连接被拒绝，请确认你的 C++ Server 已经启动，并且端口正确。")
    except Exception as e:
        print(f"[-] 发生错误: {e}")

if __name__ == "__main__":
    run_client('127.0.0.1', 2222)