#include <lmhttpd.hpp>
#include "worker.hpp"
#include <fstream>

// Deterministic work gate: tests release a suspended request without timing guesses.
class Delayed : public lmh::Controller {
    struct State : lmh::ConnectionState {
        using ConnectionState::ConnectionState;
        std::atomic<bool> ready{false};
        unsigned status = 200;
    };
    demo::Worker& worker_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool started_ = false;
    bool released_ = false;
    std::atomic<unsigned> errors_{0};
    std::atomic<unsigned> completed_{0};

public:
    explicit Delayed(demo::Worker& worker) : worker_(worker) {}
    bool validPath(const char* path, const char*) override { return std::string_view(path) == "/work"; }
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

    // Capture only state whose lifetime MHD retains until resume/completion.
    int handleRequest(MHD_Connection* connection, const char*, const char*, const char*,
                      size_t* size, void** ptr) override {

        if(!*ptr) { *ptr = new State(*this); return MHD_YES; }
        if(*size) return MHD_NO;
        auto& state = *static_cast<State*>(*ptr);

        if(state.ready.load(std::memory_order_acquire)) {
            auto* response = MHD_create_response_from_buffer(4, const_cast<char*>("done"), MHD_RESPMEM_PERSISTENT);
            if(!response) return MHD_NO;
            const int result = MHD_queue_response(connection, state.status, response);
            MHD_destroy_response(response);
            return result;
        }

        MHD_suspend_connection(connection);

        try {
            if(worker_.submit([this, &state, connection] {
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    started_ = true;
                    changed_.notify_all();
                    changed_.wait(lock, [&] { return released_; });
                }
                state.ready.store(true, std::memory_order_release);
                MHD_resume_connection(connection);
            })) return MHD_YES;
        } catch(...) {
            ++errors_;
        }

        state.status = 503;
        state.ready.store(true, std::memory_order_release);
        MHD_resume_connection(connection);
        return MHD_YES;
    }

    int handleComplete(MHD_Connection*, MHD_RequestTerminationCode, lmh::ConnectionState* state) override {
        ++completed_;
        delete static_cast<State*>(state);
        return MHD_YES;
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

int main(int argc, char** argv) {
    if(argc < 3) return 2;
    try {
        demo::Worker worker;
        lmh::WebServer server(0);
        auto controller = std::make_shared<Delayed>(worker);
        Shutdown shutdown{*controller, worker, server};
        server.options().listen_socket = std::stoi(argv[1]);
        server.options().allow_suspend = true;
        if(std::string_view(argv[2]) == "pool") server.options().thread_pool_size = 4;
        if(std::string_view(argv[2]) == "tls") server.options().certificate = {read_file(argv[3]), read_file(argv[4])};
        server.addController(controller);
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
            if(command == "stats") std::cout << controller->completed() << ' ' << controller->errors() << std::endl;
        }
    } catch(const std::runtime_error& error) {
        if(std::string_view(error.what()) != "requested unwind") throw;
    }
}
