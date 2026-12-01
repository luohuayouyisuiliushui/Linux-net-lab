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
#include <netinet/in.h>
using namespace std;

int EpollServer::set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if(flags == -1) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

EpollServer::EpollServer(uint16_t port, size_t worker_count, size_t backlog) {
    if(worker_count == 0) worker_count = 1;
    if(backlog == 0) backlog = 1;
    backlog_ = backlog;

    listen_fd_.reset(socket(AF_INET, SOCK_STREAM, 0));
    if(listen_fd_.get() < 0)
        throw runtime_error("socket call failed: " + string(strerror(errno)));
    if(set_nonblocking(listen_fd_.get()) < 0)
        throw runtime_error("set nonblocking failed: " + string(strerror(errno)));

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);

    int opt = 1;
    if(setsockopt(listen_fd_.get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
        throw runtime_error("setsockopt failed: " + string(strerror(errno)));
    if(bind(listen_fd_.get(), reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0)
        throw runtime_error("bind call failed: " + string(strerror(errno)));
    if(listen(listen_fd_.get(), static_cast<int>(backlog_)) < 0)
        throw runtime_error("listen call failed: " + string(strerror(errno)));

    // 预留一个 fd：EMFILE 时腾出来完成一次 accept，避免 ET 模式下连接饥饿
    idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);

    // 创建 worker：每个线程一个独立 EventLoop
    for(size_t i = 0; i < worker_count; ++i) {
        auto w = make_unique<Worker>();
        w->loop = make_unique<EventLoop>();
        EventLoop* loop = w->loop.get();
        w->worker_thread = thread([loop]() { loop->loop(); });
        workers_.push_back(move(w));
    }

    // 主线程只跑 accept
    accept_channel_ = make_unique<Channel>(&main_loop_, listen_fd_.get());
    accept_channel_->set_read_callback([this]() { this->handle_new_connection(); });
    accept_channel_->enable_reading();
}

EpollServer::~EpollServer() {
    stop();
    join_workers();
    if(idle_fd_ >= 0) ::close(idle_fd_);
}

void EpollServer::stop() {
    main_loop_.quit();
    for(auto& w : workers_) w->loop->quit();
}

void EpollServer::join_workers() {
    for(auto& w : workers_)
        if(w->worker_thread.joinable()) w->worker_thread.join();
}

void EpollServer::run() {
    main_loop_.loop();     // 主线程阻塞，直到 stop() 唤醒
    join_workers();
}

void EpollServer::close_connection_in_worker(Worker& worker, int fd) {
    auto it = worker.connections.find(fd);
    if(it == worker.connections.end()) return;
    worker.loop->remove_channel(it->second->get_channel());
    worker.connections.erase(it);
}

void EpollServer::handle_new_connection() {
    while(true) {
        int conn_fd = accept(listen_fd_.get(), nullptr, nullptr);
        if(conn_fd < 0) {
            if(errno == EINTR) continue;
            if(errno == EAGAIN || errno == EWOULDBLOCK) return;
            if(errno == EMFILE || errno == ENFILE) {
                // 关掉预留 fd 腾出描述符，重试一次 accept
                if(idle_fd_ >= 0) { ::close(idle_fd_); idle_fd_ = -1; }
                conn_fd = accept(listen_fd_.get(), nullptr, nullptr);
                if(idle_fd_ < 0) {
                    idle_fd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
                    if(idle_fd_ < 0)
                        cerr << "[Server] 警告: 预留 fd 重建失败（" << strerror(errno)
                             << "），下次 fd 耗尽将无兜底" << endl;
                }
                if(conn_fd < 0) { perror("accept (EMFILE retry)"); return; }
                // 拿到连接，继续往下处理
            } else {
                perror("accept");
                return;
            }
        }
        if(set_nonblocking(conn_fd) < 0) {
            perror("set nonblocking conn_fd");
            close(conn_fd);
            continue;
        }

        // 轮询分摊到一个 worker
        Worker* w = workers_[next_worker_.fetch_add(1) % workers_.size()].get();
        // 连接的创建与登记都投递到该 worker 线程执行：连接表只在 worker 线程访问，天然无锁
        bool queued = w->loop->run_in_loop([this, w, conn_fd]() {
            auto conn = make_shared<Connection>(w->loop.get(), UniqueFd{conn_fd},
                [this, w](int fd, const FrameCodec::ParsedMessage& msg) {
                    // 逐包日志由编译期开关 NET_LOG_PER_PACKET 控制（见 config.hpp）：
                    // 高并发下同步 stdout 会拖慢整个事件循环
                    if(NET_LOG_PER_PACKET)
                        cout << "[Server 收包] worker FD=" << fd << " Payload=" << msg.payload << endl;
                    auto it = w->connections.find(fd);
                    if(it != w->connections.end()) it->second->echo_message(msg);
                },
                [this, w](int fd) { this->close_connection_in_worker(*w, fd); });
            conn->get_channel()->tie(conn);
            w->connections[conn_fd] = conn;
            conn->connect_established();
        });
        if(!queued) {
            // worker 已停止（正在停机），任务不会被执行：这里必须自己关闭 fd，否则泄漏
            cerr << "[Server] worker 已停止，丢弃新连接 FD=" << conn_fd << endl;
            ::close(conn_fd);
        }
    }
}
