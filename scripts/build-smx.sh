#!/usr/bin/env bash
# Compatibility wrapper; the manifest-driven implementation lives in smx_tool.py.
#   bash scripts/build-smx.sh plugins/hello [dist/plugins]
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
exec python3 "$here/scripts/smx_tool.py" build "$@"
