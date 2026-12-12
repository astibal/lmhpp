#include "demo.hpp"
using namespace std::chrono_literals;

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    auto& guards = server.options().request_limits;
    guards.first_header_timeout = 2s; // Only the first headers, including TLS handshake.
    guards.pending_headers_per_ip = 2;
    guards.max_body_bytes = 1024; // Per request, including chunked uploads.
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("guarded"); }));
    return demo::run(server); // Exceeding a guard closes the connection.
}
