# Thin-shell session primitives and plugin bridge core (SDK-free host tests)

Host-side tests for the SDK-free thin-shell session primitives
(`include/template_ext/shell_session.h`) and the SDK-free lifecycle core of the
SourceMod plugin bridge (`src/binding/sourcemod_plugin_bridge.h`). No
SourceMod/HL2SDK/hook header is needed to build or run this test. The SourceMod
adapter (`src/binding/sourcemod_plugin_bridge.cpp`) is compiled separately in
`template_binding`.

## Files

| File | Purpose |
|---|---|
| `include/template_ext/shell_session.h` | `ShellToken`, `ShellGate`, `ShellPhase`, `ShellObserver`, `ShellSubscription`, `ShellLease`, `ShellSession`. |
| `src/binding/sourcemod_plugin_bridge.h` | SDK-free `ShellPluginIdentity`, `ShellPluginEvent`, `ShellPluginListener`, `ShellPluginSnapshot`, `ShellPluginBridgeCore` and the pimpl facade `SourceModPluginBridge`. |
| `src/binding/sourcemod_plugin_bridge.cpp` | Only TU that includes `<smsdk_ext.h>` / `<IPluginSys.h>`: requests `IPluginManager` (API 8) from `sharesys`, forwards `IPluginsListener` callbacks to `ShellPluginBridgeCore`, unregisters the listener in its destructor. |
| `tests/shell_session/test_shell_session.cpp` | Hand-written test executable covering both parts. |
| `tests/support/alloc_counter.cpp` | Existing test-only allocation counter used to prove hot-path queries allocate nothing. |

## Coverage

- Initial silent state for `ShellGate` and `ShellSession`; silent `Acquire()`/`Attach()` rejection.
- Attach/detach, repeated attach idempotence, monotonic generation, no reuse after
  detach/pause/resume/re-attach, generation exhaustion fail-closed.
- Pause is silent; resume always issues a new generation and re-engages observers.
- Old token / old `ShellLease` rejection for writes and late callbacks after
  pause, resume, detach, re-attach and shutdown.
- Observer order: engage in registration order, disengage in reverse order;
  immediate engage for subscriptions added while attached; LIFO teardown.
- Subscription rules: null/duplicate rejection, idempotent `Unbind()`, stale
  entry id cannot remove a newer subscription, subscriptions and leases may
  outlive the session.
- Reentrant observer mutations rejected with `Conflict`; `Shutdown()` from a
  callback ignored; observer/listener exceptions caught and ignored.
- Idempotent `Shutdown()` and destructor cleanup exactly once.
- Hot-path queries compile as `noexcept` and allocate zero bytes over 1024
  iterations (counted by `p4test::ScopedAllocCount`).
- Bridge core: filename/name/serial identity matching, ignored non-matching
  plugins, `OnPluginLoaded` before handshake (no auto attach), handshake
  `Attach`/`Detach` preconditions, pause/resume without a new Pawn handshake,
  `WillUnload`/`Unloaded`/`Destroyed` cleanup, failed load cleanup, reload with
  a new serial, stale callbacks from the old serial, replacement while old is
  still tracked, pinned serial, name-only identity needing public info.

## Verification commands used

Artifacts were built under `/tmp` and are not committed:

```bash
# Host GCC (WSL g++ 14.4.1)
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror \
    -Iinclude -Isrc/binding -Ithird_party/tl_expected/include -Itests/support \
    tests/shell_session/test_shell_session.cpp tests/support/alloc_counter.cpp \
    -o /tmp/shell_session_tests && /tmp/shell_session_tests

# Repository strict Clang 23 (dev image), bounds + function effects enabled
STRICT_UNSAFE_BUFFER=1 clang++-strict \
    -Iinclude -Isrc/binding -Ithird_party/tl_expected/include -Itests/support \
    tests/shell_session/test_shell_session.cpp tests/support/alloc_counter.cpp \
    -Wfunction-effects -o /tmp/shell_session_tests && /tmp/shell_session_tests

# SDK adapter compile-only, cs2-64 SDK headers mounted read-only
STRICT_UNSAFE_BUFFER=1 clang++-strict \
    -Iinclude -Isrc -Isrc/binding -Ithird_party/tl_expected/include \
    -isystem <sdk>/public -isystem <sdk>/public/amtl \
    -isystem <sdk>/public/amtl/amtl -isystem <sdk>/public/sourcepawn \
    -isystem <sdk>/sourcepawn/include -isystem <sdk>/hl2sdk/public \
    -isystem <sdk>/hl2sdk/public/tier1 -isystem <sdk>/hl2sdk/public/tier0 \
    -Wfunction-effects -c src/binding/sourcemod_plugin_bridge.cpp -o /tmp/bridge.o
```

## Root build wiring (integrated; kept for reference)

`CMakeLists.txt`, the architecture metadata and extension glue are outside this
task's write scope. Required integration:

1. Add `src/binding/sourcemod_plugin_bridge.cpp` to the `template_binding`
   `add_library` source list and to its `template_bounds_enforced(...)` list.
   No new include directory, link dependency or `SMEXT_ENABLE_PLUGINSYS` macro
   is needed: the adapter requests `IPluginManager` from `sharesys` itself.
2. Add a host test target (inside `if(BUILD_TESTING)`):

```cmake
# SDK-free thin-shell session primitives + SourceMod plugin bridge core.
add_executable(shell_session_tests
    tests/shell_session/test_shell_session.cpp
    tests/support/alloc_counter.cpp)
target_link_libraries(shell_session_tests PRIVATE template_contracts)
target_include_directories(shell_session_tests PRIVATE
    src/binding tests/support)
template_bounds_enforced(
    tests/shell_session/test_shell_session.cpp
    tests/support/alloc_counter.cpp)
template_warnings(shell_session_tests)
add_test(NAME shell_session COMMAND shell_session_tests)
```

3. Metadata (otherwise `scripts/check_module_boundaries.py` reports the new TUs
   as untidy/unowned):
   - `docs/architecture/MODULE-OWNERS.json`: add `shell_session_tests` to the
     `tests` module `targets`.
   - `docs/architecture/TIDY-COVERAGE.json`: add `shell_session_tests` to
     `scopes.host.targets`, `tests/shell_session/test_shell_session.cpp` to
     `scopes.host.files`, and `src/binding/sourcemod_plugin_bridge.cpp` to
     `scopes.binding.files`.
   - Optionally add `shell_session` to `GATES-BASELINE.json` `required_tests`.
