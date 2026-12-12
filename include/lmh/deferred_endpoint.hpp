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
#include <mutex>
#include <atomic>

namespace lmh {

struct DeferredEndpointStats {
    uint64_t handler_errors = 0;  // Exceptions from on_request, even after completion.
    uint64_t callback_errors = 0; // State creation and other HTTP callback exceptions.
};

// Own application data in a derived state. Never retain Request or its views.
class DeferredState {
public:
    virtual ~DeferredState() = default;
    // First completion wins; safe from a worker or directly inside the handler.
    bool complete(Response response);
    [[nodiscard]] bool ready() const;

private:
    friend class DeferredEndpoint;
    mutable std::mutex mutex_;
    MHD_Connection* connection_ = nullptr;
    std::optional<Response> response_;
    bool attached_ = false;
};

// Enable allow_suspend; finish/join all application jobs before stopping MHD.
// This endpoint accepts no upload body and does not create worker threads.
class DeferredEndpoint : public Controller {
public:
    using Handler = std::function<void(Request&, std::shared_ptr<DeferredState>)>;
    DeferredEndpoint(std::string path, Handler handler, std::string method = {});
    [[nodiscard]] DeferredEndpointStats endpoint_stats() const noexcept;
    bool validPath(const char* path, const char* method) final;
    int handleRequest(MHD_Connection*, const char*, const char*, const char*,
                      size_t*, void**) noexcept final;
    int handleComplete(MHD_Connection*, MHD_RequestTerminationCode, ConnectionState*) final;

protected:
    explicit DeferredEndpoint(std::string path, std::string method = {});
    // Return a fresh state for each request; derived state destruction is virtual.
    virtual std::shared_ptr<DeferredState> make_state();
    virtual void on_request(Request&, std::shared_ptr<DeferredState>);

private:
    struct Context;
    const std::string path_;
    const std::string method_;
    Handler handler_;
    std::atomic<uint64_t> handler_errors_{0};
    std::atomic<uint64_t> callback_errors_{0};
};
}
