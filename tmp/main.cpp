#include "server.cpp"   // 因为 server.cpp 本质是头文件
#include <iostream>
#include <string>

int main(int argc, char* argv[]) {
    uint16_t port = 8080;
    if (argc > 1) {
        try { port = static_cast<uint16_t>(std::stoi(argv[1])); }
        catch (...) { std::cerr << "Invalid port\n"; return 1; }
    }
    try {
        EpollServer server(port);
        std::cout << "[Server] listening on port " << port << std::endl;
        server.run();
    } catch (const std::exception& e) {
        std::cerr << "[Server] fatal: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}