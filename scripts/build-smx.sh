#!/usr/bin/env bash
# Build a pure SourcePawn .smx plugin with the pinned SourceMod 1.12 compiler.
#
#   bash scripts/build-smx.sh [plugins/hello.sp] [dist/plugins/hello.smx]
#
# Override the pinned compiler archive with SM_ARCHIVE_URL / SM_ARCHIVE_SHA256
# and the cache location with SM_COMPILER_CACHE. The .smx output is
# platform-independent; do not commit it to git.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
source_file=${1:-"$here/plugins/hello.sp"}
output=${2:-"$here/dist/plugins/$(basename "${source_file%.sp}").smx"}

archive_url=${SM_ARCHIVE_URL:-"https://sm.alliedmods.net/smdrop/1.12/sourcemod-1.12.0-git7268-linux.tar.gz"}
archive_sha=${SM_ARCHIVE_SHA256:-"cddbf9f07df9d25d11359ea81694c3b823e9a83d67bbbb3270fb40bfcf43d9ff"}
cache=${SM_COMPILER_CACHE:-"$here/.cache/sourcemod-1.12.0-git7268"}
compiler="$cache/addons/sourcemod/scripting/spcomp64"
include_dir="$cache/addons/sourcemod/scripting/include"

if [[ ! -x "$compiler" || ! -f "$include_dir/sourcemod.inc" ]]; then
    mkdir -p "$cache"
    archive=$(mktemp "${TMPDIR:-/tmp}/sourcemod-smx.XXXXXX.tar.gz")
    trap 'rm -f "$archive"' EXIT
    echo "== downloading pinned SourceMod compiler: $archive_url"
    curl -fsSL "$archive_url" -o "$archive"
    actual_sha=$(sha256sum "$archive" | awk '{print $1}')
    if [[ "$actual_sha" != "$archive_sha" ]]; then
        echo "SourceMod compiler archive checksum mismatch: expected $archive_sha got $actual_sha" >&2
        exit 1
    fi
    tar -xzf "$archive" -C "$cache" \
        addons/sourcemod/scripting/spcomp64 \
        addons/sourcemod/scripting/include
fi

[[ -f "$source_file" ]] || {
    echo "missing SourcePawn plugin source: $source_file" >&2
    exit 1
}
mkdir -p "$(dirname "$output")"
"$compiler" -i"$include_dir" -o"$output" "$source_file"
echo "== .smx plugin: $output"
ls -l "$output"
