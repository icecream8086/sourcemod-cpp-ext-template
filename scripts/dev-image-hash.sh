#!/usr/bin/env bash
# Print the content hash that identifies the standard development/CI image.
#
# Both image.yml (publish) and ensure-dev-image (pull/build fallback) use this
# script so the tag is derived from one source of truth. Keep the file names
# relative to the repository root so the hash stays stable across machines.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
sha256sum containers/dev/Containerfile scripts/clang-strict.sh \
    | sha256sum | cut -c1-16
