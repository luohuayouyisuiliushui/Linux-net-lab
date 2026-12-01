#pragma once
#include "config.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cerrno>
#include <cstring>
#include <getopt.h>
using namespace std;

// 命令行解析：getopt_long 实现，支持长短选项、--opt=value、-pVALUE。
//   -p/--port N      监听端口 1..65535
//   -w/--workers N   事件循环线程数（仅多线程版）
//   -b/--backlog N   listen 队列长度
//   -h/--help        打印帮助
//   -v/--version     打印版本
// 同时兼容位置参数写法 port [workers] [backlog]，但两种写法不允许混用。
namespace cli {

struct Options {
    uint16_t port    = net::kDefaultPort;
    size_t   workers = net::kDefaultWorkerCount;
    size_t   backlog = net::kDefaultBacklog;
    bool     help    = false;
    bool     version = false;
};

inline constexpr const char* kVersion = "1.0.0";

// 退出码约定：0 正常，2 命令行用法错误（与多数 POSIX 工具一致）
static constexpr int kOk         = 0;
static constexpr int kUsageError = 2;

// 严格数值解析：必须整串被消费，且落在 [lo, hi]
inline bool parse_number(const char* text, size_t lo, size_t hi, size_t& out) {
    if(text == nullptr || *text == '\0') return false;
    errno = 0;
    char* end = nullptr;
    unsigned long long v = strtoull(text, &end, 10);
    if(end == text || *end != '\0') return false;      // 有残留字符（含 "12abc"）
    if(errno == ERANGE || v < lo || v > hi) return false;  // 溢出或越界（"-1" 会回绕成极大值）
    out = static_cast<size_t>(v);
    return true;
}

inline void print_usage(const char* prog, bool with_workers) {
    printf("用法:\n");
    if(with_workers)
        printf("  %s [选项]\n  %s <port> [workers] [backlog]\n", prog, prog);
    else
        printf("  %s [选项]\n  %s <port> [backlog]\n", prog, prog);
    printf("\n选项:\n");
    printf("  -p, --port <n>      监听端口，1..65535\n");
    if(with_workers)
        printf("  -w, --workers <n>   事件循环线程数，1..256（默认 %zu）\n",
               net::kDefaultWorkerCount);
    printf("  -b, --backlog <n>   listen 队列长度，1..65535（默认 %zu）\n",
           net::kDefaultBacklog);
    printf("  -h, --help          显示本帮助\n");
    printf("  -v, --version       显示版本\n");
    printf("\n默认值:\n");
    printf("  port=%u", static_cast<unsigned>(net::kDefaultPort));
    if(with_workers) printf(" workers=%zu", net::kDefaultWorkerCount);
    printf(" backlog=%zu\n", net::kDefaultBacklog);
    printf("\n编译期参数（用 -D 覆盖）:\n");
    printf("  max_body=%d  events_max=%d  read_buf=%d  buffer_init=%d"
           "  worker_count=%d  log_per_packet=%d\n",
           NET_MAX_BODY_LEN, NET_EVENTS_MAX, NET_READ_BUF_SIZE,
           NET_BUFFER_INIT_SIZE, NET_WORKER_COUNT, NET_LOG_PER_PACKET);
    printf("\n示例:\n");
    if(with_workers) {
        printf("  %s -p 8080 -w 8 -b 512\n", prog);
        printf("  %s --port=8080 --workers=8\n", prog);
        printf("  %s 8080 8 512\n", prog);
    } else {
        printf("  %s -p 8080 -b 512\n", prog);
        printf("  %s --port=8080\n", prog);
        printf("  %s 8080 512\n", prog);
    }
}

inline void print_version(const char* prog) { printf("%s %s\n", prog, kVersion); }

// 选项表：多线程版比单线程版多 -w
inline const struct option* long_options(bool with_workers) {
    static const struct option with_w[] = {
        {"port",    required_argument, nullptr, 'p'},
        {"workers", required_argument, nullptr, 'w'},
        {"backlog", required_argument, nullptr, 'b'},
        {"help",    no_argument,       nullptr, 'h'},
        {"version", no_argument,       nullptr, 'v'},
        {nullptr,   0,                 nullptr,  0 }
    };
    static const struct option without_w[] = {
        {"port",    required_argument, nullptr, 'p'},
        {"backlog", required_argument, nullptr, 'b'},
        {"help",    no_argument,       nullptr, 'h'},
        {"version", no_argument,       nullptr, 'v'},
        {nullptr,   0,                 nullptr,  0 }
    };
    return with_workers ? with_w : without_w;
}

// 统一报告用法错误：给出具体原因 + 一行提示
inline int usage_error(const char* prog, bool with_workers, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "错误: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    fprintf(stderr, "使用 %s --help 查看完整选项\n", prog);
    (void)with_workers;
    return kUsageError;
}

// 位置参数写法：port [workers] [backlog]
inline int parse_positional(int argc, char** argv, bool with_workers, Options& opt,
                            const char* prog, int first) {
    int idx = first;
    if(idx < argc) {
        size_t v = 0;
        if(!parse_number(argv[idx], 1, 65535, v))
            return usage_error(prog, with_workers,
                               "port 必须是 1..65535 的整数，收到 \"%s\"", argv[idx]);
        opt.port = static_cast<uint16_t>(v);
        ++idx;
    }
    if(with_workers && idx < argc) {
        size_t v = 0;
        if(!parse_number(argv[idx], 1, 256, v))
            return usage_error(prog, with_workers,
                               "workers 必须是 1..256 的整数，收到 \"%s\"", argv[idx]);
        opt.workers = v;
        ++idx;
    }
    if(idx < argc) {
        size_t v = 0;
        if(!parse_number(argv[idx], 1, 65535, v))
            return usage_error(prog, with_workers,
                               "backlog 必须是 1..65535 的整数，收到 \"%s\"", argv[idx]);
        opt.backlog = v;
        ++idx;
    }
    if(idx < argc)
        return usage_error(prog, with_workers, "多余的参数 \"%s\"", argv[idx]);
    return kOk;
}

// 返回 kOk / kUsageError；成功时 opt 内是最终配置（help/version 由调用方处理）
inline int parse(int argc, char** argv, bool with_workers, Options& opt) {
    const char* prog = (argc > 0 && argv[0] != nullptr && argv[0][0] != '\0')
                       ? argv[0] : "server";

    // 只要出现以 '-' 开头的参数就走选项模式，避免与位置参数混用产生歧义
    bool has_option = false;
    for(int i = 1; i < argc; ++i) {
        if(argv[i] != nullptr && argv[i][0] == '-' && argv[i][1] != '\0') {
            has_option = true;
            break;
        }
    }
    if(!has_option)
        return parse_positional(argc, argv, with_workers, opt, prog, 1);

    optind  = 1;   // getopt 全局状态，重复解析前必须重置
    opterr  = 0;   // 关掉 getopt 自带报错，统一由本文件输出
    const char* short_opts = with_workers ? "p:w:b:hv" : "p:b:hv";
    int c = 0;
    while((c = getopt_long(argc, argv, short_opts, long_options(with_workers), nullptr)) != -1) {
        switch(c) {
        case 'p': {
            size_t v = 0;
            if(!parse_number(optarg, 1, 65535, v))
                return usage_error(prog, with_workers,
                                   "--port 必须是 1..65535 的整数，收到 \"%s\"", optarg);
            opt.port = static_cast<uint16_t>(v);
            break;
        }
        case 'w': {
            size_t v = 0;
            if(!parse_number(optarg, 1, 256, v))
                return usage_error(prog, with_workers,
                                   "--workers 必须是 1..256 的整数，收到 \"%s\"", optarg);
            opt.workers = v;
            break;
        }
        case 'b': {
            size_t v = 0;
            if(!parse_number(optarg, 1, 65535, v))
                return usage_error(prog, with_workers,
                                   "--backlog 必须是 1..65535 的整数，收到 \"%s\"", optarg);
            opt.backlog = v;
            break;
        }
        case 'h':
            opt.help = true;
            return kOk;
        case 'v':
            opt.version = true;
            return kOk;
        case '?':
        default:
            // 缺参数：短选项时 optopt 是选项字符；长选项或未知选项时用原样文本
            if(optopt != 0)
                return usage_error(prog, with_workers, "选项 -%c 缺少参数或无效",
                                   static_cast<char>(optopt));
            return usage_error(prog, with_workers, "无法识别的选项 \"%s\"",
                               argv[optind > 0 ? optind - 1 : 0]);
        }
    }
    if(optind < argc)
        return usage_error(prog, with_workers,
                           "位置参数不能与选项混用，多余的是 \"%s\"", argv[optind]);
    return kOk;
}

}  // namespace cli
