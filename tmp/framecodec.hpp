#pragma once
#include <string>
#include <cstring>
#include <arpa/inet.h>
#include <optional>
#include <iostream>
using namespace std;
class FrameCodec {
private:
    string recv_buf_;
    struct Header {
        uint8_t protocol;
        uint8_t type;
        uint16_t length;
        uint32_t seq_id;
    };
    struct ParsedMessage {
        Header hdr;
        string payload;
    };
    static constexpr size_t HEADER_SIZE = sizeof(Header);
    uint16_t claculate_checksum(const string& data) const noexcept {
        uint32_t sum = 0;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
        for(size_t i = 0; i < data.size() - 1; i += 2)
            sum += (p[i] << 8) | p[i + 1];
        if(data.size() % 2 != 0) 
            sum += (p[data.size() - 1] << 8);
        while(sum >> 16)
            sum = (sum & 0xffff) + (sum >> 16); 
        return ~sum;
    }
    std::optional<size_t> get_length(const string& data) const {
        if(data.size() < HEADER_SIZE)
            return std::nullopt;
        Header hdr;
        memcpy(&hdr, data.data(), HEADER_SIZE);
        return ntohs(hdr.length);
    }
public:
    void append_raw_bytes(const string& data) {
        recv_buf_.append(data);
    }
    bool has_complete_frame() const {
        auto len_opt = get_length(recv_buf_);
        if(!len_opt.has_value()) return false;
        return recv_buf_.size() >= len_opt.value();
    }
    std::optional<ParsedMessage> extract_frame() {
        if(!has_complete_frame()) 
            return std::nullopt;
        size_t total_len = get_length(recv_buf_).value();
        ParsedMessage msg;
        memcpy(&msg.hdr, recv_buf_.data(), HEADER_SIZE);
        msg.payload = recv_buf_.substr(HEADER_SIZE, total_len - HEADER_SIZE);
        recv_buf_.erase(0, total_len);
        return msg;
    }
    string pack(const string& payload) const {
        Header hdr;
        hdr.protocol = 1;
        hdr.type = 8;
        hdr.length = htons(HEADER_SIZE + payload.size());
        hdr.seq_id = htonl(1);
        string packet;
        packet.append(reinterpret_cast<const char*>(&hdr), HEADER_SIZE);
        packet.append(payload);
        return packet;
    }
};