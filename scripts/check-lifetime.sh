#!/bin/bash
# Runs the strict C++20 build with Clang 23 lifetime safety in a container.
#
# Clang 23 is required (-Wlifetime-safety); the wrapper refuses older compilers.
# The dedicated template image is not built yet, so the default is the current
# Clang 23 reference image. Override with IMAGE=... REAL_CXX=... when needed.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
image=${IMAGE:-localhost/bucket-build:dev-http-c23}
real_cxx=${REAL_CXX:-clang++-23}
podman_cmd=${PODMAN_CMD:-podman}
work=$(mktemp -d "${TMPDIR:-/tmp}/template-lifetime.XXXXXX")
chmod 777 "$work"
trap 'rm -rf "$work" || true' EXIT

$podman_cmd run --rm --network none --user 0 \
    -v "$here:/work:ro" -v "$work:/out" \
    -v anne-suite-ccache:/ccache -e CCACHE_DIR=/ccache \
    -e TEMPLATE_STRICT_REAL_CXX="$real_cxx" \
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
