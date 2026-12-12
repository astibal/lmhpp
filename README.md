# lmhpp
Small **libmicrohttpd** C++ wrapper.

Based on gist: https://gist.github.com/artur-kink/96fffe58ddb7e4b081f6

Reason to make it separate repository is to:
* better control source while adding to multiple projects
* easy interface to libmicrohttpd

Just don't forget it's intentionally very simple. You can extend it
as you wish, also PRs are welcome.

# Install
The public entry point remains `#include <lmhttpd.hpp>`. Request guards and endpoints are
compiled separately; the project is no longer header-only.

With CMake, add this repository and link the exported build-tree target:

```cmake
add_subdirectory(path/to/lmhpp)
target_link_libraries(your_app PRIVATE lmhpp::lmhpp)
```

The target supplies the include directory, C++17 requirement, libmicrohttpd and
thread-library dependencies. The static library is built with PIC and can also
be linked into shared libraries. `LMHPP_BUILD_TESTING` controls the bundled tests:
it defaults to OFF under `add_subdirectory()`, independently of the parent's
`BUILD_TESTING`. In a standalone build its initial default follows `BUILD_TESTING`.
Set `LMHPP_BUILD_TESTING=OFF` explicitly to disable this suite in an existing build.
Enabling it requires Python >= 3.9; the library itself does not require Python. For a manual build, keep the full `include/` tree and compile
`src/request_guards.cpp`, `src/endpoint.cpp`, `src/access.cpp` and
`src/deferred_endpoint.cpp` alongside your application, linking libmicrohttpd and
the platform thread library (typically `-lmicrohttpd -pthread`).

`Request` and `Response` stay inline in `lmhttpd.hpp`. Guard configuration and
statistics are declared in `lmh/request_limits.hpp`; the internal guard class is
declared in `lmh/detail/request_guards.hpp` and implemented in
`src/request_guards.cpp`.

# Request and response conveniences

`Request` borrows the connection, path and method. Returned `string_view` values
must not outlive the request (or their caller-owned path/method strings). Copy a
value to `std::string` if it must be retained. No request body is buffered.

```cpp
lmh::Request request(connection, url, method);
auto session = request.cookie("session");
auto token = request.bearer_token();
auto query = request.query("q");
auto origin = request.header("Origin");
```

Missing values are `std::nullopt`; present empty values remain engaged. Query
flags (`?flag`) and explicitly empty values (`?flag=`) both yield an empty view;
`has_query()` distinguishes them from an absent key. Query and cookie names are
case-sensitive, header names are ASCII case-insensitive. Repeated fields return
the first occurrence. `bearer_token()` rejects repeated Authorization fields and
malformed credentials; it does not verify tokens or grant access.

`Response` owns its body and headers. Use it inside an existing `createResponse()`
override without changing the callback signature:

```cpp
auto result = lmh::Response::json(serialized_json, 200);
result.set_header("Cache-Control", "no-store");
return result.write_to(response); // Existing std::stringstream& argument.
```

Factories include `text(body, status = 200)`, `json(body, status = 200)`,
`empty(status = 204)` and `redirect(location, status = 303)`. JSON is already
serialized text; no JSON library is required. `write_to()` appends the body, so
use a fresh response stream. It does not queue a response or consume uploads.
Existing callbacks remain responsible for their upload handling.

`set_header()` replaces all matching fields; `add_header()` preserves repeated
fields such as `Set-Cookie`. Invalid header names/values, invalid final status
codes and bodies for 204/205/304 throw `std::invalid_argument`. Build responses
before entering a C callback, or handle application exceptions inside it.

# Tests and examples

See [the test-suite guide](tests/README.md) for positive/negative cases, named
sections, fault injection, sanitizer runs and complete wrapper line coverage.
Run `bash tests/run.sh` for the full suite.

[22 small recipes](examples/recipes/README.md) demonstrate the public features,
from a text response to guards, TLS, borrowed listeners and streaming controllers.
Every recipe is compiled and exercised by the suite.

# Native security limits

Configure the optional limits before `start()` or `start_daemon()`:

```cpp
lmh::WebServer server(8080);
auto& security = server.options().security;
security.connection_limit = 256;
security.per_ip_connection_limit = 8;
security.idle_timeout_seconds = 10;
security.connection_memory_limit = 32 * 1024;
security.strict_http = true;
```

These are example values, not a universal security profile. Unset fields preserve
libmicrohttpd defaults. All configured fields are passed to MHD on the plain HTTP,
TLS and thread-pool startup paths. Changes take effect on daemon restart.

| Field | Native MHD option | Meaning |
|---|---|---|
| `connection_limit` | `MHD_OPTION_CONNECTION_LIMIT` | Concurrent accepted TCP connections per daemon; positive value |
| `per_ip_connection_limit` | `MHD_OPTION_PER_IP_CONNECTION_LIMIT` | Same concurrent connection cap for every peer IP; 0 disables it |
| `idle_timeout_seconds` | `MHD_OPTION_CONNECTION_TIMEOUT` | Seconds without activity; 0 disables it |
| `connection_memory_limit` | `MHD_OPTION_CONNECTION_MEMORY_LIMIT` | Bytes in MHD's per-connection pool; at least 64 |
| `strict_http` | `MHD_OPTION_STRICT_FOR_CLIENT` | `true`: strictness level 1; `false`: native level 0 |

Invalid or unrepresentable configured limits throw `std::invalid_argument` before
an existing daemon is stopped. The memory limit covers MHD buffers and metadata,
including headers. It is not an exact header-size limit, a body-size limit, an
application allocation limit or a total process memory limit. A usable pool size
must leave room for metadata and responses; the accepted lower bound is not a
recommended operating size. MHD and OS limits may reduce effective capacity.

The idle timeout applies while receiving incomplete headers or uploads, and on
idle keep-alive connections. It is **not a fixed header or request deadline**:
continued traffic can keep a connection alive. Absolute first-header deadlines and upload-size limits are provided separately
by `RequestLimits` below. Native MHD 1.x does not expose separate absolute
header/request deadlines through these options.

Inside a request callback, `request.set_idle_timeout(seconds)` wraps
`MHD_set_connection_option()` and returns success as `bool`. It changes the TCP
connection's idle timeout, including later keep-alive requests; it does not reset
an absolute request deadline or protect headers already received. Passing zero
turns the idle timeout off. Call it for each request if your policy depends on
that request. It cannot interrupt a blocking application handler.

Per-IP counting uses the actual peer IP, not `Forwarded` or `X-Forwarded-For`.
Clients behind the same NAT/proxy share the cap. The native cap is not a request
rate limit. Distinct per-IP caps/profiles require additional admission bookkeeping
and are deliberately left for a separate extension. `SecurityOptions` can be
copied to reuse a configuration across servers.

Security integration tests: `tests/run.sh --suite http --section security`.
They require OpenSSL's CLI for an ephemeral TLS certificate and test plain/TLS/
worker-pool startup, real connection caps, incomplete headers/uploads, continued
traffic, memory limits, per-connection overrides and invalid configuration.

# Wrapper request guards (patch 03)

These opt-in protections add small connection/request bookkeeping on top of MHD:

```cpp
using namespace std::chrono_literals;
auto& limits = server.options().request_limits;
limits.first_header_timeout = 10s;
limits.pending_headers_per_ip = 4;
limits.max_body_bytes = 1024 * 1024;
```

* `first_header_timeout`: absolute elapsed time from the connection-start
  notification to its first access callback (complete decoded headers). Traffic
  does not extend it. For TLS, this budget also includes the handshake. Zero
  disables it; negative values are rejected before stopping an existing daemon.
* `pending_headers_per_ip`: simultaneous connections whose **first** headers are
  still incomplete, counted by real peer IP. Completing headers, disconnecting
  or timing out releases the slot. Zero disables the cap. This complements the
  native concurrent-connection cap; it is not a request-rate limit.
* `max_body_bytes`: per-request HTTP body bytes offered to the controller,
  after HTTP transfer framing is removed, including chunked uploads. Each chunk
  is checked before invoking the controller. Partially consumed data is not
  counted twice. The budget resets on request completion, including keep-alive
  and pipelined requests. Unset means unlimited; zero allows only empty bodies.
  This is not a decompression limit or a total on-wire byte limit.

The first-header protections deliberately do not re-arm for later requests on a
keep-alive connection. The native idle timeout continues to apply. These guards
also do not impose an absolute upload/handler/response deadline. Existing
controllers still control body consumption and response timing.

An exceeded limit closes the connection; an HTTP 413 response is not guaranteed
because MHD does not allow queuing a response from an upload-chunk callback.
No wrapper-owned request body buffering is introduced.

A deadline-enabled server has one watchdog thread checking every 100 ms; actual
closure can be later due to scheduling. Each pending first-header connection
holds one extra CLOEXEC socket descriptor. The watchdog uses `shutdown()` on
that owned duplicate, never `close()` on MHD's descriptor or a cross-thread MHD
connection dereference. The duplicate is released when the first headers finish
or the connection is rejected/closed. Failure to establish the tracking state or
duplicate fails closed and increments `internal_errors`.

The bookkeeping uses one mutex and connection/IP maps. No watchdog runs when the
header timeout is disabled; with all guards disabled, no tracking runtime is
allocated. Configure options before startup; active guard settings are a snapshot.
Native connection limits should still bound total accepted connections.

`server.guard_stats()` returns `header_timeouts`, `pending_header_rejections`,
`body_rejections`, and `internal_errors`. Counters apply to the current daemon run
and reset on stop/restart. Read them before stopping the server. Lifecycle calls
and mutation of server options must be serialized by the caller; do not stop the
server from one of its own callbacks. The watchdog is stopped before MHD shutdown.

`WebServer` now stops its daemon in its destructor and is explicitly non-copyable;
its running callbacks retain its address, so it is also non-movable. Existing
controller callback signatures and `ConnectionState` remain unchanged. Link
consumers with the platform thread library (`Threads::Threads` in CMake, typically
`-pthread` with GCC). The supplied CMake example does this automatically.

Run `tests/run.sh --suite http --section guards` for real-socket tests.
The separate `--section exhaustion` deliberately exhausts process descriptors
and must run without ASan, whose runtime needs spare descriptors of its own.
A complete unsanitized run includes both sections. For an
AddressSanitizer/UndefinedBehaviorSanitizer build use `--sanitizer address
--build-dir build-asan`. The suite covers steady trickling, silence, TLS handshake,
per-IP accounting, body boundaries, chunked/partial uploads, keep-alive/pipelining,
concurrent connection churn, restarts and descriptor exhaustion. Coverage checks
require >93% executable-line coverage of the new guard implementation.

### Supplied listen socket

Set `server.options().listen_socket` to an already bound and listening descriptor
(default `-1` creates a listener). The server duplicates it with close-on-exec;
the caller retains ownership of the original across stop/restart. Bind settings
and `configure_listen_socket` are used only for internally created listeners.
Security options and request guards also apply to supplied listeners, including
TLS and thread-pool startup paths.

# Endpoint

`Endpoint` is an additive convenience on top of `DynamicController`. Include
`<lmhttpd.hpp>` or `<lmh/endpoint.hpp>` and link `lmhpp::lmhpp` as before.
Existing controllers and callback signatures are unchanged.

```cpp
server.addController(std::make_shared<lmh::Endpoint>("/health",
    [](lmh::Request& request) {
        return lmh::Response::json(R"({"ok":true})");
    }, "GET"));

server.addController(std::make_shared<lmh::Endpoint>("/echo", 1024,
    [](lmh::Request& request, std::string_view body) {
        return lmh::Response::text(std::string(body));
    }, "POST"));
```

Paths match exactly; an empty method filter permits every method. A nonmatching
method lets the server try the next controller, eventually returning 404, not an
automatic 405. Use an unrestricted endpoint and return 405 yourself if needed.
Registration order remains the existing controller order.

The metadata-only constructor permits **only empty bodies**. The second
constructor explicitly buffers at most `max_body_bytes` decoded bytes per
request, including chunked uploads; zero again permits only empty bodies.
Exceeded limits close the connection without guaranteeing a 413. Global
`RequestLimits` still apply first. Body views are valid only during the callback;
copy anything retained. For streaming uploads use `Controller` directly.

For inheritance, call the protected `Endpoint(path, max_body_bytes, method)`
constructor and override `Response on_request(Request&, std::string_view)`.
Optionally override `Response on_error(const Request&, std::exception_ptr)`.
The default error hook returns an empty 500, without exposing exception details.
Exceptions in the error hook close the connection. State-allocation or upload
buffering failures also close the connection; they cannot safely produce an HTTP
error during the upload callback. No exception from this processing escapes to MHD.

`endpoint_stats()` returns cumulative, thread-safe `errors`,
`error_handler_failures` and `body_rejections` counters for the endpoint object's
lifetime (not reset by daemon restart). Concurrent reads are not a transactional
snapshot. Configure endpoints before registration; callbacks and overridden
hooks must synchronize any application state shared across worker threads.

Tests: `bash tests/run.sh --section endpoint`. Recipes use `Endpoint` directly;
there is no separate example-only Page adapter.

### Access checks

`lmh::with_access(check, handler)` decorates either Endpoint handler signature.
The check returns `std::nullopt` to permit access, or a `Response` to deny it.
`lmh::require_bearer(verifier)` builds a check that rejects missing, malformed,
duplicate or unverified Authorization credentials with `401` and
`WWW-Authenticate: Bearer`. The verifier receives `const Request&` and a token view.
Use your application's credential/session verifier; token extraction alone is not authentication.

Checks run before the handler, **after** Endpoint's bounded body buffering.
They do not protect upload resources; configure body limits and request guards too.
Exceptions use Endpoint's error hook (default 500); missing callbacks are rejected
at construction. Callbacks can run concurrently and must not retain request/token views.
This adds no session store, token generation, expiry, logout or JWT implementation.
Cookie-based applications must additionally handle CSRF and secure cookie issuance.
Examples 04 and 21 use public demonstration credentials only; use TLS and a real verifier.

### Suspend/resume

`server.options().allow_suspend = true` enables MHD's native
`MHD_ALLOW_SUSPEND_RESUME` flag (including its internal wake-up channel) in plain,
TLS and worker-pool modes. It defaults to false. This imports the switch used by
Ricochet's vendor copy; it does not add a task pool or a coroutine runtime.

`DeferredEndpoint(path, handler, method)` wraps this protocol. Its handler receives
`Request&` and `std::shared_ptr<DeferredState>`. Copy any request values needed by
the worker: `Request` and its views are only valid inside the callback. Complete
with `state->complete(Response)`; the first completion returns true, publishes the
response and resumes MHD exactly once. Further calls return false. `ready()` is a
thread-safe observation, not a substitute for `complete()`'s arbitration.
Completion can also happen immediately inside the handler. Handler exceptions
produce 500 unless the state is already completed; worker exceptions must be
handled by the application.

For application state, derive from `DeferredState` and override the endpoint's
`make_state()` to return a fresh shared instance. Override `on_request()` instead
of supplying a lambda if preferred. The state has a virtual destructor and can
outlive HTTP completion; completed states cannot be reused for another request.
The endpoint accepts empty bodies only; uploads are rejected by closing the
connection. Missing `allow_suspend` also closes the request safely.

MHD invokes the HTTP callback again after resume; it does not continue the
previous C++ stack. The library owns this callback and response queuing. It does
not supply an executor or retain the application's thread.

Suspended connections still count toward connection limits, but MHD does not
apply idle timeouts or detect peer disconnects until they resume. Applications
must bound work duration and admission. Before stop, restart, or destruction,
reject new work and finish/resume all accepted work while the daemon is alive.
This ordering must also hold on exceptions; `WebServer` cannot drain an
application-owned pool automatically.

`endpoint_stats()` exposes cumulative `handler_errors` (including exceptions after
successful completion) and `callback_errors` (state allocation and other callback
failures). Counters are atomic; snapshots during concurrent traffic are approximate.
Exceptions in application workers remain the application's responsibility.

[Recipe 22](examples/recipes/22_suspend_resume.cpp) holds `GET /work` until
`POST /release` completes all waiting requests. `/health` remains responsive without a worker thread.
A bounded registry owns up to eight shared states; additional requests receive 503.
The application-owned `DrainingGuard` closes every pending request with 503 before
stopping MHD, including during stack unwinding. The registry does not reference the server.

### Migration and security boundary

This update is not a single-header drop-in replacement. Ship the complete headers
and link the compiled library. Rebuild consumers; no binary ABI compatibility is
promised. The controller callback signatures remain available, but `WebServer`
is now non-copyable/non-movable and stops MHD on destruction. `DynamicController`
initializes GET/HEAD before responding (preserving keep-alive) and consumes upload
callbacks before queuing the final response. Retest application upload and
connection-reuse behavior when updating an older vendor copy.

The library parses credentials; it does not authenticate tokens by itself.
Applications own verification, authorization, session issuance/revocation/expiry,
CSRF policy and transport configuration. Bearer helpers reject duplicate or malformed
Authorization fields; they do not validate JWT signatures or claims. Access checks
on body handlers run after bounded body buffering, so set body and connection limits
independently of authentication. Example credentials are demonstrations only.

Native limits and wrapper guards are opt-in, not complete denial-of-service
protection. The first-header deadline does not cover subsequent keep-alive requests;
no absolute worker deadline or automatic worker cancellation is supplied. Suspended
connections do not receive ordinary MHD idle-timeout protection. Before stopping or
destroying a server, complete/resume outstanding requests and finish application
work that uses its dependencies, including on exceptional exits. `complete()` is
not proof that an application worker has finished. The example's `DrainingGuard`
closes a registry of waiting HTTP requests; it does not join arbitrary workers.

Project-specific migration observations: [docs/MIGRATION.md](docs/MIGRATION.md).
