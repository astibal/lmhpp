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
#include <lmh/endpoint.hpp>

namespace lmh {

    // Empty optional permits access; a response denies it without calling the handler.
    // Configure before serving. Callbacks must support concurrent worker-pool calls.
    using AccessCheck = std::function<std::optional<Response>(const Request&)>;
    using BearerVerifier = std::function<bool(const Request&, std::string_view)>;

    // Decorate a handler with an access check. Exceptions reach Endpoint::on_error.
    // Runs after bounded body buffering, not at header arrival. Views are callback-local.
    [[nodiscard]] Endpoint::Handler with_access(AccessCheck check, Endpoint::Handler handler);
    [[nodiscard]] Endpoint::BodyHandler with_access(AccessCheck check, Endpoint::BodyHandler handler);

    // Require one valid Bearer credential and application verification; otherwise 401.
    // No token storage, JWT validation or session lifecycle is implied.
    [[nodiscard]] AccessCheck require_bearer(BearerVerifier verify);
}
