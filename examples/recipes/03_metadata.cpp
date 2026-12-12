#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto& request) {
        std::string body(request.query("name").value_or("guest"));
        body += "\n" + std::string(request.cookie("session").value_or("missing"));
        body += "\n" + std::string(request.header("X-Trace").value_or("missing"));
        return lmh::Response::text(body); // Views are used only during this callback.
    }));
    return demo::run(server);
}
