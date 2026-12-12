#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/", 1024, [](const auto& request, auto body) {
        if(!request.is_method("POST")) return lmh::Response::empty(405);
        return lmh::Response::text(std::string(body)); // Endpoint assembles a bounded body.
    }));
    return demo::run(server);
}
