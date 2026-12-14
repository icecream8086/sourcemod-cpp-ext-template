#!/usr/bin/env bash
# Build the example game-SDK image on top of the standard template image.
#
#   bash scripts/build-sdk-image.sh
#   # -> localhost/sm-cpp-sdk:cs2-64
#
# The SDK layer is optional and game-specific: keep the base image lean and
# add only the one game you target. See containers/sdk/README.md.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
engine=${ENGINE:-podman}
base=${BASE_IMAGE:-ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1}
image=${SDK_IMAGE:-localhost/sm-cpp-sdk:cs2-64}
github_proxy=${GITHUB_PROXY-https://ghfast.top/}
network_args=()
if [ "${BUILD_NETWORK:-}" = "host" ]; then
    network_args=(--network host)
fi

exec "$engine" build \
    --file "$here/containers/sdk/Containerfile" \
    --build-arg "BASE_IMAGE=${base}" \
    --build-arg "GITHUB_PROXY=${github_proxy}" \
    "${network_args[@]}" \
    --layers \
    --tag "$image" \
    "$here"
