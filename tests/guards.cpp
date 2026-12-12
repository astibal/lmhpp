#include <lmhttpd.hpp>
#include <fstream>
#include <sys/resource.h>

namespace {

class Controller : public lmh::Controller {
public:
    bool validPath(const char*, const char*) override { return true; }

    int handleRequest(MHD_Connection* connection, const char* url, const char*,
                      const char* data, size_t* size, void** state) override {

        if(!*state) {
            *state = create_state();
            return MHD_YES;
        }

        auto& current = *static_cast<lmh::ConnectionState*>(*state);

        if(*size) {
            const bool partial = std::string_view(url) == "/partial";
            const size_t consumed = partial ? std::min(*size, size_t{3}) : *size;
            current.request_data.append(data, consumed);
            *size -= consumed;
            return MHD_YES;
        }

        const auto body = std::to_string(current.request_data.size());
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
    const std::string mode = argv[2];
    server.options().bind_loopback = true;
    server.options().security.connection_limit = 128;
    server.options().security.idle_timeout_seconds = 0;
    server.options().configure_listen_socket = [](int fd) {
        const int reuse = 1;
        return ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0;
    };
    auto& limits = server.options().request_limits;
    limits.first_header_timeout = std::chrono::milliseconds(600);
    limits.pending_headers_per_ip = 2;
    limits.max_body_bytes = 32;

    if(mode == "body-only") {
        limits.first_header_timeout = std::chrono::milliseconds(0);
        limits.pending_headers_per_ip = 0;
    }

    if(mode == "cap-only") {
        limits.first_header_timeout = std::chrono::milliseconds(0);
        limits.max_body_bytes.reset();
    }

    if(mode == "empty-body") limits.max_body_bytes = 0;
    if(mode == "disabled") limits = {};
    if(mode == "pool") server.options().thread_pool_size = 4;
    if(mode == "tls") server.options().certificate = std::make_pair(read(argv[3]), read(argv[4]));

    server.addController(std::make_shared<Controller>());
    server.start_daemon();

    if(!server.is_daemon_alive()) return 1;

    std::vector<int> occupied;

    if(mode == "dup-failure") {
        const rlimit limit{64, 64};

        if(::setrlimit(RLIMIT_NOFILE, &limit) != 0) return 1;

        int fd;

        while((fd = ::open("/dev/null", O_RDONLY)) >= 0) occupied.push_back(fd);

        ::close(occupied.back());
        occupied.pop_back(); // Exactly one descriptor remains for MHD's accept.
    }

    std::cout << "ready" << std::endl;
    std::string command;

    while(std::getline(std::cin, command)) {
        if(command == "stop") break;

        if(command == "stats") {
            const auto stats = server.guard_stats();
            std::cout << stats.header_timeouts << ' ' << stats.pending_header_rejections << ' '
                      << stats.body_rejections << ' ' << stats.internal_errors << std::endl;
        } else if(command == "restart") {
            server.start_daemon();
            std::cout << "ready" << std::endl;
        } else if(command == "invalid") {
            const auto previous = limits.first_header_timeout;
            limits.first_header_timeout = std::chrono::milliseconds(-1);
            bool rejected = false;

            try {
                server.start_daemon();
            } catch(const std::invalid_argument&) {
                rejected = true;
            }

            limits.first_header_timeout = previous;
            std::cout << (rejected && server.is_daemon_alive() ? "retained" : "failed") << std::endl;
        }
    }

    for(int fd : occupied) ::close(fd);

    // Exercise RAII cleanup with both idle and incomplete connections alive.
    return 0;
}
