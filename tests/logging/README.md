# Logging sink tests

Hand-written host tests (no GoogleTest, no SDK required for the first two) for:

| file | covers |
|---|---|
| `test_log_sink_core.cpp` | SDK-free `BoundedLogQueue`, level filtering, AsyncLog-compatible `ProgressEvent`/`TraceEvent` rendering, console newline flattening (`include/template_ext/log_sink.h`) |
| `test_composite_sink.cpp` | owning fan-out `CompositeSink` (`include/template_ext/composite_sink.h`) |
| `test_sourcemod_log_sink_host.cpp` | the real `src/binding/sourcemod_log_sink.cpp` included textually and compiled against the minimal fake SDK in `fake_sdk/`: LogMessage/LogError/console channels, literal-format safety, bounded queue/drop counter, worker-thread Publish, frame-hook install/remove/rollback, Stop/destructor cleanup, restart, multi-sink hook sharing |

`fake_sdk/smsdk_ext.h` and `fake_sdk/tier0/dbg.h` are test-only stand-ins
matching the signatures used from the real SourceMod 1.12 / HL2SDK sources
(`ISourceMod::{LogMessage,LogError,AddGameFrameHook,RemoveGameFrameHook}`,
`tier0/dbg.h` `ConMsg(const tchar*, ...)` with `tchar == char`). They are never
compiled into `template_binding` or the extension.

## Root build wiring (integrated; kept for reference)

```cmake
add_executable(log_sink_core_tests tests/logging/test_log_sink_core.cpp)
target_link_libraries(log_sink_core_tests PRIVATE template_contracts)
template_bounds_enforced(tests/logging/test_log_sink_core.cpp)
template_warnings(log_sink_core_tests)
add_test(NAME log_sink_core COMMAND log_sink_core_tests)

add_executable(composite_sink_tests tests/logging/test_composite_sink.cpp)
target_link_libraries(composite_sink_tests PRIVATE template_contracts)
template_bounds_enforced(tests/logging/test_composite_sink.cpp)
template_warnings(composite_sink_tests)
add_test(NAME composite_sink COMMAND composite_sink_tests)

# Compiles the real binding translation unit against the fake SDK, so no
# SourceMod/HL2SDK installation is needed.
add_executable(sourcemod_log_sink_host_tests
    tests/logging/test_sourcemod_log_sink_host.cpp)
target_link_libraries(sourcemod_log_sink_host_tests PRIVATE
    template_contracts Threads::Threads)
target_include_directories(sourcemod_log_sink_host_tests PRIVATE
    include src/binding)
target_include_directories(sourcemod_log_sink_host_tests SYSTEM PRIVATE
    tests/logging/fake_sdk)
template_bounds_enforced(tests/logging/test_sourcemod_log_sink_host.cpp)
template_warnings(sourcemod_log_sink_host_tests)
add_test(NAME sourcemod_log_sink_host COMMAND sourcemod_log_sink_host_tests)
```

The root build already registers these targets in `cmake/TemplateChecks.cmake`
and `docs/architecture/TIDY-COVERAGE.json`, and compiles
`src/binding/sourcemod_log_sink.cpp` into `template_binding` with
`template_bounds_enforced`.

## Manual run without CMake

```bash
g++ -std=c++20 -Wall -Wextra -Werror -Wpedantic -O2 -pthread \
  -I include -I third_party/tl_expected/include \
  tests/logging/test_log_sink_core.cpp -o /tmp/log_sink_core && /tmp/log_sink_core
g++ -std=c++20 -Wall -Wextra -Werror -Wpedantic -O2 -pthread \
  -I include -I third_party/tl_expected/include \
  tests/logging/test_composite_sink.cpp -o /tmp/composite_sink && /tmp/composite_sink
g++ -std=c++20 -Wall -Wextra -Werror -Wpedantic -O2 -pthread \
  -I src/binding -I include -I third_party/tl_expected/include \
  -isystem tests/logging/fake_sdk \
  tests/logging/test_sourcemod_log_sink_host.cpp -o /tmp/sourcemod_log_sink_host \
  && /tmp/sourcemod_log_sink_host
```
