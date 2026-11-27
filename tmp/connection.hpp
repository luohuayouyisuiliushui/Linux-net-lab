#pragma once 
#include "uniquefd.hpp"
#include "framecodec.hpp"
#include "channel.hpp"
#include <memory>
#include <functional>
#include <string>
class Connection : public enable_shared_from_this<Connection> {
public:
    using CloseCallback = function<void(int)>;
    using MessageCallback = function<void(int, const FrameCodec::ParsedMessage&)>;
    explicit Connection(UniqueFd&& fd, MessageCallback msg_cb, CloseCallback close_cb, function<void(Channel*)> channel_update_cb);
    ~Connection() = default;
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    void send_message(const string& payload);
    void connect_established();
    Channel* get_channel() { return channel_.get();}
private:
    void handle_read();
    void handle_write();
    void handle_close();
    void handle_error();
    void flush_send_buf();
    UniqueFd fd_;
    unique_ptr<Channel> channel_;
    FrameCodec codec_;
    string send_buf_;
    string recv_buf_;
    MessageCallback msg_cb_;
    CloseCallback close_cb_;
};