#!/bin/bash
# Reject native string buffers cast directly from params[N].
# SourcePawn passes a local address; use template_ext::NativeString().
set -euo pipefail
cd "$(dirname "$0")/.."
if grep -nE 'reinterpret_cast<char\s*\*>\s*\(\s*params\[' src include 2>/dev/null; then
    echo "NATIVE-ABI FAIL: use LocalToPhysAddr / NativeString" >&2
    exit 1
fi
echo "NATIVE-ABI: OK"
