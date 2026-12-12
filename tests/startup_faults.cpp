#include <lmhttpd.hpp>
#include <dirent.h>
#include <cerrno>

namespace {
std::string fault;
unsigned calls = 0;

// Linker wrappers are confined to this executable: deterministic syscall failures.
bool fails(const char* operation) {

    if(fault != operation) return false;
    ++calls;
    errno = EMFILE;
    return true;
}

size_t descriptors() {

    size_t count = 0;
    auto* directory = ::opendir("/proc/self/fd");
    if(!directory) throw std::runtime_error("opendir failed");
    while(::readdir(directory)) ++count;
    ::closedir(directory);
    return count;
}

class EmptyController : public lmh::DynamicController {
public:
    bool validPath(const char*, const char*) override { return true; }
    lmh::ResponseParams createResponse(MHD_Connection*, const char*, const char*, const char*,
                                      size_t*, void**, std::stringstream&) override { return {}; }
};
}

extern "C" {
int __real_socket(int, int, int);
int __real_setsockopt(int, int, int, const void*, socklen_t);
int __real_bind(int, const sockaddr*, socklen_t);
int __real_listen(int, int);
int __wrap_socket(int domain, int type, int protocol) {
    return fails("socket") ? -1 : __real_socket(domain, type, protocol);
}
int __wrap_setsockopt(int fd, int level, int option, const void* value, socklen_t size) {
    return fails("interface") ? -1 : __real_setsockopt(fd, level, option, value, size);
}
int __wrap_bind(int fd, const sockaddr* address, socklen_t size) {
    return fails("bind") ? -1 : __real_bind(fd, address, size);
}
int __wrap_listen(int fd, int backlog) {
    return fails("listen") ? -1 : __real_listen(fd, backlog);
}
int __wrap_nanosleep(const timespec*, timespec*) { return 0; } // Skip retry delay only in this test binary.
MHD_Daemon* __wrap_MHD_start_daemon(unsigned int, uint16_t, MHD_AcceptPolicyCallback,
                                  void*, MHD_AccessHandlerCallback, void*, ...) {
    ++calls;
    return nullptr;
}
MHD_Response* __wrap_MHD_create_response_from_buffer(size_t, void*, MHD_ResponseMemoryMode) {
    return nullptr;
}
}

// Fail every startup stage, verify bounded retries and that no descriptor leaks.
int main(int argc, char** argv) {

    if(argc != 2) return 2;
    fault = argv[1];
    const auto baseline = descriptors();
    if(fault == "response") {
        EmptyController controller;
        void* state = nullptr;
        size_t size = 0;
        if(controller.handleRequest(nullptr, "/", "GET", nullptr, &size, &state) != MHD_YES) return 1;
        const int result = controller.handleRequest(nullptr, "/", "GET", nullptr, &size, &state);
        controller.handleComplete(nullptr, MHD_REQUEST_TERMINATED_WITH_ERROR,
                                  static_cast<lmh::ConnectionState*>(state));
        if(result != MHD_NO) return 1;
    } else {
        lmh::WebServer server(0);
        server.options().bind_loopback = true;
        if(fault == "duplicate") server.options().listen_socket = 1000000;
        if(fault == "interface") server.options().bind_interface = "lo";
        if(fault == "configure") {
            server.options().configure_listen_socket = [](int) { ++calls; return false; };
        }
        server.start_daemon();
        if(server.is_daemon_alive()) return 1;
        if(fault != "duplicate" && calls != 13) return 1;
    }
    if(descriptors() != baseline) return 1;
    std::cout << "PASS fault/" << fault << '\n';
}
