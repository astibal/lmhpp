/*
 *
Copyright (c) 2021, Ales Stibal <astib@mag0.net>
All rights reserved.

Redistribution and use in source and binary forms, with or without
        modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
this list of conditions and the following disclaimer in the documentation
and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
contributors may be used to endorse or promote products derived from
this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
        IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
        FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
        DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
        SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
        CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

 */

#ifndef LMHTTPD_HPP
#define LMHTTPD_HPP

#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>

#include <microhttpd.h>

// RFC 9110 renamed status 422. Older libmicrohttpd lacks the new name,
// newer releases deprecate the old one.
#ifndef MHD_HTTP_UNPROCESSABLE_CONTENT
#define MHD_HTTP_UNPROCESSABLE_CONTENT 422
#endif

#include <lmh/request_limits.hpp>
#include <lmh/detail/request_guards.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <memory>
#include <iostream>
#include <cstring>
#include <vector>
#include <sstream>
#include <optional>
#include <functional>
#include <string_view>

namespace lmh {

    namespace detail {

        // HTTP names use ASCII case folding, independently of the process locale.
        inline bool ascii_equal(std::string_view left, std::string_view right) noexcept {

            auto lower = [](unsigned char ch) {
                return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
            };

            return left.size() == right.size() &&
                   std::equal(left.begin(), left.end(), right.begin(),
                              [&](unsigned char a, unsigned char b) { return lower(a) == lower(b); });
        }

        inline bool token_char(unsigned char ch) noexcept {

            const bool alphanumeric = (ch >= 'a' && ch <= 'z') ||
                                      (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
            return alphanumeric || std::string_view("!#$%&'*+-.^_`|~").find(ch) != std::string_view::npos;
        }
    }

    /** Borrowed request metadata. The connection and all returned views must remain
     * valid; do not retain them beyond request completion. No upload body is owned.
     * Path and method borrow the strings supplied by the caller as well.
     */
    class Request {
        MHD_Connection* connection_;
        std::string_view path_;
        std::string_view method_;

        struct Lookup {
            std::string_view name;
            bool ignore_case;
            size_t count = 0;
            std::optional<std::string_view> value;
        };

#if MHD_VERSION >= 0x00097002
        using IteratorResult = MHD_Result;
#else
        using IteratorResult = int;
#endif

        static IteratorResult visit(void* context, MHD_ValueKind, const char* key,
                                    const char* value) noexcept {

            auto& lookup = *static_cast<Lookup*>(context);

            if(!key) return MHD_YES;

            const bool matches = lookup.ignore_case ? detail::ascii_equal(key, lookup.name)
                                                    : std::string_view(key) == lookup.name;

            if(matches) {
                ++lookup.count;

                if(lookup.count == 1) lookup.value = value ? std::string_view(value) : std::string_view{};
            }

            return MHD_YES;
        }

        Lookup lookup(MHD_ValueKind kind, std::string_view name) const {

            Lookup result{name, kind == MHD_HEADER_KIND, 0, std::nullopt};

            if(connection_) MHD_get_connection_values(connection_, kind, &visit, &result);

            return result;
        }

    public:
        explicit Request(MHD_Connection* connection, std::string_view path = {},
                         std::string_view method = {}) noexcept
            : connection_(connection), path_(path), method_(method) {}

        [[nodiscard]] std::string_view path() const noexcept { return path_; }
        [[nodiscard]] std::string_view method() const noexcept { return method_; }
        [[nodiscard]] bool is_method(std::string_view method) const noexcept { return method_ == method; }

        /** Override the inactivity timeout of this TCP connection, in seconds.
         * Call from its request callback. Zero disables the timeout. The setting
         * persists across keep-alive requests; it is not a request deadline and
         * cannot protect the headers that have already arrived for this request.
         */
        [[nodiscard]] bool set_idle_timeout(unsigned int seconds) {

            return connection_ && MHD_set_connection_option(
                connection_, MHD_CONNECTION_OPTION_TIMEOUT, seconds) == MHD_YES;
        }

        // Repeated fields return their first occurrence. Cookies and query keys
        // are case-sensitive; header names are ASCII case-insensitive.
        [[nodiscard]] std::optional<std::string_view> header(std::string_view name) const {

            return lookup(MHD_HEADER_KIND, name).value;
        }

        [[nodiscard]] std::optional<std::string_view> cookie(std::string_view name) const {

            return lookup(MHD_COOKIE_KIND, name).value;
        }

        // Both ?flag and ?flag= return an engaged, empty view. A missing key
        // returns nullopt. MHD has already decoded query arguments.
        [[nodiscard]] std::optional<std::string_view> query(std::string_view name) const {

            return lookup(MHD_GET_ARGUMENT_KIND, name).value;
        }

        [[nodiscard]] bool has_header(std::string_view name) const { return header(name).has_value(); }
        [[nodiscard]] bool has_query(std::string_view name) const { return query(name).has_value(); }

        /** Extract a single Bearer credential; this does not authenticate it.
         * Reject duplicate Authorization fields, empty credentials and invalid
         * token syntax. Scheme matching is ASCII case-insensitive.
         */
        [[nodiscard]] std::optional<std::string_view> bearer_token() const {

            const auto authorization = lookup(MHD_HEADER_KIND, "Authorization");
            const bool single_value = authorization.count == 1 && authorization.value.has_value();

            if(!single_value) return std::nullopt;

            auto value = *authorization.value;

            while(!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);

            const auto separator = value.find(' ');
            const bool bearer = separator != std::string_view::npos &&
                                detail::ascii_equal(value.substr(0, separator), "Bearer");

            if(!bearer) return std::nullopt;

            value.remove_prefix(separator + 1);

            while(!value.empty() && value.front() == ' ') value.remove_prefix(1);

            if(value.empty()) return std::nullopt;

            bool padding = false;
            size_t characters = 0;

            for(unsigned char ch : value) {
                if(ch == '=') {
                    padding = true;
                    continue;
                }

                const bool alphanumeric = (ch >= 'a' && ch <= 'z') ||
                                          (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
                const bool valid = alphanumeric || std::string_view("-._~+/").find(ch) != std::string_view::npos;

                if(padding || !valid) return std::nullopt;

                ++characters;
            }

            return characters ? std::optional<std::string_view>(value) : std::nullopt;
        }
    };

    [[nodiscard]] inline bool request_method_accepts_body(std::string_view method) noexcept {
        return method == "POST" || method == "PUT" ||
               method == "PATCH" || method == "DELETE";
    }

/**
 * Base controller for handling http requests.
 */

    class Controller;
    struct ConnectionState {
        explicit ConnectionState(Controller& controller) : conroller(controller) {}
        Controller& conroller;
        std::string request_data;

        bool response_sent = false;
        unsigned short response_code = MHD_HTTP_OK;
        std::vector<std::pair<std::string,std::string>> response_headers;
        std::string response_data;

        uint32_t request_waiting_loop_counter = 0;
    };

    class Controller{

    public:
        virtual ~Controller() = default;
        /**
         * Check if given path and method are handled by this controller.
         */
        virtual bool validPath(const char* path, const char* method) = 0;

        /**
         * Handles given request.
         */
        virtual int handleRequest(struct MHD_Connection* connection,
                                  const char* url, const char* method, const char* upload_data,
                                  size_t* upload_data_size, void** ptr) = 0;
        virtual int handleComplete(struct MHD_Connection* /* connection */,
                                   enum MHD_RequestTerminationCode /* toe */,
                                   ConnectionState* cs) {
            if(cs) delete cs;
            return MHD_YES;
        }
        virtual ConnectionState* create_state() { return new ConnectionState(*this); };
    };


    struct ResponseParams {
        ResponseParams() = default;

        unsigned short response_code = MHD_YES;
        std::string response_message;

        std::vector<std::pair<std::string, std::string>> headers;
    };

    /** Owning response value, usable with the existing createResponse callback.
     * write_to() appends the body to its stream and returns legacy parameters.
     * JSON helpers accept serialized JSON and do not add a JSON dependency.
     */
    class Response {
        ResponseParams params_;
        std::string body_;

        static void validate_header(std::string_view name, std::string_view value) {

            const bool valid_name = !name.empty() &&
                std::all_of(name.begin(), name.end(), detail::token_char);
            const bool valid_value = std::all_of(value.begin(), value.end(), [](unsigned char ch) {
                return ch == '\t' || (ch >= 32 && ch != 127);
            });

            if(!valid_name || !valid_value) throw std::invalid_argument("Invalid HTTP response header");
        }

    public:
        explicit Response(unsigned short status = 200, std::string body = {}) : body_(std::move(body)) {

            if(status < 200 || status > 599) throw std::invalid_argument("Invalid final HTTP status");

            const bool forbids_body = status == 204 || status == 205 || status == 304;

            if(forbids_body && !body_.empty()) throw std::invalid_argument("HTTP status forbids a body");

            params_.response_code = status;
        }

        [[nodiscard]] static Response text(std::string body, unsigned short status = 200) {

            Response response(status, std::move(body));
            response.set_header("Content-Type", "text/plain; charset=utf-8");
            return response;
        }

        [[nodiscard]] static Response json(std::string body, unsigned short status = 200) {

            Response response(status, std::move(body));
            response.set_header("Content-Type", "application/json");
            return response;
        }

        [[nodiscard]] static Response empty(unsigned short status = 204) {

            return Response(status);
        }

        [[nodiscard]] static Response redirect(std::string location, unsigned short status = 303) {

            const bool redirect_status = status == 301 || status == 302 || status == 303 ||
                                         status == 307 || status == 308;

            if(!redirect_status) throw std::invalid_argument("Invalid redirect status");

            Response response(status);
            response.set_header("Location", std::move(location));
            return response;
        }

        // Append preserves repeated fields, notably individual Set-Cookie headers.
        Response& add_header(std::string name, std::string value) {

            validate_header(name, value);
            params_.headers.emplace_back(std::move(name), std::move(value));
            return *this;
        }

        // Replace all occurrences, matching header names case-insensitively.
        Response& set_header(std::string name, std::string value) {

            validate_header(name, value);
            auto& headers = params_.headers;
            headers.erase(std::remove_if(headers.begin(), headers.end(), [&](const auto& header) {
                return detail::ascii_equal(header.first, name);
            }), headers.end());
            headers.emplace_back(std::move(name), std::move(value));
            return *this;
        }

        [[nodiscard]] unsigned short status() const noexcept { return params_.response_code; }
        [[nodiscard]] const std::string& body() const noexcept { return body_; }
        [[nodiscard]] const ResponseParams& params() const noexcept { return params_; }

        [[nodiscard]] ResponseParams write_to(std::ostream& stream) const {

            stream << body_;
            return params_;
        }
    };

/**
 * The dynamic controller is a controller for creating user defined pages.
 */
    class DynamicController: public Controller {
    public:
        static inline timespec waiting_usec_sleep = { 0, 10000000 }; // 10 ms
        static inline uint32_t waiting_loops = 300; // this is ~ 3s

        bool validPath(const char* path, const char* method) override = 0;

        /**
         * User defined http response.
         */
        virtual ResponseParams createResponse(struct MHD_Connection* connection,
                                    const char* url, const char* method, const char* upload_data,
                                    size_t* upload_data_size, void** ptr, std::stringstream& response) = 0;

        int handleRequest(struct MHD_Connection* connection,
                                  const char* url, const char* method, const char* upload_data,
                                  size_t* upload_data_size, void** ptr) override {

            // libmicrohttpd invokes a new request once with an empty
            // connection context before delivering its body (including an
            // empty body).  Initialize the context and let it call us again.
            const bool first_call = not *ptr;
            if(first_call) *ptr = create_state();

            auto* state = reinterpret_cast<lmh::ConnectionState*>(*ptr);

            // default return is - continue with connection
            int ret = MHD_YES;
            if(not state->response_sent) {


                // Initialize every request before responding. An answer from the
                // initial MHD callback forces connection close, even for GET/HEAD.
                if(first_call) return MHD_YES;

                // it response is not created yet, call createResponse & co
                if(state->response_data.empty()) {
                    const bool had_upload_data = upload_data_size && *upload_data_size > 0;
                    std::stringstream response_ss;
                    auto const response_params = createResponse(connection, url, method, upload_data, upload_data_size,
                                                                ptr,
                                                                response_ss);

                    // we should not continue with connection, bail out now
                    if(response_params.response_code == MHD_NO) {
                        return MHD_NO;
                    }

                    // Upload callbacks consume data; queue only after the final empty callback.
                    if(had_upload_data) return MHD_YES;

                    state->response_data = response_ss.str();
                    state->response_headers = response_params.headers;
                    // MHD_YES historically meant "continue" in older
                    // controllers. Preserve that as HTTP 200, but honor
                    // explicit HTTP error/status codes from responders.
                    state->response_code = response_params.response_code == MHD_YES
                                         ? MHD_HTTP_OK
                                         : response_params.response_code;
                }

                auto *response = MHD_create_response_from_buffer(
                        state->response_data.size(),
                        (void *) state->response_data.c_str(), MHD_RESPMEM_MUST_COPY);

                if(!response) return MHD_NO;

                for(auto const& [hdr, hdr_val]: state->response_headers) {
                    MHD_add_response_header(response, hdr.c_str(), hdr_val.c_str());
                }

                ret = MHD_queue_response(connection, state->response_code, response);
                if (ret == MHD_YES) {
                    state->response_sent = true;
                }

                MHD_destroy_response(response);
            }

            // except handlers won't say otherwise, we continue with connection
            return MHD_YES;
        }
    };

    /** Native MHD resource limits. Unset values preserve MHD defaults.
     * Configure before starting the daemon; changes require a restart.
     * Limits count TCP peers, never X-Forwarded-For or other HTTP headers.
     */
    struct SecurityOptions {
        std::optional<unsigned int> connection_limit;
        // One shared limit for every source IP; zero disables the per-IP limit.
        std::optional<unsigned int> per_ip_connection_limit;
        // Inactivity, including incomplete headers/uploads; zero disables it.
        std::optional<unsigned int> idle_timeout_seconds;
        // MHD's connection pool, not application-owned bodies or total RSS.
        std::optional<size_t> connection_memory_limit;
        // Enable MHD's stricter HTTP parsing (native strictness level 1).
        std::optional<bool> strict_http;
    };

    class WebServer{
    private:
        uint16_t port_;
        MHD_Daemon* daemon_ = nullptr;
        bool supplied_listener_ = false;
        struct options_t {
            bool bind_loopback = false;
            std::string bind_address;
            std::string bind_interface;

            std::optional<std::pair<std::string, std::string>> certificate;
            unsigned int thread_pool_size = 0;
            bool allow_upgrade = false;
            // Native suspend/resume; resume every connection before stop/restart/destruction.
            bool allow_suspend = false;

            // optional handlers
            std::optional<std::function<bool()>> handler_should_terminate;
            std::optional<std::function<bool(int)>> configure_listen_socket;
            std::vector<std::string> allowed_ips = { "*", };
            SecurityOptions security;
            RequestLimits request_limits;
            // Borrow an already bound/listening socket; MHD owns a duplicate.
            // Bind options and configure_listen_socket apply only to new sockets.
            int listen_socket = -1;

            bool is_allowed_ip(std::string_view ip) const {
                return std::any_of(allowed_ips.begin(), allowed_ips.end(),
                                   [&](auto const& it){
                                       if(it == "all" or it == "*") {
                                           return true;
                                       }
                                       return it == ip;
                                   });
            };
        };
        options_t options_;
        std::unique_ptr<detail::RequestGuards> guards_;

        // A single option array is passed through every startup path (plain,
        // TLS and worker pool). Validate before stopping an existing daemon.
        std::vector<MHD_OptionItem> security_options() const {

            const auto& security = options_.security;
            std::vector<MHD_OptionItem> result;
            auto append = [&](MHD_OPTION option, const auto& value) {
                if(!value) return;

                const bool representable = static_cast<uintmax_t>(*value) <= static_cast<uintmax_t>(
                    std::numeric_limits<intptr_t>::max());

                if(!representable) throw std::invalid_argument("MHD option value is too large");

                result.push_back({option, static_cast<intptr_t>(*value), nullptr});
            };

            const bool invalid_limit = security.connection_limit && *security.connection_limit == 0;
            const bool invalid_memory = security.connection_memory_limit &&
                                        *security.connection_memory_limit < 64;

            if(invalid_limit || invalid_memory) throw std::invalid_argument("Invalid MHD resource limit");

            append(MHD_OPTION_CONNECTION_LIMIT, security.connection_limit);
            append(MHD_OPTION_PER_IP_CONNECTION_LIMIT, security.per_ip_connection_limit);
            append(MHD_OPTION_CONNECTION_TIMEOUT, security.idle_timeout_seconds);
            append(MHD_OPTION_CONNECTION_MEMORY_LIMIT, security.connection_memory_limit);
            append(MHD_OPTION_STRICT_FOR_CLIENT, security.strict_http);
            result.push_back({MHD_OPTION_END, 0, nullptr});
            return result;
        }

        /** List of controllers this server has. */
        std::vector<std::shared_ptr<Controller>> controllers;

        static int request_handler(void * cls, struct MHD_Connection * connection,
                                   const char * url, const char * method,
                                   const char * /* version */,
                                   const char * upload_data, size_t * upload_data_size, void ** ptr) {


            auto const* server = static_cast<WebServer*>(cls);
            const size_t offered_body = *upload_data_size;

            if(server->guards_ && !server->guards_->allow_request(connection, offered_body)) return MHD_NO;

            const auto queue_empty = [connection](unsigned int status) -> int {

                auto* response = MHD_create_response_from_buffer(0, nullptr, MHD_RESPMEM_PERSISTENT);

                if(!response) return MHD_NO;

                const int result = MHD_queue_response(connection, status, response);
                MHD_destroy_response(response);
                return result;
            };

            if(!server->is_ip_allowed(connection)) return queue_empty(MHD_HTTP_FORBIDDEN);


            for(auto const& c: server->controllers){
                if(c and c->validPath(url, method)){
                    const int result = c->handleRequest(connection, url, method, upload_data, upload_data_size, ptr);

                    if(server->guards_) {
                        // MHD may offer an unconsumed suffix again. Account only
                        // consumed bytes so retries cannot count a chunk twice.
                        if(*upload_data_size > offered_body) return MHD_NO;

                        server->guards_->consumed(connection, offered_body - *upload_data_size);
                    }

                    return result;
                }
            }

            return queue_empty(MHD_HTTP_NOT_FOUND);
        }

        static void request_complete_handler(void * cls,
                                             struct MHD_Connection* connection,
                                             void **con_cls,
                                             enum MHD_RequestTerminationCode toe) {

            auto* server = static_cast<WebServer*>(cls);

            if(server->guards_) server->guards_->request_complete(connection);

            auto* cs = static_cast<struct ConnectionState*>(*con_cls);

            if(cs)
                cs->conroller.handleComplete(connection, toe, cs);
        }

        static void connection_notification(void* context, MHD_Connection* connection,
                                            void**, MHD_ConnectionNotificationCode reason) {

            auto* server = static_cast<WebServer*>(context);

            if(!server->guards_) return;

            if(reason == MHD_CONNECTION_NOTIFY_CLOSED) {
                server->guards_->closed(connection);
                return;
            }

            try {
                server->guards_->opened(connection, connection_ip(connection));
            } catch(...) {
                // Observable fail-closed handling at the C callback boundary.
                server->guards_->failed(connection);
            }
        }

    public:
        explicit WebServer(uint16_t p) : port_(p) {};
        ~WebServer() { stop_daemon(); }
        WebServer(const WebServer&) = delete;
        WebServer& operator=(const WebServer&) = delete;

        // Counters belong to the current daemon run; read before stop/restart.
        [[nodiscard]] GuardStats guard_stats() const {

            return guards_ ? guards_->stats() : GuardStats{};
        }

        options_t& options() { return options_; }
        options_t const& options() const { return options_; }


        void addController(std::shared_ptr<Controller> const& controller){
            controllers.emplace_back(controller);
        };

        bool is_daemon_alive() {

            if(!daemon_) return false;

            auto const* fd_info = MHD_get_daemon_info(daemon_, MHD_DAEMON_INFO_LISTEN_FD);
            if (not fd_info || ::fcntl(fd_info->listen_fd, F_GETFL) == -1) {
                return false;
            }
            return true;
        }

        void start_daemon() {

            const auto hardening = security_options();
            const auto limits = options_.request_limits;

            if(limits.first_header_timeout.count() < 0) throw std::invalid_argument("Negative header timeout");

            stop_daemon();
            const bool guards_enabled = limits.first_header_timeout.count() > 0 ||
                                        limits.pending_headers_per_ip > 0 || limits.max_body_bytes.has_value();

            if(guards_enabled) guards_ = std::make_unique<detail::RequestGuards>(limits);

            auto sleepy = [](auto l) {
                timespec ts{};
                ts.tv_sec = l;
                nanosleep(&ts, nullptr);
            };

            int attempts = 12;
            while(!daemon_ && attempts-- >= 0) {
                int listen_socket = -1;
                const bool supplied_listener = options().listen_socket >= 0;

                if(supplied_listener) {
                    listen_socket = ::fcntl(options().listen_socket, F_DUPFD_CLOEXEC, 0);

                    if(listen_socket < 0) {
                        sleepy(5);
                        continue;
                    }
                }

                if(!supplied_listener) {
                    sockaddr_in bind_addr{};

                    memset(&bind_addr, 0, sizeof(bind_addr));
                    bind_addr.sin_family = AF_INET;
                    bind_addr.sin_port = htons(port_);
                    if(options().bind_loopback) {
                        bind_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                    }
                    else {
                        if(! options().bind_address.empty())
                            ::inet_pton(AF_INET, options().bind_address.c_str(), &bind_addr.sin_addr);
                    }

                    listen_socket = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
                    if (listen_socket == -1) {
                        sleepy(5);
                        continue;
                    }

                    if (options().configure_listen_socket.has_value() &&
                        !options().configure_listen_socket.value()(listen_socket)) {
                        ::close(listen_socket);
                        sleepy(5);
                        continue;
                    }

                    if(! options().bind_interface.empty()) {
                        auto ret = ::setsockopt(listen_socket, SOL_SOCKET, SO_BINDTODEVICE, options().bind_interface.c_str(),
                                   static_cast<unsigned int>(options().bind_interface.size()));
                        if(ret < 0) {
                            ::close(listen_socket);
                            sleepy(5);
                            continue;
                        }
                    }

                    if (::bind(listen_socket, (sockaddr*)&bind_addr, sizeof(bind_addr)) == -1) {
                        ::close(listen_socket);
                        sleepy(5);
                        continue;
                    }

                    if (::listen(listen_socket, SOMAXCONN) == -1) {
                        ::close(listen_socket);
                        sleepy(5);
                        continue;
                    }
                }

                // Signal shutdown through ITC, never shutdown() the shared listener.
                const auto daemon_flags = static_cast<unsigned int>(
                    MHD_USE_EPOLL_INTERNALLY | (supplied_listener ? MHD_USE_ITC : 0) |
                    (options().allow_upgrade ? MHD_ALLOW_UPGRADE : 0) |
                    (options().allow_suspend ? MHD_ALLOW_SUSPEND_RESUME : 0));

                if(options().certificate.has_value()) {

                    auto key_src = options().certificate->first;
                    auto cert_src = options().certificate->second;

                    daemon_ = MHD_start_daemon(daemon_flags | MHD_USE_SSL,
                                               port_, nullptr, nullptr,
                                               reinterpret_cast<MHD_AccessHandlerCallback>(&request_handler),
                                               this,
                                               MHD_OPTION_ARRAY, hardening.data(),
                                               MHD_OPTION_LISTEN_SOCKET, listen_socket,
                                               MHD_OPTION_NOTIFY_CONNECTION, &connection_notification, this,
                                               MHD_OPTION_NOTIFY_COMPLETED,
                                               reinterpret_cast<MHD_RequestCompletedCallback>(request_complete_handler),
                                               this,
                                               MHD_OPTION_HTTPS_MEM_KEY, key_src.c_str(),
                                               MHD_OPTION_HTTPS_MEM_CERT, cert_src.c_str(),
                                               MHD_OPTION_END);

                } else if(options().thread_pool_size > 0) {
                    daemon_ = MHD_start_daemon(daemon_flags,
                                               port_, nullptr, nullptr,
                                               reinterpret_cast<MHD_AccessHandlerCallback>(&request_handler),
                                               this,
                                               MHD_OPTION_ARRAY, hardening.data(),
                                               MHD_OPTION_LISTEN_SOCKET, listen_socket,
                                               MHD_OPTION_NOTIFY_CONNECTION, &connection_notification, this,
                                               MHD_OPTION_NOTIFY_COMPLETED,
                                               reinterpret_cast<MHD_RequestCompletedCallback>(request_complete_handler),
                                               this,
                                               MHD_OPTION_THREAD_POOL_SIZE, options().thread_pool_size,
                                               MHD_OPTION_END);
                } else {
                    daemon_ = MHD_start_daemon(daemon_flags,
                                               port_, nullptr, nullptr,
                                               reinterpret_cast<MHD_AccessHandlerCallback>(&request_handler),
                                               this,
                                               MHD_OPTION_ARRAY, hardening.data(),
                                               MHD_OPTION_LISTEN_SOCKET, listen_socket,
                                               MHD_OPTION_NOTIFY_CONNECTION, &connection_notification, this,
                                               MHD_OPTION_NOTIFY_COMPLETED,
                                               reinterpret_cast<MHD_RequestCompletedCallback>(request_complete_handler),
                                               this,
                                               MHD_OPTION_END);
                }

                if(daemon_) supplied_listener_ = supplied_listener;

                if(! daemon_) {
                    ::close(listen_socket);
                    timespec wait{};
                    timespec remain{};
                    wait.tv_sec = 5;
                    nanosleep(&wait, &remain);
                }

            }
        }

        void stop_daemon() {

            if(guards_) guards_->stop();

            if(daemon_) {
                // Detach before stopping workers: shutdown on any duplicate would
                // disable the caller's socket too. Close our copy after threads exit.
                const auto detached = supplied_listener_ ? MHD_quiesce_daemon(daemon_) : MHD_INVALID_SOCKET;
                MHD_stop_daemon(daemon_);

                if(detached != MHD_INVALID_SOCKET) ::close(detached);

                daemon_ = nullptr;
                supplied_listener_ = false;
            }

            guards_.reset();
        }

        int start(){

            start_daemon();

            timespec sleeptime {};
            sleeptime.tv_sec = 1;


            while(true){
                nanosleep(&sleeptime, nullptr);

                if(not is_daemon_alive()) {
                    start_daemon();
                }

                if(options().handler_should_terminate.has_value()) {
                    auto const& sh_callback = options().handler_should_terminate.value();
                    if(sh_callback())
                        break;
                }
            }

            stop_daemon();
            return true;
        }

        static std::string connection_ip(MHD_Connection *connection) {
            // Get the IP address of the client

            std::string ip;

            auto const* ci = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_CLIENT_ADDRESS);
            if (nullptr == ci || nullptr == ci->client_addr) {
                return ip;
            }
            std::array<char, INET6_ADDRSTRLEN>client_ip {0};

            if (ci->client_addr->sa_family == AF_INET) { // IPv4
                auto *addr = (struct sockaddr_in const*) ci->client_addr;
                inet_ntop(AF_INET, &addr->sin_addr, client_ip.data(), client_ip.size());
            }
            else if (ci->client_addr->sa_family == AF_INET6) { // IPv6
                auto *addr = (struct sockaddr_in6 const*) ci->client_addr;
                inet_ntop(AF_INET6, &addr->sin6_addr, client_ip.data(), client_ip.size());
            }
            else {
                return ip;
            }

            ip.assign(client_ip.begin(), std::find(client_ip.begin(), client_ip.end(), '\0'));
            return ip;
        }

        bool is_ip_allowed(MHD_Connection *connection) const {

            auto ip = connection_ip(connection);
            return options().is_allowed_ip(ip);
        }
    };
}
#include <lmh/endpoint.hpp>
#include <lmh/deferred_endpoint.hpp>

#endif //LMHTTPD_HPP
