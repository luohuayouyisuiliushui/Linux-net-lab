#include "server.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include <vector>

namespace net {

// 逐包日志用：payload 完全由对端控制，原样打印能让客户端伪造出与真实日志
// 逐字节相同的行（含换行、终端转义）。规则：
//   可打印 ASCII 原样；合法 UTF-8（U+00A0 以上）原样，中文日志才可读；
//   控制字符与 C1 控制区（U+0080..U+009F，8 位终端里是转义序列引子）转成 \xNN。
static std::string log_safe(const std::string& s, std::size_t limit = 64) {
    std::string out;
    out.reserve(limit + 3);
    std::size_t i = 0, produced = 0;
    while(i < s.size() && produced < limit) {
        unsigned char ch = static_cast<unsigned char>(s[i]);

        if(ch < 0x80) {
            if(ch >= 0x20 && ch != 0x7F) {
                out += static_cast<char>(ch);
                ++produced; ++i;
                continue;
            }
        } else {
            std::size_t len = (ch & 0xE0) == 0xC0 ? 2 : (ch & 0xF0) == 0xE0 ? 3 : (ch & 0xF8) == 0xF0 ? 4 : 0;
            // 0xC0/0xC1 是过长编码，0xC2 是 C1 控制区，0xF5..0xFF 超出 U+10FFFF，都不放行
            bool shareable = (len == 2) ? ch >= 0xC3 : (len >= 3 && ch <= 0xF4);
            if(shareable && i + len <= s.size()) {
                bool valid = true;
                for(std::size_t k = 1; k < len; ++k)
                    if((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) { valid = false; break; }
                // 续字节落在 0x80..0xBF 还不够：首字节限定了第二字节的合法区间，
                // 否则会放行过长编码（E0 80..9F、F0 80..8F）、UTF-16 代理项（ED A0..BF）
                // 和超出 U+10FFFF 的码点（F4 90..BF）。
                if(valid) {
                    unsigned char c2 = static_cast<unsigned char>(s[i + 1]);
                    if(ch == 0xE0)      valid = c2 >= 0xA0;
                    else if(ch == 0xED) valid = c2 <= 0x9F;
                    else if(ch == 0xF0) valid = c2 >= 0x90;
                    else if(ch == 0xF4) valid = c2 <= 0x8F;
                }
                if(valid) {
                    out.append(s, i, len);
                    ++produced; i += len;
                    continue;
                }
            }
        }
        char esc[8];
        std::snprintf(esc, sizeof(esc), "\\x%02X", ch);
        out += esc;
        ++produced; ++i;
    }
    if(i < s.size()) out += "...";
    return out;
}

EpollServer::EpollServer(ServerConfig cfg, BusinessHandler handler)
    : cfg_(std::move(cfg)), handler_(std::move(handler))
{
    if(!handler_)
        throw std::runtime_error("EpollServer 需要一个业务处理器，不能为空");

    listen_fd_.reset(::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    if(listen_fd_.get() < 0)
        throw std::runtime_error("socket call failed: " + std::string(std::strerror(errno)));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(cfg_.port);
    // 监听地址是运行期配置：INADDR_ANY 只是 bind_addr="0.0.0.0" 的特例，不再硬编码在代码里。
    // main 已在解析命令行时拦过一遍；这里再校验一次，因为 EpollServer 也允许被程序化构造。
    if(::inet_pton(AF_INET, cfg_.bind_addr.c_str(), &addr.sin_addr) != 1)
        throw std::runtime_error("监听地址非法: \"" + cfg_.bind_addr +
                                 "\"（需要点分十进制 IPv4）");

    int opt = 1;
    if(::setsockopt(listen_fd_.get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
        throw std::runtime_error("setsockopt failed: " + std::string(std::strerror(errno)));
    if(::bind(listen_fd_.get(), reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
        throw std::runtime_error("bind call failed: " + std::string(std::strerror(errno)));
    if(::listen(listen_fd_.get(), static_cast<int>(cfg_.backlog)) < 0)
        throw std::runtime_error("listen call failed: " + std::string(std::strerror(errno)));

    // 预留一个空 fd：EMFILE 时先关掉它腾出槽位，把 accept 队列摘空，再重建
    // （单条摘取会留下"已握手但永远没人 accept"的连接，见 handle_new_connection）
    idle_fd_.reset(::open("/dev/null", O_RDONLY | O_CLOEXEC));
    if(idle_fd_.get() < 0)
        throw std::runtime_error("预留 fd 打开失败: " + std::string(std::strerror(errno)));

    accept_channel_ = std::make_unique<Channel>(&main_loop_, listen_fd_.get());
    accept_channel_->set_read_callback([this]() { this->handle_new_connection(); });
    accept_channel_->enable_reading();
    if(!accept_channel_->registered())
        throw std::runtime_error("listen fd 注册进 epoll 失败: " + std::string(std::strerror(errno)));

    // 周期定时器：空闲连接扫描 + 运行期统计共用（stats 只按 tick 检查，最坏滞后一个 tick）
    if(cfg_.idle_timeout > 0 || cfg_.stats_interval > 0) {
        timer_fd_.reset(::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC));
        if(timer_fd_.get() < 0)
            throw std::runtime_error("timerfd_create failed: " + std::string(std::strerror(errno)));
        struct itimerspec spec{};
        spec.it_interval.tv_sec = cfg_.timer_tick;
        spec.it_value.tv_sec    = cfg_.timer_tick;
        if(::timerfd_settime(timer_fd_.get(), 0, &spec, nullptr) < 0)
            throw std::runtime_error("timerfd_settime failed: " + std::string(std::strerror(errno)));

        timer_channel_ = std::make_unique<Channel>(&main_loop_, timer_fd_.get());
        timer_channel_->set_read_callback([this]() { this->handle_timer(); });
        timer_channel_->enable_reading();
        if(!timer_channel_->registered())
            throw std::runtime_error("timerfd 注册进 epoll 失败: " + std::string(std::strerror(errno)));
    }
    if(cfg_.stats_interval > 0)
        next_stats_ = std::chrono::steady_clock::now() +
                      std::chrono::seconds(cfg_.stats_interval);
}

EpollServer::~EpollServer() {
    stop();
}

void EpollServer::stop() { main_loop_.quit(); }

void EpollServer::run() {
    main_loop_.loop();
    // 停机排空：全体连接共享 --drain-ms 总预算，按 5ms 切片轮转（见 drain_outgoing）。
    // 不做这一步的话，signal -> quit -> 对象析构 会把 send_buf_ 里的数据直接丢掉
    // （实测压 4000 帧后停机，客户端只收到 43.6%）。
    if(cfg_.drain_ms > 0) {
        // 收尾分两步，各自使用一份 --drain-ms 预算：
        // 1) 先跑完 read-budget 排队的续读任务，把 recv_buf_ 里已收未解析的帧生成回显；
        // 2) 再按轮转排空发送缓冲。
        main_loop_.drain_pending_tasks(cfg_.drain_ms);
        drain_outgoing(cfg_.drain_ms);
    }
}

void EpollServer::drain_outgoing(int budget_ms) {
    if(connections_.empty()) return;
    const auto global_deadline = std::chrono::steady_clock::now() +
                                 std::chrono::milliseconds(budget_ms);
    // 先取快照：drain 过程中连接可能关闭（handle_close 会 erase connections_）
    std::vector<std::shared_ptr<Connection>> snapshot;
    snapshot.reserve(connections_.size());
    for(auto& kv : connections_) snapshot.push_back(kv.second);

    // 轮转切片：总预算固定为 budget_ms，每条连接每轮最多 5ms。
    // 旧实现把所有连接串行塞进同一个 deadline，注释却写"每条最多 200ms"：
    // 10000 条连接时每条实际只剩 20us。现在至少保证前若干条能拿到完整切片，
    // 剩下的在日志里明确报"未发完"，不假装排空了。
    const auto slice = std::chrono::milliseconds(5);
    const std::size_t n = snapshot.size();
    std::size_t start = 0;
    std::size_t pending = n;
    while(pending > 0 && std::chrono::steady_clock::now() < global_deadline) {
        pending = 0;
        for(std::size_t k = 0; k < n; ++k) {
            auto& conn = snapshot[(start + k) % n];
            if(conn->is_closed() || conn->send_buffer_bytes() == 0) continue;
            auto slice_deadline = std::min(global_deadline,
                std::chrono::steady_clock::now() + slice);
            if(!conn->drain_until(slice_deadline)) ++pending;
            if(std::chrono::steady_clock::now() >= global_deadline) break;
        }
        start = (start + 1) % n;
    }

    std::size_t unfinished = 0;
    for(auto& conn : snapshot)
        if(!conn->is_closed() && conn->send_buffer_bytes() > 0) ++unfinished;
    if(unfinished > 0)
        std::cerr << "[Server] 停机排空超时（总预算 " << budget_ms << "ms），仍有 "
                  << unfinished << " 条连接的用户态发送缓冲未发完" << std::endl;
}

// 丢弃新连接时不能每条打一行：刷连接时 cerr 会变成事件循环里的同步 I/O 放大。
// 这里按秒聚合，每秒最多一行，带上这一秒丢了多条。
void EpollServer::note_accept_dropped(const char* why, std::size_t count) {
    dropped_since_log_ += count;
    const auto now = std::chrono::steady_clock::now();
    if(now - last_drop_log_ < std::chrono::seconds(1)) return;
    std::cerr << "[Server] " << why;
    if(dropped_since_log_ > 0) std::cerr << "，约 1s 内丢弃 " << dropped_since_log_ << " 条新连接";
    std::cerr << "（max_conn=" << cfg_.max_connections << "，fd 上限见启动日志）" << std::endl;
    last_drop_log_ = now;
    dropped_since_log_ = 0;
}

void EpollServer::remove_connection(int fd) {
    auto it = connections_.find(fd);
    if(it == connections_.end()) return;
    // 不从 epoll 再摘一次：close_cb 只在 Connection::handle_close 里触发，
    // 而 handle_close 已经先 disable_all 把 fd DEL 掉了。
    // 把 shared_ptr 交给 loop 延后释放：同批 epoll_wait 返回的事件里可能还有
    // 这条连接的 Channel*，立即析构会让后续派发读到已释放内存。
    main_loop_.retire(std::move(it->second));
    connections_.erase(it);
    ++closed_total_;

    // 懒重建预留 fd：EMFILE 期间腾出的槽位可能到连接释放时才空出来
    if(idle_fd_.get() < 0) {
        idle_fd_.reset(::open("/dev/null", O_RDONLY | O_CLOEXEC));
        if(idle_fd_.get() < 0)
            std::cerr << "[Server] 警告: 预留 fd 重建失败（" << std::strerror(errno) << "）" << std::endl;
    }
}

void EpollServer::handle_timer() {
    // timerfd 在 ET 模式下必须把累计计数读干净，否则会反复触发；
    // EINTR 是被信号打断的正常返回，不算错
    uint64_t expirations = 0;
    ssize_t n = ::read(timer_fd_.get(), &expirations, sizeof(expirations));
    if(n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        std::perror("timerfd read failed");
        return;
    }
    if(cfg_.idle_timeout > 0) close_idle_connections();
    maybe_print_stats();
}

void EpollServer::maybe_print_stats() {
    if(cfg_.stats_interval <= 0) return;
    const auto now = std::chrono::steady_clock::now();
    if(now < next_stats_) return;

    // 计数器由每条连接增量维护，这里 O(1) 读取；比遍历连接表更稳（连接数上万时也是常数）
    const std::size_t send_total = send_buf_total_;
    std::cout << "[Stats] conns=" << connections_.size()
              << " accepted=" << accepted_total_
              << " closed=" << closed_total_
              << " idle_closed=" << idle_closed_total_
              << " rejected=" << rejected_total_
              << " emfile=" << emfile_total_
              << " send_buf=" << send_total << std::endl;
    next_stats_ = now + std::chrono::seconds(cfg_.stats_interval);
}

void EpollServer::close_idle_connections() {
    if(cfg_.idle_timeout <= 0) return;

    // 收集先于删除：close 回调里会 erase connections_，边遍历边删会失效
    std::vector<int> expired;
    expired.reserve(8);
    for(const auto& kv : connections_) {
        if(kv.second->idle_seconds() >= cfg_.idle_timeout)
            expired.push_back(kv.first);
    }
    for(int fd : expired) {
        auto it = connections_.find(fd);
        if(it == connections_.end()) continue;
        std::cout << "[Server] 空闲超时 " << cfg_.idle_timeout << "s，关闭 FD=" << fd << std::endl;
        it->second->force_close();   // 资源保护：不等排空，立即释放连接
        ++idle_closed_total_;
    }
}

void EpollServer::handle_new_connection() {
    // 单次 accept 事件的连接预算：连接风暴时不能无限循环，否则定时器与已有连接被饿住。
    // 到预算后把"继续 accept"排到本批事件之后，而不是靠 epoll_ctl(MOD) 重新武装——
    // 该 fd 的事件已在本批 events[] 里时，MOD 不保证再投递（见 PITFALLS 第 25 条）。
    constexpr std::size_t kAcceptBudget = 64;
    std::size_t accepted_this_call = 0;
    while(true) {
        // accept4 一次系统调用搞定「非阻塞 + CLOEXEC」：省掉一次 fcntl，
        // 也避免 fd 泄漏给将来 fork 出来的子进程。
        // 同时取出对端地址：--verbose 时能直接看到来源 IP:port，排障不需要再抓包。
        struct sockaddr_in peer{};
        socklen_t peer_len = sizeof(peer);
        int conn_fd = ::accept4(listen_fd_.get(), reinterpret_cast<struct sockaddr*>(&peer),
                                &peer_len, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if(conn_fd < 0) {
            if(errno == EINTR) continue;
            if(errno == EAGAIN || errno == EWOULDBLOCK) return;
            if(errno == EMFILE || errno == ENFILE) {
                // 关掉预留 fd 腾出一个描述符，然后把内核 accept 队列摘空再重建预留 fd。
                // 必须摘空而不是只摘一条：ET 模式下 listen fd 不会因为"队列还非空"
                // 再次触发，只处理一条会让其余已三次握手的连接无限期挂在队列里
                // （客户端 connect 成功，然后永远收不到任何响应）。
                // 这里不接管这些连接：accept 到就 close，对端立刻收到 RST/FIN。
                idle_fd_.reset();
                std::size_t drained = 0;
                while(true) {
                    int rejected = ::accept4(listen_fd_.get(), nullptr, nullptr,
                                             SOCK_NONBLOCK | SOCK_CLOEXEC);
                    if(rejected < 0) {
                        if(errno == EINTR) continue;
                        if(errno != EAGAIN && errno != EWOULDBLOCK)
                            std::perror("accept (EMFILE retry)");
                        break;
                    }
                    ::close(rejected);   // 每轮用完即还，腾出的槽位供下一次 accept
                    ++drained;
                }
                emfile_total_ += drained;
                idle_fd_.reset(::open("/dev/null", O_RDONLY | O_CLOEXEC));
                if(idle_fd_.get() < 0)
                    std::cerr << "[Server] 警告: 预留 fd 重建失败（" << std::strerror(errno)
                              << "），后续连接释放时会重试" << std::endl;
                note_accept_dropped("fd 耗尽（EMFILE/ENFILE），已摘空 accept 队列", drained);
                return;   // fd 已耗尽，本轮不再 accept
            }
            std::perror("accept");
            return;
        }
        ++accepted_total_;

        // 连接数上限：超过直接关掉，不进入连接表
        if(cfg_.max_connections > 0 && connections_.size() >= cfg_.max_connections) {
            ++rejected_total_;
            note_accept_dropped("连接数已达上限");
            ::close(conn_fd);
            continue;
        }

        // 逐连接关闭 Nagle：请求-响应型负载跨机时避免小包等 ACK。
        // 失败不致命（个别内核/协议栈不支持），静默继续。
        if(cfg_.tcp_nodelay) {
            int one = 1;
            (void)::setsockopt(conn_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        }

        // 业务回调：把 Connection 自己交给 handler，具体处理由注入的 handler 决定
        auto conn = std::make_shared<Connection>(&main_loop_, UniqueFd{conn_fd},
            [this](Connection& c, const FrameCodec::ParsedMessage& msg) {
                if(cfg_.verbose) {   // 逐包日志由 --verbose 打开；payload 必须转义后再打印
                    std::cout << "[Server 收包] FD=" << c.fd() << " seq=" << msg.hdr.seq_id
                              << " len=" << msg.payload.size()
                              << " Payload=" << log_safe(msg.payload) << std::endl;
                }
                // 业务异常的隔离边界：handler 是外部注入的代码，抛一次异常不能把整个
                // 事件循环带走（否则一个 handler bug 会杀掉全部连接）。只断当前这条。
                try {
                    handler_(c, msg);
                } catch(const std::exception& e) {
                    std::cerr << "[Server] 业务回调抛异常: " << e.what()
                              << "，断开 FD=" << c.fd() << std::endl;
                    c.force_close();
                } catch(...) {
                    std::cerr << "[Server] 业务回调抛未知异常，断开 FD=" << c.fd() << std::endl;
                    c.force_close();
                }
            },
            [this](int fd) { this->remove_connection(fd); },
            cfg_.send_high_water, cfg_.read_budget,
            &send_buf_total_, cfg_.global_send_budget);
        conn->get_channel()->tie(conn);
        connections_[conn_fd] = conn;
        conn->connect_established();

        // 注册失败时 connect_established() 已经关掉连接，别再把"新连接"写进日志。
        if(cfg_.verbose && !conn->is_closed()) {
            char peer_ip[INET_ADDRSTRLEN] = "?";
            ::inet_ntop(AF_INET, &peer.sin_addr, peer_ip, sizeof(peer_ip));
            std::cout << "[Server] 新连接 FD=" << conn_fd << " 来自 " << peer_ip << ":"
                      << ntohs(peer.sin_port) << std::endl;
        }

        ++accepted_this_call;
        if(accepted_this_call >= kAcceptBudget) {
            main_loop_.queue_after_batch([this]() { this->handle_new_connection(); });
            return;
        }
    }
}

} // namespace net
