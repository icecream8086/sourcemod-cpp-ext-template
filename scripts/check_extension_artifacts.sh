#!/bin/bash
# Pre-release gate for a SourceMod extension package.
#
# Usage: check_extension_artifacts.sh <ext.so> <arch|auto> <glibc_max> [und_pattern]
#
# Verifies the things that host tests and link-time checks miss:
#   - artifact and <name>.autoload exist (load order)
#   - ELF/GLIBC/NEEDED/static-libstdc++ via check_extension_abi.sh
#   - no unresolved SDKExtension / optional SDK globals
set -euo pipefail

so="${1:?usage: $0 <ext.so> <arch|auto> <glibc_max> [und_pattern]}"
arch="${2:-auto}"
glibc_max="${3:-}"
und_pattern="${4:-}"

[[ -f "$so" ]] || { echo "ARTIFACT FAIL: missing $so" >&2; exit 1; }

here=$(cd "$(dirname "$0")" && pwd)
bash "$here/check_extension_abi.sh" "$so" "$arch" "$glibc_max" "$und_pattern"

base=$(basename "$so")
base=${base%%.*}
autoload="$(dirname "$so")/${base}.autoload"
if [[ ! -f "$autoload" ]]; then
    echo "ARTIFACT FAIL: missing $autoload (SourceMod will load plugins before the extension)" >&2
    exit 1
fi

echo "ARTIFACT: OK ($so + $(basename "$autoload"))"
