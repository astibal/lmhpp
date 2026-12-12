#include "demo.hpp"
#include <atomic>
#include <thread>

int main(int argc, char** argv) {
    std::atomic<bool> stop{false};
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("running"); }));
    server.options().handler_should_terminate = [&stop] { return stop.load(); };
    std::thread input([&stop] { std::string line; std::getline(std::cin, line); stop = true; });
    server.start(); // Blocks and checks the termination callback approximately once a second.
    input.join();
}
