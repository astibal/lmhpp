#include "demo.hpp"

int main(int argc, char** argv) {
    if(argc != 2) return 2; // Inherited, already bound/listening file descriptor.
    lmh::WebServer server(0);
    server.options().listen_socket = std::stoi(argv[1]); // Borrowed; server owns a duplicate.
    server.addController(std::make_shared<lmh::Endpoint>("/", [](const auto&) { return lmh::Response::text("external listener"); }));
    return demo::run(server); // The caller's listener remains usable after stop.
}
