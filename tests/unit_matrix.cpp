#include <lmhttpd.hpp>
#include <map>
#include <type_traits>

static_assert(MHD_HTTP_UNPROCESSABLE_CONTENT == 422);

namespace {
using Cases = std::map<std::string, std::function<void()>>;
void check(bool ok) { if(!ok) throw std::runtime_error("assertion failed"); }

// Invalid inputs must fail explicitly, without changing an existing response.
template<class Function> void rejects(Function function) {

    try { function(); }
    catch(const std::invalid_argument&) { return; }
    throw std::runtime_error("expected invalid_argument");
}

// Register independent cases with stable names for individual reruns.
Cases cases() {

    Cases result;
    for(int status : {0, 1, 100, 199, 600, 65535}) {
        result["status_reject_" + std::to_string(status)] = [status] {
            rejects([status] { lmh::Response response(status); });
        };
    }
    for(int status : {200, 201, 202, 299, 300, 400, 401, 403, 404, 418, 500, 599}) {
        result["status_accept_" + std::to_string(status)] = [status] {
            const lmh::Response response(status, "body");
            check(response.status() == status && response.body() == "body");
        };
    }
    for(int status : {204, 205, 304}) {
        result["body_forbidden_" + std::to_string(status)] = [status] {
            rejects([status] { lmh::Response response(status, "x"); });
            check(lmh::Response::empty(status).body().empty());
        };
    }
    for(int status : {301, 302, 303, 307, 308}) {
        result["redirect_" + std::to_string(status)] = [status] {
            auto response = lmh::Response::redirect("/next?q=1", status);
            check(response.status() == status && response.params().headers.front().second == "/next?q=1");
        };
    }
    for(int status : {200, 300, 304, 305, 306, 400}) {
        result["redirect_reject_" + std::to_string(status)] = [status] {
            rejects([status] { (void)lmh::Response::redirect("/", status); });
        };
    }
    const std::vector<std::string> names{"", "x y", "x:y", "x\ty", "x\ry", "x\ny", "x(y", "x@y", "x/y", std::string("x\0y", 3), "x\x80"};
    for(size_t i = 0; i < names.size(); ++i) {
        result["header_name_reject_" + std::to_string(i)] = [name = names[i]] {
            lmh::Response response;
            rejects([&] { response.add_header(name, "ok"); });
            check(response.params().headers.empty());
        };
    }
    for(unsigned char ch : {0, 1, 8, 10, 13, 31, 127}) {
        result["header_value_reject_" + std::to_string(ch)] = [ch] {
            lmh::Response response;
            response.add_header("X", "original");
            rejects([&] { response.set_header("x", std::string(1, ch)); });
            check(response.params().headers.size() == 1 && response.params().headers[0].second == "original");
        };
    }
    result["headers_valid_tokens"] = [] {
        lmh::Response response;
        response.add_header("!#$%&'*+-.^_`|~Az09", "a\tb\x80");
        check(response.params().headers.size() == 1);
    };
    result["headers_replace_case_insensitive"] = [] {
        lmh::Response response;
        response.add_header("X", "1").add_header("x", "2").add_header("Y", "3").set_header("x", "4");
        check(response.params().headers.size() == 2 && response.params().headers.back().second == "4");
    };
    result["headers_cookies_repeat"] = [] {
        lmh::Response response;
        response.add_header("Set-Cookie", "a=1").add_header("Set-Cookie", "b=2");
        check(response.params().headers.size() == 2);
    };
    result["headers_empty_value"] = [] { check(lmh::Response{}.add_header("X", "").params().headers[0].second.empty()); };
    result["binary_body"] = [] {
        const std::string binary("a\0b", 3);
        std::stringstream stream;
        auto response = lmh::Response::text(binary);
        (void)response.write_to(stream);
        check(stream.str() == binary);
    };
    result["write_appends"] = [] {
        std::stringstream stream;
        stream << "prefix:";
        const auto params = lmh::Response::text("suffix", 201).write_to(stream);
        check(stream.str() == "prefix:suffix" && params.response_code == 201);
    };
    result["response_owns_body"] = [] {
        std::string source = "before";
        auto response = lmh::Response::text(source);
        source = "after";
        check(response.body() == "before");
    };
    result["response_copy_independent"] = [] {
        auto original = lmh::Response::json("{}");
        auto copy = original;
        copy.set_header("Content-Type", "custom");
        check(original.params().headers[0].second == "application/json");
    };
    result["json_is_not_a_serializer"] = [] { check(lmh::Response::json("already serialized").body() == "already serialized"); };
    result["null_request"] = [] {
        lmh::Request request(nullptr);
        check(!request.header("x") && !request.cookie("x") && !request.query("x"));
        check(!request.has_header("x") && !request.has_query("x") && !request.bearer_token());
        check(!request.set_idle_timeout(0) && !request.set_idle_timeout(1));
    };
    result["request_views"] = [] {
        lmh::Request request(nullptr, "/abc", "GET");
        check(request.path() == "/abc" && request.method() == "GET");
        check(request.is_method("GET") && !request.is_method("get"));
    };
    for(std::string method : {"POST", "PUT", "PATCH", "DELETE", "GET", "HEAD", "OPTIONS", "TRACE", "CONNECT", "post", ""}) {
        result["body_method_" + (method.empty() ? "empty" : method)] = [method] {
            const bool expected = method == "POST" || method == "PUT" || method == "PATCH" || method == "DELETE";
            check(lmh::request_method_accepts_body(method) == expected);
        };
    }
    result["server_noncopyable_nonmovable"] = [] {
        static_assert(!std::is_copy_constructible_v<lmh::WebServer>);
        static_assert(!std::is_move_constructible_v<lmh::WebServer>);
        lmh::WebServer server(0);
        check(!server.is_daemon_alive());
        server.stop_daemon();
        server.stop_daemon();
        check(server.guard_stats().internal_errors == 0);
    };
    for(std::string entry : {"*", "all", "127.0.0.1", "127.0.0.2", "127.0.0.0/8"}) {
        result["allowlist_" + entry] = [entry] {
            lmh::WebServer server(0);
            server.options().allowed_ips = {entry};
            check(server.options().is_allowed_ip("127.0.0.1") == (entry == "*" || entry == "all" || entry == "127.0.0.1"));
        };
    }
    for(int variant = 0; variant < 4; ++variant) {
        result["invalid_configuration_" + std::to_string(variant)] = [variant] {
            lmh::WebServer server(0);
            if(variant == 0) server.options().security.connection_limit = 0;
            if(variant == 1) server.options().security.connection_memory_limit = 63;
            if(variant == 2) server.options().security.connection_memory_limit = std::numeric_limits<size_t>::max();
            if(variant == 3) server.options().request_limits.first_header_timeout = std::chrono::milliseconds(-1);
            rejects([&] { server.start_daemon(); });
            check(!server.is_daemon_alive());
        };
    }
    return result;
}
}

// Each failure names its contract, even when running the complete unit group.
int main(int argc, char** argv) {

    const auto tests = cases();
    const std::string selected = argc > 1 ? argv[1] : "all";
    if(selected != "all" && tests.count(selected) == 0) return 2;
    size_t count = 0;
    for(const auto& [name, test] : tests) {
        if(selected != "all" && selected != name) continue;
        try {
            test();
            ++count;
            std::cout << "PASS " << name << '\n';
        } catch(const std::exception& error) {
            std::cerr << "FAIL " << name << ": " << error.what() << '\n';
            return 1;
        }
    }
    std::cout << count << " unit contracts passed\n";
}
