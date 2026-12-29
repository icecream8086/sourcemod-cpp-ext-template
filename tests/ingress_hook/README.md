# SafetyHook typed inline provider tests

Verification for `SafetyHookProvider`, the typed inline `Intercept` provider
behind the private EngineIngress provider seam. Each test installs a real
inline detour on a fixture function in the test executable, invokes it, and
verifies delivery, verdict handling, uninstall/restore and destructor cleanup.

The tests run on Linux x86_64 and Linux i386 (`TEMPLATE_ARCH=32`) with the
prebuilt SafetyHook/Zydis static SDK (`TEMPLATE_EXT_HOOK_SDK=ON`) and the
project's strict Clang toolchain. No gtest, KHook/SourceHook/CDetour/DHooks or
extra runtime `.so` is required.

## Files

| File | Purpose |
|---|---|
| `safetyhook_provider_test.cpp` | U64 signature (`uint64_t(uint64_t,uint64_t)`): direct provider tests with a recording sink, real `IngressRuntime` wiring, failure injection, slot registry and destructor. |
| `safetyhook_provider_u32_test.cpp` | U32 signature (`uint32_t(uint32_t,uint32_t)`): zero-extension, low-32-bit verdict conversion, failure injection, runtime wiring, destructor and shared slot registry. |
| `safetyhook_provider_void_ptr_test.cpp` | `void(const void*,const void*)`: pointer forwarding without exposing pointers in events, Ignore/Override/Supercede semantics and fail-closed sink errors/exceptions. |
| `README.md` | This file. |

Implementation under test:

- `src/binding/ingress/safetyhook_provider.h` — SDK-free binding header:
  typed signature specialisations, config, provider template, slot capacity and
  platform predicate.
- `src/binding/ingress/safetyhook_provider.cpp` — the only translation unit
  including `<safetyhook.hpp>`; typed detour table, static slot registry and
  `safetyhook::InlineHook` lifecycle.
- Core under test: `include/template_ext/engine_ingress.h`,
  `src/runtime/ingress/provider.h` and `src/runtime/ingress/ingress_runtime.cpp`.

## Configuration and build

The SDK directory must contain `include/safetyhook.hpp`, `include/Zydis.h`
and the architecture matching `lib/linux64` or `lib/linux32` with
`libsafetyhook.a` and `libZydis.a`. Standard CMake configuration:

```bash
cmake -S . -B build-hook -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DCMAKE_BUILD_TYPE=Release -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DTEMPLATE_EXT_HOOK_SDK=ON -DTEMPLATE_HOOK_SDK_DIR=<hook-sdk-dir> \
  -DBUILD_TESTING=ON -DTEMPLATE_BUILD_BENCH=OFF
cmake --build build-hook --target \
  safetyhook_provider_tests safetyhook_provider_u32_tests safetyhook_provider_void_ptr_tests \
  ingress_vertical_slice_tests l4d2_reference_data_tests l4d2_take_damage_reference_tests -j
ctest --test-dir build-hook -R 'ingress_safetyhook|ingress_vertical_slice|l4d2_reference|l4d2_take_damage' --output-on-failure
```

Hook tests require a non-sanitizer strict build: ASan is incompatible with
inline detours, so these tests are not registered when `TEMPLATE_SANITIZE` is
non-empty. The SDK is Linux x86_64/i386 only; other platforms report
`IsSafetyHookPlatformSupported() == false` and `Create()` fails closed.

## API summary

```cpp
#include "binding/ingress/safetyhook_provider.h"

using namespace template_ext;
using namespace template_ext::binding::ingress;
using Provider = SafetyHookProvider<TypedInlineU64U64Signature>;

SafetyHookProviderConfig<TypedInlineU64U64Signature> config;
config.hook_point = HookPointId::Valid(9001);
config.event_kind = EventKind::Valid(300);  // provider-specific non-zero id
config.target = &SomeEngineFunction;        // exact typed function pointer
config.source = 42;                         // optional diagnostic id

auto created = Provider::Create(config);    // Result<std::unique_ptr<Provider>>
if (!created) { /* ErrorKind + fixed message */ }

ingress_detail::IngressRuntimeDependencies deps;
deps.providers.push_back(std::move(*created));
auto runtime = ingress_detail::MakeIngressRuntime(std::move(deps));
auto lease = runtime->Install(request);     // must request {event_kind, Intercept, true}
// Hold the lease while calling the target; Unbind()/destruction restores the original.
```

Three explicit function-pointer signatures are supported:
`uint64_t(uint64_t,uint64_t)`, `uint32_t(uint32_t,uint32_t)` and
`void(const void*,const void*)`; all other instantiations of
`TypedInlineHook` are intentionally undefined. Each provider claims one of the
eight process-wide detour slots at `Create()` and releases it on destruction.
Conflicting target/hook-point claims and slot exhaustion return `Conflict`.

Verdict behavior:

- U64/U32: `Ignore` calls the original and returns its result; `Override` calls
  the original and returns the verdict result (full 64 bits for U64, low 32
  bits for U32); `Supercede` skips the original and returns the verdict result.
- Void pointers: `Ignore` calls the original; `Override` calls the original and
  ignores `verdict.result`; `Supercede` skips the original. Original pointer
  arguments are forwarded to the trampoline but are never written into
  `IngressEvent`.
- Sink error, handler exception or unknown decision fails closed as `Ignore`:
  the original runs with its original arguments and no exception escapes into
  engine code.

## Coverage and limits

Tests cover all three typed signatures on both supported architectures, slot
reuse/conflict, partial installation failure, Uninstall/restore, destruction
without dangling delivery, repeated install/uninstall, runtime wiring,
temporarily disabled/reinstalled hooks, handler failures and runtime
failure-injection paths. They do not test arbitrary signatures, mid-function
or vtable hooks, other platforms, concurrent threads calling a target while it
is patched, ASan with inline hooks, or real game hook points beyond the L4D2
reference binding documentation in `tests/l4d2_reference/`.
