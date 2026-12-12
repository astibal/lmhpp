#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) {
        return lmh::Response::text("Hello!\n");
    }));
    return demo::run(server);
}
