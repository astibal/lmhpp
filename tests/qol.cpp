#include <lmhttpd.hpp>
#include <cstdlib>

namespace {

void check(bool value) {

    if(!value) throw std::runtime_error("QOL assertion failed");
}

template<typename Function>
void rejects(Function function) {

    bool rejected = false;

    try {
        function();
    } catch(const std::invalid_argument&) {
        rejected = true;
    }

    check(rejected);
}

void response_tests() {

    const auto text = lmh::Response::text(std::string("a\0b", 3), 201);
    check(text.status() == 201 && text.body() == std::string("a\0b", 3));
    check(text.params().headers.front().second == "text/plain; charset=utf-8");
    std::stringstream stream;
    const auto params = text.write_to(stream);
    check(stream.str() == text.body() && params.response_code == 201);

    const auto json = lmh::Response::json("{}", 202);
    check(json.body() == "{}" && json.status() == 202);
    check(json.params().headers.front().second == "application/json");
    check(lmh::Response::empty().body().empty());

    for(auto status : {301, 302, 303, 307, 308}) {
        const auto redirect = lmh::Response::redirect("/next", status);
        check(redirect.status() == status && redirect.params().headers.front().second == "/next");
    }

    lmh::Response response;
    response.add_header("Set-Cookie", "a=1").add_header("Set-Cookie", "b=2");
    response.add_header("X-Test", "one").add_header("x-test", "two");
    response.set_header("X-TEST", "three");
    check(response.params().headers.size() == 3);
    check(response.params().headers.back().second == "three");
    response.add_header("X-Valid", "a\tb\x80");

    for(const auto& name : {"", "Bad Name", "Bad:Name", "Bad\rName", "Bad\nName"}) {
        rejects([&] { response.add_header(name, "x"); });
    }

    for(const std::string& value : {std::string("a\0b", 3), std::string("a\r\nb"), std::string("\x7f")}) {
        rejects([&] { response.set_header("X-Test", value); });
    }

    check(response.params().headers.size() == 4);
    rejects([] { lmh::Response response(199); });
    rejects([] { lmh::Response response(600); });

    for(auto status : {204, 205, 304}) {
        rejects([&] { lmh::Response response(status, "body"); });
        check(lmh::Response::empty(status).status() == status);
    }

    rejects([] { (void)lmh::Response::redirect("/", 200); });
    rejects([] { (void)lmh::Response::redirect("/\r\nInjected: yes"); });
}

void request_tests() {

    lmh::Request request(nullptr, "/test", "GET");
    check(request.path() == "/test" && request.method() == "GET");
    check(request.is_method("GET") && !request.is_method("get"));
    check(!request.header("X") && !request.cookie("X") && !request.query("X"));
    check(!request.has_header("X") && !request.has_query("X") && !request.bearer_token());
}

std::string show(std::optional<std::string_view> value) {

    return value ? "[" + std::string(*value) + "]" : "missing";
}

class EchoController : public lmh::DynamicController {
public:
    bool validPath(const char*, const char*) override { return true; }

    lmh::ResponseParams createResponse(MHD_Connection* connection, const char* url,
                                      const char* method, const char*, size_t*, void**,
                                      std::stringstream& stream) override {

        lmh::Request request(connection, url, method);
        std::stringstream body;
        body << show(request.header("x-value")) << '\n'
             << show(request.cookie("session")) << '\n'
             << show(request.cookie("Session")) << '\n'
             << show(request.query("q")) << '\n'
             << show(request.query("flag")) << '\n'
             << request.has_query("flag") << '\n'
             << request.has_header("X-Value") << '\n'
             << show(request.bearer_token());

        return lmh::Response::text(body.str(), 202).write_to(stream);
    }
};

MHD_Result serve(void* context, MHD_Connection* connection, const char* url, const char* method,
                 const char*, const char* data, size_t* size, void** state) {

    auto& controller = *static_cast<EchoController*>(context);
    return static_cast<MHD_Result>(controller.handleRequest(connection, url, method, data, size, state));
}

void complete(void* context, MHD_Connection* connection, void** state, MHD_RequestTerminationCode reason) {

    auto& controller = *static_cast<EchoController*>(context);
    controller.handleComplete(connection, reason, static_cast<lmh::ConnectionState*>(*state));
}

}

int main(int argc, char** argv) {

    if(argc == 3 && std::string_view(argv[1]) == "--serve") {
        EchoController controller;
        auto* daemon = MHD_start_daemon(MHD_USE_INTERNAL_POLLING_THREAD,
            static_cast<uint16_t>(std::stoi(argv[2])), nullptr, nullptr, serve, &controller,
            MHD_OPTION_NOTIFY_COMPLETED, complete, &controller, MHD_OPTION_END);

        if(!daemon) return 1;

        std::cout << "ready" << std::endl;
        std::string stop;
        std::getline(std::cin, stop);
        MHD_stop_daemon(daemon);
        return 0;
    }

    const std::string_view section = argc > 1 ? argv[1] : "all";

    if(section == "all" || section == "response") response_tests();
    if(section == "all" || section == "request") request_tests();

    std::cout << "PASS " << section << '\n';
}
