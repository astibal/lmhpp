#include "demo.hpp"
#include <atomic>

int main(int argc, char** argv) {
    std::atomic<unsigned> calls{0};
    lmh::WebServer server(demo::port(argc, argv));
    server.options().thread_pool_size = 4;
    server.addController(std::make_shared<lmh::Endpoint>("/", [&calls](const auto&) {
        return lmh::Response::text(std::to_string(++calls)); // Shared state must be synchronized.
    }));
    return demo::run(server);
}
