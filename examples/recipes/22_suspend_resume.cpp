#include "demo.hpp"

// A bounded registry owns waiting requests until release or application shutdown.
struct Pending {
    std::mutex mutex;
    static constexpr size_t capacity = 8;
    std::vector<std::shared_ptr<lmh::DeferredState>> states;
    bool closing = false;

    void close() {
        std::scoped_lock lock(mutex);
        closing = true;
        for(const auto& state : states) state->complete(lmh::Response::empty(503));
        states.clear();
    }
};

// Application-owned ordering, also on exceptions. Both objects must outlive this guard.
struct DrainingGuard {
    Pending& pending;
    lmh::WebServer& server;
    ~DrainingGuard() {
        pending.close();       // Reject new work and resume every waiting request.
        server.stop_daemon();  // Finish callbacks before Pending can be destroyed.
    }
};

int main(int argc, char** argv) {
    Pending pending;
    lmh::WebServer server(demo::port(argc, argv));
    DrainingGuard shutdown{pending, server}; // Destroyed first; captured state stays alive.
    server.options().allow_suspend = true;
    server.addController(std::make_shared<lmh::DeferredEndpoint>("/work",
        [&pending](auto&, auto state) {
            std::scoped_lock lock(pending.mutex);
            if(pending.closing || pending.states.size() >= Pending::capacity) state->complete(lmh::Response::empty(503));
            else pending.states.push_back(std::move(state));
        }, "GET"));
    server.addController(std::make_shared<lmh::Endpoint>("/release",
        [&pending](auto&) {
            std::scoped_lock lock(pending.mutex);
            if(pending.states.empty()) return lmh::Response::empty(409);
            for(const auto& state : pending.states)
                state->complete(lmh::Response::text("done\n"));
            pending.states.clear();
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
