# Standard development image

`containers/dev/Containerfile` defines the reproducible toolchain this template
is developed and tested with. It is a **standard Debian image** built from
pinned packages, not a hand-assembled layer of whatever happened to be on the
machine.

## What is inside

| Component | Version / purpose |
|---|---|
| Base | `debian:12-slim` |
| Clang | 23.1.8 (apt.llvm.org), `clang++-strict`, `lld-23` |
| C++ | C++20, static + shared libstdc++, 32-bit via standard `gcc-multilib` / `g++-multilib` (64-bit Clang + 32-bit libs) |
| Sanitizers | compiler-rt 23: ASan/UBSan, native and `-m32` |
| Build | CMake 3.25, Ninja 1.11, ccache (`/ccache` volume) |
| Formatting/lint | `clang-format-23`, `clang-tidy-23` |
| Formal | Python 3 + Z3 4.8 |
| Degradation | `qemu-user` for `scripts/qemu_matrix.sh` |
| Misc | git, binutils, file, zip/unzip |

The image has **no game SDK**: it is the reusable toolchain. Build a small
game-specific layer on top (`containers/sdk/Containerfile`, tutorial in
`containers/sdk/README.md`), or mount a prebuilt SDK:

```bash
podman run --rm -it \
  -v "$PWD:/work" -w /work \
  -v /path/to/sourcemod:/sdk/sourcemod:ro \
  -v /path/to/hl2sdk:/sdk/hl2sdk:ro \
  ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1 bash
```

The same image is the default for `scripts/dev-shell.sh`,
`scripts/check-lifetime.sh` and the SDK layer.

## Build

```bash
bash scripts/build-dev-image.sh                  # podman (default)
ENGINE=docker bash scripts/build-dev-image.sh    # docker
```

Rebuilds reuse downloaded `.deb` files from `~/.cache/sm-cpp-build/apt`
(override with `SM_CPP_BUILD_CACHE=...`); podman builds also pass `--layers`.
Set `BUILD_NETWORK=host` if the rootless build network is flaky.

## Prebuilt image

Release tags are published to GHCR by `.github/workflows/image.yml`. Each
publish also gets a content-hash tag (`Containerfile` + `clang-strict.sh`),
which CI uses to pull the image instead of rebuilding it:

```bash
docker pull ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1
# or use it directly:
docker run --rm -it -v "$PWD:/work" -w /work \
  ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1 bash
```

The script defaults to the Tsinghua Debian and LLVM mirrors because they are
much faster from mainland China. CI and other regions build the Containerfile
directly (official `deb.debian.org` / `apt.llvm.org` defaults), or pass:

```bash
LLVM_APT_BASE=https://apt.llvm.org/bookworm \
DEBIAN_MIRROR=http://deb.debian.org/debian \
DEBIAN_SECURITY_MIRROR=http://deb.debian.org/debian-security \
  bash scripts/build-dev-image.sh
```

The build runs smoke checks (strict compile, 32-bit link/run, ASan native and
`-m32`, `import z3`) and fails early if the toolchain drifts.

## Use

```bash
bash scripts/dev-shell.sh                    # interactive shell, repo at /work
bash scripts/dev-shell.sh cmake --build build -j4
```

Inside the image the normal workflow applies:

```bash
cmake -S . -B build -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build build -j
ctest --test-dir build --output-on-failure
cmake --build build --target check_isa
cmake --build build --target verify
bash scripts/qemu_matrix.sh build
```

`scripts/check-lifetime.sh` runs the strict profile in this image by default.

## Verified matrix

The image is validated with the template itself:

| Configuration | Result |
|---|---|
| Clang 23 strict, native | 7/7 |
| Clang 23 strict, 32-bit | 7/7 |
| `TEMPLATE_DISABLE_AVX2=ON` | 7/7 + ISA audit PASS |
| ASan+UBSan | 7/7 |
| `check_isa` / `verify` | PASS / 24 checks |
| QEMU `qemu32/Nehalem/Haswell` | PASS (scalar + AVX2 paths) |
| 32-bit extension + `check_package` | ABI/GLIBC/artifact OK |
| 64-bit CS2 extension + `check_package` | ELF64, NEEDED `libtier0.so`/`libsteam_api.so`, GLIBC 2.35 ≤ 2.36（SDK 层） |

## Updating the toolchain

Bump `LLVM_VERSION` in the Containerfile (and the image tag) only together with
`scripts/clang-strict.sh`: the wrapper requires `-Wlifetime-safety`, which is a
Clang 23 feature. CI builds the image from the Containerfile, so a version bump
is reviewed like code.
