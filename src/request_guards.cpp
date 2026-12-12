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

#include <lmh/detail/request_guards.hpp>

#include <fcntl.h>
#include <unistd.h>
#include <stdexcept>
#include <utility>

namespace lmh::detail {

    struct RequestGuards::State {
        std::string ip;
        Clock::time_point accepted = Clock::now();
        int watch_fd = -1;
        bool pending = false;
        bool rejected = false;
        size_t consumed_body = 0;

        ~State() { close_watch(); }

        void close_watch() noexcept {

            if(watch_fd >= 0) ::close(watch_fd);

            watch_fd = -1;
        }
    };

    void RequestGuards::release_pending(State& state) {

        if(!state.pending) return;

        auto count = pending_per_ip_.find(state.ip);

        if(--count->second == 0) pending_per_ip_.erase(count);

        state.pending = false;
        state.close_watch();
    }

    bool RequestGuards::expired(const State& state, Clock::time_point now) const {

        const bool deadline_enabled = limits_.first_header_timeout.count() > 0;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - state.accepted);
        return state.pending && deadline_enabled && elapsed >= limits_.first_header_timeout;
    }

    void RequestGuards::expire(State& state) {

        // shutdown affects the shared socket, while close only releases
        // our duplicate. MHD retains ownership and performs its cleanup.
        ::shutdown(state.watch_fd, SHUT_RDWR);
        state.rejected = true;
        ++stats_.header_timeouts;
        release_pending(state);
    }

    void RequestGuards::watch() {

        std::unique_lock<std::mutex> lock(mutex_);

        while(!wake_.wait_for(lock, std::chrono::milliseconds(100), [&] { return stopping_; })) {
            const auto now = Clock::now();

            for(auto& entry : connections_) {
                if(expired(*entry.second, now)) expire(*entry.second);
            }
        }
    }

    RequestGuards::RequestGuards(RequestLimits limits) : limits_(std::move(limits)) {

        if(limits_.first_header_timeout.count() > 0) watchdog_ = std::thread([this] { watch(); });
    }

    RequestGuards::~RequestGuards() { stop(); }

    void RequestGuards::stop() {

        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }

        wake_.notify_one();

        if(watchdog_.joinable()) watchdog_.join();
    }

    void RequestGuards::opened(MHD_Connection* connection, std::string ip) {

        auto state = std::make_unique<State>();
        state->ip = std::move(ip);
        std::lock_guard<std::mutex> lock(mutex_);
        auto& stored = *connections_.emplace(connection, std::move(state)).first->second;
        auto& count = pending_per_ip_[stored.ip];
        const bool capped = limits_.pending_headers_per_ip > 0 && count >= limits_.pending_headers_per_ip;

        if(capped) {
            stored.rejected = true;
            ++stats_.pending_header_rejections;
            const auto* info = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_CONNECTION_FD);
            ::shutdown(info->connect_fd, SHUT_RDWR);
            return;
        }

        ++count;
        stored.pending = true;

        if(limits_.first_header_timeout.count() > 0) {
            const auto* info = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_CONNECTION_FD);
            stored.watch_fd = ::fcntl(info->connect_fd, F_DUPFD_CLOEXEC, 0);

            if(stored.watch_fd < 0) throw std::runtime_error("Cannot duplicate guarded socket");
        }
    }

    void RequestGuards::closed(MHD_Connection* connection) {

        std::lock_guard<std::mutex> lock(mutex_);
        auto found = connections_.find(connection);

        if(found == connections_.end()) return;

        release_pending(*found->second);
        connections_.erase(found);
    }

    void RequestGuards::failed(MHD_Connection* connection) {

        closed(connection);
        std::lock_guard<std::mutex> lock(mutex_);
        ++stats_.internal_errors;
        const auto* info = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_CONNECTION_FD);

        if(info) ::shutdown(info->connect_fd, SHUT_RDWR);
    }

    bool RequestGuards::allow_request(MHD_Connection* connection, size_t offered_body) {

        std::lock_guard<std::mutex> lock(mutex_);
        auto found = connections_.find(connection);

        if(found == connections_.end()) return false;

        auto& state = *found->second;

        if(expired(state, Clock::now())) expire(state);

        if(state.rejected) return false;

        // The first access callback proves that the initial headers are
        // complete. Never re-arm this deadline for keep-alive requests.
        release_pending(state);
        const bool oversized = limits_.max_body_bytes &&
            offered_body > *limits_.max_body_bytes - state.consumed_body;

        if(oversized) {
            state.rejected = true;
            ++stats_.body_rejections;
            return false;
        }

        return true;
    }

    void RequestGuards::consumed(MHD_Connection* connection, size_t bytes) {

        if(!limits_.max_body_bytes) return;

        std::lock_guard<std::mutex> lock(mutex_);
        connections_.at(connection)->consumed_body += bytes;
    }

    void RequestGuards::request_complete(MHD_Connection* connection) {

        std::lock_guard<std::mutex> lock(mutex_);
        auto found = connections_.find(connection);

        if(found != connections_.end()) found->second->consumed_body = 0;
    }

    GuardStats RequestGuards::stats() const {

        std::lock_guard<std::mutex> lock(mutex_);
        return stats_;
    }
}
