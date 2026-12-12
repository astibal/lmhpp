#include <lmhttpd.hpp>
#include <fstream>

namespace {

class Controller : public lmh::Controller {
public:
    bool validPath(const char*, const char*) override { return true; }

    int handleRequest(MHD_Connection* connection, const char* url, const char* method,
                      const char*, size_t* size, void** state) override {

        if(!*state) {
            *state = create_state();
            return MHD_YES;
        }

        if(*size) {
            *size = 0;
            return MHD_YES;
        }

        lmh::Request request(connection, url, method);
        const bool custom_timeout = request.path() == "/timeout";
        const bool timeout_ok = !custom_timeout || request.set_idle_timeout(1);
        const auto body = timeout_ok ? std::string("ok") : std::string("failed");
        auto* response = MHD_create_response_from_buffer(body.size(),
            const_cast<char*>(body.data()), MHD_RESPMEM_MUST_COPY);

        if(!response) return MHD_NO;

        const auto result = MHD_queue_response(connection, 200, response);
        MHD_destroy_response(response);
        return result;
    }
};

std::string read(const char* path) {

    std::ifstream input(path);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

}

int main(int argc, char** argv) {

    if(argc < 3) return 2;

    lmh::WebServer server(static_cast<uint16_t>(std::stoi(argv[1])));
    auto& security = server.options().security;
    const std::string mode = argv[2];
    server.options().bind_loopback = true;
    server.addController(std::make_shared<Controller>());

    if(mode == "invalid") {
        unsigned int rejected = 0;

        for(int variant = 0; variant < 3; ++variant) {
            security = {};

            if(variant == 0) security.connection_limit = 0;
            if(variant == 1) security.connection_memory_limit = 63;
            if(variant == 2) security.connection_memory_limit = std::numeric_limits<size_t>::max();

            try {
                server.start_daemon();
            } catch(const std::invalid_argument&) {
                ++rejected;
            }
        }

        lmh::Request request(nullptr);
        return rejected == 3 && !request.set_idle_timeout(1) && !server.is_daemon_alive() ? 0 : 1;
    }

    if(mode != "defaults") {
        security.connection_limit = mode == "global" ? 1 : 16;
        security.per_ip_connection_limit = mode == "per-ip" ? 1 : 0;
        const bool idle_limit = mode == "idle" || mode == "pool" || mode == "tls";
        security.idle_timeout_seconds = idle_limit ? 1 : 0;
        security.connection_memory_limit = 8192;
        security.strict_http = mode != "relaxed";
    }

    if(mode == "pool") server.options().thread_pool_size = 2;
    if(mode == "tls") server.options().certificate = std::make_pair(read(argv[3]), read(argv[4]));

    server.start_daemon();

    if(!server.is_daemon_alive()) return 1;

    std::cout << "ready" << std::endl;
    std::string command;
    std::getline(std::cin, command);
    server.stop_daemon();
    server.stop_daemon();
    return server.is_daemon_alive() ? 1 : 0;
}
