// C++ 测试客户端：网络四模式（seq / pipeline / concurrent / edge）+ 纯逻辑单元测试（unit）。
// 编译：在项目根执行 make client（产物 build/test_client）
// 用法：./build/test_client <host> <port> <mode> [count] [conns] [batch]
//       mode = ping | seq | pipeline | concurrent | edge
//       ./build/test_client unit    只跑 Buffer / FrameCodec 断言，不需要服务端
#include <arpa/inet.h>
#include "config.hpp"
#include "buffer.hpp"
#include "framecodec.hpp"
#include "uniquefd.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <mutex>
#include <poll.h>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using namespace std;
using namespace net;

using Clock = chrono::steady_clock;

static const uint8_t PROTO = 1;
static const uint8_t TYPE_ECHO = 1;
static const size_t HEADER_SIZE = 8;

// 8 字节头：protocol(1) | type(1) | length(2, htons) | seq_id(4, htonl)
static string pack_frame(uint32_t seq, const string& payload,
                              uint8_t type = TYPE_ECHO, uint8_t proto = PROTO) {
    string out(HEADER_SIZE, '\0');
    out[0] = static_cast<char>(proto);
    out[1] = static_cast<char>(type);
    uint16_t net_len = htons(static_cast<uint16_t>(payload.size()));
    uint32_t net_seq = htonl(seq);
    memcpy(&out[2], &net_len, sizeof(net_len));
    memcpy(&out[4], &net_seq, sizeof(net_seq));
    out.append(payload);
    return out;
}

// 构造头里显式写 body 长度、不跟 body 的帧：专供非法长度用例（len=0 / len>MAX）
static string pack_frame_raw(uint32_t seq, uint16_t body_len, uint8_t type = TYPE_ECHO,
                             uint8_t proto = PROTO) {
    string out(HEADER_SIZE, '\0');
    out[0] = static_cast<char>(proto);
    out[1] = static_cast<char>(type);
    uint16_t net_len = htons(body_len);
    uint32_t net_seq = htonl(seq);
    memcpy(&out[2], &net_len, sizeof(net_len));
    memcpy(&out[4], &net_seq, sizeof(net_seq));
    return out;
}

struct Response {
    bool ok = false;
    uint8_t proto = 0, type = 0;
    uint16_t length = 0;
    uint32_t seq = 0;
    string payload;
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

static int connect_to(const string& host, uint16_t port) {
    int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if(fd < 0) { perror("socket"); return -1; }
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if(inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        cerr << "invalid host: " << host << "\n";
        ::close(fd);
        return -1;
    }

    // 非阻塞 connect + 5s 上限：跨机网络不通时不能按系统默认 SYN 重试挂一两分钟。
    int r = ::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
    if(r < 0 && errno != EINPROGRESS) {
        perror("connect");
        ::close(fd);
        return -1;
    }
    if(r < 0) {
        struct pollfd pfd{fd, POLLOUT, 0};
        int pr;
        do { pr = ::poll(&pfd, 1, 5000); } while(pr < 0 && errno == EINTR);
        if(pr == 0) {
            cerr << "connect 超时（5s）: " << host << ":" << port << "\n";
            ::close(fd);
            return -1;
        }
        if(pr < 0) {
            perror("poll");
            ::close(fd);
            return -1;
        }
        int err = 0;
        socklen_t len = sizeof(err);
        if(::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0) {
            cerr << "connect 失败: " << host << ":" << port << " "
                 << std::strerror(err ? err : errno) << "\n";
            ::close(fd);
            return -1;
        }
    }

    // 恢复阻塞模式，并给收发都加 5s 上限：服务端卡住时测试要报 FAIL，不能永久阻塞
    int flags = ::fcntl(fd, F_GETFL, 0);
    if(flags >= 0) ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    struct timeval tv{};
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

static bool check(const Response& r, uint32_t exp_seq, uint8_t exp_type,
                  const string& exp_payload) {
    return r.ok && r.proto == PROTO && r.type == exp_type && r.seq == exp_seq &&
           r.payload == exp_payload;
}

// 等对端断开：FIN(recv==0) 与 RST(ECONNRESET/EPIPE) 都算服务端主动断开；
// 超时、或还能读到数据，返回 false。避免把 RST 误判成 FAIL。
static bool wait_closed(int fd, int timeout_ms = 3000) {
    struct timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    char c = 0;
    ssize_t n = ::recv(fd, &c, 1, 0);
    if(n == 0) return true;
    if(n < 0 && (errno == ECONNRESET || errno == EPIPE)) return true;
    return false;
}

static void report(const string& name, size_t planned, size_t ok, double sec,
                   const vector<double>& rtts, const string& extra = "") {
    cout << "\n========== " << name << " ==========\n";
    cout << "[" << name << "] 计划 " << planned << "  成功 " << ok
              << "  失败 " << (planned - ok) << "\n";
    cout << "[" << name << "] 耗时 " << sec << " s";
    if(sec > 0 && ok) cout << "  吞吐 " << static_cast<size_t>(ok / sec) << " req/s";
    cout << "\n";
    if(!rtts.empty()) {
        double sum = 0;
        for(double x : rtts) sum += x;
        vector<double> s = rtts;
        sort(s.begin(), s.end());
        auto pct = [&](double q) { return s[min(s.size() - 1,
                             static_cast<size_t>(s.size() * q))]; };
        cout << "[" << name << "] RTT 平均 " << sum / s.size() << "ms  p95 "
                  << pct(0.95) << "ms  p99 " << pct(0.99) << "ms\n";
    }
    if(!extra.empty()) cout << "[" << name << "] 口径 " << extra << "\n";
    cout << "==============================\n";
}

// 模式 1：单连接顺序收发，校验 seq/type/payload 并计时
static int g_total  = 0;
static int g_failed = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        ++g_total;                                                         \
        if(!(cond)) {                                                      \
            ++g_failed;                                                    \
            fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                                  \
    } while(0)

#define CHECK_EQ(a, b)                                                     \
    do {                                                                   \
        ++g_total;                                                         \
        auto _va = (a);                                                    \
        auto _vb = (b);                                                    \
        if(!(_va == _vb)) {                                                \
            ++g_failed;                                                    \
            fprintf(stderr, "  FAIL %s:%d  %s != %s\n",                    \
                    __FILE__, __LINE__, #a, #b);                           \
        }                                                                  \
    } while(0)

static void case_begin(const char* name) { printf("[case] %s\n", name); }

// ---------------------------------------------------------------- Buffer

static void test_buffer_empty() {
    case_begin("buffer: 初始为空");
    Buffer b;
    CHECK(b.empty());
    CHECK_EQ(b.readable_bytes(), 0u);
}

static void test_buffer_append_retrieve() {
    case_begin("buffer: append/retrieve 游标推进");
    Buffer b;
    b.append("hello", 5);
    CHECK(!b.empty());
    CHECK_EQ(b.readable_bytes(), 5u);
    CHECK(memcmp(b.peek(), "hello", 5) == 0);

    b.retrieve(2);                       // 部分消费
    CHECK_EQ(b.readable_bytes(), 3u);
    CHECK(memcmp(b.peek(), "llo", 3) == 0);

    b.retrieve(3);                       // 消费完
    CHECK(b.empty());
    CHECK_EQ(b.readable_bytes(), 0u);
}

static void test_buffer_retrieve_more_than_readable() {
    case_begin("buffer: retrieve 超过可读长度时清空");
    Buffer b;
    b.append("abc", 3);
    b.retrieve(100);                     // 防御行为：直接清空
    CHECK(b.empty());
    CHECK_EQ(b.readable_bytes(), 0u);
}

static void test_buffer_compaction() {
    case_begin("buffer: 尾部不足时搬移，数据顺序不能乱");
    // 容量 16：先写 10 再读掉 8，read_index_=8、可读 2、尾部剩 6。
    // 再追加 10 字节：6 + 8 >= 10，应走搬移而不是扩容。
    Buffer b(16);
    b.append(string(10, 'A').data(), 10);
    b.retrieve(8);
    CHECK_EQ(b.readable_bytes(), 2u);

    b.append(string(10, 'B').data(), 10);
    CHECK_EQ(b.readable_bytes(), 12u);

    string got(b.peek(), b.readable_bytes());
    CHECK(got == string(2, 'A') + string(10, 'B'));   // 顺序与内容都必须对
}

static void test_buffer_compaction_overlap() {
    case_begin("buffer: 搬移时源/目标重叠（read_index_ < 可读长度）");
    // 容量 16：写 14 读 2 → read_index_=2、可读 12、尾部剩 2。
    // 再追加 4：2 + 2 >= 4 走搬移，源 [2,14) 与目标 [0,12) 重叠。
    // 上面那条 compaction 用例的区间是不重叠的，覆盖不到这里。
    Buffer b(16);
    string first;
    for(int i = 0; i < 14; ++i) first += static_cast<char>('a' + i);
    b.append(first.data(), 14);
    b.retrieve(2);
    CHECK_EQ(b.readable_bytes(), 12u);

    b.append("WXYZ", 4);
    CHECK_EQ(b.readable_bytes(), 16u);
    CHECK(string(b.peek(), b.readable_bytes()) == first.substr(2) + "WXYZ");
}

static void test_buffer_grow() {
    case_begin("buffer: 超出容量时扩容");
    Buffer b(8);
    string big(100, 'x');
    b.append(big.data(), big.size());
    CHECK_EQ(b.readable_bytes(), 100u);
    CHECK(string(b.peek(), 100) == big);
}

static void test_buffer_append_string() {
    case_begin("buffer: append(string) 重载");
    Buffer b;
    string s = "abcdef";
    b.append(s);
    CHECK_EQ(b.readable_bytes(), s.size());
    CHECK(string(b.peek(), b.readable_bytes()) == s);
}

static void test_buffer_append_zero() {
    case_begin("buffer: append 0 字节不改状态");
    Buffer b;
    b.append("x", 0);
    CHECK(b.empty());
}

static void test_buffer_long_cycle() {
    case_begin("buffer: 反复读写 1000 轮不错位");
    Buffer b(32);
    size_t expect_total = 0;
    for(int i = 0; i < 1000; ++i) {
        string s = "frame-" + to_string(i) + ";";
        b.append(s.data(), s.size());
        expect_total += s.size();
        CHECK_EQ(b.readable_bytes(), expect_total);
        string got(b.peek(), b.readable_bytes());
        CHECK(got.back() == ';');
        b.retrieve(b.readable_bytes());   // 每轮消费干净
        expect_total = 0;
    }
    CHECK(b.empty());
}

// ------------------------------------------------------------ FrameCodec

static string make_frame(uint8_t proto, uint8_t type, uint16_t len, uint32_t seq,
                         const string& body) {
    FrameCodec::Header h;
    h.protocol = proto;
    h.type     = type;
    h.length   = len;
    h.seq_id   = seq;
    return FrameCodec::serialize_header(h) + body;
}

static void test_codec_serialize_layout() {
    case_begin("codec: 序列化字节布局与网络序");
    FrameCodec::Header h;
    h.protocol = 0x01;
    h.type     = 0x02;
    h.length   = 0x0102;
    h.seq_id   = 0x01020304;
    string s = FrameCodec::serialize_header(h);
    CHECK_EQ(s.size(), (size_t)FrameCodec::HEADER_SIZE);
    CHECK((unsigned char)s[0] == 0x01);
    CHECK((unsigned char)s[1] == 0x02);
    CHECK((unsigned char)s[2] == 0x01);    // length 高字节在前（htons）
    CHECK((unsigned char)s[3] == 0x02);
    CHECK((unsigned char)s[4] == 0x01);    // seq 高字节在前（htonl）
    CHECK((unsigned char)s[5] == 0x02);
    CHECK((unsigned char)s[6] == 0x03);
    CHECK((unsigned char)s[7] == 0x04);
}

static void test_codec_write_header_matches() {
    case_begin("codec: write_header 与 serialize_header 逐字节一致");
    // 热路径改用栈数组 + write_header，两者必须是同一份字节布局
    FrameCodec::Header h;
    h.protocol = 0x01;
    h.type     = 0x02;
    h.length   = 0x0102;
    h.seq_id   = 0x01020304;
    char buf[FrameCodec::HEADER_SIZE];
    FrameCodec::write_header(h, buf);
    CHECK(string(buf, FrameCodec::HEADER_SIZE) == FrameCodec::serialize_header(h));
}

static void test_codec_valid_frame() {
    case_begin("codec: 合法帧解析");
    FrameCodec codec;
    string payload = "hello";
    string frame = make_frame(1, 1, (uint16_t)payload.size(), 42, payload);
    auto msg = codec.parse_frame(frame.data(), frame.size());
    CHECK(msg.has_value());
    CHECK_EQ((int)msg->hdr.protocol, 1);
    CHECK_EQ((int)msg->hdr.type, 1);
    CHECK_EQ(msg->hdr.length, (uint16_t)5);
    CHECK_EQ(msg->hdr.seq_id, (uint32_t)42);
    CHECK(msg->payload == payload);
    CHECK(!codec.failed());
}

static void test_codec_half_packet() {
    case_begin("codec: 半包返回 nullopt 且不算错误");
    FrameCodec codec;
    string frame = make_frame(1, 1, 10, 7, string(10, 'x'));

    auto msg = codec.parse_frame(frame.data(), 4);      // 半个头
    CHECK(!msg.has_value());
    CHECK(!codec.failed());

    msg = codec.parse_frame(frame.data(), 12);          // 头全、body 不全
    CHECK(!msg.has_value());
    CHECK(!codec.failed());

    msg = codec.parse_frame(frame.data(), frame.size()); // 全了
    CHECK(msg.has_value());
    CHECK_EQ(msg->payload.size(), (size_t)10);
}

static void test_codec_bad_protocol() {
    case_begin("codec: 非法 protocol 判定坏帧");
    FrameCodec codec;
    string frame = make_frame(9, 1, 2, 1, "xx");
    auto msg = codec.parse_frame(frame.data(), frame.size());
    CHECK(!msg.has_value());
    CHECK(codec.failed());
}

static void test_codec_bad_type() {
    case_begin("codec: 非法 type 判定坏帧");
    FrameCodec codec;
    string frame = make_frame(1, 99, 2, 1, "xx");
    auto msg = codec.parse_frame(frame.data(), frame.size());
    CHECK(!msg.has_value());
    CHECK(codec.failed());
}

static void test_codec_zero_length() {
    case_begin("codec: length==0 判定坏帧");
    FrameCodec codec;
    string frame = make_frame(1, 1, 0, 1, "");
    auto msg = codec.parse_frame(frame.data(), frame.size());
    CHECK(!msg.has_value());
    CHECK(codec.failed());
}

static void test_codec_oversize() {
    case_begin("codec: length 超过上限判定坏帧");
    // uint16_t 表达不了 65536：MAX=65535 时 "MAX+1" 会回绕成 0，
    // 用例就退化成 "length==0"，看起来绿但测的不是超限。显式跳过，别给假绿。
    if(FrameCodec::MAX_BODY_LEN >= 65535) {
        printf("  SKIP: MAX_BODY_LEN=%zu，uint16_t 无法表达更大的 length\n",
               static_cast<size_t>(FrameCodec::MAX_BODY_LEN));
        return;
    }
    FrameCodec codec;
    uint16_t over = static_cast<uint16_t>(FrameCodec::MAX_BODY_LEN + 1);
    string frame = make_frame(1, 1, over, 1, "");
    auto msg = codec.parse_frame(frame.data(), frame.size());
    CHECK(!msg.has_value());
    CHECK(codec.failed());
}

static void test_codec_max_len_exact() {
    case_begin("codec: length == MAX 是合法上限（不是 MAX-1）");
    FrameCodec codec;
    uint16_t len = FrameCodec::MAX_BODY_LEN;
    string payload(len, 'z');
    string frame = make_frame(1, 1, len, 5, payload);
    auto msg = codec.parse_frame(frame.data(), frame.size());
    CHECK(msg.has_value());
    CHECK_EQ(msg->payload.size(), (size_t)len);
    CHECK(!codec.failed());
}

static void test_codec_failure_is_sticky() {
    case_begin("codec: 坏帧标记是粘性的");
    FrameCodec codec;
    string bad = make_frame(9, 1, 2, 1, "xx");
    codec.parse_frame(bad.data(), bad.size());
    CHECK(codec.failed());

    // 之后即使给一个完全合法的帧，也必须是 nullopt（连接应当已被断开）
    string good = make_frame(1, 1, 2, 2, "yy");
    auto msg = codec.parse_frame(good.data(), good.size());
    CHECK(!msg.has_value());
    CHECK(codec.failed());
}

static void test_codec_multiple_frames() {
    case_begin("codec: 连续多帧按序解析（模拟 Connection 用法）");
    FrameCodec codec;
    string buf;
    for(int i = 1; i <= 3; ++i)
        buf += make_frame(1, 1, 4, (uint32_t)i, "data");

    size_t consumed = 0;
    int count = 0;
    while(true) {
        auto msg = codec.parse_frame(buf.data() + consumed, buf.size() - consumed);
        if(!msg) break;
        ++count;
        CHECK_EQ(msg->hdr.seq_id, (uint32_t)count);
        CHECK(msg->payload == "data");
        consumed += FrameCodec::HEADER_SIZE + msg->payload.size();
    }
    CHECK_EQ(count, 3);
    CHECK_EQ(consumed, buf.size());
    CHECK(!codec.failed());
}

static void test_codec_straddle_feed() {
    case_begin("codec: 逐字节喂入也能解出完整帧");
    FrameCodec codec;
    string frame = make_frame(1, 1, 5, 88, "abcde");
    string acc;
    FrameCodec::ParsedMessage out;
    bool got = false;
    for(size_t i = 0; i < frame.size(); ++i) {
        acc.push_back(frame[i]);
        auto msg = codec.parse_frame(acc.data(), acc.size());
        if(msg) { out = msg.value(); got = true; }
    }
    CHECK(got);
    CHECK_EQ(out.hdr.seq_id, (uint32_t)88);
    CHECK(out.payload == "abcde");
    CHECK(!codec.failed());
}

// ---------------------------------------------------------------- UniqueFd

static void test_uniquefd_move_and_reset() {
    case_begin("uniquefd: 接管/自 reset/移动/析构关闭");
    UniqueFd empty;
    CHECK_EQ(empty.get(), -1);

    int p[2];
    CHECK_EQ(::pipe(p), 0);
    {
        UniqueFd owner(p[0]);
        CHECK_EQ(owner.get(), p[0]);
        owner.reset(p[0]);                       // 同一个 fd：必须什么都不做
        CHECK(::fcntl(p[0], F_GETFD) >= 0);

        UniqueFd moved(std::move(owner));        // 移动构造：源变 -1
        CHECK_EQ(owner.get(), -1);
        CHECK_EQ(moved.get(), p[0]);

        UniqueFd assigned;
        assigned = std::move(moved);             // 移动赋值
        CHECK_EQ(moved.get(), -1);
        CHECK_EQ(assigned.get(), p[0]);
    }
    // 离开作用域后 fd 必须已关闭
    CHECK(::fcntl(p[0], F_GETFD) < 0);
    CHECK_EQ(errno, EBADF);
    ::close(p[1]);
}

static void test_uniquefd_reset_closes_old() {
    case_begin("uniquefd: reset 新 fd 时关闭旧 fd");
    int p[2];
    CHECK_EQ(::pipe(p), 0);
    UniqueFd f(p[0]);
    f.reset(p[1]);
    CHECK_EQ(f.get(), p[1]);
    CHECK(::fcntl(p[0], F_GETFD) < 0);
    CHECK_EQ(errno, EBADF);
}

// 单元测试入口：只测 Buffer 与 FrameCodec 的纯逻辑，不需要服务端。
// 返回 0 表示全部断言通过。
static int run_unit() {
    printf("=== Buffer ===\n");
    test_buffer_empty();
    test_buffer_append_retrieve();
    test_buffer_retrieve_more_than_readable();
    test_buffer_compaction();
    test_buffer_compaction_overlap();
    test_buffer_grow();
    test_buffer_append_string();
    test_buffer_append_zero();
    test_buffer_long_cycle();

    printf("=== FrameCodec ===\n");
    test_codec_serialize_layout();
    test_codec_write_header_matches();
    test_codec_valid_frame();
    test_codec_half_packet();
    test_codec_bad_protocol();
    test_codec_bad_type();
    test_codec_zero_length();
    test_codec_oversize();
    test_codec_max_len_exact();
    test_codec_failure_is_sticky();
    test_codec_multiple_frames();
    test_codec_straddle_feed();

    printf("=== UniqueFd ===\n");
    test_uniquefd_move_and_reset();
    test_uniquefd_reset_closes_old();

    printf("\n断言 %d 个，失败 %d 个\n", g_total, g_failed);
    if(g_failed != 0) {
        printf("UNIT-TEST-FAIL\n");
        return 1;
    }
    printf("UNIT-TEST-OK\n");
    return 0;
}

static int run_seq(const string& host, uint16_t port, size_t total) {
    int fd = connect_to(host, port);
    if(fd < 0) return 1;
    size_t ok = 0;
    vector<double> rtts;
    auto start_all = Clock::now();
    for(size_t i = 1; i <= total; ++i) {
        string payload = "seq #" + to_string(i);
        uint32_t seq = static_cast<uint32_t>(i);
        string pkt = pack_frame(seq, payload);
        auto t0 = Clock::now();
        if(::send(fd, pkt.data(), pkt.size(), 0) != static_cast<ssize_t>(pkt.size())) {
            cerr << "[-] seq=" << seq << " send 失败\n";
            break;
        }
        Response r = recv_one(fd);
        if(!check(r, seq, TYPE_ECHO, payload)) {
            cerr << "[-] seq=" << seq << " 校验失败: ok=" << r.ok
                      << " seq=" << r.seq << " type=" << static_cast<int>(r.type)
                      << " len=" << r.length << "\n";
            break;
        }
        double ms = chrono::duration<double, milli>(Clock::now() - t0).count();
        rtts.push_back(ms);
        ++ok;
    }
    double sec = chrono::duration<double>(Clock::now() - start_all).count();
    ::close(fd);
    report("seq", total, ok, sec, rtts);
    return ok == total ? 0 : 1;
}

// 模式 2：单连接 pipeline，一次发完再统一校验
static int run_pipeline(const string& host, uint16_t port, size_t total) {
    int fd = connect_to(host, port);
    if(fd < 0) return 1;
    string blob;
    vector<string> payloads;
    payloads.reserve(total);
    for(size_t i = 1; i <= total; ++i) {
        string p = "pipeline #" + to_string(i);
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
            cerr << "[-] pipeline #" << (i + 1) << " 校验失败\n";
            break;
        }
        ++ok;
    }
    double sec = chrono::duration<double>(Clock::now() - t0).count();
    ::close(fd);
    report("pipeline", total, ok, sec, {},
           "吞吐是单连接批量发送+解析的速度，受客户端与网络限制，不是服务端上限");
    return ok == total ? 0 : 1;
}

// 模式 3：多连接并发，每连接 batch pipeline；seq 全局唯一可校验
static int run_concurrent(const string& host, uint16_t port, size_t conns,
                          size_t total, size_t batch) {
    // seq = tid * 10^7 + ...：tid 超过 429 就溢出 uint32，逐帧校验会静默失效
    if(conns > 400) {
        cerr << "conns 过大（>400 会让 seq 溢出 uint32，校验失效）\n";
        return 1;
    }
    if(conns == 0) conns = 1;
    if(batch == 0) batch = 1;
    size_t per_conn = max<size_t>(1, total / conns);
    size_t loops = max<size_t>(1, per_conn / batch);
    size_t planned = conns * loops * batch;

    mutex mu;
    size_t all_ok = 0;
    vector<double> all_rtts;
    vector<thread> threads;
    threads.reserve(conns);

    for(size_t tid = 0; tid < conns; ++tid) {
        threads.emplace_back([&, tid]() {
            int fd = connect_to(host, port);
            if(fd < 0) return;
            size_t local_ok = 0;
            vector<double> local_rtts;
            for(size_t loop = 0; loop < loops; ++loop) {
                string blob;
                vector<uint32_t> seqs;
                vector<string> payloads;
                for(size_t j = 0; j < batch; ++j) {
                    uint32_t seq = static_cast<uint32_t>(tid * 10000000ULL + loop * batch + j + 1);
                    string p = "c" + to_string(tid) + " #" + to_string(loop * batch + j + 1);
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
                    chrono::duration<double, milli>(Clock::now() - t0).count());
            }
            ::close(fd);
            lock_guard<mutex> lock(mu);
            all_ok += local_ok;
            all_rtts.insert(all_rtts.end(), local_rtts.begin(), local_rtts.end());
        });
    }
    auto t0 = Clock::now();
    for(auto& t : threads) t.join();
    double sec = chrono::duration<double>(Clock::now() - t0).count();
    report("concurrent", planned, all_ok, sec, all_rtts,
           "RTT 是每批 " + to_string(batch) + " 帧的往返，不是单帧延迟；batch=1 才能对比 seq");
    return all_ok == planned ? 0 : 1;
}

// 模式 4：边界用例（校验 echo 修复 + 非法帧断开 + 半包 + 半关闭）
static int run_edge(const string& host, uint16_t port) {
    int fail = 0;
    // 4.1 seq 原样回显（type 必须是合法的 TYPE_ECHO，Python 脚本曾漏掉 seq 校验）
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            string pkt = pack_frame(4242, "hello-seq");
            ::send(fd, pkt.data(), pkt.size(), 0);
            Response r = recv_one(fd);
            bool ok = check(r, 4242, TYPE_ECHO, "hello-seq");
            cout << "[edge] seq 原样回显: " << (ok ? "PASS" : "FAIL")
                      << " (seq=" << r.seq << " type=" << static_cast<int>(r.type) << ")\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.2 非法协议：期望服务端断开（recv 到 EOF）
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            string pkt = pack_frame(1, "xx", TYPE_ECHO, 9);
            ::send(fd, pkt.data(), pkt.size(), 0);
            bool ok = wait_closed(fd);
            cout << "[edge] 非法协议断开: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.3 非法 type：服务端新增 type 校验后应断开
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            string pkt = pack_frame(1, "xx", 99);
            ::send(fd, pkt.data(), pkt.size(), 0);
            bool ok = wait_closed(fd);
            cout << "[edge] 非法 type 断开: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.3 半包：分 3 段发送，期望完整回显
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            string pkt = pack_frame(9, "split-header-and-body");
            size_t cuts[] = {4, 4, pkt.size() - 8};
            size_t off = 0;
            for(size_t c : cuts) {
                ::send(fd, pkt.data() + off, c, 0);
                off += c;
                usleep(100000);
            }
            Response r = recv_one(fd);
            bool ok = check(r, 9, TYPE_ECHO, "split-header-and-body");
            cout << "[edge] 半包拼帧: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.4 逐字节半包：每字节间隔 2ms，ET 下必须攒够整帧再回显
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            string payload = "byte-by-byte";
            string pkt = pack_frame(77, payload);
            bool sent = true;
            for(char ch : pkt) {
                if(::send(fd, &ch, 1, 0) != 1) { sent = false; break; }
                usleep(2000);
            }
            Response r = sent ? recv_one(fd) : Response{};
            bool ok = sent && check(r, 77, TYPE_ECHO, payload);
            cout << "[edge] 逐字节半包: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.5 非法长度：len=0 / len>MAX，服务端必须在读完头后主动断开
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            string pkt = pack_frame_raw(1, 0);
            ::send(fd, pkt.data(), pkt.size(), 0);
            bool ok = wait_closed(fd);
            cout << "[edge] 非法长度(len=0) 断开: " << (ok ? "PASS" : "FAIL") << "\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    {
        if(FrameCodec::MAX_BODY_LEN >= 65535) {
            cout << "[edge] 非法长度(len>MAX): SKIP（uint16_t 无法表达更大的 length）\n";
        } else {
            int fd = connect_to(host, port);
            if(fd >= 0) {
                uint16_t over = static_cast<uint16_t>(FrameCodec::MAX_BODY_LEN + 1);
                string pkt = pack_frame_raw(2, over);
                ::send(fd, pkt.data(), pkt.size(), 0);
                bool ok = wait_closed(fd);
                cout << "[edge] 非法长度(len>MAX) 断开: " << (ok ? "PASS" : "FAIL") << "\n";
                if(!ok) ++fail;
                ::close(fd);
            } else ++fail;
        }
    }
    // 4.6 半关闭：发完 shutdown(SHUT_WR)，仍能收到回显
    {
        int fd = connect_to(host, port);
        if(fd >= 0) {
            // body 不能超过编译期上限（默认 1024；用 -D 调到 64 时 900 会被判非法帧）
            string payload(std::min<std::size_t>(900, FrameCodec::MAX_BODY_LEN), 'A');
            string pkt = pack_frame(1, payload);
            ::send(fd, pkt.data(), pkt.size(), 0);
            ::shutdown(fd, SHUT_WR);
            string got;
            char buf[net::kReadBufSize];
            ssize_t n;
            while((n = ::recv(fd, buf, sizeof(buf), 0)) > 0) got.append(buf, static_cast<size_t>(n));
            bool ok = (got == pkt);
            cout << "[edge] 半关闭回显: " << (ok ? "PASS" : "FAIL")
                      << " (" << got.size() << "/" << pkt.size() << " bytes)\n";
            if(!ok) ++fail;
            ::close(fd);
        } else ++fail;
    }
    // 4.7 突发建连：连续 connect 后立刻 close，服务端不能漏 fd、不能丢后续连接
    {
        int done = 0;
        for(int i = 0; i < 200; ++i) {
            int fd = connect_to(host, port);
            if(fd < 0) break;
            ::close(fd);
            ++done;
        }
        bool ok = (done == 200);
        cout << "[edge] 突发建连: " << (ok ? "PASS" : "FAIL")
                  << " (" << done << "/200 次建连即关)\n";
        if(!ok) ++fail;
    }
    cout << "EDGE-DONE fail=" << fail << "\n";
    return fail == 0 ? 0 : 1;
}

int main(int argc, char* argv[]) {
    // 单元测试不需要地址与端口：test_client unit
    if(argc >= 2 && string(argv[1]) == "unit")
        return run_unit();

    if(argc < 4) {
        cerr << "usage: " << argv[0]
                  << " <host> <port> <ping|seq|pipeline|concurrent|edge> [count] [conns] [batch]\n"
                  << "       " << argv[0] << " unit             只跑单元测试，不需要服务端\n";
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    string host = argv[1];
    int port = atoi(argv[2]);
    string mode = argv[3];
    size_t count = argc > 4 ? strtoul(argv[4], nullptr, 10) : 100;
    size_t conns = argc > 5 ? strtoul(argv[5], nullptr, 10) : 20;
    size_t batch = argc > 6 ? strtoul(argv[6], nullptr, 10) : 1;
    if(port <= 0 || port > 65535) { cerr << "invalid port\n"; return 1; }

    if(mode == "ping") {
        int fd = connect_to(host, static_cast<uint16_t>(port));
        if(fd < 0) return 1;
        ::close(fd);
        return 0;
    }
    if(mode == "seq")            return run_seq(host, static_cast<uint16_t>(port), count);
    if(mode == "pipeline")       return run_pipeline(host, static_cast<uint16_t>(port), count);
    if(mode == "concurrent")     return run_concurrent(host, static_cast<uint16_t>(port), conns, count, batch);
    if(mode == "edge")           return run_edge(host, static_cast<uint16_t>(port));
    cerr << "unknown mode: " << mode << "\n";
    return 1;
}
