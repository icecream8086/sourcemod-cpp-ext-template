# Hook SDK layer (optional, reference-image sourced)

`sourcemod-lobby-guard` takes the **real third-party wheels** it needs from its
reference image instead of reimplementing them:

- [SafetyHook](https://github.com/cursey/safetyhook) + Zydis for inline/MidHook,
  prebuilt as static 32-bit PIC libraries by
  `containers/dev/Containerfile` from the SourceMod SDK source tree;
- libFuzzer (Clang runtime) for the optional policy fuzz smoke;
- `tl::expected` vendored only as a header.

`containers/hooks/Containerfile` copies that idea for the template:

```mermaid
flowchart TD
    ref["localhost/bucket-build:dev-http-c23-uv<br/>reference image：/opt/sdk/sourcemod/public/safetyhook 提供 SafetyHook + Zydis 源码"]
    build["离线构建：clang -m32/-m64 + clang++ -std=c++23 -m32/-m64 + ar"]
    wheel["/opt/sm-cpp-hook-sdk/<br/>include：safetyhook.hpp、safetyhook 头文件、expected.hpp、Zydis.h<br/>lib/linux32、lib/linux64 静态库<br/>share/licenses、BUILD-INFO.txt"]
    image["localhost/sm-cpp-hook-sdk:23<br/>= localhost/sm-cpp-sdk:cs2-64 + hook SDK"]
    ref --> build
    build --> wheel
    wheel --> image
```

The wheel is a standalone static asset exposed as the `template_hook_sdk`
`INTERFACE` target. Hook-enabled binding targets are compiled as C++23
(SafetyHook headers use `std::expected`); the extension and kernel targets stay
C++20 and add no runtime `.so` dependency.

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
export SM_SDK_DIR=/opt/sdk64/sourcemod
export HL2SDK_DIR=/opt/sdk64/hl2sdk
cmake --preset extension-cs2-64-binding -DTEMPLATE_EXT_HOOK_SDK=ON
cmake --build --preset extension-cs2-64-binding \
  --target template_ext check_glibc check_abi check_package -j2
```

`TEMPLATE_EXT_HOOK_SDK=ON` does not require `TEMPLATE_EXT_ENGINE_BINDING=ON` or
`TEMPLATE_BUILD_EXTENSION=ON`. The configure step fails early when the header or
the architecture-specific archives are absent. Only `src/binding/` may include
`<safetyhook.hpp>` / `Zydis.h`; the standalone test fixture is the explicit
exception and the architecture self-test enforces this boundary.

With the asset available, CMake adds:

- `template_hook_sdk` — the `INTERFACE` include/link asset;
- `template_ingress_safetyhook` — the C++23 typed inline provider for
  `uint64_t(uint64_t,uint64_t)`, `uint32_t(uint32_t,uint32_t)` and
  `void(const void*,const void*)` signatures;
- `template_l4d2_reference` — the optional Linux i386 reference binding using
  gamedata, a caller-supplied BuildID and ELF `.symtab` validation; it is never
  linked into `template_ext` or `template_runtime`;
- the optional `template_binding_fixture` test consumer plus its smoke test.

The template ships no game offsets or automatic production hook wiring.
Verified gate code belongs in `src/binding/`, with rollback on partial install,
fail-closed capabilities and RAII cleanup. See `docs/ENGINE-INGRESS.md` for the
provider API, reference-binding flow, support matrix and remaining limits.
