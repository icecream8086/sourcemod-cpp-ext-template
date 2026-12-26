#!/usr/bin/env python3
"""Build and package pure SourcePawn .smx plugins from plugin.json manifests.

The workflow never hard-codes a game directory. A plugin manifest declares its
compiler pin, source, .smx name, package name and community-style layout.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_URL = (
    "https://sm.alliedmods.net/smdrop/1.12/"
    "sourcemod-1.12.0-git7268-linux.tar.gz"
)
DEFAULT_SHA = "cddbf9f07df9d25d11359ea81694c3b823e9a83d67bbbb3270fb40bfcf43d9ff"


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"smx_tool: {message}")


def load_plugin(path: str | Path) -> tuple[Path, dict]:
    p = Path(path).resolve()
    if p.is_dir():
        p = p / "plugin.json"
    if not p.is_file():
        fail(f"plugin manifest not found: {p}")
    try:
        data = json.loads(p.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        fail(f"invalid JSON in {p}: {exc}")
    for key in ("source", "smx", "artifact", "package"):
        if key not in data:
            fail(f"{p} is missing required key: {key}")
    pkg = data["package"]
    for key in ("artifact", "name", "smx_destination"):
        if key not in pkg:
            fail(f"{p} package is missing required key: {key}")
    return p.parent, data


def safe_relative(value: str) -> Path:
    out = Path(value)
    if out.is_absolute() or ".." in out.parts or not out.parts:
        fail(f"unsafe relative path in manifest: {value!r}")
    return out


def compiler_config(data: dict) -> tuple[str, str, str]:
    compiler = data.get("compiler", {})
    url = compiler.get("archive_url", DEFAULT_URL)
    sha = str(compiler.get("archive_sha256", DEFAULT_SHA)).lower()
    cache = Path(
        os.environ.get(
            "SM_COMPILER_CACHE",
            str(ROOT / ".cache" / "sourcemod-compiler" / sha[:16]),
        )
    )
    return url, sha, str(cache)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def ensure_compiler(data: dict) -> tuple[Path, Path]:
    url, expected, cache_name = compiler_config(data)
    cache = Path(cache_name)
    compiler = cache / "addons/sourcemod/scripting/spcomp64"
    includes = cache / "addons/sourcemod/scripting/include"
    if compiler.is_file() and os.access(compiler, os.X_OK) and (includes / "sourcemod.inc").is_file():
        return compiler, includes

    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(suffix=".tar.gz", delete=False) as handle:
        archive = Path(handle.name)
    try:
        print(f"== downloading pinned SourceMod compiler: {url}")
        # SourceMod's CDN rejects Python's default urllib user agent (403);
        # use a curl-compatible request header just like the old bash script.
        request = urllib.request.Request(
            url, headers={"User-Agent": "curl/8.5.0", "Accept": "*/*"}
        )
        with urllib.request.urlopen(request) as response, archive.open("wb") as output:
            shutil.copyfileobj(response, output)
        actual = sha256_file(archive)
        if actual != expected:
            fail(f"compiler archive checksum mismatch: expected {expected}, got {actual}")
        with tarfile.open(archive, "r:gz") as tar:
            members = [
                m
                for m in tar.getmembers()
                if m.name == "addons/sourcemod/scripting/spcomp64"
                or m.name.startswith("addons/sourcemod/scripting/include/")
            ]
            if not members:
                fail("compiler archive did not contain spcomp64/include")
            if sys.version_info >= (3, 12):
                tar.extractall(cache, members=members, filter="data")
            else:
                tar.extractall(cache, members=members)
        compiler.chmod(compiler.stat().st_mode | 0o111)
    finally:
        archive.unlink(missing_ok=True)
    if not (includes / "sourcemod.inc").is_file():
        fail(f"sourcemod include missing after extraction: {includes}")
    return compiler, includes


def cmd_describe(args: argparse.Namespace) -> None:
    _, data = load_plugin(args.plugin_dir)
    pkg = data["package"]
    print(f"smx={data['smx']}")
    print(f"artifact={data['artifact']}")
    print(f"package_artifact={pkg['artifact']}")
    print(f"package_file={pkg['name']}.zip")


def cmd_build(args: argparse.Namespace) -> None:
    plugin_dir, data = load_plugin(args.plugin_dir)
    source = plugin_dir / safe_relative(data["source"])
    if not source.is_file():
        fail(f"missing SourcePawn plugin source: {source}")
    compiler, includes = ensure_compiler(data)
    out_dir = Path(args.output_dir).resolve() if args.output_dir else ROOT / "dist/plugins"
    out_dir.mkdir(parents=True, exist_ok=True)
    smx = out_dir / safe_relative(data["smx"])
    subprocess.run(
        [str(compiler), f"-i{includes}", f"-o{smx}", str(source)],
        check=True,
    )
    print(f"== .smx plugin: {smx}")
    print(f"{smx.stat().st_size} {smx}")


def copy_package_inputs(plugin_dir: Path, pkg: dict, staging: Path) -> None:
    for source_name, destination_name in pkg.get("files", {}).items():
        src = plugin_dir / safe_relative(source_name)
        dst = staging / safe_relative(destination_name)
        if src.is_dir():
            shutil.copytree(src, dst, dirs_exist_ok=True)
        elif src.is_file():
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
        else:
            fail(f"missing package input: {src}")
    static_root = pkg.get("static_root")
    if static_root:
        src = plugin_dir / safe_relative(static_root)
        if not src.is_dir():
            fail(f"missing package static_root: {src}")
        shutil.copytree(src, staging, dirs_exist_ok=True)


def cmd_package(args: argparse.Namespace) -> None:
    plugin_dir, data = load_plugin(args.plugin_dir)
    pkg = data["package"]
    smx = Path(args.smx).resolve()
    if not smx.is_file():
        fail(f"missing built .smx: {smx}")
    out_dir = Path(args.output_dir).resolve() if args.output_dir else ROOT / "dist/packages"
    out_dir.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix=".smx-package-", dir=out_dir))
    try:
        copy_package_inputs(plugin_dir, pkg, staging)
        destination = staging / safe_relative(pkg["smx_destination"])
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(smx, destination)
        zip_path = out_dir / f"{pkg['name']}.zip"
        with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for file_path in sorted(staging.rglob("*")):
                if file_path.is_file():
                    zf.write(file_path, file_path.relative_to(staging).as_posix())
        digest = sha256_file(zip_path)
        (out_dir / "SHA256SUMS").write_text(
            f"{digest}  {zip_path.name}\n", encoding="utf-8"
        )
        print(f"== package: {zip_path}")
        print(f"{digest}  {zip_path.name}")
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    describe = sub.add_parser("describe")
    describe.add_argument("plugin_dir", nargs="?", default="plugins/hello")
    describe.set_defaults(func=cmd_describe)
    build = sub.add_parser("build")
    build.add_argument("plugin_dir", nargs="?", default="plugins/hello")
    build.add_argument("--output-dir")
    build.set_defaults(func=cmd_build)
    package = sub.add_parser("package")
    package.add_argument("plugin_dir", nargs="?", default="plugins/hello")
    package.add_argument("smx")
    package.add_argument("--output-dir")
    package.set_defaults(func=cmd_package)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
