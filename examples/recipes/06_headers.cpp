#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) {
        auto response = lmh::Response::text("cookies set");
        response.set_header("Cache-Control", "no-store");
        response.add_header("Set-Cookie", "a=1; HttpOnly; SameSite=Lax");
        response.add_header("Set-Cookie", "b=2; HttpOnly; SameSite=Lax");
        return response; // add preserves duplicates; set replaces case-insensitively.
    }));
    return demo::run(server);
}
