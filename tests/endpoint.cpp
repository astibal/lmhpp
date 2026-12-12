#include <lmh/endpoint.hpp>

namespace {
// Demonstrate subclass hooks independently of the lambda constructors.
class Hook : public lmh::Endpoint {
public:
    Hook() : Endpoint("/hook") {}
    lmh::Response on_request(lmh::Request&, std::string_view) override { throw std::runtime_error("private detail"); }
    lmh::Response on_error(const lmh::Request&, std::exception_ptr error) override {

        try { std::rethrow_exception(error); }
        catch(const std::runtime_error&) { return lmh::Response::text("handled", 418); }
        return lmh::Response::empty(500);
    }
};
class BrokenHook : public lmh::Endpoint {
public:
    BrokenHook() : Endpoint("/broken") {}
    lmh::Response on_request(lmh::Request&, std::string_view) override { throw 1; }
    lmh::Response on_error(const lmh::Request&, std::exception_ptr) override { throw 2; }
};
class MissingHook : public lmh::Endpoint {
public:
    MissingHook() : Endpoint("/missing-hook") {}
};
class FailedState : public lmh::Endpoint {
public:
    FailedState() : Endpoint("/state-fail") {}
    lmh::ConnectionState* create_state() override { throw std::bad_alloc(); }
};

// Invalid construction must fail before any controller is registered.
void unit_tests() {

    const auto handler = [](lmh::Request&) { return lmh::Response::text("ok"); };
    unsigned rejected = 0;

    for(const std::string& path : {std::string{}, std::string("relative"), std::string("/a\0b", 4)}) {
        try { lmh::Endpoint endpoint(path, handler); }
        catch(const std::invalid_argument&) { ++rejected; }
    }

    try { lmh::Endpoint endpoint("/", lmh::Endpoint::Handler{}); }
    catch(const std::invalid_argument&) { ++rejected; }
    try { lmh::Endpoint endpoint("/", 32, lmh::Endpoint::BodyHandler{}); }
    catch(const std::invalid_argument&) { ++rejected; }
    try { lmh::Endpoint endpoint("/", handler, "BAD METHOD"); }
    catch(const std::invalid_argument&) { ++rejected; }

    unsigned empty_checks = 0;
    try { (void)lmh::require_bearer({}); }
    catch(const std::invalid_argument&) { ++empty_checks; }
    const lmh::AccessCheck allow = [](const lmh::Request&) { return std::optional<lmh::Response>{}; };
    try { (void)lmh::with_access({}, lmh::Endpoint::Handler(handler)); }
    catch(const std::invalid_argument&) { ++empty_checks; }
    try { (void)lmh::with_access(allow, lmh::Endpoint::Handler{}); }
    catch(const std::invalid_argument&) { ++empty_checks; }
    try { (void)lmh::with_access({}, lmh::Endpoint::BodyHandler([](auto&, auto) { return lmh::Response::empty(); })); }
    catch(const std::invalid_argument&) { ++empty_checks; }
    try { (void)lmh::with_access(allow, lmh::Endpoint::BodyHandler{}); }
    catch(const std::invalid_argument&) { ++empty_checks; }
    if(empty_checks != 5) throw std::runtime_error("Empty access configuration accepted");

    lmh::Endpoint endpoint("/exact", handler, "GET");
    const bool matching = endpoint.validPath("/exact", "GET");
    const bool nonmatching = endpoint.validPath("/other", "GET") || endpoint.validPath("/exact/", "GET") ||
                             endpoint.validPath("/exact", "POST") || endpoint.validPath("/exact", "get") ||
                             endpoint.validPath(nullptr, "GET") || endpoint.validPath("/exact", nullptr);

    if(rejected != 6 || !matching || nonmatching) throw std::runtime_error("Endpoint constructor/matching contract failed");
}
}

// Real daemon exercises endpoint state, errors and body policy through HTTP.
int main(int argc, char** argv) {

    if(argc == 2 && std::string_view(argv[1]) == "--unit") {
        unit_tests();
        return 0;
    }
    if(argc < 2) return 2;

    lmh::WebServer server(0);
    server.options().listen_socket = std::stoi(argv[1]);
    if(argc > 2 && std::string_view(argv[2]) == "pool") server.options().thread_pool_size = 4;
    std::vector<std::shared_ptr<lmh::Endpoint>> endpoints;
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/", [](lmh::Request& request) {
        return lmh::Response::text(std::string(request.query("q").value_or("ok")));
    }));
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/upload", 32,
        [](lmh::Request&, std::string_view body) { return lmh::Response::text(std::string(body)); }));
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/only-get",
        [](lmh::Request&) { return lmh::Response::text("get"); }, "GET"));
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/throw", [](lmh::Request&) -> lmh::Response {
        throw std::runtime_error("private detail");
    }));
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/throw-int", [](lmh::Request&) -> lmh::Response { throw 7; }));
    endpoints.push_back(std::make_shared<Hook>());
    endpoints.push_back(std::make_shared<BrokenHook>());
    endpoints.push_back(std::make_shared<MissingHook>());
    endpoints.push_back(std::make_shared<FailedState>());

    std::atomic<unsigned> verified{0}, handled{0};
    const auto access = lmh::require_bearer([&](const lmh::Request&, std::string_view token) {
        ++verified;
        if(token == "throw") throw std::runtime_error("secret verifier detail");
        return token == "valid";
    });
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/protected", lmh::with_access(access,
        [&](lmh::Request&) { ++handled; return lmh::Response::text("allowed"); })));
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/protected-body", 32, lmh::with_access(access,
        [&](lmh::Request&, std::string_view body) { ++handled; return lmh::Response::text(std::string(body)); })));
    const lmh::AccessCheck forbidden = [](const lmh::Request&) -> std::optional<lmh::Response> {
        return lmh::Response::text("forbidden", 403).set_header("X-Denied", "yes");
    };
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/forbidden", lmh::with_access(forbidden,
        [&](lmh::Request&) { ++handled; return lmh::Response::empty(); })));
    endpoints.push_back(std::make_shared<lmh::Endpoint>("/auth-counts", [&](lmh::Request&) {
        return lmh::Response::text(std::to_string(verified.load()) + " " + std::to_string(handled.load()));
    }));

    for(const auto& endpoint : endpoints) server.addController(endpoint);
    server.start_daemon();
    if(!server.is_daemon_alive()) return 1;
    std::cout << "ready" << std::endl;
    std::string command;

    while(std::getline(std::cin, command)) {
        if(command == "quit") break;
        if(command == "stats") {
            lmh::EndpointStats total;
            for(const auto& endpoint : endpoints) {
                const auto stats = endpoint->endpoint_stats();
                total.errors += stats.errors;
                total.error_handler_failures += stats.error_handler_failures;
                total.body_rejections += stats.body_rejections;
            }
            std::cout << total.errors << ' ' << total.error_handler_failures << ' ' << total.body_rejections << std::endl;
        }
    }
}
