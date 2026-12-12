#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.options().configure_listen_socket = [](int fd) {
        const int reuse = 1;
        return ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0;
    };
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("restarted"); }));
    server.start_daemon();
    if(!server.is_daemon_alive()) return 1;
    server.stop_daemon();
    server.options().security.idle_timeout_seconds = 10;
    return demo::run(server); // Start again after changing options; destructor is a final safety net.
}
