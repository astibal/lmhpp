#include "demo.hpp"

// One waiting request, completed by another HTTP request instead of a worker.
struct Pending {
    lmh::WebServer& server;
    std::mutex mutex;
    std::shared_ptr<lmh::DeferredState> state;
    bool closing = false;

    ~Pending() {
        {
            std::scoped_lock lock(mutex);
            closing = true;
            if(state) state->complete(lmh::Response::empty(503));
        }
        server.stop_daemon(); // Resume pending work before stopping MHD.
    }
};

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    Pending pending{server};
    server.options().allow_suspend = true;
    server.addController(std::make_shared<lmh::DeferredEndpoint>("/work",
        [&pending](auto&, auto state) {
            std::scoped_lock lock(pending.mutex);
            if(pending.closing || pending.state) state->complete(lmh::Response::empty(503));
            else pending.state = std::move(state);
        }, "GET"));
    server.addController(std::make_shared<lmh::Endpoint>("/release",
        [&pending](auto&) {
            std::scoped_lock lock(pending.mutex);
            if(!pending.state) return lmh::Response::empty(409);
            pending.state->complete(lmh::Response::text("done\n"));
            pending.state.reset();
            return lmh::Response::empty(204);
        }, "POST"));
    server.addController(std::make_shared<lmh::Endpoint>("/health",
        [](auto&) { return lmh::Response::text("alive\n"); }));

    server.start_daemon();
    if(!server.is_daemon_alive()) return 1;
    std::cout << "ready" << std::endl;
    std::string line;
    std::getline(std::cin, line);
}
