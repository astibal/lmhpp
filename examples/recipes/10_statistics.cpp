#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.options().request_limits.max_body_bytes = 16;
    server.addController(std::make_shared<lmh::Endpoint>("/stats", [&server](const auto&) {
        const auto stats = server.guard_stats();
        return lmh::Response::text(std::to_string(stats.body_rejections));
    }));
    return demo::run(server); // Counters reset on stop/restart; read them before stopping.
}
