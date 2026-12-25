#!/bin/bash
# Reject direct hardcoded engine offsets / pointer arithmetic. Engine data must
# go through gamedata + build_info.h and fail closed on unknown builds.
set -euo pipefail
cd "$(dirname "$0")/.."

status=0
if grep -RInE 'reinterpret_cast<[^>]+>[[:space:]]*\([[:space:]]*[A-Za-z_][A-Za-z0-9_]*[[:space:]]*\+[[:space:]]*0x[0-9a-fA-F]{4,}' src include 2>/dev/null; then
    echo "ENGINE-ACCESS FAIL: hardcoded module offset used in pointer arithmetic" >&2
    status=1
fi
if grep -RInE 'constexpr[^;]*(Vaddr|GlobalOffset|EntityListOffset)[^;]*0x[0-9a-fA-F]{4,}' src include 2>/dev/null; then
    echo "ENGINE-ACCESS FAIL: hardcoded engine address constant" >&2
    status=1
fi
if grep -RIn 'dl_iterate_phdr' src include 2>/dev/null | grep -v 'src/binding/build_info.h' >/dev/null; then
    echo "ENGINE-ACCESS FAIL: raw dl_iterate_phdr is only allowed in src/binding/build_info.h" >&2
    status=1
fi
if [[ $status -eq 0 ]]; then
    echo "ENGINE-ACCESS: OK"
fi
exit $status
