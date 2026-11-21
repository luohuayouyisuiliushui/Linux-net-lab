#include "uniquefd.hpp"
#include "framecodec.hpp"
#include "connection.hpp"
#include <iostream>
#include <fcntl.h>
#include <sys/socket.h>
using namespace std;
void test_connection() {
    int fds[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, fds);
    Connection conn(UniqueFd{fds[0]});
    // 这个是什么写法，构造函数调用吗，为什么里面的参数用{}?
    UniqueFd client_fd(fds[1]);
    conn.send_message("Response from C++!");
    conn.handle_write();
    char buf[128] = {0};
    read(client_fd.get(), buf, sizeof(buf));
    std::cout << "Client received raw bytes (first 8 are header): " << buf + 8 << std::endl;
}
void test_move() {
    int raw_fd = open("/dev/null", O_WRONLY);
    cout << "Original raw_fd: " << raw_fd << endl;
    UniqueFd ufd1(raw_fd);
    cout << "ufd1 owns: " << ufd1.get() << endl;
    UniqueFd ufd2 = move(ufd1);
    cout << "After move -> ufd1 owns: " << ufd1.get() << endl;
    cout << "After move -> ufd2 owns: " << ufd2.get() << endl;
    cout << "Exiting test_move(), destructor should clos fd now." << endl;
}
int main() {
    test_connection();
    test_move();
    cout << "Back in main().\n";
    FrameCodec codec;
    string packet = codec.pack("hello c++17!");
    cout << "Packed size: " << packet.size() << endl;
    codec.append_raw_bytes(packet.substr(0, 4));
    cout << "Has frame after 4 bytes?" << codec.has_complete_frame() << endl;
    codec.append_raw_bytes(packet.substr(4));
    cout << "Has frame after 4 bytes?" << codec.has_complete_frame() << endl;
    auto payload_opt = codec.extract_frame();
    if(payload_opt.has_value()) 
        cout << "Extracted Payload: " << payload_opt.value().payload << endl;
    return 0;
}