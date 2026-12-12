# LMHPP test suite

Run from the repository root with a C++17 compiler, CMake >= 3.19, libmicrohttpd
headers/library, Python >= 3.9, OpenSSL CLI and GCC-compatible `gcov` installed.
The complete suite targets Linux: descriptor accounting uses `/proc/self/fd`,
network tests use IPv4/IPv6 loopback, and fault tests use GNU/LLVM linker wrapping.
No external HTTP service, Python package or privileged listening port is needed.

```sh
bash tests/run.sh                                     # All tests + production line-coverage gate
bash tests/run.sh --suite unit --section contract     # Value/helper contracts
bash tests/run.sh --suite unit --section faults       # Startup failures, allocation failure
bash tests/run.sh --suite http --section matrix       # Individually named black-box cases
bash tests/run.sh --suite http --section guards       # Drip, caps, partial uploads, churn, TLS
bash tests/run.sh --suite http --section examples     # Every small example over HTTP
bash tests/run.sh --suite all --sanitizer address --build-dir build-asan
```

Endpoint hooks, bounded bodies and exceptions: `bash tests/run.sh --section endpoint`.

Other sections: `response`, `request`, `security`, `listener`, `exhaustion`.
Use `ctest --test-dir build-qol -N` to list every CTest name, then select precisely:

```sh
ctest --test-dir build-qol --output-on-failure -R '^http.matrix.body_POST_33_chunked$'
build-qol/unit_matrix header_value_reject_13
ctest --test-dir build-qol --output-on-failure --repeat until-fail:5 -R '^http.matrix.pool_fds$'
```

`unit.contract` contains individually named C++ contracts and prints each PASS.
The HTTP matrix registers each case separately with CTest. Old integration groups
remain as regression coverage. Every test uses assertions or explicit failures;
there are no success-on-timeout retries and no automatic flaky-pass conversions.

## What is checked

| Area | Positive and negative cases |
|---|---|
| Request | missing/empty/duplicate/case-sensitive metadata, URL decoding, bearer syntax, null connection |
| Response | status boundaries, forbidden bodies, redirects, header injection, repeated cookies, ownership, stream append |
| Controllers | all four upload methods, empty/binary bodies, partial consumption, chunked framing, status propagation, 404/403 |
| Guards | 0/1/limit-1/limit/limit+1 sizes, silent/dripping headers, TLS handshake, cap release, peer isolation, keep-alive/pipelining |
| Lifecycle | completion on success/abort/disconnect, repeated restart, double stop, invalid config preserving daemon, config snapshot, counter reset |
| Listeners | plain/pool/TLS supplied sockets, caller ownership after stop/restart, IPv6 peer, descriptor counts |
| Native options | connection caps, idle timeout and override, memory pool, strict parser, exact allowlist, forwarded-header spoofing, upgrade flag |
| Concurrency | eight clients with independent bodies, connection churn, no cross-request state contamination |
| Failures | socket/configure/interface/bind/listen/daemon/duplication failures and response allocation failure |
| Examples | compile and execute every recipe; check its demonstrated HTTP behavior |

Fault injection is explicit and isolated to `startup_faults`. Linker wrappers
force startup syscalls to fail, replace only that test's retry sleep, and verify
13 bounded attempts plus unchanged open-descriptor counts. Normal integration
executables use real sockets and real MHD. The `upgrade` case checks enabling the
native option and normal HTTP, not an upgraded protocol implementation.

## Sanitizers and coverage

`--sanitizer address` enables AddressSanitizer **and** UndefinedBehaviorSanitizer.
That run explicitly excludes `http.exhaustion`: deliberately exhausting all file
descriptors prevents ASan's own runtime from operating. A complete **unsanitized**
run includes it. Selecting exhaustion with sanitizers is an error, not a pass.

The full unsanitized run merges gcov JSON from all executed binaries, including
examples and fault tests. `build-qol/production-coverage.json` records per-file
executable-line counts and uncovered line numbers for `include/` and `src/` only.
Every measured production file must exceed **93% executable-line coverage**.
This is not branch coverage, not coverage of libmicrohttpd, and not a claim that
allocation failures or all OS/TLS errors have been exhaustively simulated.
Headers with no executable lines are omitted. Each scripted run clears counters.

Finite socket, control-channel and CTest timeouts make stalled tests fail.
Timing assertions allow watchdog scheduling margin rather than requiring exact
millisecond delivery. IPv6 loopback and TLS support are required; missing support
fails the suite rather than silently skipping those checks.

CMake consumer regression: `bash tests/run.sh --suite unit --section build`. Checks shared-library linking, parent test policies ON/OFF/unset without Python, and explicit LMHPP test opt-in. `LMHPP_BUILD_TESTING` defaults off for subprojects; the runner explicitly enables it.

Suspend/resume: `bash tests/run.sh --section suspend`. Deterministically held work
verifies plain/TLS/pool resume, responsive health handling, overload and stopped-worker
503s, disconnect cleanup, same-socket keep-alive, and shutdown with pending work on
normal and exceptional exits. Recipe 22 also runs through the examples suite.

Deferred endpoints: `bash tests/run.sh --section deferred`. Includes immediate and
worker completion, racing/duplicate completion, exception counters, disabled suspend,
upload rejection, keep-alive, TLS and shutdown. The default `all` selection includes
these cases. Recipe 22 tests eight simultaneous waiters, overload, repeated release
and shutdown with all waiters pending. CMake regenerates named test lists when their
Python sources change.
