#include "server.hpp"
#include <iostream>
#include <stdexcept>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <netinet/in.h>
using namespace std;

// 逐包日志用：payload 完全由对端控制，原样打印能让客户端伪造出与真实日志
// 逐字节相同的行（含换行、终端转义）。规则：
//   可打印 ASCII 原样；合法 UTF-8（U+00A0 以上）原样，中文日志才可读；
//   控制字符与 C1 控制区（U+0080..U+009F，8 位终端里是转义序列引子）转成 \xNN。
static string log_safe(const string& s, size_t limit = 64) {
    string out;
    out.reserve(limit + 3);
    size_t i = 0, produced = 0;
    while(i < s.size() && produced < limit) {
        unsigned char ch = static_cast<unsigned char>(s[i]);

        if(ch < 0x80) {
            if(ch >= 0x20 && ch != 0x7F) {
                out += static_cast<char>(ch);
                ++produced; ++i;
                continue;
            }
        } else {
            size_t len = (ch & 0xE0) == 0xC0 ? 2 : (ch & 0xF0) == 0xE0 ? 3 : (ch & 0xF8) == 0xF0 ? 4 : 0;
            // 0xC0/0xC1 是过长编码，0xC2 是 C1 控制区，都不放行
            bool shareable = (len == 2) ? ch >= 0xC3 : len >= 3;
            if(shareable && i + len <= s.size()) {
                bool valid = true;
                for(size_t k = 1; k < len; ++k)
                    if((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) { valid = false; break; }
                if(valid) {
                    out.append(s, i, len);
                    ++produced; i += len;
                    continue;
                }
            }
        }
        char esc[8];
        snprintf(esc, sizeof(esc), "\\x%02X", ch);
        out += esc;
        ++produced; ++i;
    }
    if(i < s.size()) out += "...";
    return out;
}

int EpollServer::set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags == -1) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

EpollServer::EpollServer(ServerConfig cfg, BusinessHandler handler)
    : cfg_(move(cfg)), handler_(move(handler))
{
    if(!handler_)
        throw runtime_error("EpollServer 需要一个业务处理器，不能为空");

    listen_fd_.reset(socket(AF_INET, SOCK_STREAM, 0));
    if(listen_fd_.get() < 0)
        throw runtime_error("socket call failed: " + string(strerror(errno)));
    if(set_nonblocking(listen_fd_.get()) < 0)
        throw runtime_error("set nonblocking failed: " + string(strerror(errno)));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(cfg_.port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    int opt = 1;
    if(setsockopt(listen_fd_.get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
        throw runtime_error("setsockopt failed: " + string(strerror(errno)));
    if(bind(listen_fd_.get(), reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
        throw runtime_error("bind call failed: " + string(strerror(errno)));
    if(listen(listen_fd_.get(), static_cast<int>(cfg_.backlog)) < 0)
        throw runtime_error("listen call failed: " + string(strerror(errno)));

    // 预留一个空 fd：EMFILE 时先关掉它腾出槽位，把 accept 队列摘空，再重建
    // （单条摘取会留下"已握手但永远没人 accept"的连接，见 handle_new_connection）
    idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);

    accept_channel_ = make_unique<Channel>(&main_loop_, listen_fd_.get());
    accept_channel_->set_read_callback([this]() { this->handle_new_connection(); });
    accept_channel_->enable_reading();

    // 周期定时器：只做一件事——把长时间没有读写的连接关掉
    if(cfg_.idle_timeout > 0) {
        timer_fd_.reset(timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC));
        if(timer_fd_.get() < 0)
            throw runtime_error("timerfd_create failed: " + string(strerror(errno)));
        struct itimerspec spec{};
        spec.it_interval.tv_sec = cfg_.timer_tick;
        spec.it_value.tv_sec    = cfg_.timer_tick;
        if(timerfd_settime(timer_fd_.get(), 0, &spec, nullptr) < 0)
            throw runtime_error("timerfd_settime failed: " + string(strerror(errno)));

        timer_channel_ = make_unique<Channel>(&main_loop_, timer_fd_.get());
        timer_channel_->set_read_callback([this]() { this->handle_timer(); });
        timer_channel_->enable_reading();
    }
}

EpollServer::~EpollServer() {
    stop();
    if(idle_fd_ >= 0) ::close(idle_fd_);
}

void EpollServer::stop() { main_loop_.quit(); }

void EpollServer::run() {
    main_loop_.loop();
    // 停机前给每条连接最多 200ms 把用户态发送缓冲排空。
    // 不做这一步的话，signal -> quit -> 对象析构 会把 send_buf_ 里的数据直接丢掉
    // （实测压 4000 帧后停机，客户端只收到 43.6%）。
    drain_outgoing(200);
}

void EpollServer::drain_outgoing(int budget_ms) {
    if(connections_.empty()) return;
    const auto deadline = chrono::steady_clock::now() + chrono::milliseconds(budget_ms);
    // 先取快照：drain 过程中连接可能关闭（handle_close 会 erase connections_）
    vector<shared_ptr<Connection>> snapshot;
    snapshot.reserve(connections_.size());
    for(auto& kv : connections_) snapshot.push_back(kv.second);
    for(auto& conn : snapshot)
        conn->drain_until(deadline);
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

    // 懒重建预留 fd：EMFILE 期间腾出的槽位可能到连接释放时才空出来
    if(idle_fd_ < 0) {
        idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        if(idle_fd_ < 0)
            cerr << "[Server] 警告: 预留 fd 重建失败（" << strerror(errno) << "）" << endl;
    }
}

void EpollServer::handle_timer() {
    // timerfd 在 ET 模式下必须把累计计数读干净，否则会反复触发
    uint64_t expirations = 0;
    ssize_t n = ::read(timer_fd_.get(), &expirations, sizeof(expirations));
    if(n != sizeof(expirations) && errno != EAGAIN) {
        perror("timerfd read failed");
        return;
    }
    close_idle_connections();
}

void EpollServer::close_idle_connections() {
    if(cfg_.idle_timeout <= 0) return;

    // 收集先于删除：close 回调里会 erase connections_，边遍历边删会失效
    vector<int> expired;
    expired.reserve(8);
    for(const auto& kv : connections_) {
        const auto& conn = kv.second;
        if(conn->idle_seconds() >= cfg_.idle_timeout)
            expired.push_back(kv.first);
    }
    for(int fd : expired) {
        auto it = connections_.find(fd);
        if(it == connections_.end()) continue;
        cout << "[Server] 空闲超时 " << cfg_.idle_timeout << "s，关闭 FD=" << fd << endl;
        it->second->force_close();   // 资源保护：不等排空，立即释放连接
    }
}

void EpollServer::handle_new_connection() {
    while(true) {
        int conn_fd = accept(listen_fd_.get(), nullptr, nullptr);
        if(conn_fd < 0) {
            if(errno == EINTR) continue;
            if(errno == EAGAIN || errno == EWOULDBLOCK) return;
            if(errno == EMFILE || errno == ENFILE) {
                // 关掉预留 fd 腾出一个描述符，然后把内核 accept 队列摘空再重建预留 fd。
                // 必须摘空而不是只摘一条：ET 模式下 listen fd 不会因为"队列还非空"
                // 再次触发，只处理一条会让其余已三次握手的连接无限期挂在队列里
                // （客户端 connect 成功，然后永远收不到任何响应）。
                // 这里不接管这些连接：accept 到就 close，对端立刻收到 RST/FIN。
                if(idle_fd_ >= 0) { ::close(idle_fd_); idle_fd_ = -1; }
                while(true) {
                    int rejected = accept(listen_fd_.get(), nullptr, nullptr);
                    if(rejected < 0) {
                        if(errno == EINTR) continue;
                        if(errno != EAGAIN && errno != EWOULDBLOCK)
                            perror("accept (EMFILE retry)");
                        break;
                    }
                    ::close(rejected);   // 每轮用完即还，腾出的槽位供下一次 accept
                }
                idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
                if(idle_fd_ < 0)
                    cerr << "[Server] 警告: 预留 fd 重建失败（" << strerror(errno)
                         << "），后续连接释放时会重试" << endl;
                return;   // fd 已耗尽，本轮不再 accept
            }
            perror("accept");
            return;
        }

        // 连接数上限：超过直接关掉，不进入连接表
        if(cfg_.max_connections > 0 && connections_.size() >= cfg_.max_connections) {
            cerr << "[Server] 连接数已达上限 " << cfg_.max_connections
                 << "，拒绝新连接 FD=" << conn_fd << endl;
            ::close(conn_fd);
            continue;
        }

        if(set_nonblocking(conn_fd) < 0) {
            perror("set nonblocking conn_fd");
            ::close(conn_fd);
            continue;
        }

        // 业务回调：只做查表与转发，具体处理由注入的 handler 决定
        auto conn = make_shared<Connection>(&main_loop_, UniqueFd{conn_fd},
            [this](int fd, const FrameCodec::ParsedMessage& msg) {
                if(cfg_.verbose)  // 逐包日志由 --verbose 打开；payload 必须转义后再打印
                    cout << "[Server 收包] FD=" << fd << " seq=" << msg.hdr.seq_id
                         << " len=" << msg.payload.size()
                         << " Payload=" << log_safe(msg.payload) << endl;
                auto it = this->connections_.find(fd);
                if(it != this->connections_.end())
                    this->handler_(*it->second, msg);
            },
            [this](int fd) { this->remove_connection(fd); },
            cfg_.send_high_water);
        conn->get_channel()->tie(conn);
        connections_[conn_fd] = conn;
        conn->connect_established();
    }
}
