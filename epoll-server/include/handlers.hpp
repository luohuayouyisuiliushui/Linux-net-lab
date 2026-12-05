#pragma once
#include "connection.hpp"
#include "framecodec.hpp"
#include <string>
using namespace std;

// 业务处理器集合。Server 只认 BusinessHandler 这个签名，
// 换业务只需要换一个 handler，不用动网络层。

// 回显：把请求帧原样发回（沿用 protocol/type/length/seq）。
class EchoHandler {
public:
    void operator()(Connection& conn, const FrameCodec::ParsedMessage& msg) const {
        conn.send_frame(msg.hdr, msg.payload);
    }
};

// 接入新业务的唯一改动点就是换掉注入给 EpollServer 的这个 handler。
// 两条边界，别为了"省事"把逻辑塞进 Server：
//   1. 广播类 handler 若要在回调里关闭「别的」连接，先看 PITFALLS 里 data.ptr
//      那条：同一次 epoll_wait 返回的批次里，后一个 Channel 可能已被前面的
//      事件关闭析构。
//   2. 新增帧类型不能只改 handler：合法 type 的判定写死在
//      FrameCodec::parse_header（framecodec.hpp），要连 codec 与 test_client
//      的用例一起改。这条见 README「协议」一节。
