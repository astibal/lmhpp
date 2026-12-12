#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    const auto authorized = lmh::require_bearer([](const auto&, std::string_view token) {
        return token == "example"; // Demo only; use your credential/session verifier and TLS.
    });
    server.addController(std::make_shared<lmh::Endpoint>("/", lmh::with_access(authorized,
        [](auto&) { return lmh::Response::text("authorized"); })));
    return demo::run(server);
}
