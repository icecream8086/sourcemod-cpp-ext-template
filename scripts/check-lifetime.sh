#!/bin/bash
# Runs the strict C++20 build with Clang 23 lifetime safety in the standard
# development image (containers/dev/Containerfile).
#
# The image ships clang++-strict; the script still installs the repository copy
# so the wrapper under test is always the one in this checkout. Override with
# IMAGE=... when running against another Clang 23 image.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
image=${IMAGE:-ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1}
podman_cmd=${PODMAN_CMD:-podman}
work=$(mktemp -d "${TMPDIR:-/tmp}/template-lifetime.XXXXXX")
chmod 777 "$work"
trap 'rm -rf "$work" || true' EXIT

$podman_cmd run --rm --network none --user 0 \
    -v "$here:/work:ro" -v "$work:/out" \
    -v sm-cpp-ccache:/ccache -e CCACHE_DIR=/ccache \
    "$image" \
    bash -c '
        install -m0755 /work/scripts/clang-strict.sh /usr/local/bin/clang++-strict
        cmake -S /work -B /out/build -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_TOOLCHAIN_FILE=/work/cmake/toolchains/clang-strict.cmake \
            -DTEMPLATE_BUILD_EXTENSION=OFF \
            -DCMAKE_CXX_COMPILER_LAUNCHER=ccache >/out/cmake.log 2>&1
        cmake --build /out/build -j2 >/out/build.log 2>&1
        ctest --test-dir /out/build --output-on-failure
    '
