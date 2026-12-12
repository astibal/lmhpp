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

#include <lmh/access.hpp>

namespace lmh {

    // Reject invalid configuration immediately; never silently bypass a missing check.
    Endpoint::Handler with_access(AccessCheck check, Endpoint::Handler handler) {

        if(!check || !handler) throw std::invalid_argument("Empty access check or handler");

        return [check = std::move(check), handler = std::move(handler)](Request& request) {
            auto denied = check(request);

            if(denied) return std::move(*denied);

            return handler(request);
        };
    }

    // Keep the body view intact and call the protected handler only after permission.
    Endpoint::BodyHandler with_access(AccessCheck check, Endpoint::BodyHandler handler) {

        if(!check || !handler) throw std::invalid_argument("Empty access check or body handler");

        return [check = std::move(check), handler = std::move(handler)](Request& request, std::string_view body) {
            auto denied = check(request);

            if(denied) return std::move(*denied);

            return handler(request, body);
        };
    }

    // Parse through Request so duplicate or malformed credentials never reach verification.
    AccessCheck require_bearer(BearerVerifier verify) {

        if(!verify) throw std::invalid_argument("Empty bearer verifier");

        return [verify = std::move(verify)](const Request& request) -> std::optional<Response> {
            const auto token = request.bearer_token();
            const bool authorized = token && verify(request, *token);

            if(authorized) return std::nullopt;

            return Response::empty(401).set_header("WWW-Authenticate", "Bearer");
        };
    }
}
