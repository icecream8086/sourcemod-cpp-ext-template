# SourceMod C++ Extension Template

A reusable template for SourceMod C++ extensions with:

- **32-bit and 64-bit targets** (`TEMPLATE_ARCH=32|64|native`) — L4D2 is 32-bit i386, but SourceMod also runs on 64-bit games;
- **CMake** build (extension target + host-side tests/bench),
- **runtime ISA dispatch** (CPUID + XCR0 detection, one-time cached function pointer, scalar fallback),
- **fool-proof C++ API** (span-based primitives, bool returns, extent/overflow guards, static ABI assertions),
- **kernel-style module boundaries** (`template_contracts` ports, `template_base` kernel, `src/platform` adapters, composition root in `src/extension`; enforced by CTest architecture checks) — see `docs/ARCHITECTURE.md`,
- **RAII & lifetime discipline** (`lifetime.hpp` annotations, `ScopeExit` rollback, idempotent noexcept `Shutdown`/destructors, lifetime-captured callbacks) — see `docs/ARCHITECTURE.md`,
- **one engine port** (`EngineBinding` + `src/binding/` as the only SDK/engine-aware module; optional SourceMod client-event reference binding, fail-closed status/capabilities) — see `docs/ENGINE-SAFETY.md`,
- **thin-shell lifecycle wheel** (`ShellGate`/`ShellSession` + `SourceModPluginBridge`): SourceMod plugin load/pause/unload/destroy events drive generation-checked session tokens, RAII observers/leases and automatic silence/resynchronisation — see `docs/HOST-WHEELS.md` and `plugins/shell/`,
- **SourceMod log/console sink and sink fan-out**: `SourceModLogSink` renders `EventSink` events to `LogMessage`/`LogError` and the server console from the main thread; `CompositeSink` combines it with `AsyncLog` — see `docs/HOST-WHEELS.md`,
- **opt-in ConVar port** (`TEMPLATE_EXT_CONVAR_BINDING=ON`): name-based `Find`/`Read`/`Write`/`Watch` with capability reporting and RAII watch leases; fail-closed until verified on target srcds — see `docs/HOST-WHEELS.md`,
- **bounded async logging** (`template_ext::AsyncLog`: game thread only enqueues, a worker owns all file I/O; discard-new instead of blocking),
- **destructive smoke tests** (unsupported ISA paths, edge sizes, forced scalar, disabled-AVX2 build, sanitizers),
- **Z3 formal checks** for dispatch safety, completeness and algorithm invariants,
- **vendored header-only wheels** (radix heap, robin_hood, nanobench; ska_sort reference),
- **GLIBC symbol ceiling gate** for old-distro portability,
- **L4D2 strict profile** (`clang++-strict` + lifetime annotations + EntRef/BuildID rules) — see `docs/COVENANT-L4D2.md`.
- **SDK-free protocol and ingress layers** (`template_protocol`, `template_ingress`): strong IDs (`StrongId`, `Epoch`, `BuildId`, `PathType`), generation-checked handles, ticketed completions, commit gates, RAII leases, and engine-event ingress — see `docs/ENGINE-INGRESS.md`.
- **Fixed-capacity hot data plane** (`template_hot`): `HotWorld`, `HotView`, `HotCommandSink` and `HotTickArena` for real-time tick work; test/benchmark only and not linked into production targets — see `docs/architecture/PHASE4-HOT-API.md`.
- **Optional hook SDK and L4D2 reference binding**: typed SafetyHook provider plus gamedata/ELF BuildID-gated reference path, enabled explicitly with `TEMPLATE_EXT_HOOK_SDK=ON`; the default extension does not link them — see `docs/ENGINE-INGRESS.md`.
- **Optional interaction/MVC example** (`interaction/`, default OFF, test-only) — see `docs/architecture/INTERACTION-LAYER.md`.
- **Lean/TLA+ models** for hot reload, handles/epoch, callbacks, ingress, tasks, apply bridges and leases under `formal/` — see `formal/README.md`.

See `docs/ISA.md` for ISA/ABI rules and `AGENTS.md` for the contribution/DoD checklist.

> Compatibility policy: the template provides detection, dispatch, and a GLIBC
> check **as features**. What "compatible" means for your server is your call —
> this repo does not promise legacy runtimes. Keep the scalar path and the
> symbol gate, choose your own baseline.

## Layout

```text
include/template_ext/     kernel public ports/contracts + adapter public headers
include/extension/        extension-only SourceMod headers (native_args.h)
src/extension/            SourceMod adapter + composition root (optional target)
src/binding/              only SDK/engine-aware module: SourceModEngineBinding + private build_info
src/platform/             WorkerPool and AsyncLog adapters
src/base/isa/             scalar reference implementations
src/isa/avx2/             ISA variants (target attribute, not global -mavx2)
src/dispatch.cpp          CPUID/XCR0 detection + cached selection rule
spec/                     human-readable contracts / invariants
verify/                   Z3 models (dispatch, completeness, distance, sorting)
tests/                    host-side tests + destructive smoke tests (hand-rolled + gtest smoke)
bench/                    nanobench benchmark
third_party/              vendored header-only wheels
containers/dev/           standard development image (Clang 23 + 32-bit + sanitizers)
containers/hooks/         optional SafetyHook/Zydis wheel layer (reference-image sourced)
docs/ARCHITECTURE.md      kernel-style modules, ports, adapters, composition root
docs/ENGINE-SAFETY.md     EngineBinding port + binding-only engine interaction + RAII
docs/LLVM23-PLAYBOOK.md   full Clang 23 safety feature guide: annotations, flags, negative examples
docs/ASYNC-LOGGING.md     bounded worker-thread logging rules
docs/ISA.md               ISA/ABI rules
docs/ABI.md               extension ABI/load gate
docs/ADAPTER.md           SourceMod adapter pitfalls (SDKHooks/timer/EntRef)
include/template_ext/protocol*.h  protocol kernel public contracts and value types
src/runtime/protocol/     generation/session/job/commit state machine
src/runtime/ingress/      EngineIngress runtime, leases and hot dispatch tables
src/hot/                  fixed-capacity hot world and tick pipeline
interaction/              optional MVC example (default OFF, test-only)
formal/                   Lean/TLA+ models, specifications and results
docs/ENGINE-INGRESS.md    ingress runtime, providers, hook SDK and reference binding
docs/ENGINEERING-DECISIONS.md  public architecture decision record
docs/architecture/INTERACTION-LAYER.md  optional MVC boundaries and guard rules
docs/architecture/PHASE4-HOT-API.md     hot-entry API contract and borrowing rules
cmake/check_glibc.cmake   GLIBC ceiling check
cmake/Template*.cmake     options/compiler/platform/hardening/checks modules
cmake/toolchains/         clang-strict (Linux) and clang-cl-strict (Windows host)
CMakePresets.json         canonical local/CI build matrix
scripts/check_extension_abi.sh  ELF/libstdc++/tier0 ABI gate
scripts/check_module_boundaries.py  architecture gate + self-test
scripts/check_third_party.py  vendored-dependency manifest gate
third_party/manifest.json  third-party source/license/usage inventory
```

## Quick start (standard image)

```bash
# standard toolchain (Debian 12 + Clang 23 + 32-bit + sanitizers + z3/qemu)
docker pull ghcr.io/icecream8086/sourcemod-cpp-ext-template:main
bash scripts/dev-shell.sh
# inside the image: /work is this repository
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
```

`scripts/dev-shell.sh`, `scripts/check-lifetime.sh` and the SDK layer default to
the published image above. Rebuild the image locally only when changing the
toolchain:

```bash
bash scripts/build-dev-image.sh   # -> localhost/sm-cpp-dev:23
IMAGE=localhost/sm-cpp-dev:23 bash scripts/dev-shell.sh
```

Native host builds work too; **strict mode is the standard build**, so
`clang++-strict` (Clang 23) is required by default:

```bash
# Presets require CMake >= 3.25 and are the canonical entry point.
# strict is required: configure fails without clang++-strict
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
cmake --build build/linux-release --target check_all -j

# Full host matrix (native/32-bit, sanitizer native/32-bit, lifetime-full, no-avx):
for p in linux-32 linux-sanitize linux-sanitize-32 linux-lifetime-full linux-noavx; do
  cmake --preset "$p" && cmake --build --preset "$p" -j && ctest --preset "$p"
done

# Explicit L4D2 strict profile (same toolchain, pinned)
cmake -S . -B build-strict \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build build-strict -j && ctest --test-dir build-strict --output-on-failure
```

Without `clang++-strict`, configure **fails** and points at the standard image.
An explicit `-DCMAKE_CXX_COMPILER=...` / `-DCMAKE_TOOLCHAIN_FILE=...` still opts
out (not recommended: no lifetime/bounds checks); GCC additionally warns that
it is not the supported compiler.

Formal checks (requires `pip install z3-solver`):

```bash
cmake --build build/linux-release --target verify
```

`check_all` runs `ctest`, the ISA audit, Z3 (`verify`, when `z3` is importable),
and extension ABI/GLIBC/package checks when the extension target exists.

### GitHub Actions (bucket-sync-inspired workflow set)

- `.github/workflows/ci.yml`: `actionlint`, Linux host/ABI tests, reusable
  Linux extension, Windows host tests, Windows L4D2 32-bit build and pure-SMX
  jobs run in parallel; package jobs wait for their extension/plugin inputs;
- `.github/workflows/architecture.yml`: module boundaries, third-party manifest,
  Z3 formal checks and clang-tidy (`.clang-tidy` derived from bucket-sync).
  It owns the clang-tidy and Z3 gates, so `ci.yml` keeps the multi-config
  CTest/QEMU matrix and the `check_isa` target without running `check_all`'s
  duplicate tidy/Z3 work;
- `.github/workflows/build-linux-extension.yml` /
  `build-windows-extension.yml`: reusable build workflows that upload extension
  artifacts (`template-extension-linux-cs2-64` and
  `template-extension-windows-l4d2-32`);
- `.github/workflows/package-extensions.yml`: downloads both artifacts, creates
  `template-linux-cs2-64.tar.gz` and `template-windows-l4d2-32.zip` with
  community-style `install/<game-root>/addons/...` trees from
  `packaging/extension-layout.json`, plus `readme.txt`/LICENSE and
  `SHA256SUMS`; uploads `template-packages`. The workflow has no game
  directory hard-coded: each package's game root comes from the layout file;
- `.github/workflows/release.yml`: manual `workflow_dispatch` tag release,
  requires a GitHub-verified commit, verifies package checksums and publishes
  the extension archives and the SMX plugin package with
  `softprops/action-gh-release`;
- `.github/actions/ensure-dev-image` and
  `.github/actions/setup-clang-cl-23`: shared composite actions for the
  content-hash dev image (via `scripts/dev-image-hash.sh`) and pinned LLVM 23.
  The image workflow rebuilds only when the Containerfile or strict wrapper
  changes; the ensure action pulls the published image or builds it on a miss.

The reusable build/package workflows accept `preset`, extension/autoload
filenames, package names and artifact names as inputs, and expose artifact
outputs; the defaults are the template names. `release.yml` accepts
`workflow_dispatch` inputs `tag`, `draft` and `prerelease`.

### Pure `.smx` plugin pipeline (optional, no committed binaries)

`plugins/hello/hello.sp` is a minimal pure SourcePawn example declared by
`plugins/hello/plugin.json`. Build it locally with
`python3 scripts/smx_tool.py build plugins/hello`; see
[`docs/SPCOMP-PLUGIN.md`](docs/SPCOMP-PLUGIN.md). The `.smx` bytecode is
platform-independent, so CI uses one Linux `spcomp64` build:

- `.github/workflows/build-smx.yml` reads `plugin.json` and uploads the raw
  `template-plugin-hello` artifact;
- `.github/workflows/package-smx.yml` builds the zip layout declared by
  `plugin.json` (`package.smx_destination`, `package.files`, optional
  `static_root`) plus `SHA256SUMS`; the workflow itself does not hard-code
  L4D2 or any game directory;
- `ci.yml` has independent `plugin` / `plugin-package` jobs; `release.yml`
  publishes the plugin package together with extension packages;
- extension packages use the same community-style tree
  (`install/<game-root>/...`, `readme.txt`, optional `files`) via
  `packaging/extension-layout.json`; the plugin package uses `plugin.json`.
  Both are configurable per package, not hard-coded to L4D2 in workflow code;
- `.gitignore` excludes `*.smx`/`dist/`, and the `workflows` CI job rejects
  tracked `.smx` files.

The CI is modular: remove plugin jobs/workflows for an extension-only project,
or remove extension jobs/workflows for a pure-plugin project.

### Windows (native host tests and functional extension build)

Linux host tests, Windows host tests and both extension builds run as parallel
CI jobs; packaging waits for both extension builds. Windows uses native
`windows-2022` runners:

- host tests: `TEMPLATE_BUILD_EXTENSION=OFF` (`windows-host-release`) builds
  the tests and runs them natively with CTest;
- 32-bit L4D2 extension: `windows-l4d2-32` (clang-cl i686, static MSVC CRT `/MT`,
  pinned SourceMod 1.12 + HL2SDK L4D2 Windows import libs); produces
  `template.ext.2.l4d2.dll` + `template.autoload`. Its `check_package` target
  verifies the PE32/i386 DLL, rejects dynamic MSVC/UCRT runtime imports,
  requires the `GetSMExtAPI` export and checks the adjacent empty `.autoload`
  marker.

The Windows extension still covers 32-bit L4D2 only: `EngineBinding`, the hook
SDK, 64-bit CS2 Windows and a real Windows `srcds` load test are not available
yet. Linux remains the owner of ELF/GLIBC/ABI and sanitizer gates. Use a native
Windows runner, not a Windows container:

1. load the Visual Studio developer environment (`vcvarsall`/`msvc-dev-cmd`);
2. install LLVM 23 and make `clang-cl` available (`TEMPLATE_CLANG_CL` can point to it);
3. run:

```powershell
cmake --preset windows-host-release
cmake --build --preset windows-host-release
ctest --preset windows-host-release --output-on-failure

# functional L4D2 32-bit extension build (set SM_SDK_DIR/HL2SDK_DIR first)
cmake --preset windows-l4d2-32
cmake --build --preset windows-l4d2-32 --target template_ext check_package
```

The presets use `cmake/toolchains/clang-cl-strict.cmake`; missing clang-cl 23 or
required strict warning flags fail configure.

## API fool-proofing

The primitive takes spans, so the buffer extent travels with the pointer, and
returns `bool`:
```cpp
using DistanceBatchFn = bool (*)(std::span<const float> ax, /* ... */
                                 std::span<float> out, std::size_t count);

bool ValidDistanceBatch(...);   // rejects count*3 overflow and short spans
```

Implementations return `false` instead of crashing on invalid input; the
extension native maps `false` to `0`.

## Protocol, ingress, and hot-path layers

The template includes three SDK-free runtime layers for extensions that need
more than a single native call:

- **`template_protocol`** owns identities, generations, epochs, session/job
  bookkeeping, commit gates and in-place `Validate -> Apply` hot paths. It
  depends only on the standard library and `template_contracts`.
- **`template_ingress`** turns engine or host callbacks into `IngressEvent`s,
  with capability checks, install/subscribe RAII leases and a safe-point
  dispatch queue. Providers are opt-in: the zero-hook host-callback provider is
  always available, while the typed SafetyHook provider and the L4D2 reference
  binding require the hook SDK.
- **`template_hot`** is an optional fixed-capacity tick pipeline: create a
  `HotWorld` on the cold path, borrow `HotView`/`HotCommandSink`/`HotTickArena`
  during a tick, and return compact `HotStatus`/report values from hot paths.
  It is never linked into `template_runtime`, `template_ext` or the release
  package.

See `docs/ENGINE-INGRESS.md` for the ingress API, provider matrix and hook-SDK
configuration, and `docs/architecture/PHASE4-HOT-API.md` for the hot-entry
contract, borrowing rules and examples. The optional `interaction/` MVC
skeleton is documented in `docs/architecture/INTERACTION-LAYER.md`; it is
default OFF and test-only. Host tests cover these layers by default, while
hook/L4D2 tests are registered only when `TEMPLATE_EXT_HOOK_SDK=ON` and the
required SDK files are configured. The optional `template_hot_bench` target is
enabled with `-DTEMPLATE_BUILD_HOT_BENCH=ON`; see `bench/hot/README.md`.

## Async logging

`template_ext::AsyncLog` keeps file I/O off the game thread and implements the
`EventSink` output port. Link the `template_async_log` target when you use it
and read `docs/ASYNC-LOGGING.md` before using it.

```cpp
template_ext::AsyncLog log;
template_ext::AsyncLogConfig cfg;
cfg.path = ".../logs/myext.log";
cfg.queue_size = 8192;
const template_ext::Result<void> started = log.Start(cfg);
if (started)
    log.Info("probe: selected=avx2");
else
{
    // started.error().kind is InvalidArgument or Io; .message has details.
}
...
log.Stop();   // join worker in SDK_OnUnload
```

`Start` returns `Result<void>`; failure does not throw.

Do **not** call global `spdlog::info()` from game-thread code; that is a
synchronous sink and defeats the queue.

When `TEMPLATE_EXT_ENGINE_BINDING=ON`, the composition root also offers
`SourceModLogSink` (`LogMessage`/`LogError` + server console via `ConMsg`,
main-thread drained from a bounded queue) and composes it with `AsyncLog` using
`CompositeSink`. See `docs/HOST-WHEELS.md` for the thread model, level mapping
and `RuntimeOptions` switches (`sourcemod_log`, `console_log`, `log_level`).

## RAII, lifetime, and engine binding

`template_ext/lifetime.hpp` provides `STRICT_LIFETIMEBOUND`,
`STRICT_LIFETIME_CAPTURE_BY_THIS`, `STRICT_NOESCAPE`, `STRICT_NONBLOCKING`, and
`STRICT_NONALLOCATING` (the old `strict/lifetime.hpp` include forwards here).
Callbacks and references captured by long-lived objects are annotated; tests
compile with Clang `-Wfunction-effects`.

The default strict profile already enables lifetime safety, function-effects,
stack-clash/CET, stack protector and per-source `-Wunsafe-buffer-usage`; host
ASan/UBSan now uses `-fno-sanitize-recover=all`, Release non-sanitizer gets
`_FORTIFY_SOURCE=3`, and `-DTEMPLATE_LIFETIME_FULL=ON` opts into Clang 23's
lifetime inference + TU analysis. The full guided tour, real diagnostics and
what not to enable on a release extension are in
[`docs/LLVM23-PLAYBOOK.md`](docs/LLVM23-PLAYBOOK.md).

For rollback and cleanup:

```cpp
auto guard = template_ext::MakeScopeExit([&]() noexcept { rollback(); });
if (!commit()) return;   // rollback() runs at scope exit
guard.Release();         // committed: cleanup does not run
```

`WorkerPool` stops and joins in its destructor, clears queued captures on
`RequestStop()`, rolls back partly-created workers on constructor failure, and
exposes idempotent noexcept `Shutdown()`. `AsyncLog` still joins its worker in
`Stop()`/destructor. Callback boundaries use `IgnoreCaughtException()`.

Engine access goes through `template_ext::EngineBinding`
(`include/template_ext/engine_binding.h`). Only `src/binding/` may include
engine/SDK headers or touch `playerhelpers`/`g_pCVar`/ICvar-style globals;
kernel/platform modules never see them. Enable the optional reference binding
with `-DTEMPLATE_EXT_ENGINE_BINDING=ON` (it installs a SourceMod
`IClientListener` through the public `playerhelpers` interface and reports
`verified=false` with a reason when unavailable). It has no inline hooks or
hand-written offsets; the private `src/binding/build_info.h` build-id helper is
not part of the business include path. See `docs/ENGINE-SAFETY.md`.

`TEMPLATE_EXT_ENGINE_BINDING=ON` also compiles the thin-shell lifecycle bridge
(`TEMPLATE_EXT_SHELL_PLUGIN`, default `template_shell.smx`; the example thin
shell is in `plugins/shell/`) and the SourceMod log/console sink. The ConVar
port is opt-in with `-DTEMPLATE_EXT_CONVAR_BINDING=ON`; it stays default OFF
until `Find/Read/Write/Watch` have been smoke-tested on the target srcds
because the CS2 backend references engine symbols that are only resolved at
runtime. Details, event mapping and limits: `docs/HOST-WHEELS.md`.

`EngineBinding`, `EngineIngress`/`SafetyHookProvider`, the ConVar port and the
log sink are Source engine/HL2SDK-generation-level capabilities (the ConVar port
is keyed by the classic Source 1 `ICvar`/`ConVar` vs Source 2
`ConVarRefAbstract` ABI), not tied to a particular game; L4D2 is only the current reference
adapter/reproduction path. `SourceModConVarBinding` attaches lazily and retries
on the main thread when `g_pCVar` is published after `SDK_OnLoad`.
`SafetyHookProvider` covers only three explicit plain-function signatures:
SDKHooks/SourceHook vtable hooks, payload write-back, and
`SDKHooks_TakeDamage`'s `bypassHooks=true` default (`SH_MCALL` skips the whole
hook chain) are outside its scope — see `docs/ENGINE-INGRESS.md` §4.4.

**Empty-server / `+map` / hibernation smoke-test notes** (details in
`docs/HOST-WHEELS.md`):

- `+map` and empty-server startup may load SourceMod plugins late; a late
  extension cannot match the earlier shell load, and `OnConfigsExecuted` may be
  delayed or not fire at all (a downstream report mentions `sm_internal 1`;
  this is not verified here — check the SourceMod version/game you use).
- With no players / hibernation, frames may not advance (`frames=0`):
  `RequestFrame`, timers and game-frame hooks do not run. Anything that depends
  on a forward/timer/game frame — including the `SourceModLogSink` main-thread
  drain — must not be the only path for startup state or log lines to appear.
- Attach happens before cfg/`AutoExecConfig` execution, so values read in
  `OnShellEngage` may still be defaults. Apply what can be applied immediately,
  keep configuration values behind an idempotent `ApplyConfig()` that re-reads
  current values on every available trigger (`OnConfigsExecuted`, `OnMapStart`,
  cvar change, explicit native), and keep an attach-time snapshot / explicit
  native fallback when no frame or forward runs.
- For tests, enable a map/config (non-empty, non-hibernating server), verify
  frames actually advance (for example a game-frame tick count and drained log
  lines), and separately cover empty-server `+map`, late plugin load and
  `frames=0`/hibernation cases.

The third-party hook wheel (SafetyHook + Zydis, the same libraries used by
`sourcemod-lobby-guard`) is an optional image layer:
`sudo -n -u smdev bash scripts/build-hook-sdk-image.sh` builds
`localhost/sm-cpp-hook-sdk:23` offline from the reference image's SourceMod SDK
sources, then `-DTEMPLATE_EXT_HOOK_SDK=ON` links it only into
`template_binding` (C++23 binding TU). See `containers/hooks/README.md`.

## Build the extension

```bash
# 32-bit L4D2: extension presets read SDK paths from the environment
export SM_SDK_DIR=/path/to/sourcemod
export HL2SDK_DIR=/path/to/hl2sdk-l4d2
cmake --preset extension-l4d2-32
cmake --build --preset extension-l4d2-32 \
  --target template_ext check_glibc check_abi check_package -j

# 64-bit (CS2 SDK layout); the base image is SDK-free, so build/enter the SDK layer
bash scripts/build-sdk-image.sh
podman run --rm -it -v "$PWD:/work" -w /work localhost/sm-cpp-sdk:cs2-64 bash
# inside the SDK image:
export SM_SDK_DIR=/opt/sdk64/sourcemod
export HL2SDK_DIR=/opt/sdk64/hl2sdk
cmake --preset extension-cs2-64
cmake --build --preset extension-cs2-64 \
  --target template_ext check_glibc check_abi check_package -j

# Optional reference EngineBinding variant:
cmake --preset extension-cs2-64-binding
cmake --build --preset extension-cs2-64-binding \
  --target template_ext check_glibc check_abi check_package -j

# Optional ConVar binding (requires the EngineBinding variant above):
cmake --preset extension-cs2-64-binding -DTEMPLATE_EXT_CONVAR_BINDING=ON
```

`check_abi` is the load gate: static libstdc++, no `CXXABI_*`, explicit
`libtier0_srv.so`/`libvstdlib_srv.so`, and GLIBC ceiling. Compiling is not
enough; an extension that fails this gate is rejected by the game server.
See `docs/ABI.md`.

The output is `template.ext.2.l4d2.so` (32-bit i386) with
`-static-libgcc -static-libstdc++` and `--strip-debug`.

`sm exts info` metadata comes from CMake cache variables (`TEMPLATE_EXT_NAME`,
`TEMPLATE_EXT_VERSION`, `TEMPLATE_EXT_AUTHOR`, `TEMPLATE_EXT_URL`,
`TEMPLATE_EXT_DESCRIPTION`, `TEMPLATE_EXT_LOGTAG`, `TEMPLATE_EXT_LICENSE`).
Leaving any field empty or at its template default prints a non-fatal compile
warning from the SDK glue; the URL doubles as the GPL source-location hint.
See `docs/HOST-WHEELS.md`.

## ISA dispatch pattern

- The AVX2 function uses `__attribute__((target("avx2,fma"), noinline))`; the
  rest of the translation unit stays baseline. Do **not** compile the whole
  extension with `-mavx2` (CMake rejects explicit flags; `docs/ISA.md` explains
  distro baselines).
- `DetectCpuFeatures()` reads CPUID.1, CPUID.7 and XCR0 (`xgetbv`) once;
  `DefaultDistanceBatchFn()` caches the selection in a function-local static.
  Hot paths call the cached pointer, never CPUID.
- A scalar implementation must always exist. Add ConVar/env overrides in real
  extensions.

## Formal support (minimum)

| Level | Requirement | Example here |
|---|---|---|
| L0 | contract in `spec/` | `spec/distance.md` |
| L1 | invariant proof for base implementation | `verify_sort.py` (sorting network) |
| L2 | equivalence/invariant proof for the accelerated primitive | `verify_distance.py` |
| L3 | dispatch safety proof | `verify_dispatch.py` |
| L4 | **completeness**: size arithmetic + validity totality + dispatch totality (32/64-bit) | `verify_completeness.py` |

Any ISA-accelerated extension must provide **L1 + L2 + L3 + L4**; a base
implementation must provide **L1 + L4**. The Z3 models are spec-level (not
bit-exact float models) — extend them when the contract needs it.

All checks share `verify/z3_contract.py` (proof/refutation/exit-code harness).
A new primitive only writes its model and `SPEC`; it does not re-implement
solver setup. See `verify/README.md`.

## Vendored wheels

| 库 | 用途 | License |
|---|---|---|
| `radix_heap.h` (iwiwi/radix-heap) | 单调优先队列（Dijkstra） | MIT（见 README） |
| `robin_hood.h` | 哈希表 | MIT |
| `nanobench.h` | 基准 | MIT |
| `ska_sort.hpp` | 通用 radix 排序参考 | BSL-1.0（见 LICENSE） |

See [`third_party/README.md`](third_party/README.md) and
`third_party/manifest.json` for sources, versions, licenses and usage classes;
`python scripts/check_third_party.py` (also a CTest) validates the manifest
against the checked-in directories.

## License

GPL-3.0 (matches the SourceMod/Anne ecosystem). Vendored headers keep their
upstream licenses.

See `verify/README.md` for what Z3 proves and what it does not.


## 扩展自动加载

SourceMod 只有当扩展 `.so` 旁边存在空的 `<name>.autoload` 时才会在启动阶段自动加载扩展；
否则插件可能先加载并报 `Native ... was not found`。

模板默认 `-DTEMPLATE_EXT_AUTOLOAD=ON`，构建后会在输出目录生成 `template.autoload`；
打包时请把扩展 `.so` 与对应 `.autoload` 一起带上。


## Lifetime safety

`clang++-strict` requires **Clang 23** and always enables `-Wlifetime-safety`
(errors). Older compilers fail fast with an explicit message instead of
silently skipping the analysis.

```bash
bash scripts/check-lifetime.sh   # containerized Clang 23 strict build
```

`STRICT_LIFETIME_PERMISSIVE=1` downgrades the known
`-Wlifetime-safety-invalidation` diagnostics for evaluation runs.
`STRICT_UNSAFE_BUFFER=1` additionally opts a TU into `-Wunsafe-buffer-usage`
(the template's own sources already set it per file).


工具链（Clang 23 主门禁、Debian 12 发布）的约定见 [docs/TOOLCHAIN-MATRIX.md](docs/TOOLCHAIN-MATRIX.md)。
