#pragma once
#include <lmhttpd.hpp>
#include <fstream>

namespace demo {
inline uint16_t port(int argc, char** argv) {
    return argc > 1 ? static_cast<uint16_t>(std::stoi(argv[1])) : 8080;
}
// Start, wait for Enter/EOF and stop; stdin makes every recipe easy to smoke-test.
inline int run(lmh::WebServer& server) {

    server.start_daemon();
    if(!server.is_daemon_alive()) return 1;
    std::cout << "ready" << std::endl;
    std::string line;
    std::getline(std::cin, line);
    server.stop_daemon();
    return 0;
}
inline std::string read_file(const char* path) {
    std::ifstream input(path);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
}
