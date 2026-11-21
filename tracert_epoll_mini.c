#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/ip.h>
#include <netinet/ip_icmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#define MAX_HOPS   30          /* 默认最多跟踪 30 跳 */
#define MAX_N      10          /* 每跳最多输出 10 条时间记录 */
#define TIMEOUT_MS 2000        /* 单次探测等待回包的超时（毫秒） */
#define PAYLOAD    32          /* ICMP 负载长度，里面放一个标记串 */

/* ---------- 全局状态 ---------- */

static int            g_n    = 3;         /* -n：每一跳输出几条时间记录，默认 3 */
static int            g_hops = MAX_HOPS;  /* -m：最多跟踪多少跳，默认 30 */
static unsigned short g_id;               /* ICMP 标识（用进程号），收发比对用 */
static unsigned short g_seq;              /* 全程递增的序号，防止上一跳的包串到下一跳 */
static const char    *g_iface;            /* -i：指定从哪块网卡发出（多网卡时用） */

/* ---------- 工具函数 ---------- */

/* 单调时钟（毫秒）：测 RTT 用，不受系统改时间影响 */
static double now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* RFC 1071 校验和（ICMP 头必需；写入前要用 htons 转成网络序） */
static unsigned short checksum(unsigned char *buf, int len)
{
    unsigned int sum = 0;
    int i;

    for (i = 0; i + 1 < len; i += 2)
        sum += (unsigned short)((buf[i] << 8) | buf[i + 1]);
    if (len & 1)
        sum += (unsigned short)(buf[len - 1] << 8);
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return (unsigned short)~sum;
}

/* ---------- 发送一个探测 ---------- */

/* 发一个 Echo Request：IP_TTL 设为 ttl，ICMP 序号设为 seq，返回 0 表示发送成功 */
static int send_echo(int fd, struct sockaddr_in *dst, unsigned short seq, int ttl)
{
    unsigned char   buf[8 + PAYLOAD];
    struct icmphdr *icmp = (struct icmphdr *)buf;
    int             t = ttl;

    memset(buf, 0, sizeof(buf));
    icmp->type             = ICMP_ECHO;
    icmp->code             = 0;
    icmp->un.echo.id       = htons(g_id);
    icmp->un.echo.sequence = htons(seq);
    memcpy(buf + 8, "tracert-epoll-mini", 18);      /* 负载里放个标记，便于抓包辨认 */
    icmp->checksum = htons(checksum(buf, (int)sizeof(buf)));

    /* 关键一步：设置 TTL。TTL=1 的包只能走一跳，就会在第一台路由器超时 */
    if (setsockopt(fd, IPPROTO_IP, IP_TTL, &t, sizeof(t)) < 0)
        return -1;

    return sendto(fd, buf, sizeof(buf), 0,
                  (struct sockaddr *)dst, sizeof(*dst)) < 0 ? -1 : 0;
}

/* ---------- 判断回包是不是本次探测的应答 ---------- */

/*
 * 返回 1 表示这是我发的第 seq 个探测的回包，0 表示不是。
 * *is_goal = 1 表示这是目标主机自己回的 Echo Reply（说明已到达终点）。
 */
static int match_reply(const unsigned char *buf, int len, unsigned short seq,
                       struct in_addr src, struct in_addr dst, int *is_goal)
{
    const struct iphdr   *ip = (const struct iphdr *)buf;
    const struct icmphdr *icmp;
    int ihl;

    if (len < (int)sizeof(struct iphdr))
        return 0;
    ihl = ip->ihl * 4;                    /* IP 头长度不固定（可能有选项），要按 ihl 算 */
    if (ihl < 20 || len < ihl + (int)sizeof(struct icmphdr))
        return 0;
    icmp = (const struct icmphdr *)(buf + ihl);

    /* 情况 A：目标主机回的 Echo Reply —— id、序号都对，且确实来自目标地址 */
    if (icmp->type == ICMP_ECHOREPLY) {
        if (ntohs(icmp->un.echo.id) != g_id)
            return 0;
        if (ntohs(icmp->un.echo.sequence) != seq)
            return 0;
        if (src.s_addr != dst.s_addr)
            return 0;
        *is_goal = 1;
        return 1;
    }

    /* 情况 B：路由器回的 TTL 超时 —— 源地址就是这一跳；
       序号不在外层 ICMP 头里，要钻进内层“原始 IP 报文”里取 */
    if (icmp->type == ICMP_TIMXCEED) {
        const unsigned char  *inner = buf + ihl + sizeof(struct icmphdr);
        int                   left  = len - ihl - (int)sizeof(struct icmphdr);
        const struct iphdr   *iip;
        const struct icmphdr *iicmp;

        if (left < (int)sizeof(struct iphdr))
            return 0;
        iip = (const struct iphdr *)inner;
        if (iip->ihl * 4 < 20 || left < iip->ihl * 4 + (int)sizeof(struct icmphdr))
            return 0;
        iicmp = (const struct icmphdr *)(inner + iip->ihl * 4);
        if (ntohs(iicmp->un.echo.id) != g_id)
            return 0;
        return ntohs(iicmp->un.echo.sequence) == seq;
    }

    return 0;                             /* 其它 ICMP 类型与本程序无关 */
}

/* ---------- 用户帮助（课设要求 3） ---------- */

static void usage(const char *prog)
{
    printf("用法: %s [选项] 目标主机\n"
           "\n"
           "跟踪数据报从本机到目标主机沿途经过的每一跳路由器，\n"
           "显示该路由器的 IP 地址，以及每次探测的往返时间（RTT）。\n"
           "\n"
           "选项:\n"
           "  -h           显示本帮助\n"
           "  -n <次数>    每一跳输出几条时间记录（默认 3，范围 1~%d）\n"
           "  -m <跳数>    最多跟踪几跳（默认 %d，范围 1~255）\n"
           "  -i <网卡>    指定从哪块网卡发出（如 -i ens37；多网卡时用）\n"
           "\n"
           "示例:\n"
           "  sudo %s -n 3 8.8.8.8          每一跳打印 3 条时间记录\n"
           "  sudo %s -n 5 -m 10 8.8.8.8    最多 10 跳，每跳 5 条时间记录\n"
           "  sudo %s -h                    查看帮助\n"
           "\n"
           "说明: 发送 ICMP 原始报文需要 root 权限，请用 sudo 运行。\n",
           prog, MAX_N, MAX_HOPS, prog, prog, prog);
}

/* ---------- 主流程 ---------- */

int main(int argc, char **argv)
{
    struct sockaddr_in dst;
    struct addrinfo    hints, *res = NULL;
    struct epoll_event ev;
    char               ip[INET_ADDRSTRLEN];
    int                opt, fd, epfd, ttl, i, reached = 0;

    if (argc == 1) {                       /* 不带任何参数：直接显示帮助 */
        usage(argv[0]);
        return 1;
    }

    /* 选项解析（getopt）；":“ 表示该选项后面跟参数 */
    while ((opt = getopt(argc, argv, "hn:m:i:")) != -1) {
        switch (opt) {
        case 'h':
            usage(argv[0]);
            return 0;
        case 'n':                          /* 课设要求 2：指定每跳的时间记录条数 */
            g_n = atoi(optarg);
            if (g_n < 1 || g_n > MAX_N) {
                fprintf(stderr, "错误: -n 应在 1~%d 之间\n", MAX_N);
                return 1;
            }
            break;
        case 'm':                          /* 最多跟踪几跳 */
            g_hops = atoi(optarg);
            if (g_hops < 1 || g_hops > 255) {
                fprintf(stderr, "错误: -m 应在 1~255 之间\n");
                return 1;
            }
            break;
        case 'i':                          /* 指定出口网卡（虚拟机多网卡时很有用） */
            g_iface = optarg;
            break;
        default:
            fprintf(stderr, "无效选项，用 -h 查看帮助\n");
            return 1;
        }
    }

    if (optind >= argc) {                  /* 没有给目标主机 */
        fprintf(stderr, "错误: 缺少目标主机\n\n");
        usage(argv[0]);
        return 1;
    }

    /* ---------- 解析目标主机（域名或 IP 都交给 getaddrinfo） ---------- */
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;           /* 只处理 IPv4，报文结构简单 */
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(argv[optind], NULL, &hints, &res) != 0 || res == NULL) {
        fprintf(stderr, "无法解析目标主机: %s\n", argv[optind]);
        return 1;
    }
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_addr   = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    inet_ntop(AF_INET, &dst.sin_addr, ip, sizeof(ip));
    freeaddrinfo(res);

    g_id = (unsigned short)(getpid() & 0xFFFF);   /* 用进程号当 ICMP 标识 */

    /* ---------- 建原始套接字：接收所有 ICMP 报文（需要 root） ---------- */
    fd = socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (fd < 0) {
        fprintf(stderr, "建套接字失败: %s（请用 sudo 运行）\n", strerror(errno));
        return 1;
    }

    if (g_iface != NULL &&
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE,
                   g_iface, (socklen_t)strlen(g_iface)) < 0) {
        fprintf(stderr, "绑定网卡 %s 失败: %s（用 ip -br a 看网卡名）\n",
                g_iface, strerror(errno));
        close(fd);
        return 1;
    }

    /* ---------- epoll：一个实例，注册这一个套接字 ---------- */
    epfd = epoll_create1(0);
    if (epfd < 0) {
        perror("epoll_create1");
        close(fd);
        return 1;
    }
    
    ev.events  = EPOLLIN;                  /* 套接字可读时唤醒 */
    ev.data.fd = fd;
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) < 0) {
        perror("epoll_ctl");
        close(epfd);
        close(fd);
        return 1;
    }

    printf("通过最多 %d 个跃点跟踪到 %s 的路由：\n\n", g_hops, ip);

    /* ---------- 主循环：TTL 从 1 递增，逐跳往外探 ---------- */
    for (ttl = 1; ttl <= g_hops; ttl++) {
        double rtt[MAX_N];                 /* 本次每一跳各次探测的 RTT，-1 表示没回 */
        char   hop[INET_ADDRSTRLEN] = "";  /* 该跳的路由器 IP，收到第一个回包后填 */

        for (i = 0; i < g_n; i++) {        /* 每一跳发 g_n 次（-n 指定） */
            unsigned char      rbuf[1024];
            struct sockaddr_in from;
            socklen_t          fromlen = sizeof(from);
            double             t0, left;
            unsigned short     seq = (unsigned short)(++g_seq);
            int                n, is_goal = 0;

            rtt[i] = -1;                   /* 先按“没回包”处理 */
            if (send_echo(fd, &dst, seq, ttl) < 0)
                continue;                  /* 发不出去，这次显示 * */

            t0 = now_ms();                 /* 发送时刻，用于算 RTT */

            /* epoll_wait 的超时直接喂“本次探测还剩多少毫秒”，不用忙等 */
            while ((left = TIMEOUT_MS - (now_ms() - t0)) > 0) {
                if (epoll_wait(epfd, &ev, 1, (int)left) <= 0)
                    break;                 /* 超时或出错，结束本次等待 */

                fromlen = sizeof(from);
                n = recvfrom(fd, rbuf, sizeof(rbuf), MSG_DONTWAIT,
                             (struct sockaddr *)&from, &fromlen);
                if (n < 0)
                    continue;              /* 包已被别的读取取走，继续等 */
                if (!match_reply(rbuf, n, seq, from.sin_addr, dst.sin_addr, &is_goal))
                    continue;              /* 不是本次探测的回包，丢掉继续等 */
                rtt[i] = now_ms() - t0;    /* 收到自己的回包：算出 RTT */
                if (hop[0] == '\0')        /* 第一次收到回包，记下这一跳的 IP */
                    inet_ntop(AF_INET, &from.sin_addr, hop, sizeof(hop));
                if (is_goal)               /* 目标主机回的 Echo Reply：到头了 */
                    reached = 1;
                break;
            }
        }

        /* 打印这一跳：序号、路由器 IP、g_n 条时间记录（没回的显示 *） */
        printf("%2d  %-15s  ", ttl, hop);
        for (i = 0; i < g_n; i++) {
            if (rtt[i] >= 0)
                printf("%8.3f ms  ", rtt[i]);
            else
                printf("%8s     ", "*");
        }
        printf("\n");

        if (reached) {
            printf("\n跟踪完成：已到达目标 %s。\n", ip);
            break;
        }
    }

    if (!reached)
        printf("\n跟踪结束：%d 跳内未到达目标 %s。\n", g_hops, ip);

    close(epfd);
    close(fd);
    return 0;
}
