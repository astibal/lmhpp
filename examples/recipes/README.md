# Small LMHPP recipes

Each file demonstrates one feature using the library's `lmh::Endpoint`.
`demo.hpp` only shares port parsing, file reading and start/wait/stop boilerplate.
Metadata handlers accept empty bodies; the upload recipe explicitly selects
bounded buffering. The legacy and streaming recipes retain their original
controller interfaces to demonstrate the lower-level alternatives.

```sh
cmake -S . -B build -DBUILD_TESTING=OFF -DLMHPP_BUILD_RECIPES=ON
cmake --build build -j2
./build/example_01_hello 8080
# In another terminal:
curl http://127.0.0.1:8080/
```

Press Enter (or close stdin) to stop. Port defaults to 8080. Recipes bind using
LMHPP defaults unless they explicitly demonstrate loopback binding. The example
values are illustrative, not a universal deployment or authentication policy.
Recipes are opt-in (`LMHPP_BUILD_RECIPES=OFF` by default), so adding the library
to another project does not build these executables. The test runner enables them.

| Recipe | Feature | Try |
|---|---|---|
| [01](01_hello.cpp) | Text response | `curl localhost:8080/` |
| [02](02_routing.cpp) | Paths, methods, 404 / 405 | `curl localhost:8080/health` |
| [03](03_metadata.cpp) | Query, cookie, header, optional fallback | `curl -b session=abc -H 'X-Trace: 123' 'localhost:8080/?name=Ada'` |
| [04](04_bearer.cpp) | Bearer verification callback and protected handler | `curl -H 'Authorization: Bearer example' localhost:8080/` |
| [05](05_responses.cpp) | JSON, empty, redirect, error status | `curl -i localhost:8080/old` |
| [06](06_headers.cpp) | Header replacement and repeated cookies | `curl -i localhost:8080/` |
| [07](07_upload.cpp) | Bounded buffered upload | `curl --data-binary hello localhost:8080/` |
| [08](08_native_limits.cpp) | Native connection/memory/idle/strict limits | `curl localhost:8080/` |
| [09](09_guards.cpp) | First-header deadline, pending cap, body cap | `curl localhost:8080/` |
| [10](10_statistics.cpp) | Guard counters | `curl localhost:8080/stats` |
| [11](11_pool.cpp) | Worker pool and synchronized application state | `curl localhost:8080/` |
| [12](12_tls.cpp) | In-memory key/certificate options | see below |
| [13](13_listener.cpp) | Borrowed pre-bound listener | see below |
| [14](14_bind_and_allowlist.cpp) | Bind address, exact IP allowlist, socket setup | `curl localhost:8080/` |
| [15](15_connection_timeout.cpp) | Per-connection idle override | `curl localhost:8080/` |
| [16](16_lifecycle.cpp) | Explicit stop/reconfigure/start | `curl localhost:8080/` |
| [17](17_legacy_controller.cpp) | Original `DynamicController` interface | `curl localhost:8080/` |
| [18](18_blocking_start.cpp) | Blocking `start()` and termination callback | `curl localhost:8080/` |
| [19](19_streaming_controller.cpp) | Custom `Controller`, no body buffering, completion cleanup | `curl --data-binary hello localhost:8080/` |
| [20](20_endpoint_hooks.cpp) | Endpoint inheritance and error hook | `curl 'localhost:8080/?fail'` |
| [21](21_access_check.cpp) | Custom session-cookie check (demo verifier) | `curl -b session=demo-session localhost:8080/` |
| [22](22_suspend_resume.cpp) | DeferredEndpoint completed by an HTTP event | `curl localhost:8080/work` |

TLS accepts **port, key file, certificate file**, in that order:

```sh
./build/example_12_tls 8443 key.pem cert.pem
curl --cacert cert.pem https://localhost:8443/
```

The listener recipe accepts a **descriptor number**, not a port. A parent can
pass it without releasing/rebinding the port:

```python
import socket, subprocess
with socket.socket() as listener:
    listener.bind(("127.0.0.1", 8080))
    listener.listen()
    subprocess.run(["./build/example_13_listener", str(listener.fileno())],
                   pass_fds=(listener.fileno(),), check=True)
```

`bind_interface` and `allow_upgrade` are native pass-through options. Binding to a
network device depends on host permissions; protocol upgrade itself still needs
MHD's native callbacks and is outside these small HTTP recipes. TLS and worker
pool are shown separately: the current TLS startup path does not apply
`thread_pool_size`.

Run `bash tests/run.sh --suite http --section examples` to compile and HTTP-test
all recipes, including TLS, the borrowed listener and graceful termination.

21. `21_access_check.cpp`: application session-cookie verification via `with_access`; the fixed demo credential stands in for a session store. No sessions are issued or managed by this example.

Suspend/resume: start recipe 22 and run `curl localhost:8080/work` in several terminals,
then `curl -X POST localhost:8080/release` in another. All waiting requests return
`done`. `/health` remains responsive. The registry owns up to eight shared states;
additional requests get 503, and release without waiters gets 409. The application-owned
`DrainingGuard` closes all pending requests before stopping MHD, including on exceptions.
`Pending` does not reference the server and outlives the callbacks that capture it.
