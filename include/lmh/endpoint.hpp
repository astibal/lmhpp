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

#pragma once
#include <lmhttpd.hpp>
#include <atomic>
#include <exception>

namespace lmh {

    struct EndpointStats {
        uint64_t errors = 0;
        uint64_t error_handler_failures = 0;
        uint64_t body_rejections = 0;
    };

    // Exact-path endpoint, optionally restricted to one case-sensitive HTTP method.
    // Configure before registration; callbacks may run concurrently in a worker pool.
    class Endpoint : public DynamicController {
    public:
        using Handler = std::function<Response(Request&)>;
        using BodyHandler = std::function<Response(Request&, std::string_view)>;

        // Metadata-only endpoints accept empty bodies and never buffer uploads.
        Endpoint(std::string path, Handler handler, std::string method = {});
        // Explicit bounded buffering; the handler sees the complete decoded body.
        Endpoint(std::string path, size_t max_body_bytes, BodyHandler handler, std::string method = {});

        [[nodiscard]] EndpointStats endpoint_stats() const noexcept;
        bool validPath(const char* path, const char* method) final;
        // Catch failures from state creation/buffering too, before returning to C.
        int handleRequest(MHD_Connection*, const char*, const char*, const char*, size_t*, void**) noexcept final;
        // Assemble bounded uploads, then dispatch once or invoke the error hook.
        ResponseParams createResponse(MHD_Connection*, const char*, const char*, const char*,
                                      size_t*, void**, std::stringstream&) final;

    protected:
        // Subclass entry point: override on_request; zero permits only empty bodies.
        explicit Endpoint(std::string path, size_t max_body_bytes = 0, std::string method = {});
        virtual Response on_request(Request& request, std::string_view body);
        // Called for handler exceptions; default is an empty 500 without exception details.
        virtual Response on_error(const Request& request, std::exception_ptr error);

    private:
        const std::string path_;
        const std::string method_;
        const size_t max_body_bytes_;
        BodyHandler handler_;
        std::atomic<uint64_t> errors_{0};
        std::atomic<uint64_t> error_handler_failures_{0};
        std::atomic<uint64_t> body_rejections_{0};
    };
}

#include <lmh/access.hpp>
