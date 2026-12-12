#include "demo.hpp"

class StatusEndpoint : public lmh::Endpoint {
public:
    StatusEndpoint() : Endpoint("/") {}
    lmh::Response on_request(lmh::Request& request, std::string_view) override {
        if(request.has_query("fail")) throw std::runtime_error("internal detail");
        return lmh::Response::text("ok");
    }
    lmh::Response on_error(const lmh::Request&, std::exception_ptr) override {
        return lmh::Response::text("temporarily unavailable", 503);
    }
};

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<StatusEndpoint>());
    return demo::run(server);
}
