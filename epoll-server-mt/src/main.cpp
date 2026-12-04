#include <cstdio>
#include <cstdlib>
#include <getopt.h>

#include "config.hpp"
#include "server.hpp"

int main(int argc, char** argv) {
    std::uint16_t port = net::kDefaultPort;
    int threads = net::kDefaultThreads;

    int c = 0;
    while((c = ::getopt(argc, argv, "p:t:h")) != -1) {
        switch(c) {
            case 'p':
                port = static_cast<std::uint16_t>(std::atoi(optarg));
                break;
            case 't':
                threads = std::atoi(optarg);
                break;
            case 'h':
                std::printf("用法: %s [-p port] [-t threads]\n", argv[0]);
                return 0;
            default:
                return 2;
        }
    }

    net::EpollServer server(port, threads);
    server.start();
    return 0;
}
