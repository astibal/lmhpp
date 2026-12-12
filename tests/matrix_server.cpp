#include <lmhttpd.hpp>
#include <atomic>
#include <dirent.h>
#include <fstream>

namespace {
std::atomic<unsigned> created{0}, completed{0}, aborted{0};

// Track per-request lifecycle and expose the public helpers through real HTTP.
class MatrixController : public lmh::DynamicController {
public:
    bool validPath(const char* path, const char*) override { return std::string_view(path) != "/missing"; }
    lmh::ConnectionState* create_state() override {

        ++created;
        return Controller::create_state();
    }
    int handleComplete(MHD_Connection* connection, MHD_RequestTerminationCode reason,
                       lmh::ConnectionState* state) override {

        ++completed;
        if(reason != MHD_REQUEST_TERMINATED_COMPLETED_OK) ++aborted;
        return Controller::handleComplete(connection, reason, state);
    }
    // Buffer only in this test controller; production guards never buffer bodies.
    lmh::ResponseParams createResponse(MHD_Connection* connection, const char* url, const char* method,
                                      const char* data, size_t* size, void** ptr,
                                      std::stringstream& stream) override {

        lmh::Request request(connection, url, method);
        auto& state = *static_cast<lmh::ConnectionState*>(*ptr);
        lmh::ResponseParams pending;

        if(*size) {
            if(request.path() == "/abort") {
                pending.response_code = MHD_NO;
                return pending;
            }

            const size_t count = request.path() == "/partial" ? std::min(*size, size_t{3}) : *size;
            state.request_data.append(data, count);
            *size -= count;
            return pending;
        }

        std::string body = state.request_data;
        const auto key = request.query("key").value_or("value");
        std::optional<std::string_view> value;
        const bool lookup = request.path() == "/header" || request.path() == "/cookie" ||
                            request.path() == "/query" || request.path() == "/bearer";

        if(request.path() == "/header") value = request.header(key);
        if(request.path() == "/cookie") value = request.cookie(key);
        if(request.path() == "/query") value = request.query(key);
        if(request.path() == "/bearer") value = request.bearer_token();
        if(lookup) body = value ? "[" + std::string(*value) + "]" : "missing";
        if(request.path() == "/method") body = std::string(request.method());
        if(request.path() == "/ip") body = lmh::WebServer::connection_ip(connection);
        if(request.path() == "/path") body = std::string(request.path());
        if(request.path() == "/timeout") body = request.set_idle_timeout(1) ? "ok" : "failed";
        if(request.path() == "/json") return lmh::Response::json("{\"ok\":true}").write_to(stream);
        if(request.path() == "/empty") return lmh::Response::empty().write_to(stream);
        if(request.path() == "/redirect") return lmh::Response::redirect("/next").write_to(stream);

        unsigned short status = 200;
        if(auto code = request.query("status")) status = static_cast<unsigned short>(std::stoi(std::string(*code)));
        auto response = lmh::Response::text(body, status);

        if(request.path() == "/cookies") response.add_header("Set-Cookie", "a=1").add_header("Set-Cookie", "b=2");
        return response.write_to(stream);
    }
};

// Linux descriptor count includes opendir's temporary descriptor consistently.
size_t descriptor_count() {

    size_t count = 0;
    auto* directory = ::opendir("/proc/self/fd");
    if(!directory) throw std::runtime_error("Cannot inspect descriptors");
    while(::readdir(directory)) ++count;
    ::closedir(directory);
    return count;
}

std::string read_file(const char* path) {

    std::ifstream input(path);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
}

// A supplied listener avoids free-port reservation races. Control stays on stdin.
int main(int argc, char** argv) {

    if(argc < 3) return 2;
    const int fd = std::stoi(argv[1]);
    const std::string mode = argv[2];
    lmh::WebServer server(0);
    server.options().listen_socket = fd;
    server.options().security.idle_timeout_seconds = 0;
    server.options().request_limits.max_body_bytes = 32;

    if(mode == "unguarded") server.options().request_limits = {};
    if(mode == "zero") server.options().request_limits.max_body_bytes = 0;
    if(mode == "deadline") server.options().request_limits.first_header_timeout = std::chrono::milliseconds(300);
    if(mode == "cap") server.options().request_limits.pending_headers_per_ip = 2;
    if(mode == "pool") server.options().thread_pool_size = 4;
    if(mode == "tls") server.options().certificate = std::make_pair(read_file(argv[3]), read_file(argv[4]));
    if(mode == "deny") server.options().allowed_ips.clear();
    if(mode == "allow") server.options().allowed_ips = {"127.0.0.1"};
    if(mode == "all") server.options().allowed_ips = {"all"};
    if(mode == "native-ip") server.options().security.per_ip_connection_limit = 1;
    if(mode == "upgrade") server.options().allow_upgrade = true;
    if(mode == "strict") server.options().security.strict_http = true;
    if(mode == "idle") server.options().security.idle_timeout_seconds = 1;
    server.addController(std::make_shared<MatrixController>());
    server.start_daemon();
    if(!server.is_daemon_alive()) return 3;
    std::cout << "ready" << std::endl;
    std::string command;

    while(std::getline(std::cin, command)) {
        if(command == "quit") break;
        if(command == "stats") {
            const auto stats = server.guard_stats();
            std::cout << stats.header_timeouts << ' ' << stats.pending_header_rejections << ' '
                      << stats.body_rejections << ' ' << stats.internal_errors << ' '
                      << created << ' ' << completed << ' ' << aborted << std::endl;
        } else if(command == "fds") {
            std::cout << descriptor_count() << std::endl;
        } else if(command == "stop") {
            server.stop_daemon();
            server.stop_daemon();
            std::cout << (server.is_daemon_alive() ? "alive" : "stopped") << std::endl;
        } else if(command == "restart") {
            server.start_daemon();
            std::cout << (server.is_daemon_alive() ? "ready" : "failed") << std::endl;
        } else if(command == "snapshot") {
            server.options().request_limits.max_body_bytes = 0;
            std::cout << "changed" << std::endl;
        } else if(command == "invalid") {
            server.options().security.connection_limit = 0;
            bool rejected = false;
            try {
                server.start_daemon();
            } catch(const std::invalid_argument&) {
                rejected = true;
            }
            server.options().security.connection_limit.reset();
            std::cout << (rejected && server.is_daemon_alive() ? "retained" : "failed") << std::endl;
        }
    }
}
