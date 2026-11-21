#!/usr/bin/env bash
# Post-link ABI gate for SourceMod extensions.
#
# Usage: check_extension_abi.sh <extension.so> [arch|auto] [glibc_max]
#   arch:       32 | 64 | auto (default: auto)
#   glibc_max:  e.g. 2.31 (optional)
#
# Fails when the artifact would be rejected by the game server boot:
#   - wrong ELF class
#   - dynamically linked libstdc++ (brings build-host CXXABI into the game)
#   - missing engine-provided tier0/vstdlib NEEDED entries
#   - GLIBC symbol version above the target ceiling
set -euo pipefail

so="${1:?usage: $0 <extension.so> [arch|auto] [glibc_max]}"
arch="${2:-auto}"
glibc_max="${3:-}"

fail() { printf 'ABI FAIL: %s\n' "$*" >&2; exit 1; }
note() { printf 'ABI: %s\n' "$*"; }

[[ -f "$so" ]] || fail "no such file: $so"

file_info="$(file -b "$so")"
note "file: $file_info"
case "$arch" in
    32)
        [[ "$file_info" == *"ELF 32-bit"* ]] || fail "expected ELF 32-bit, got: $file_info"
        ;;
    64)
        [[ "$file_info" == *"ELF 64-bit"* ]] || fail "expected ELF 64-bit, got: $file_info"
        ;;
    auto) ;;
    *) fail "arch must be 32, 64 or auto (got '$arch')" ;;
esac

needed="$(readelf -d "$so" | awk '/NEEDED/ { gsub(/[][]/, "", $5); print $5 }')"
note "NEEDED: $(printf '%s ' $needed)"

if grep -qx 'libstdc++.so.6' <<<"$needed"; then
    fail "dynamic libstdc++.so.6; rebuild with -static-libstdc++ (install libstdc++-static for 32-bit)"
fi
if grep -qx 'libgcc_s.so.1' <<<"$needed" && [[ "$arch" == "32" ]]; then
    : # harmless, libgcc_s is usually available; keep explicit for visibility
fi

for required in libtier0_srv.so libvstdlib_srv.so; do
    grep -qx "$required" <<<"$needed" ||
        fail "missing NEEDED $required (link ${required%.so} from the game SDK)"
done

if [[ -n "$glibc_max" ]]; then
    while read -r version; do
        [[ -n "$version" ]] || continue
        highest="$(printf '%s\n%s\n' "$glibc_max" "${version#GLIBC_}" | sort -V | tail -1)"
        if [[ "$highest" == "${version#GLIBC_}" && "$highest" != "$glibc_max" ]]; then
            fail "GLIBC symbol $version exceeds ceiling $glibc_max"
        fi
    done < <(readelf --version-info "$so" | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)+' | sort -u)
fi

# A statically linked C++ runtime should not expose undefined CXXABI symbols.
if readelf --version-info "$so" | grep -q 'CXXABI_'; then
    fail "CXXABI version symbols present; expected static libstdc++ (no libstdc++.so.6)"
fi

note "OK"
