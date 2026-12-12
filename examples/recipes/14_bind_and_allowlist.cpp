#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.options().bind_address = "127.0.0.1";
    server.options().allowed_ips = {"127.0.0.1"}; // Exact peers, not CIDRs or forwarded headers.
    server.options().configure_listen_socket = [](int fd) {
        const int reuse = 1;
        return ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0;
    };
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("local"); }));
    return demo::run(server);
}
