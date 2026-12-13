#!/usr/bin/env bash
# Open the standard development shell for this template.
#
# The repository is mounted at /work, the ccache volume is shared between runs,
# and the image already contains clang++-strict (Clang 23), Ninja, 32-bit
# multilib, sanitizer runtimes, z3 and qemu-user.
#
#   bash scripts/dev-shell.sh
#   bash scripts/dev-shell.sh cmake --build build -j4
#   IMAGE=localhost/sm-cpp-dev:23 ENGINE=docker bash scripts/dev-shell.sh
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
engine=${ENGINE:-podman}
image=${IMAGE:-ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1}
ccache_volume=${CCACHE_VOLUME:-sm-cpp-ccache}

if [ "$#" -eq 0 ]; then
    set -- bash
fi

tty_args=()
if [ -t 0 ] && [ -t 1 ]; then
    tty_args=(-it)
fi

exec "$engine" run --rm "${tty_args[@]}" \
    --volume "$here:/work" \
    --volume "${ccache_volume}:/ccache" \
    --workdir /work \
    "$image" "$@"
