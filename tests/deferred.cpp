#include <lmhttpd.hpp>
#include "worker.hpp"
#include <fstream>

// Deterministic work gate: tests release a suspended request without timing guesses.
class Delayed : public lmh::DeferredEndpoint {
    struct State : lmh::DeferredState {
        std::atomic<unsigned>& completed;
        explicit State(std::atomic<unsigned>& count) : completed(count) {}
        ~State() override { ++completed; }
    };
    std::shared_ptr<lmh::DeferredState> make_state() override {
        return std::make_shared<State>(completed_);
    }
    demo::Worker& worker_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool started_ = false;
    bool released_ = false;
    std::atomic<unsigned> errors_{0};
    std::atomic<unsigned> completed_{0};

public:
    explicit Delayed(demo::Worker& worker) : DeferredEndpoint("/work"), worker_(worker) {}
    void wait_started() {
        std::unique_lock<std::mutex> lock(mutex_);
        if(!changed_.wait_for(lock, std::chrono::seconds(5), [&] { return started_; }))
            throw std::runtime_error("worker never started");
    }
    void release() {
        std::lock_guard<std::mutex> lock(mutex_);
        released_ = true;
        changed_.notify_all();
    }
    unsigned completed() const { return completed_.load(); }
    unsigned errors() const { return errors_.load(); }

    void on_request(lmh::Request&, std::shared_ptr<lmh::DeferredState> state) override {
        if(state->ready()) ++errors_;
        if(worker_.submit([this, state] {
            {
                std::unique_lock<std::mutex> lock(mutex_);
                started_ = true;
                changed_.notify_all();
                changed_.wait(lock, [&] { return released_; });
            }
            if(!state->complete(lmh::Response::text("done"))) ++errors_;
            if(!state->ready()) ++errors_;
            if(state->complete(lmh::Response::empty(500))) ++errors_;
        })) return;
        state->complete(lmh::Response::text("done", 503));
    }

};

// Also enforce release/drain/stop when the fixture unwinds through an exception.
struct Shutdown {
    Delayed& controller;
    demo::Worker& worker;
    lmh::WebServer& server;
    ~Shutdown() { controller.release(); worker.drain(); server.stop_daemon(); }
};

std::string read_file(const char* path) {
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

class FailedState : public lmh::DeferredEndpoint {
public:
    FailedState() : DeferredEndpoint("/state-fail") {}
    std::shared_ptr<lmh::DeferredState> make_state() override { throw std::bad_alloc(); }
};

int main(int argc, char** argv) {
    if(argc == 2 && std::string_view(argv[1]) == "--unit") {
        lmh::DeferredState state;
        if(state.ready() || state.complete(lmh::Response::empty())) return 1;
        unsigned rejected = 0;
        const lmh::DeferredEndpoint::Handler handler = [](auto&, auto) {};
        for(const auto& path : {std::string{}, std::string("relative"), std::string("/a\0b", 4)}) {
            try { lmh::DeferredEndpoint endpoint(path, handler); }
            catch(const std::invalid_argument&) { ++rejected; }
        }
        try { lmh::DeferredEndpoint endpoint("/", lmh::DeferredEndpoint::Handler{}); }
        catch(const std::invalid_argument&) { ++rejected; }
        try { lmh::DeferredEndpoint endpoint("/", handler, "BAD METHOD"); }
        catch(const std::invalid_argument&) { ++rejected; }
        lmh::DeferredEndpoint endpoint("/exact", handler, "GET");
        const bool matching = endpoint.validPath("/exact", "GET");
        const bool mismatching = endpoint.validPath("/exact/", "GET") ||
            endpoint.validPath("/exact", "POST") || endpoint.validPath(nullptr, "GET") ||
            endpoint.validPath("/exact", nullptr);
        return rejected == 5 && matching && !mismatching ? 0 : 1;
    }
    if(argc < 3) return 2;
    try {
        demo::Worker worker;
        lmh::WebServer server(0);
        auto controller = std::make_shared<Delayed>(worker);
        Shutdown shutdown{*controller, worker, server};
        server.options().listen_socket = std::stoi(argv[1]);
        server.options().allow_suspend = std::string_view(argv[2]) != "disabled";
        if(std::string_view(argv[2]) == "pool") server.options().thread_pool_size = 4;
        if(std::string_view(argv[2]) == "tls") server.options().certificate = {read_file(argv[3]), read_file(argv[4])};
        server.addController(controller);
        server.addController(std::make_shared<lmh::DeferredEndpoint>("/race", [](auto&, auto state) {
            std::atomic<unsigned> winners{0};
            auto finish = [&] { if(state->complete(lmh::Response::text("race"))) ++winners; };
            std::thread other(finish);
            finish();
            other.join();
            if(winners != 1) std::abort();
        }));
        server.addController(std::make_shared<lmh::DeferredEndpoint>("/inline", [](auto&, auto state) {
            state->complete(lmh::Response::text("inline", 201).add_header("X-Deferred", "yes"));
            if(state->complete(lmh::Response::empty(500))) std::abort();
        }));
        auto throwing = std::make_shared<lmh::DeferredEndpoint>("/throw", [](auto&, auto) { throw 1; });
        server.addController(throwing);
        auto failed_state = std::make_shared<FailedState>();
        server.addController(failed_state);
        auto complete_throw = std::make_shared<lmh::DeferredEndpoint>("/complete-throw", [](auto&, auto state) {
            state->complete(lmh::Response::empty(204));
            throw 1;
        });
        server.addController(complete_throw);
        server.addController(std::make_shared<lmh::Endpoint>("/health", [](auto&) { return lmh::Response::text("alive"); }));
        server.start_daemon();
        if(!server.is_daemon_alive()) return 1;
        std::cout << "ready" << std::endl;
        std::string command;
        while(std::getline(std::cin, command)) {
            if(command == "quit") break;
            if(command == "unwind") throw std::runtime_error("requested unwind");
            if(command == "started") { controller->wait_started(); std::cout << "started" << std::endl; }
            if(command == "release") { controller->release(); std::cout << "released" << std::endl; }
            if(command == "drain") { controller->release(); worker.drain(); std::cout << "drained" << std::endl; }
            if(command == "exception-stats") {
                for(const auto& endpoint : {throwing, complete_throw, std::static_pointer_cast<lmh::DeferredEndpoint>(failed_state)}) {
                    const auto stats = endpoint->endpoint_stats();
                    std::cout << stats.handler_errors << ' ' << stats.callback_errors << ' ';
                }
                std::cout << std::endl;
            }
            if(command == "stats") std::cout << controller->completed() << ' ' << controller->errors() << std::endl;
        }
    } catch(const std::runtime_error& error) {
        if(std::string_view(error.what()) != "requested unwind") throw;
    }
}
