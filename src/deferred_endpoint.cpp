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

#include <lmh/deferred_endpoint.hpp>

namespace lmh {
bool DeferredState::complete(Response response) {
    std::scoped_lock lock(mutex_);
    if(!connection_ || response_) return false;
    // Publish before waking MHD; the same lock arbitrates competing completions.
    response_.emplace(std::move(response));
    MHD_resume_connection(connection_);
    connection_ = nullptr;
    return true;
}

bool DeferredState::ready() const {
    std::scoped_lock lock(mutex_);
    return response_.has_value();
}

// MHD owns this wrapper; application jobs may retain the shared state longer.
struct DeferredEndpoint::Context : ConnectionState {
    using ConnectionState::ConnectionState;
    std::shared_ptr<DeferredState> deferred;
};

DeferredEndpoint::DeferredEndpoint(std::string path, std::string method)
    : path_(std::move(path)), method_(std::move(method)) {
    const bool valid_path = !path_.empty() && path_.front() == '/' &&
                            path_.find('\0') == std::string::npos;
    const bool valid_method = std::all_of(method_.begin(), method_.end(), detail::token_char);
    if(!valid_path || !valid_method) throw std::invalid_argument("Invalid deferred endpoint route");
}

DeferredEndpoint::DeferredEndpoint(std::string path, Handler handler, std::string method)
    : DeferredEndpoint(std::move(path), std::move(method)) {
    if(!handler) throw std::invalid_argument("Empty deferred handler");
    handler_ = std::move(handler);
}

DeferredEndpointStats DeferredEndpoint::endpoint_stats() const noexcept {
    return {handler_errors_.load(), callback_errors_.load()};
}

bool DeferredEndpoint::validPath(const char* path, const char* method) {
    const bool path_matches = path && path_ == path;
    const bool method_matches = method_.empty() || (method && method_ == method);
    return path_matches && method_matches;
}

std::shared_ptr<DeferredState> DeferredEndpoint::make_state() {
    return std::make_shared<DeferredState>();
}

void DeferredEndpoint::on_request(Request& request, std::shared_ptr<DeferredState> state) {
    if(!handler_) throw std::logic_error("Override on_request or supply a handler");
    handler_(request, std::move(state));
}

int DeferredEndpoint::handleRequest(MHD_Connection* connection, const char* url,
        const char* method, const char*, size_t* size, void** ptr) noexcept {
    try {
        if(!*ptr) {
            *ptr = new Context(*this);
            return MHD_YES;
        }
        auto& context = *static_cast<Context*>(*ptr);
        if(*size) return MHD_NO;
        if(context.response_sent) return MHD_YES;

        if(!context.deferred) {
            // Fail closed rather than invoking MHD_suspend_connection without its flag.
            const auto* info = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_DAEMON);
            const auto* daemon = info ? MHD_get_daemon_info(info->daemon, MHD_DAEMON_INFO_FLAGS) : nullptr;
            const bool enabled = daemon &&
                (daemon->flags & MHD_ALLOW_SUSPEND_RESUME) == MHD_ALLOW_SUSPEND_RESUME;
            if(!enabled) return MHD_NO;

            auto state = make_state();
            if(!state) return MHD_NO;
            {
                std::scoped_lock lock(state->mutex_);
                if(state->attached_) return MHD_NO;
                state->attached_ = true;
                context.deferred = state;
                // Suspend before handing state to code that may complete immediately.
                MHD_suspend_connection(connection);
                state->connection_ = connection;
            }
            Request request(connection, url, method);
            try {
                on_request(request, state);
            } catch(...) {
                ++handler_errors_;
                // A previously completed response wins; still record the exception.
                state->complete(Response::empty(500));
            }
            return MHD_YES;
        }

        // Resume starts a fresh MHD callback; only this callback queues the reply.
        auto& state = *context.deferred;
        std::scoped_lock lock(state.mutex_);
        if(!state.response_) return MHD_YES;
        const auto& reply = *state.response_;
        auto* response = MHD_create_response_from_buffer(reply.body().size(),
            const_cast<char*>(reply.body().data()), MHD_RESPMEM_MUST_COPY);
        if(!response) return MHD_NO;
        bool headers_ok = true;
        for(const auto& header : reply.params().headers) {
            if(MHD_add_response_header(response, header.first.c_str(), header.second.c_str()) == MHD_NO)
                headers_ok = false;
        }
        const int result = headers_ok ? MHD_queue_response(connection, reply.status(), response) : MHD_NO;
        MHD_destroy_response(response);
        context.response_sent = result == MHD_YES;
        return result;
    } catch(...) {
        ++callback_errors_;
        return MHD_NO;
    }
}

int DeferredEndpoint::handleComplete(MHD_Connection*, MHD_RequestTerminationCode, ConnectionState* base) {
    auto* context = static_cast<Context*>(base);
    if(context && context->deferred) {
        std::scoped_lock lock(context->deferred->mutex_);
        context->deferred->connection_ = nullptr;
    }
    delete context;
    return MHD_YES;
}
}
