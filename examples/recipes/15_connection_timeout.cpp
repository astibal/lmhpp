#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto& view) {
        auto request = view;
        const bool changed = request.set_idle_timeout(2); // Persists across keep-alive requests.
        return lmh::Response::text(changed ? "timeout set" : "timeout failed", changed ? 200 : 500);
    }));
    return demo::run(server);
}
