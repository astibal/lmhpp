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

#include <lmh/endpoint.hpp>

namespace lmh {

    Endpoint::Endpoint(std::string path, size_t max_body_bytes, std::string method)
        : path_(std::move(path)), method_(std::move(method)), max_body_bytes_(max_body_bytes) {

        if(path_.empty() || path_.front() != '/' || path_.find('\0') != std::string::npos)
            throw std::invalid_argument("Endpoint requires an absolute path");

        const bool valid_method = std::all_of(method_.begin(), method_.end(), detail::token_char);

        if(!valid_method) throw std::invalid_argument("Invalid endpoint method");
    }

    Endpoint::Endpoint(std::string path, Handler handler, std::string method)
        : Endpoint(std::move(path), 0, std::move(method)) {

        if(!handler) throw std::invalid_argument("Empty endpoint handler");

        handler_ = [handler = std::move(handler)](Request& request, std::string_view) {
            return handler(request);
        };
    }

    Endpoint::Endpoint(std::string path, size_t max_body_bytes, BodyHandler handler, std::string method)
        : Endpoint(std::move(path), max_body_bytes, std::move(method)) {

        if(!handler) throw std::invalid_argument("Empty endpoint body handler");

        handler_ = std::move(handler);
    }

    EndpointStats Endpoint::endpoint_stats() const noexcept {

        return {errors_.load(), error_handler_failures_.load(), body_rejections_.load()};
    }

    bool Endpoint::validPath(const char* path, const char* method) {

        const bool path_matches = path && path_ == path;
        const bool method_matches = method_.empty() || (method && method_ == method);
        return path_matches && method_matches;
    }

    // Let DynamicController own request state and response queuing as before.
    int Endpoint::handleRequest(MHD_Connection* connection, const char* url, const char* method,
                                const char* data, size_t* size, void** ptr) noexcept {

        try {
            return DynamicController::handleRequest(connection, url, method, data, size, ptr);
        } catch(...) {
            ++errors_;
            return MHD_NO;
        }
    }

    // MHD cannot queue a reply while consuming an upload chunk: reject by closing.
    ResponseParams Endpoint::createResponse(MHD_Connection* connection, const char* url, const char* method,
                                            const char* data, size_t* size, void** ptr,
                                            std::stringstream& stream) {

        auto& state = *static_cast<ConnectionState*>(*ptr);

        if(*size) {
            const bool too_large = state.request_data.size() > max_body_bytes_ ||
                                   *size > max_body_bytes_ - state.request_data.size();

            if(too_large) {
                ++body_rejections_;
                ResponseParams rejected;
                rejected.response_code = MHD_NO;
                return rejected;
            }

            state.request_data.append(data, *size);
            *size = 0;
            return {};
        }

        Request request(connection, url, method);

        try {
            return on_request(request, state.request_data).write_to(stream);
        } catch(...) {
            ++errors_;
            const auto error = std::current_exception();

            try {
                stream.str({});
                stream.clear();
                return on_error(request, error).write_to(stream);
            } catch(...) {
                ++error_handler_failures_;
                ResponseParams rejected;
                rejected.response_code = MHD_NO;
                return rejected;
            }
        }
    }

    Response Endpoint::on_request(Request& request, std::string_view body) {

        if(!handler_) throw std::logic_error("Override Endpoint::on_request or supply a handler");

        return handler_(request, body);
    }

    Response Endpoint::on_error(const Request&, std::exception_ptr) {

        return Response::empty(500);
    }
}
