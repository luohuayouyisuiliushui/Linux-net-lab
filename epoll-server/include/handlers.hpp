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

// 下面两个是"怎么接入新业务"的示例，未启用：
//
// 广播：需要访问全部连接，所以 handler 要持有连接表的访问方式。
//   ⚠ 一旦 handler 在回调里关闭了「别的」连接，就触发了 PITFALLS 附录里那条
//     data.ptr 裸指针隐患：同一次 epoll_wait 返回的批次里，后一个 Channel
//     可能已被前面的事件销毁。写广播前必须先给 EventLoop 加活跃集合校验，
//     否则就是 heap-use-after-free。
//   class BroadcastHandler {
//   public:
//       explicit BroadcastHandler(function<void(const string&)> fanout) : fanout_(move(fanout)) {}
//       void operator()(Connection& conn, const FrameCodec::ParsedMessage& msg) const {
//           fanout_(FrameCodec::serialize_header(msg.hdr) + msg.payload);
//       }
//   ...
//
// 别的协议：handler 里自己判断 msg.hdr.type，分派到不同处理分支即可，
// 不需要在 Server 的 accept 回调里加 if。
