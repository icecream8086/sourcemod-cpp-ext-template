# L4D2 reference binding tests

Reference adaptation of the L4D2 Linux 32-bit (`i386`) server to the generic
`EngineIngress` / `IngressRuntime` / `SafetyHookProvider` facilities. The core
(`include/template_ext/engine_ingress.h`, `src/runtime/**`, `template_protocol`,
`template_ingress`) remains game-agnostic; L4D2-specific data and rules live
under `src/binding/l4d2/`, `gamedata/template.ext.l4d2.txt` and `tests/`.

## Selected hook point: `CBaseEntity::TakeDamage`

- SourceMod 1.12 / HL2SDK L4D2 headers declare
  `virtual int OnTakeDamage(const CTakeDamageInfo&)` and
  `void TakeDamage(const CTakeDamageInfo&)` (`TakeDamage` is non-virtual, void).
- SourceMod 1.12 gamedata contains `"CBaseEntity::TakeDamage"`, library
  `"server"`, and the Linux symbol
  `"@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo"`. The minimal shipped
  gamedata retains the parsed/validated vtable provenance offsets but no
  BuildID or server address.
- A real L4D2 32-bit `server_srv.so` keeps the function in local `.symtab`
  (not `.dynsym`), so resolution must parse `.symtab`; stripped binaries fail
  closed rather than falling back to byte signatures or `dlsym`.
- On Linux i386 the C++ member ABI passes `this` as the first stack argument
  and `info` second, matching the typed free-function pointer signature
  `void(const void*, const void*)`. `OnTakeDamage` is virtual and would need a
  live `CBaseEntity`/vtable instance, so it is not the reference hook point.

## ABI, typed provider and payload

`TakeDamage(this, info)` matches `TypedInlineVoidPtrPtrSignature`. The provider
forwards pointer arguments unchanged to the original trampoline but never
stores pointers in `IngressEvent`: events carry `arg_count == 0`, zero args,
`data_size == 0`, plus token, kind `event_kinds::Damage` (7), mode `Intercept`,
source and per-install sequence.

| Verdict | Original runs? | Result |
|---|---|---|
| `Ignore` | yes | none (void) |
| `Override` | yes (side effects happen) | no return value to replace; `verdict.result` ignored |
| `Supercede` | no | none (original damage application skipped) |
| sink Error / exception / unknown decision | yes | fail closed as `Ignore` |

This hook is a session/token-gated synchronous veto point (allow or cancel
`TakeDamage`), not a damage-payload adapter. Reading entity index or damage
scalars would require a separately validated `CTakeDamageInfo` layout
projection, which is intentionally out of scope. `OnTakeDamage` vtable hooking
is also not implemented.

## API (`src/binding/l4d2/`)

- `l4d2_gamedata.h/.cpp`: fail-closed KeyValues parser for the L4D2 gamedata
  subset (`ParseL4D2Gamedata`, `LoadL4D2GamedataFile`, `FindL4D2Signature`).
  Requires root `Games`, exactly one `left4dead2` block, non-empty `Signatures`,
  `library`, a Linux `@`-symbol and numeric uint32 offsets; rejects unknown
  sections/keys, duplicates, malformed numbers, non-Linux entries and invalid
  symbols.
- `l4d2_elf.h/.cpp`: read-only ELF32 little-endian x86 parser; extracts the GNU
  BuildID from `SHT_NOTE` and resolves one defined `STT_FUNC` symbol from
  `.symtab` with bounds checks. It does not load libraries or execute code.
- `l4d2_reference.h/.cpp`: `NormalizeL4D2ExpectedBuildId` (exact 40-hex,
  lowercase output, placeholder/illegal values rejected), typed
  `BuildId`/module checks, injectable `L4D2Environment`, and
  `PrepareL4D2TakeDamageHook` / `MakeL4D2TakeDamageRuntime` /
  `MakeL4D2TakeDamageInstallRequest`. Preparation validates in order: platform
  (Linux i386 only) -> expected BuildID syntax -> gamedata signature/library/
  symbol -> loaded `server_srv.so` BuildID -> exact BuildID match ->
  `.symtab` symbol resolution -> readable/executable mapping -> provider
  creation. Every failure leaves no hook, sink or claimed slot.
- A valid plan holds a typed provider and target address; the hook is not
  patched until the caller installs it on the `IngressRuntime`. The expected
  BuildID is always supplied by the caller; no BuildID/address is embedded in
  the repository or library. The standalone reference library is never linked
  into `template_ext` or `template_runtime`.

## Tests and build

```bash
cmake -S . -B build-hook -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DCMAKE_BUILD_TYPE=Release -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DTEMPLATE_EXT_HOOK_SDK=ON -DTEMPLATE_HOOK_SDK_DIR=<hook-sdk-dir> \
  -DBUILD_TESTING=ON -DTEMPLATE_BUILD_BENCH=OFF
cmake --build build-hook --target l4d2_reference_data_tests l4d2_take_damage_reference_tests -j
ctest --test-dir build-hook -R 'l4d2_reference|l4d2_take_damage' --output-on-failure
```

`test_l4d2_reference_data.cpp` covers gamedata parsing/validation, ELF32
BuildID and `.symtab` resolution, identifier/path/typed value contracts and
fail-closed environment/provider paths using synthetic fixtures. Host-independent
tests run on x86_64 and i386; preparation/hook tests require Linux i386 and are
skipped or fail closed with `Permission` elsewhere. `test_l4d2_take_damage_reference.cpp`
covers the TakeDamage preparation and runtime wiring on fixtures.

## Limits

- Reference path only on Linux i386; other platforms fail closed before touching
  the environment. Windows/non-x86 is unsupported.
- No `OnTakeDamage` vtable hook, no `CTakeDamageInfo` payload projection, no
  byte-signature fallback and no dynamic symbol fallback.
- Requires a matching caller-supplied BuildID and readable `.symtab`; unknown
  builds, mismatched modules and stripped binaries are rejected.
- Tests use fixtures/synthetic environments; they do not claim a real server
  was run. Inline-hook tests require a non-sanitizer build. No concurrent
  thread-safety or performance guarantee is provided.
