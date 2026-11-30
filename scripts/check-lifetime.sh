#!/bin/bash
# Runs the strict C++20 build with clang's experimental lifetime safety on the
# Fedora image (clang 21). The Debian 12 release image (clang 14) does NOT know
# -fexperimental-lifetime-safety; this script exists so that check is not
# silently skipped by the release pipeline.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
image=${IMAGE:-localhost/sm-cc-strict:3}
podman_cmd=${PODMAN_CMD:-podman}
work=$(mktemp -d "${TMPDIR:-/tmp}/template-lifetime.XXXXXX")
chmod 777 "$work"
trap 'rm -rf "$work" || true' EXIT

$podman_cmd run --rm --network none --user 0 \
    -v "$here:/work:ro" -v "$work:/out" \
    -v anne-suite-ccache:/ccache -e CCACHE_DIR=/ccache \
    -e STRICT_REQUIRE_LIFETIME=1 \
    "$image" \
    bash -c '
        cmake -S /work -B /out/build -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_TOOLCHAIN_FILE=/work/cmake/toolchains/clang-strict.cmake \
            -DTEMPLATE_BUILD_EXTENSION=OFF \
            -DCMAKE_CXX_COMPILER_LAUNCHER=ccache >/out/cmake.log 2>&1
        cmake --build /out/build -j2 >/out/build.log 2>&1
        ctest --test-dir /out/build --output-on-failure
    '
