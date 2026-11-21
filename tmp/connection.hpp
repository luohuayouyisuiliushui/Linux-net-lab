#pragma once
#include "uniquefd.hpp"
#include "framecodec.hpp"
#include <unistd.h>
#include <iostream>
using namespace std;
class Connection {
private:
    UniqueFd fd_;
    FrameCodec codec_;
    std::string send_buf_;
public:
    explicit Connection(UniqueFd&& fd) : fd_(move(fd)) {}
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    // 我现在还不知道operator是干什么的
    void handle_read() {
        char buf[4096];
       
        while(true) { // 注册一个int信号，函数内吧valite类型的全局变量g_stop设置为1，退出循环就直接收尾处理，但是我感觉这样有问题，因为直接在一个函数内部这样搞，会阻塞的吧
            ssize_t n = read(fd_.get(), buf, sizeof(buf));
            if(n > 0) {
                codec_.append_raw_bytes(string(buf, n));
                while(auto msg_opt = codec_.extract_frame())
                    cout << "[业务层收到包] Type: " << (int)msg_opt.value().hdr.type 
                        << " | Payload: " << msg_opt.value().payload << std::endl;
            } else if(n == 0) cout << "Peer closed connection." << std::endl;
            else {
                if(errno == EINTR) continue;
                if(errno == EAGAIN || errno == EWOULDBLOCK) break; // 这里的处理逻辑不是简单断开，但是我记不得了，等下给我讲一下，不要作为重点来讲了
                perror("read");
                break;
            }
        }
    }
    void send_message(const string& payload) {
        string packet = codec_.pack(payload);
        send_buf_.append(packet); 
    }
    void handle_write() {
        if(send_buf_.empty()) return;
        ssize_t n = write(fd_.get(), send_buf_.data(), send_buf_.size());
        if(n > 0) {
            send_buf_.erase(0, n);
            cout << "Wrote " << n << " bytes to network." << endl;
        }
    }
};