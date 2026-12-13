# Game SDK layer (optional)

The standard image (`containers/dev/Containerfile`, tag `sm-cpp-dev:23`) is
**SDK-free**: it is the Clang 23 toolchain, 32-bit support, sanitizers, gtest,
Z3 and QEMU. Game SDKs are large, versioned per game, and most projects target
only one game — so they belong in a derived image, not in the base.

```text
sm-cpp-dev:23            toolchain only            (~950 MB)
  └── sm-cpp-sdk:cs2-64  + SourceMod/hl2sdk-cs2    (+146 MB)
```

## 1. Build the base image

```bash
bash scripts/build-dev-image.sh
```

## 2. Build the example SDK image

`containers/sdk/Containerfile` layers a pinned SourceMod 1.12 source tree,
sourcepawn, amtl and `hl2sdk-cs2` under `/opt/sdk64`:

```bash
bash scripts/build-sdk-image.sh
# -> localhost/sm-cpp-sdk:cs2-64
```

All four tarballs are pinned by commit and verified with SHA256. `GITHUB_PROXY`
defaults to `https://ghfast.top/` for local builds; pass `GITHUB_PROXY=` to use
GitHub directly.

## 3. Build the extension

```bash
podman run --rm -it -v "$PWD:/work" -w /work localhost/sm-cpp-sdk:cs2-64 bash
# inside the image:
cmake -S . -B build64 -DTEMPLATE_ARCH=64 \
  -DSM_SDK_DIR=/opt/sdk64/sourcemod \
  -DHL2SDK_DIR=/opt/sdk64/hl2sdk \
  -DTEMPLATE_GLIBC_MAX=2.36
cmake --build build64 --target template_ext check_glibc check_abi check_package
```

Output: `template.ext.2.cs2.so` + `template.autoload`.

## 4. Adapt it for your game (L4D2 example)

Copy `containers/sdk/Containerfile` and swap the SDK pieces. For 32-bit L4D2
you need `hl2sdk-l4d2` instead of `hl2sdk-cs2`; the SourceMod/sourcepawn/amtl
tarballs are the same:

```dockerfile
ARG HL2SDK_COMMIT=<hl2sdk-l4d2 commit>
ARG HL2SDK_SHA256=<sha256>
# URL: https://github.com/alliedmodders/hl2sdk/archive/${HL2SDK_COMMIT}.tar.gz
# extract to /opt/sdk32/hl2sdk
```

Then build with the same base:

```bash
podman build -f containers/sdk/Containerfile.l4d2 \
  -t localhost/sm-cpp-sdk:l4d2-32 .
```

and configure:

```bash
cmake -S . -B build32 -DTEMPLATE_ARCH=32 \
  -DSM_SDK_DIR=/opt/sdk32/sourcemod \
  -DHL2SDK_DIR=/opt/sdk32/hl2sdk \
  -DTEMPLATE_GLIBC_MAX=2.31
```

Pin the commit and record its SHA256 in your copy — do not float a branch.

## 5. Or mount a prebuilt SDK

If you already have a SourceMod/HL2SDK tree, skip the SDK image entirely:

```bash
podman run --rm -it -v "$PWD:/work" -w /work \
  -v /path/to/sourcemod:/sdk/sourcemod:ro \
  -v /path/to/hl2sdk:/sdk/hl2sdk:ro \
  ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1 bash
```

## CI

A project that ships an extension can build its SDK image in CI (layer cache
makes it cheap) and run the extension gates there. The template's own CI does
exactly that for the example CS2 image; projects targeting another game swap
the Containerfile/URLs.
