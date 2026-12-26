# Hook SDK layer (optional, reference-image sourced)

`sourcemod-lobby-guard` takes the **real third-party wheels** it needs from its
reference image instead of reimplementing them:

- [SafetyHook](https://github.com/cursey/safetyhook) + Zydis for inline/MidHook,
  prebuilt as static 32-bit PIC libraries by
  `containers/dev/Containerfile` from the SourceMod SDK source tree;
- libFuzzer (Clang runtime) for the optional policy fuzz smoke;
- `tl::expected` vendored only as a header.

`containers/hooks/Containerfile` copies that idea for the template:

```text
localhost/bucket-build:dev-http-c23-uv   reference image: supplies
   /opt/sdk/sourcemod/public/safetyhook  SafetyHook + Zydis sources
              │  (offline build: clang -m32/-m64 + clang++ -std=c++23 -m32/-m64 + ar)
              ▼
/opt/sm-cpp-hook-sdk/
  include/safetyhook.hpp, safetyhook/*.hpp, expected.hpp, Zydis.h
  lib/linux32/libsafetyhook.a, libZydis.a
  lib/linux64/libsafetyhook.a, libZydis.a
  share/licenses/...
  BUILD-INFO.txt
              │
              ▼
localhost/sm-cpp-hook-sdk:23 = localhost/sm-cpp-sdk:cs2-64 + the hook SDK
```

The wheel is statically linked only into `template_binding`, which is compiled
as C++23 in that configuration (SafetyHook headers use `std::expected`); the
extension/kernel targets stay C++20 and add no runtime `.so` dependency.

## Build

Both inputs are local images; the build runs offline:

```bash
# 1. template SDK image (contains /opt/sdk64 headers)
bash scripts/build-sdk-image.sh        # -> localhost/sm-cpp-sdk:cs2-64

# 2. hook SDK layer; SOURCE_IMAGE defaults to the lobby-guard reference image
sudo -n -u smdev bash scripts/build-hook-sdk-image.sh
# -> localhost/sm-cpp-hook-sdk:23
```

Override `HOOK_SOURCE_IMAGE`, `BASE_IMAGE`, or `HOOK_SDK_IMAGE` when your
local tags differ. No network is used during the layer build.

## Use

Inside `localhost/sm-cpp-hook-sdk:23`:

```bash
cmake -S . -B build64 -DCMAKE_BUILD_TYPE=Release \
  -DTEMPLATE_ARCH=64 \
  -DSM_SDK_DIR=/opt/sdk64/sourcemod -DHL2SDK_DIR=/opt/sdk64/hl2sdk \
  -DTEMPLATE_EXT_ENGINE_BINDING=ON \
  -DTEMPLATE_EXT_HOOK_SDK=ON
cmake --build build64 --target template_ext check_glibc check_abi check_package -j2
```

`TEMPLATE_EXT_HOOK_SDK=ON` requires `TEMPLATE_EXT_ENGINE_BINDING=ON`. The
configure step fails early with the missing path if the header or the
architecture-specific archives are absent. Only `src/binding/` may include
`<safetyhook.hpp>` / `Zydis.h`; the architecture self-test enforces this.

This layer gives downstream binding code the wheel and link flags. The template
itself ships no inline/MidHook targets or game offsets: add verified gate code
inside `src/binding/` following `sourcemod-lobby-guard`'s `docs/HOOK-SDK.md`
(full rollback on partial install, fail-closed capabilities, RAII `ScopeExit`
restore of per-request state).
