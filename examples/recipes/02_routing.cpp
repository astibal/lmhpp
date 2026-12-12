#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("home"); }));
    server.addController(std::make_shared<lmh::Endpoint>("/health", [](const auto& request) {
        if(!request.is_method("GET")) return lmh::Response::empty(405);
        return lmh::Response::text("ok"); // Unregistered paths get 404 automatically.
    }));
    return demo::run(server);
}
