#include "demo.hpp"

int main(int argc, char** argv) {
    if(argc != 4) return 2; // port key.pem cert.pem
    lmh::WebServer server(demo::port(argc, argv));
    server.options().certificate = std::make_pair(demo::read_file(argv[2]), demo::read_file(argv[3]));
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("TLS"); }));
    return demo::run(server);
}
