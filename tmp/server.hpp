#pragma once
#include "config.hpp"
#include "uniquefd.hpp"
#include "connection.hpp"
#include "eventloop.hpp"
#include "framecodec.hpp"
#include <unordered_map>
#include <memory>
#include <vector>
#include <thread>
#include <atomic>
#include <cstdint>

// 多线程 one-loop-per-thread：
//   主线程：main_loop_ 只跑 accept，把新连接滚到某个 worker_loop；
//   worker 线程：各自持有一个 EventLoop，独立跑 read/write，连接表互不共享 -> 无锁。
class EpollServer {
private:
    struct Worker {
        std::unique_ptr<EventLoop> loop;
        std::thread thread;
        // 只由该 worker 线程访问
        std::unordered_map<int, std::shared_ptr<Connection>> connections;
    };

    EventLoop main_loop_;
    UniqueFd listen_fd_;
    std::unique_ptr<Channel> accept_channel_;
    std::vector<std::unique_ptr<Worker>> workers_;
    std::atomic<size_t> next_worker_{0};
    // 预留 fd：EMFILE 时先关掉它腾出描述符，accept 后再关连接并重新打开
    int idle_fd_ = -1;
    size_t backlog_ = dsh::kDefaultBacklog;

public:
    explicit EpollServer(uint16_t port,
                         size_t worker_count = dsh::kDefaultWorkerCount,
                         size_t backlog = dsh::kDefaultBacklog);
    ~EpollServer();
    EpollServer(const EpollServer&) = delete;
    EpollServer& operator=(const EpollServer&) = delete;

    int set_nonblocking(int fd);
    void run();
    void stop();

private:
    void join_workers();
    void handle_new_connection();
    void close_connection_in_worker(Worker& worker, int fd);
};
