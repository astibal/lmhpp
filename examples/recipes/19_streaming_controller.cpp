#include "demo.hpp"

// A custom controller counts bytes without retaining the upload body.
class Counter : public lmh::Controller {
    struct State : lmh::ConnectionState {
        using ConnectionState::ConnectionState;
        size_t bytes = 0;
    };
public:
    bool validPath(const char*, const char* method) override { return std::string_view(method) == "POST"; }
    lmh::ConnectionState* create_state() override { return new State(*this); }
    int handleRequest(MHD_Connection* connection, const char*, const char*, const char*,
                      size_t* size, void** ptr) override {
        if(!*ptr) { *ptr = create_state(); return MHD_YES; }
        auto& state = *static_cast<State*>(*ptr);
        if(*size) { state.bytes += *size; *size = 0; return MHD_YES; }
        const auto body = std::to_string(state.bytes);
        auto* response = MHD_create_response_from_buffer(body.size(),
            const_cast<char*>(body.data()), MHD_RESPMEM_MUST_COPY);
        if(!response) return MHD_NO;
        const int result = MHD_queue_response(connection, 200, response);
        MHD_destroy_response(response);
        return result;
    }
    int handleComplete(MHD_Connection*, MHD_RequestTerminationCode, lmh::ConnectionState* state) override {
        delete static_cast<State*>(state); // ConnectionState has no virtual destructor.
        return MHD_YES;
    }
};

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.options().request_limits.max_body_bytes = 1024 * 1024;
    server.addController(std::make_shared<Counter>());
    return demo::run(server);
}
