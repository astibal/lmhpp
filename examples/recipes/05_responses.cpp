#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/json", [](const auto&) { return lmh::Response::json("{\"ok\":true}"); }));
    server.addController(std::make_shared<lmh::Endpoint>("/empty", [](const auto&) { return lmh::Response::empty(); }));
    server.addController(std::make_shared<lmh::Endpoint>("/old", [](const auto&) { return lmh::Response::redirect("/json"); }));
    server.addController(std::make_shared<lmh::Endpoint>("/error", [](const auto&) { return lmh::Response::text("unavailable", 503); }));
    return demo::run(server);
}
