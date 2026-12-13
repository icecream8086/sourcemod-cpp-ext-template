#!/usr/bin/env bash
# clang++-strict equivalent for CI / machines without a preinstalled wrapper.
# Install as `clang++-strict` in PATH, or point CMAKE_CXX_COMPILER at this file.
#
# Requires Clang 23: lifetime safety is `-Wlifetime-safety`; older compilers
# fail fast instead of silently skipping the check.
set -euo pipefail

CXX="${TEMPLATE_STRICT_REAL_CXX:-}"
if [ -z "$CXX" ]; then
    if command -v clang++-23 >/dev/null 2>&1; then
        CXX=clang++-23
    else
        CXX=clang++
    fi
fi

FLAGS=(-std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
       -Wnon-virtual-dtor -Woverloaded-virtual
       -Wdangling -Wdangling-gsl -Wreturn-stack-address
       -Warray-bounds -Warray-bounds-pointer-arithmetic
       -Wconditional-uninitialized
       -D_GLIBCXX_ASSERTIONS -fstack-protector-strong
       -fstrict-flex-arrays=3
       -Werror)
# The template's own sources are span-safe; opt in explicitly for modules that
# still contain legacy C arrays/pointer arithmetic.
if [ "${STRICT_UNSAFE_BUFFER:-0}" = "1" ]; then
    FLAGS+=(-Wunsafe-buffer-usage)
fi
if [ "${STRICT_NO_WERROR:-0}" = "1" ]; then
    FILTERED=()
    for flag in "${FLAGS[@]}"; do
        [ "$flag" = "-Werror" ] || FILTERED+=("$flag")
    done
    FLAGS=("${FILTERED[@]}")
fi

# Clang 23 is the supported compiler: lifetime safety is a first-class warning.
# Set STRICT_LIFETIME_PERMISSIVE=1 to evaluate the analysis without failing on
# the known legacy -Wlifetime-safety-invalidation diagnostics.
if ! printf 'int main(){return 0;}\n' | \
     "$CXX" -x c++ -std=c++20 -Wlifetime-safety -Werror -fsyntax-only - \
            >/dev/null 2>&1; then
    echo "clang-strict: $($CXX --version | head -1)" >&2
    echo "clang-strict: this compiler does not support -Wlifetime-safety; Clang 23 is required" >&2
    echo "clang-strict: set TEMPLATE_STRICT_REAL_CXX=clang++-23 or install clang++-23" >&2
    exit 1
fi
if [ "${STRICT_LIFETIME_PERMISSIVE:-0}" = "1" ]; then
    FLAGS+=(-Wlifetime-safety-permissive)
else
    FLAGS+=(-Wlifetime-safety)
fi

exec "$CXX" "${FLAGS[@]}" "$@"
