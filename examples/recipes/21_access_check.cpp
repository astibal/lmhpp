#include "demo.hpp"

int main(int argc, char** argv) {
    lmh::WebServer server(demo::port(argc, argv));
    const lmh::AccessCheck session_verifier = [](const lmh::Request& request) -> std::optional<lmh::Response> {
        const auto token = request.cookie("session");

        // Demo lookup; replace with your session store, including expiry/revocation checks.
        if(token && *token == "demo-session") return std::nullopt;

        return lmh::Response::text("login required", 401);
    };

    server.addController(std::make_shared<lmh::Endpoint>(
        "/",
        lmh::with_access(
            session_verifier,
            [](auto&) {
                return lmh::Response::text("session accepted");
            }
        )
    ));

    return demo::run(server);
}
