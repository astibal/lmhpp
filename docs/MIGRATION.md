# QOL migration notes

Scope: source review of local consumers, plus an isolated compile/runtime check of
Ricochet's actual ApiController against LMHPP. These are migration notes, not full
product integration certification. Consumer repositories were not modified.

## Common changes

- Vendor the complete `include/` and `src/` trees, not just `lmhttpd.hpp`.
- Prefer `add_subdirectory(...)` and link `lmhpp::lmhpp`. The target propagates
  C++17, headers, libmicrohttpd and Threads; it is PIC-compatible for shared consumers.
- Rebuild consumers. WebServer is non-copyable/non-movable and stops its MHD daemon
  on destruction. No server value copies/moves were found in the prior consumer audit.
- Serialize lifecycle operations. Resume pending HTTP requests and finish dependent
  application work before stop/destruction, including exception paths.
- DynamicController now preserves initial GET/HEAD keep-alive and waits for the final
  upload callback before replying. Retest uploads, status codes and connection reuse.
- New hardening settings are opt-in. Credential helpers do not implement session
  management or replace application authorization.

## Ricochet

Replace flattened `third_party/lmhpp` vendoring and link `ricochet_lib` publicly to
`lmhpp::lmhpp` so its executable/test consumers inherit the dependency. Keep
`allow_suspend = true`; map `connection_limit` to `security.connection_limit` and
`connection_timeout` to `security.idle_timeout_seconds` (current values: 256 and 15).
The old fork's zero/unset limit convention should map to an unset optional, not an
explicit zero total-connection cap, which the new API rejects.

Add an application-owned RAII guard that drains the controller before stopping the
server. The current normal exit already does this, but exception unwinding destroys
the server before the controller. Also handle submission exceptions after suspend:
`WorkerPool::submit` can throw while allocating its queue entry; a rejected/failed
submission must still publish an error and resume, with observable error accounting.

Keep the current ApiController initially. It handles JSON POST bodies, separate
bounded worker queues and streamed file responses, which DeferredEndpoint does not
replace. Its real HTTP implementation compiled against the new library; isolated
GET/POST, malformed JSON, unsupported method, keep-alive and normal drained shutdown
passed. Before production migration, test real application shutdown with pending
work, worker/submission failures, queue saturation and file streaming.

## Smithproxy

Link the HTTP-enabled smithproxy target and HTTP-using test targets to LMHPP; the
current build links microhttpd directly. Keep the existing Http_Responder and test
GET keep-alive, authenticated POST/uploads and status/body propagation. The API uses
a local WebServer in its HTTP thread. Its normal `start()` path already stops MHD;
the new destructor is an idempotent final cleanup. Preserve the borrowed listener's
ownership: the caller closes its descriptor after the server stops.

## Sift

Link siftd to `lmhpp::lmhpp` and ship the full headers. Its custom Controller and
local WebServer can remain. No additional source API blocker was found; verify body
limits, application responses and normal/exceptional shutdown in its own suite.

## Smithproxy Spider

Link smithproxy-spider to `lmhpp::lmhpp`. Preserve the existing controller and native
upgrade handling. Test actual WebSocket lifetime/shutdown after migration: LMHPP's
upgrade-option tests do not certify Spider's upgraded protocol implementation.

## Smithproxy GUI

Link the backend and HTTP transaction fixture to `lmhpp::lmhpp`; keep full headers
and update the LMHPP revision recorded in the SBOM. The custom request-state cleanup
can remain. Test mutations, body limits and shutdown with in-flight requests.

## Lore / lored

Current code uses Controller/ConnectionState with its own MHD_Daemon rather than
WebServer or Endpoint. Those existing inline uses alone do not introduce new linked
symbols, but the complete include tree is still required. Its own MHD lifecycle
remains authoritative. Link LMHPP if adopting the out-of-line helpers later.

## Keyway

Link LMHPP and retain complete headers. Its derived server already calls stop_daemon
in its destructor; repeated stop is safe. Update the old comment claiming LMHPP does
not stop automatically. Adoption through add_subdirectory requires CMake >= 3.19;
the prior audited consumer minimum was 3.18. Unique_ptr ownership is not a server move.

## Incubator

Replace the single vendor header with the complete library and link incubator-data.
Retain borrowed-listener ownership and test shutdown/restart. No additional source
API blocker was found in the earlier consumer audit.

## Capera

The earlier local source/build scan found no direct LMHPP dependency. No migration
is currently identified; revisit if the project's dependencies have changed.
