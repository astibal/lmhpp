#include "demo.hpp"

class Hello : public lmh::DynamicController {
public:
    bool validPath(const char* path, const char* method) override {
        return std::string_view(path) == "/" && std::string_view(method) == "GET";
    }
    lmh::ResponseParams createResponse(MHD_Connection*, const char*, const char*, const char*,
                                      size_t*, void**, std::stringstream& stream) override {
        return lmh::Response::text("legacy callback").write_to(stream);
    }
};

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    server.addController(std::make_shared<Hello>()); // Existing callback signatures still work.
    return demo::run(server);
}
