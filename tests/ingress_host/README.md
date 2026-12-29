# HostCallbackProvider and safe-point host tests (SDK-free)

Host-side verification for the zero-hook SourceMod public-callback provider and
main-thread safe-point driver. These tests do not include SourceMod, HL2SDK or
hook headers; the SourceMod adapter is compiled in the binding target but is
not executed by this host test.

## Files

| File | Purpose |
|---|---|
| `src/binding/ingress/host_callback_provider.h` | SDK-free contract: capability matrix, event payload contract, `IHostCallbackSink`, `IHostCallbackPort`, `HostSafePointDriver`, `HostCallbackProvider` and `MakeSourceModHostCallbackPort`. |
| `src/binding/ingress/host_callback_provider.cpp` | SDK-free implementation: validation, transactional registration/rollback, token-only uninstall, event construction and Post/Emit delivery. |
| `src/binding/ingress/sourcemod_host_callback.cpp` | SourceMod adapter using public APIs: `SourceMod::IClientListener` and `ISourceMod::AddGameFrameHook`; compiled in the binding target. |
| `tests/ingress_host/fake_host_callbacks.h` | Test-only `FakeHostCallbackPort` (registration/failure/throw knobs and recorded state) and `RecordingEventSink`. |
| `tests/ingress_host/test_host_callback_provider.cpp` | Plain-main test suite using `IngressRuntime`, the fake host port and `tests/ingress/fake_provider.h` for cross-provider conflicts. |
| `README.md` | This file. |

## Capability matrix

| Event kind | Mode | synchronous | Host source | Delivery |
|---|---|---:|---|---|
| `ClientConnected` (1) | Observe | false | `IClientListener::OnClientConnected` | `sink.Post` (deferred) |
| `ClientPutInServer` (2) | Observe | false | `IClientListener::OnClientPutInServer` | `sink.Post` |
| `ClientDisconnected` (3) | Observe | false | `IClientListener::OnClientDisconnected` | `sink.Post` |
| `ServerActivated` (4) | Observe | false | `IClientListener::OnServerActivated` | `sink.Post` |
| `GameFrame` (5) | Observe | true | `ISourceMod::AddGameFrameHook` | `sink.Emit` (inline) |

No `Intercept`, `SoundEmit`, `Damage`, synchronous client events or asynchronous
`GameFrame` is advertised. Runtime `EmitEvent` requires `synchronous=true`;
`PostEvent` is used only for `synchronous=false` capabilities.

Event fields: `token` = exact install token; `mode` = Observe; `source` =
1 (client listener) or 2 (game-frame hook); `arg_count` = 1; `args[0]` =
client index (int32 sign-extended to int64), `max_clients` for
`ServerActivated`, or `simulating ? 1 : 0` for `GameFrame`; `sequence` =
provider-local counter from 1; `data_size` = 0 and all inline data bytes zero.
`IngressEvent` is trivially copyable and contains no pointer to host memory.

## Wiring (composition root, main thread)

```cpp
auto provider = std::make_unique<template_ext::binding::HostCallbackProvider>(
    template_ext::binding::MakeSourceModHostCallbackPort());
auto* provider_ref = provider.get();

template_ext::ingress_detail::IngressRuntimeDependencies deps;
deps.config.queue_capacity = 64;
deps.providers.push_back(std::move(provider));
auto runtime = template_ext::ingress_detail::MakeIngressRuntime(std::move(deps));
provider_ref->BindSafePoint(*runtime);  // before Status()/Install()
```

`Status()`/`Capabilities()` fail closed until the safe-point driver is bound and
the port reports `verified && available`; `Install` enforces the binding
(`Permission` otherwise). The bound `EngineIngress*` must outlive the provider,
and bind/unbind must not run from a callback or during a frame tick.

On every frame tick the provider first runs `HostSafePointDriver::Run()`
(`EngineIngress::DrainSafePoint`), then emits inline `GameFrame` if installed.
The frame hook is registered for every install because it is also the safe
point for deferred Observe events; client-only installs do not emit
`GameFrame`, and GameFrame-only installs do not register a client listener.

## Build and run

```bash
cmake --preset linux-release -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build --preset linux-release --target host_callback_provider_tests ingress_vertical_host_tests -j
ctest --test-dir build/linux-release -R 'ingress_host_provider|ingress_vertical_host' --output-on-failure
```

## Coverage

Tests cover fail-closed status/capabilities, capability-matrix validation,
transactional install/uninstall and rollback, token-only teardown, conflict
with another provider, callback event-field construction, deferred safe-point
drain, inline GameFrame emission, reentrant calls and throwing/failed ports.
They use a fake host port and protocol; they do not claim a real SourceMod
server or engine callback was executed.
