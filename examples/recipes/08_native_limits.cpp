#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    auto& limits = server.options().security;
    limits.connection_limit = 64;
    limits.per_ip_connection_limit = 4;
    limits.idle_timeout_seconds = 5; // Inactivity, not an absolute request deadline.
    limits.connection_memory_limit = 32 * 1024;
    limits.strict_http = true;
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("limited"); }));
    return demo::run(server);
}
