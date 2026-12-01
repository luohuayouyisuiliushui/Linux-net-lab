// 单元测试：只测 Buffer 与 FrameCodec 的纯逻辑，不涉及网络与 epoll。
// 用最朴素的断言宏，不引入第三方测试框架（本机无 cmake，也无需为此加依赖）。
// 编译运行：make unit
#include "buffer.hpp"
#include "framecodec.hpp"
#include <cstdio>
#include <cstring>
#include <string>
using namespace std;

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

int main() {
    printf("=== Buffer ===\n");
    test_buffer_empty();
    test_buffer_append_retrieve();
    test_buffer_retrieve_more_than_readable();
    test_buffer_compaction();
    test_buffer_grow();
    test_buffer_append_string();
    test_buffer_append_zero();
    test_buffer_long_cycle();

    printf("=== FrameCodec ===\n");
    test_codec_serialize_layout();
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

    printf("\n断言 %d 个，失败 %d 个\n", g_total, g_failed);
    if(g_failed != 0) {
        printf("UNIT-TEST-FAIL\n");
        return 1;
    }
    printf("UNIT-TEST-OK\n");
    return 0;
}
