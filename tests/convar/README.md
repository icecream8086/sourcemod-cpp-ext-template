# ConVar port host tests

SDK-free tests for `include/template_ext/convar_port.h` and the in-memory
`FakeConVarPort` used to exercise the port contract:

- value/name/type validation (`ConVarValue` factories, bool/int/float/string,
  NaN/Inf, control characters, length and character limits);
- find/read/write error vocabulary (`InvalidArgument`, `NotFound`,
  `Permission`, `Conflict`) and fail-closed capability/status handling;
- move-only `ConVarLease` lifecycle: move construction/assignment, `Release()`,
  `Unbind()`, multiple watches, stale lease vs. newer watch, port destroyed
  before the lease, capabilities snapshot;
- change delivery per requested `ConVarType`, old-string presence/absence,
  callback exception isolation and reentrancy guards (`Write`/`Watch` return
  `Conflict`; `Unbind`/`UnwatchAll` are refused while a callback runs;
  `Release()` is safe).

No engine SDK, gtest, thread or shared library is required.

`test_convar_binding_lazy.cpp` covers the lazy attach/retry state machine of
the real `src/binding/sourcemod_convar_binding.cpp`: it compiles the binding
against the minimal fake classic Source 1 ICvar/ConVar header in
`tests/convar/fake_sdk/` (no game SDK needed) and drives `g_pCVar`
null -> live transitions, listener install failures and retries, every retry
entry point (`Status`/`Capabilities`/`Find`/`Read`/`Write`/`Watch`), multiple
binding instances sharing one listener, non-main-thread calls and destruction
before/after attachment. The same binding source is separately syntax-checked
against the real engine SDK headers for both the classic Source 1
ICvar/ConVar and Source 2 ConVarRef ABIs. Both backends share this state
machine; the build-layer `TEMPLATE_EXT_GAME_*` selectors only pick the ABI.

## Manual build and run

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror \
    -Iinclude -Ithird_party/tl_expected/include -Itests/convar \
    tests/convar/test_convar_main.cpp \
    tests/convar/test_convar_port.cpp \
    tests/convar/test_convar_lease.cpp \
    -o /tmp/convar_tests
/tmp/convar_tests
```

Clang 23 strict:

```bash
clang++-strict -std=c++20 \
    -Iinclude -Ithird_party/tl_expected/include -Itests/convar \
    tests/convar/test_convar_main.cpp \
    tests/convar/test_convar_port.cpp \
    tests/convar/test_convar_lease.cpp \
    -o /tmp/convar_tests
/tmp/convar_tests
```

## Suggested root CMake wiring (lead-owned)

```cmake
add_executable(convar_tests
    tests/convar/test_convar_main.cpp
    tests/convar/test_convar_port.cpp
    tests/convar/test_convar_lease.cpp)
target_link_libraries(convar_tests PRIVATE template_contracts)
target_include_directories(convar_tests PRIVATE tests/convar)
template_bounds_enforced(
    tests/convar/test_convar_main.cpp
    tests/convar/test_convar_port.cpp
    tests/convar/test_convar_lease.cpp)
template_warnings(convar_tests)
add_test(NAME convar_port COMMAND convar_tests)
```

The target needs no library: the port and lease are header-only.

Architecture metadata must also be updated with the new TUs/target:

- `docs/architecture/MODULE-OWNERS.json`: add `convar_tests` to the `tests`
  module targets (then regenerate `CODEOWNERS`, e.g. via the checker's owners
  mode).
- `docs/architecture/TIDY-COVERAGE.json`: add `convar_tests` to
  `scopes.host.targets`, the three `tests/convar/*.cpp` files to
  `scopes.host.files`, and `src/binding/sourcemod_convar_binding.cpp` to
  `scopes.binding.files`.

Without those updates `scripts/check_module_boundaries.py` reports the new
source TUs as "neither in a tidy scope nor declared uncovered"; the source
files themselves pass the header/engine-symbol/threading checks.

## Lazy-attach binding host tests

```bash
g++ -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread \
    -DTEMPLATE_EXT_GAME_L4D2=1 \
    -Itests/convar/fake_sdk -Iinclude -Ithird_party/tl_expected/include \
    -Isrc/binding -Itests/convar \
    tests/convar/test_convar_binding_lazy.cpp \
    -o /tmp/convar_binding_lazy_tests
/tmp/convar_binding_lazy_tests
```

The test includes the real `src/binding/sourcemod_convar_binding.cpp` textually
so the host compile database attributes the TU to this test target only (the
same source is audited under the binding scope in extension builds).
The integrated CMake target is separate from the SDK-free `convar_tests`:

```cmake
add_executable(convar_binding_host_tests
    tests/convar/test_convar_binding_lazy.cpp)
target_link_libraries(convar_binding_host_tests PRIVATE
    template_contracts Threads::Threads)
target_include_directories(convar_binding_host_tests PRIVATE
    tests/convar tests/convar/fake_sdk src/binding)
# Build-layer ABI selector for the classic Source 1 ICvar/ConVar fake; the
# Source 2 ConVarRef path is syntax-checked against the real engine SDK.
target_compile_definitions(convar_binding_host_tests PRIVATE
    TEMPLATE_EXT_GAME_L4D2=1)
template_bounds_enforced(tests/convar/test_convar_binding_lazy.cpp)
template_warnings(convar_binding_host_tests)
add_test(NAME convar_binding_host COMMAND convar_binding_host_tests)
```

`convar_binding_host_tests` and
`tests/convar/test_convar_binding_lazy.cpp` are registered in
`MODULE-OWNERS.json`, `GATES-BASELINE.json`, `TIDY-COVERAGE.json` and
`scripts/run_clang_tidy.py`; `src/binding/sourcemod_convar_binding.cpp` stays
listed in the binding scope. The fake SDK headers under
`tests/convar/fake_sdk/` are test-only include fixtures and are not compiled
as TUs.
