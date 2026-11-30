// C++ 测试客户端：对齐 tmp/test_client.py 与 tmp/stress_client.py 的功能，
// 并补上 Python 脚本缺失的 seq_id / type 校验（实现 echo 修复后本应原样带回）。
// 编译：g++ -std=c++17 -O2 -Wall -Wextra -pthread test_client.cpp -o test_client
// 用法：./test_client <host> <port> <mode> [count] [conns] [batch]
//       mode = seq | pipeline | concurrent | edge
#include <arpa/inet.h>
#include "config.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>

using Clock = std::chrono::steady_clock;

static const uint8_t PROTO = 1;
static const uint8_t TYPE_ECHO = 1;
static const size_t HEADER_SIZE = 8;

// 8 字节头：protocol(1) | type(1) | length(2, htons) | seq_id(4, htonl)
static std::string pack_frame(uint32_t seq, const std::string& payload,
                              uint8_t type = TYPE_ECHO, uint8_t proto = PROTO) {
    std::string out(HEADER_SIZE, '\0');
    out[0] = static_cast<char>(proto);
    out[1] = static_cast<char>(type);
    uint16_t net_len = htons(static_cast<uint16_t>(payload.size()));
    uint32_t net_seq = htonl(seq);
    memcpy(&out[2], &net_len, sizeof(net_len));
    memcpy(&out[4], &net_seq, sizeof(net_seq));
    out.append(payload);
    return out;
}

struct Response {
    bool ok = false;
    uint8_t proto = 0, type = 0;
    uint16_t length = 0;
    uint32_t seq = 0;
    std::string payload;
};

// 精确读取 n 字节；读不满（EOF/超时）返回 false
static bool recv_exact(int fd, void* buf, size_t n) {
    char* p = static_cast<char*>(buf);
    size_t got = 0;
    while(got < n) {
        ssize_t r = ::recv(fd, p + got, n - got, 0);
        if(r < 0) {
            if(errno == EINTR) continue;
            return false;
        }
        if(r == 0) return false;
        got += static_cast<size_t>(r);
    }
    return true;
}

// 收一帧并校验：期望 seq/type/payload 与请求一致
static Response recv_one(int fd) {
    Response res;
    char hdr[HEADER_SIZE];
    if(!recv_exact(fd, hdr, HEADER_SIZE)) return res;
    res.proto   = static_cast<uint8_t>(hdr[0]);
    res.type    = static_cast<uint8_t>(hdr[1]);
    uint16_t net_len = 0;
    uint32_t net_seq = 0;
    memcpy(&net_len, hdr + 2, sizeof(net_len));
    memcpy(&net_seq, hdr + 4, sizeof(net_seq));
    res.length = ntohs(net_len);
    res.seq    = ntohl(net_seq);
    res.payload.resize(res.length);
    if(!recv_exact(fd, &res.payload[0], res.length)) return res;
    res.ok = true;
    return res;
}

static int connect_to(const std::string& host, uint16_t port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) { perror("socket"); return -1; }
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if(inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        std::cerr << "invalid host: " << host << "\n";
        ::close(fd);
        return -1;
    }
    if(::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("connect");
        ::close(fd);
        return -1;
    }
    return fd;
}

static bool check(const Response& r, uint32_t exp_seq, uint8_t exp_type,
                  const std::string& exp_payload) {
    return r.ok && r.proto == PROTO && r.type == exp_type && r.seq == exp_seq &&
           r.payload == exp_payload;
}

static void report(const std::string& name, size_t planned, size_t ok, double sec,
                   const std::vector<double>& rtts) {
    std::cout << "\n========== " << name << " ==========\n";
    std::cout << "[" << name << "] 计划 " << planned << "  成功 " << ok
              << "  失败 " << (planned - ok) << "\n";
    std::cout << "[" << name << "] 耗时 " << sec << " s";
    if(sec > 0 && ok) std::cout << "  吞吐 " << static_cast<size_t>(ok / sec) << " req/s";
    std::cout << "\n";
    if(!rtts.empty()) {
        double sum = 0;
        for(double x : rtts) sum += x;
        std::vector<double> s = rtts;
        std::sort(s.begin(), s.end());
        auto pct = [&](double q) { return s[std::min(s.size() - 1,
                             static_cast<size_t>(s.size() * q))]; };
        std::cout << "[" << name << "] RTT 平均 " << sum / s.size() << "ms  p95 "
                  << pct(0.95) << "ms  p99 " << pct(0.99) << "ms\n";
    }
    std::cout << "==============================\n";
}

// 模式 1：单连接顺序收发，校验 seq/type/payload 并计时
static int run_seq(const std::string& host, uint16_t port, size_t total) {
    int fd = connect_to(host, port);
    if(fd < 0) return 1;
    size_t ok = 0;
    std::vector<double> rtts;
    auto start_all = Clock::now();
    for(size_t i = 1; i <= total; ++i) {
        std::string payload = "seq #" + std::to_string(i);
        uint32_t seq = static_cast<uint32_t>(i);
        std::string pkt = pack_frame(seq, payload);
        auto t0 = Clock::now();
        if(::send(fd, pkt.data(), pkt.size(), 0) != static_cast<ssize_t>(pkt.size())) {
            std::cerr << "[-] seq=" << seq << " send 失败\n";
            break;
        }
        Response r = recv_one(fd);
        if(!check(r, seq, TYPE_ECHO, payload)) {
            std::cerr << "[-] seq=" << seq << " 校验失败: ok=" << r.ok
                      << " seq=" << r.seq << " type=" << static_cast<int>(r.type)
                      << " len=" << r.length << "\n";
            break;
        }
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        rtts.push_back(ms);
        ++ok;
    }
    double sec = std::chrono::duration<double>(Clock::now() - start_all).count();
    ::close(fd);
    report("seq", total, ok, sec, rtts);
    return ok == total ? 0 : 1;
}

// 模式 2：单连接 pipeline，一次发完再统一校验
static int run_pipeline(const std::string& host, uint16_t port, size_t total) {
    int fd = connect_to(host, port);
    if(fd < 0) return 1;
    std::string blob;
    std::vector<std::string> payloads;
    payloads.reserve(total);
    for(size_t i = 1; i <= total; ++i) {
        std::string p = "pipeline #" + std::to_string(i);
        payloads.push_back(p);
        blob += pack_frame(static_cast<uint32_t>(i), p);
    }
    auto t0 = Clock::now();
    size_t sent = 0;
    while(sent < blob.size()) {
        ssize_t n = ::send(fd, blob.data() + sent, blob.size() - sent, 0);
        if(n <= 0) { if(n < 0 && errno == EINTR) continue; break; }
        sent += static_cast<size_t>(n);
    }
    size_t ok = 0;
    for(size_t i = 0; i < total; ++i) {
        Response r = recv_one(fd);
        if(!check(r, static_cast<uint32_t>(i + 1), TYPE_ECHO, payloads[i])) {
            std::cerr << "[-] pipeline #" << (i + 1) << " 校验失败\n";
            break;
        }
        ++ok;
    }
    double sec = std::chrono::duration<double>(Clock::now() - t0).count();
    ::close(fd);
    report("pipeline", total, ok, sec, {});
    return ok == total ? 0 : 1;
}

// 模式 3：多连接并发，每连接 batch pipeline；seq 全局唯一可校验
static int run_concurrent(const std::string& host, uint16_t port, size_t conns,
                          size_t total, size_t batch) {
    if(conns == 0) conns = 1;
    if(batch == 0) batch = 1;
    size_t per_conn = std::max<size_t>(1, total / conns);
    size_t loops = std::max<size_t>(1, per_conn / batch);
    size_t planned = conns * loops * batch;

    std::mutex mu;
    size_t all_ok = 0;
    std::vector<double> all_rtts;
    std::vector<std::thread> threads;
    threads.reserve(conns);

    for(size_t tid = 0; tid < conns; ++tid) {
        threads.emplace_back([&, tid]() {
            int fd = connect_to(host, port);
            if(fd < 0) return;
            size_t local_ok = 0;
            std::vector<double> local_rtts;
            for(size_t loop = 0; loop < loops; ++loop) {
                std::string blob;
                std::vector<uint32_t> seqs;
                std::vector<std::string> payloads;
                for(size_t j = 0; j < batch; ++j) {
                    uint32_t seq = static_cast<uint32_t>(tid * 10000000ULL + loop * batch + j + 1);
                    std::string p = "c" + std::to_string(tid) + " #" + std::to_string(loop * batch + j + 1);
                    seqs.push_back(seq);
                    payloads.push_back(p);
                    blob += pack_frame(seq, p);
                }
                auto t0 = Clock::now();
                size_t sent = 0;
                while(sent < blob.size()) {
                    ssize_t n = ::send(fd, blob.data() + sent, blob.size() - sent, 0);
                    if(n <= 0) { if(n < 0 && errno == EINTR) continue; break; }
                    sent += static_cast<size_t>(n);
                }
                for(size_t j = 0; j < batch; ++j) {
                    Response r = recv_one(fd);
                    if(!check(r, seqs[j], TYPE_ECHO, payloads[j])) return;
                    ++local_ok;
                }
                local_rtts.push_back(
                    std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
            }
            ::close(fd);
            std::lock_guard<std::mutex> lock(mu);
            all_ok += local_ok;
            all_rtts.insert(all_rtts.end(), local_rtts.begin(), local_rtts.end());
        });
    }
    auto t0 = Clock::now();
    for(auto& t : threads) t.join();
    double sec = std::chrono::duration<double>(Clock::now() - t0).count();
    report("concurrent", planned, all_ok, sec, all_rtts);
    return all_ok == planned ? 0 : 1;
}

// 模式 4：边界用例（校验 echo 修复 + 非法帧断开 + 半包 + 半关闭）
static int run_edge(const std::string& host, uint16_t port) {
    int fail = 0;
    // 4.1 seq 原样回显（type 必须是合法的 TYPE_ECHO，Python 脚本曾漏掉 seq 校验）
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            std::string pkt = pack_frame(4242, "hello-seq");
            ::send(fd, pkt.data(), pkt.size(), 0);
            Response r = recv_one(fd);
            bool ok = check(r, 4242, TYPE_ECHO, "hello-seq");
            std::cout << "[edge] seq 原样回显: " << (ok ? "PASS" : "FAIL")
                      << " (seq=" << r.seq << " type=" << static_cast<int>(r.type) << ")\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.2 非法协议：期望服务端断开（recv 到 EOF）
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            std::string pkt = pack_frame(1, "xx", TYPE_ECHO, 9);
            ::send(fd, pkt.data(), pkt.size(), 0);
            char c;
            ssize_t n = ::recv(fd, &c, 1, 0);
            bool ok = (n == 0);
            std::cout << "[edge] 非法协议断开: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.3 非法 type：服务端新增 type 校验后应断开
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            std::string pkt = pack_frame(1, "xx", 99);
            ::send(fd, pkt.data(), pkt.size(), 0);
            char c;
            ssize_t n = ::recv(fd, &c, 1, 0);
            bool ok = (n == 0);
            std::cout << "[edge] 非法 type 断开: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.3 半包：分 3 段发送，期望完整回显
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            std::string pkt = pack_frame(9, "split-header-and-body");
            size_t cuts[] = {4, 4, pkt.size() - 8};
            size_t off = 0;
            for(size_t c : cuts) {
                ::send(fd, pkt.data() + off, c, 0);
                off += c;
                usleep(100000);
            }
            Response r = recv_one(fd);
            bool ok = check(r, 9, TYPE_ECHO, "split-header-and-body");
            std::cout << "[edge] 半包拼帧: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.4 半关闭：发完 shutdown(SHUT_WR)，仍能收到回显
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            std::string payload(900, 'A');
            std::string pkt = pack_frame(1, payload);
            ::send(fd, pkt.data(), pkt.size(), 0);
            ::shutdown(fd, SHUT_WR);
            std::string got;
            char buf[DSH_READ_BUF_SIZE];
            ssize_t n;
            while((n = ::recv(fd, buf, sizeof(buf), 0)) > 0) got.append(buf, static_cast<size_t>(n));
            bool ok = (got == pkt);
            std::cout << "[edge] 半关闭回显: " << (ok ? "PASS" : "FAIL")
                      << " (" << got.size() << "/" << pkt.size() << " bytes)\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    std::cout << "EDGE-DONE fail=" << fail << "\n";
    return fail == 0 ? 0 : 1;
}

int main(int argc, char* argv[]) {
    if(argc < 4) {
        std::cerr << "usage: " << argv[0]
                  << " <host> <port> <seq|pipeline|concurrent|edge> [count] [conns] [batch]\n";
        return 1;
    }
    std::string host = argv[1];
    int port = std::atoi(argv[2]);
    std::string mode = argv[3];
    size_t count = argc > 4 ? std::strtoul(argv[4], nullptr, 10) : 100;
    size_t conns = argc > 5 ? std::strtoul(argv[5], nullptr, 10) : 20;
    size_t batch = argc > 6 ? std::strtoul(argv[6], nullptr, 10) : 1;
    if(port <= 0 || port > 65535) { std::cerr << "invalid port\n"; return 1; }

    if(mode == "seq")            return run_seq(host, static_cast<uint16_t>(port), count);
    if(mode == "pipeline")       return run_pipeline(host, static_cast<uint16_t>(port), count);
    if(mode == "concurrent")     return run_concurrent(host, static_cast<uint16_t>(port), conns, count, batch);
    if(mode == "edge")           return run_edge(host, static_cast<uint16_t>(port));
    std::cerr << "unknown mode: " << mode << "\n";
    return 1;
}
