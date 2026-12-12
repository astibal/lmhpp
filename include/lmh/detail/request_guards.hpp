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

#ifndef LMH_DETAIL_REQUEST_GUARDS_HPP
#define LMH_DETAIL_REQUEST_GUARDS_HPP

#include <lmh/request_limits.hpp>
#include <microhttpd.h>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace lmh {

    namespace detail {

        // All state is protected by one mutex. The watchdog never dereferences
        // an MHD connection: its owned duplicate prevents descriptor-reuse races.
        class RequestGuards {
            using Clock = std::chrono::steady_clock;
            struct State;

            const RequestLimits limits_;
            mutable std::mutex mutex_;
            std::condition_variable wake_;
            bool stopping_ = false;
            std::unordered_map<MHD_Connection*, std::unique_ptr<State>> connections_;
            std::unordered_map<std::string, size_t> pending_per_ip_;
            GuardStats stats_;
            std::thread watchdog_;

            void release_pending(State& state);

            bool expired(const State& state, Clock::time_point now) const;

            void expire(State& state);

            void watch();

        public:
            explicit RequestGuards(RequestLimits limits);

            ~RequestGuards();

            void stop();

            // Called while MHD owns a live connection in its STARTED callback.
            // Allocation failures are caught by WebServer's C callback boundary.
            void opened(MHD_Connection* connection, std::string ip);

            void closed(MHD_Connection* connection);

            // Fail closed, without allowing allocation exceptions through MHD.
            void failed(MHD_Connection* connection);

            bool allow_request(MHD_Connection* connection, size_t offered_body);

            void consumed(MHD_Connection* connection, size_t bytes);

            void request_complete(MHD_Connection* connection);

            GuardStats stats() const;
        };
    }
}

#endif // LMH_DETAIL_REQUEST_GUARDS_HPP
