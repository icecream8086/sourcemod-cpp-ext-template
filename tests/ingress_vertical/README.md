# EngineIngress vertical slice and reload/epoch/ticket regressions

End-to-end host slice through the inbound path:

```text
SourceMod public callbacks (adapter compiled in binding target; fake in host tests)
        │  IHostCallbackPort
        ▼
HostCallbackProvider (zero hook, Observe)        SafetyHookProvider<typed uint64(uint64,uint64)> (real inline detour)
        │  Post (deferred) / Emit (inline GameFrame)        │  Intercept (synchronous)
        └────────────────────────┬───────────────────────────┘
                                 ▼
              IngressRuntime / EngineIngress (tokens, install generations,
              capability routing, bounded FIFO, main-thread safe point)
                                 ▼
              IngressHandler::OnEvent (session re-validation, handle unpack)
                                 ▼
              template_protocol ProtocolKernel
              (Attach/Detach/FinishDrain, Bind/DetachHandle, NewEpoch,
               Submit/Complete/ReclaimDone/TryCommit, TryWrite double gate)
```

This is a host-process test, not a real srcds run: no SourceMod extension is
loaded, no gamedata signature is resolved and no real engine function is
hooked. Full-slice hooks are real inline detours on typed fixture targets
compiled into the test executable. The only fake is the host-callback
registration seam (`IHostCallbackPort`), since a host process has no
`playerhelpers`/`g_pSM`. The SourceMod adapter is compiled/linked in the real
extension target but not executed here.

## Files

| File | Purpose |
|---|---|
| `slice_support.h` | SDK-free harness: `SliceCoordinator` (real protocol kernel + slice state), `HostSliceHandler`, `HookSliceHandler` and typed-handle packing. |
| `vertical_checks.h` | Plain-assert check macros and `VERTICAL_MAIN_RESULT` (no gtest). |
| `test_vertical_host_part.cpp` | Always-built (`ingress_vertical_host_tests`) zero-hook slice: real `IngressRuntime` + `HostCallbackProvider` + fake host port + protocol kernel. Covers ticket, epoch and reload regressions, uninstall/destruction, null-port fail-closed and zero-hook capability matrix. |
| `test_vertical_slice.cpp` | Hook-SDK-only (`ingress_vertical_slice_tests`) full slice: adds a real `SafetyHookProvider<TypedInlineU64U64Signature>` on a typed fixture target alongside the host provider in one runtime. Runs on Linux x86_64 and Linux i386 (fixture compiled `-fno-pic -fno-pie` and linked `-no-pie`; provider/runtime remain PIC). |
| `README.md` | This file. |

## Event → protocol mapping

Host hook point `101` (zero-hook `HostCallbackProvider`, Observe):

| Host event | Delivery | Protocol effect in the slice |
|---|---|---|
| `ClientConnected` | queued (`Post`), drained at safe point | observed: client count +1 |
| `ClientPutInServer` | queued (`Post`) | `submit(plugin, session, current_handle, job)` -> next ticket; job pending |
| `ServerActivated` | queued (`Post`) | `new_epoch()`; refresh the current handle token to the new epoch |
| `GameFrame` | inline (`Emit`, synchronous) | if a ticket is pending: `complete(job, ticket, queued_payload)` then `try_commit(plugin, session, job)`; a rejected commit (old-epoch captured handle) is followed by `reclaim_done` so the sealed payload is dropped and `mem` is untouched |
| `ClientDisconnected` | queued (`Post`) | observed: client count -1 |

Every host handler re-validates the event token's session generation against
the coordinator and the kernel's active session before any mutation; a stale
generation is counted and rejected.

Hook hook point `9001` (typed `Intercept`, event kind 300, `source=77`, target
`uint64_t target(uint64_t packed_handle, uint64_t op)`): a matching handler
validates the captured token, unpacks the handle, rejects stale sessions or
handles without writing, and returns `Supercede` only for the accepted
operation. The slice verifies that rejected/stale events do not commit, an
accepted `Ignore`/`Override`/`Supercede` behaves as documented by the typed
provider, and uninstall/restore leaves the original target path working.

## Build and run

Zero-hook host slice:

```bash
cmake --preset linux-release -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build --preset linux-release --target ingress_vertical_host_tests -j
ctest --test-dir build/linux-release -R ingress_vertical_host --output-on-failure
```

Full slice (requires hook SDK):

```bash
cmake -S . -B build-hook -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DCMAKE_BUILD_TYPE=Release -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DTEMPLATE_EXT_HOOK_SDK=ON -DTEMPLATE_HOOK_SDK_DIR=<hook-sdk-dir> \
  -DBUILD_TESTING=ON -DTEMPLATE_BUILD_BENCH=OFF
cmake --build build-hook --target ingress_vertical_slice_tests -j
ctest --test-dir build-hook -R ingress_vertical_slice --output-on-failure
```

For 32-bit builds add `-DTEMPLATE_ARCH=32` and an i386-capable toolchain; the
hook fixture itself must not be compiled PIC (the project handles this for the
test target). ASan builds do not register inline-hook tests. Tests use real
protocol/ingress runtime code, not production `template_ext` itself; they do
not claim a real server, client connection or engine callback was exercised.

## Coverage and limits

The host part covers protocol attach/bind/epoch, submit/complete/reject/reclaim,
RAII install/subscription leases, uninstall/restore, reinstallation after epoch
rotations, stale-session/handle rejection, bounded deferred delivery and
reentrancy/error paths. The full slice additionally covers real inline hook
installation, event-to-protocol wiring, verdict folding, shared runtime with a
zero-hook provider and teardown. Limits: synthetic host port and fixture
targets; no real SourceMod callbacks, no gamedata/BuildID resolution, no
multi-threaded/concurrent client stress, no performance threshold and no
physical-time liveness guarantee.
