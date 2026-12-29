# Ingress host tests (SDK-free)

Host-side verification for the `EngineIngress` port, private provider seam,
`IngressRuntime` and synthetic/fake providers. No engine SDK, hook library,
gtest or shared library is required.

## Files

| File | Purpose |
|---|---|
| `test_ingress_runtime.cpp` | Main host test suite: types, capabilities, transactions, uninstall/quarantine, event validation, queue bounds, Intercept/Observe dispatch, reentrancy, destructor and error hygiene. |
| `test_public_header.cpp` | Compiles with only `include/` and `tl_expected` on the include path to verify the public header is self-contained and leaks no provider types. |
| `fake_provider.h` | `FakeIngressProvider`: scriptable status/capabilities/failures, recorded Install/Uninstall calls and synthetic events through the runtime sink. |
| `README.md` | This file. |

Implementation under test:

- `include/template_ext/engine_ingress.h` — public port, value types and leases.
- `src/runtime/ingress/provider.h` — private SDK-free provider seam and factory.
- `src/runtime/ingress/ingress_runtime.cpp` — runtime implementation.

## Build and run

With the project presets or a direct strict CMake configuration:

```bash
cmake --preset linux-release -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build --preset linux-release --target ingress_runtime_tests ingress_public_header_tests -j
ctest --test-dir build/linux-release -R 'ingress_runtime|ingress_public_header' --output-on-failure
```

These targets are part of the default host test set. Standalone compiler
invocations must use the strict profile (`cmake/toolchains/clang-strict.cmake`
provides `clang++-strict`); GCC is not the supported project toolchain.

## Coverage map

- `types_and_capabilities`: strong tokens, capability ordering/hash, trivially
  copyable event envelope and non-copyable runtime.
- `no_provider_fail_closed`, `provider_status_fail_closed`,
  `capabilities_conflicts_and_routing`: unverified/unavailable/throwing
  providers, malformed capability reports, async Intercept rejection, missing
  or mismatched capabilities, unique primary provider per `(event_kind, mode)`
  and deterministic conflict resolution.
- `install_rollback_and_transactions`: provider install failure after another
  provider succeeded (reverse rollback), partial failures, exceptions mapped to
  errors, generation burned on failed attempts and never reused.
- `install_prechecks_and_generation`: invalid requests, already-installed
  rejection, monotonic global generation and configured cap fail-closed.
- `uninstall_semantics`, `quarantine_and_rollback_failure`: current-token-only
  uninstall, idempotent/NotFound behavior, synchronous teardown, stale queued
  events dropped, provider failure -> `Quarantined`, install/dispatch blocked
  and retry via `Uninstall(faulted_token)`.
- Delivery and subscription tests: Intercept verdict folding, Observe
  inline/deferred delivery, bounded queue/FIFO/drop accounting, handler error
  isolation, reentrancy `Conflict`, move-only lease semantics and exact
  entry-id unbinding; handler-reference (`IngressHandlerRef`) subscriptions and
  hot-dispatch allocation tests are included when the corresponding API is
  compiled.
