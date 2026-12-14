#!/usr/bin/env bash
# Build the standard development/CI image for this template.
#
#   bash scripts/build-dev-image.sh                 # podman
#   ENGINE=docker bash scripts/build-dev-image.sh   # docker
#   IMAGE=localhost/sm-cpp-dev:23 LLVM_VERSION=23 bash scripts/build-dev-image.sh
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
engine=${ENGINE:-podman}
image=${IMAGE:-localhost/sm-cpp-dev:23}
llvm_version=${LLVM_VERSION:-23}
# Local builds default to the fast mainland mirror; CI and other regions can
# pass LLVM_APT_BASE=https://apt.llvm.org/bookworm and DEBIAN_MIRROR=...
llvm_apt_base=${LLVM_APT_BASE:-https://mirrors.tuna.tsinghua.edu.cn/llvm-apt/bookworm}
debian_mirror=${DEBIAN_MIRROR:-http://mirrors.tuna.tsinghua.edu.cn/debian}
debian_security_mirror=${DEBIAN_SECURITY_MIRROR:-http://mirrors.tuna.tsinghua.edu.cn/debian-security}

# Reuse downloaded .debs between rebuilds (LLVM is the expensive part).
cache=${SM_CPP_BUILD_CACHE:-$HOME/.cache/sm-cpp-build}
mkdir -p "$cache/apt"

build_args=(
    --file "$here/containers/dev/Containerfile"
    --build-arg "LLVM_VERSION=${llvm_version}"
    --build-arg "LLVM_APT_BASE=${llvm_apt_base}"
    --build-arg "DEBIAN_MIRROR=${debian_mirror}"
    --build-arg "DEBIAN_SECURITY_MIRROR=${debian_security_mirror}"
    --tag "$image"
    --layers
)

# podman accepts bind mounts on build; docker does not, so only use them there.
if [ "$engine" = "podman" ]; then
    build_args+=(-v "$cache/apt:/var/cache/apt/archives:rw")
fi
if [ "${BUILD_NETWORK:-}" = "host" ]; then
    build_args+=(--network host)
fi

exec "$engine" build "${build_args[@]}" "$here"
