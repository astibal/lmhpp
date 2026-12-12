#include <lmhttpd.hpp>
#include <fstream>

class UploadController : public lmh::DynamicController {
public:
    bool validPath(const char* path, const char*) override {

        return std::string_view(path) != "/missing";
    }

    lmh::ResponseParams createResponse(MHD_Connection*, const char* path, const char*,
                                      const char* data, size_t* size, void** ptr,
                                      std::stringstream& response) override {

        auto& state = *static_cast<lmh::ConnectionState*>(*ptr);

        if(*size) {
            lmh::ResponseParams result{};
            result.response_code = MHD_NO;

            if(std::string_view(path) == "/abort") return result;

            state.request_data.append(data, *size);
            *size = 0;
            result.response_code = MHD_YES;
            return result;
        }

        return lmh::Response::text(state.request_data).write_to(response);
    }
};

std::string read_file(const char* path) {

    std::ifstream input(path);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

int main(int argc, char** argv) {

    if(argc < 3) return 2;

    const int fd = std::stoi(argv[1]);
    const std::string mode = argv[2];
    lmh::WebServer server(0);
    server.options().listen_socket = fd;
    server.options().configure_listen_socket = [](int) { return false; };
    server.options().bind_interface = "must-not-be-used";
    server.options().security.connection_limit = 16;
    server.options().request_limits.first_header_timeout = std::chrono::milliseconds(400);
    server.options().request_limits.max_body_bytes = 16;

    if(mode == "pool") server.options().thread_pool_size = 3;
    if(mode == "denied") server.options().allowed_ips = {};
    if(mode == "tls") server.options().certificate = std::make_pair(read_file(argv[3]), read_file(argv[4]));

    server.addController(std::make_shared<UploadController>());
    server.start_daemon();

    if(!server.is_daemon_alive()) return 3;

    std::cout << "ready" << std::endl;
    std::string command;

    while(std::getline(std::cin, command)) {
        server.stop_daemon();

        if(::fcntl(fd, F_GETFD) < 0 || server.is_daemon_alive()) return 4;
        if(command == "stop") break;

        server.start_daemon();

        if(!server.is_daemon_alive()) return 5;

        std::cout << "ready" << std::endl;
    }
}
