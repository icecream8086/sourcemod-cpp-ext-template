#!/usr/bin/env python3
"""Validate the vendored third-party manifest against third_party/."""
from __future__ import annotations

import json
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
MANIFEST = ROOT / "third_party" / "manifest.json"
USAGES = {"runtime", "test", "bench", "reference"}
REQUIRED = {"name", "version", "commit", "upstream", "license", "usage", "path"}


def fail(message: str) -> int:
    print(f"third-party manifest check failed: {message}", file=sys.stderr)
    return 1


def main() -> int:
    try:
        data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        return fail(f"cannot read {MANIFEST.relative_to(ROOT)}: {exc}")
    if data.get("schema") != 1:
        return fail(f"unsupported schema {data.get('schema')!r}")
    dependencies = data.get("dependencies")
    if not isinstance(dependencies, list) or not dependencies:
        return fail("dependencies must be a non-empty list")

    names: set[str] = set()
    paths: set[Path] = set()
    for index, entry in enumerate(dependencies):
        if not isinstance(entry, dict):
            return fail(f"entry {index} is not an object")
        missing = REQUIRED - set(entry)
        if missing:
            return fail(f"entry {index} is missing fields: {sorted(missing)}")
        name = entry["name"]
        if not isinstance(name, str) or not name or name in names:
            return fail(f"invalid or duplicate dependency name: {name!r}")
        names.add(name)
        if entry["usage"] not in USAGES:
            return fail(f"{name}: usage must be one of {sorted(USAGES)}")
        if not isinstance(entry["license"], str) or not entry["license"].strip():
            return fail(f"{name}: license must be a non-empty string")
        if not isinstance(entry["upstream"], str) or not entry["upstream"].startswith("https://"):
            return fail(f"{name}: upstream must be an https URL")
        path = ROOT / entry["path"]
        if path.parent != ROOT / "third_party" or path.name == "manifest.json":
            return fail(f"{name}: path must point under third_party/: {entry['path']}")
        if not path.is_dir():
            return fail(f"{name}: directory does not exist: {entry['path']}")
        if path in paths:
            return fail(f"{name}: duplicate path {entry['path']}")
        paths.add(path)
        licence_files = [
            item.name
            for item in path.iterdir()
            if item.is_file() and item.name.upper().startswith(("LICENSE", "COPYING"))
        ]
        if not licence_files:
            return fail(f"{name}: no LICENSE/COPYING file under {entry['path']}")

    actual_dirs = {item for item in (ROOT / "third_party").iterdir() if item.is_dir()}
    unlisted = sorted(item.name for item in actual_dirs - paths)
    if unlisted:
        return fail(f"directories missing from manifest: {unlisted}")

    print(f"third-party manifest checks passed ({len(dependencies)} dependencies)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
