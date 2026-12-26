#!/usr/bin/env bash
# Build the optional hook-SDK image layer for the template.
#
# Run as the ordinary rootless build account, e.g.:
#   sudo -n -u smdev bash scripts/build-hook-sdk-image.sh
#
# SOURCE_IMAGE supplies the SourceMod SDK's SafetyHook/Zydis sources
# (/opt/sdk/sourcemod/public/safetyhook). The reference lobby-guard image is
# localhost/bucket-build:dev-http-c23-uv; no network is used.
#
# BASE_IMAGE is the template SDK image that receives /opt/sm-cpp-hook-sdk.
# Build sm-cpp-sdk:cs2-64 first with scripts/build-sdk-image.sh.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
engine=${ENGINE:-podman}
source_image=${HOOK_SOURCE_IMAGE:-localhost/bucket-build:dev-http-c23-uv}
base_image=${BASE_IMAGE:-localhost/sm-cpp-sdk:cs2-64}
image=${HOOK_SDK_IMAGE:-localhost/sm-cpp-hook-sdk:23}

echo "== image:   $image"
echo "== source:  $source_image"
echo "== base:    $base_image"

# Both inputs are local images and the hook SDK build is fully offline.
exec "$engine" build \
    --network none \
    --layers \
    --build-arg "SOURCE_IMAGE=$source_image" \
    --build-arg "BASE_IMAGE=$base_image" \
    -t "$image" \
    -f "$here/containers/hooks/Containerfile" \
    "$here"
