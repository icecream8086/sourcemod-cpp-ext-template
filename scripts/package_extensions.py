#!/usr/bin/env python3
"""Package built extension artifacts into a community-style install tree.

Layout is data-driven (packaging/extension-layout.json):
    root: install/<game_root> (or install/ when game_root is empty)
    addons/sourcemod/extensions/... copied from each build artifact
    files: optional mapping of repo-relative sources -> package-relative paths
    readme: optional repo-relative file copied to package-root readme.txt
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import tarfile
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def fail(message: str) -> "NoReturn":
    raise SystemExit(f"package_extensions: {message}")


def safe_relative(value: str) -> Path:
    out = Path(value)
    if out.is_absolute() or ".." in out.parts:
        fail(f"unsafe relative path: {value!r}")
    return out


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def stage_platform(
    platform: str,
    config: dict,
    artifacts_dir: Path,
    output_dir: Path,
    package_name: str,
    layout_dir: Path,
) -> Path:
    artifact = artifacts_dir / platform
    if not (artifact / "addons").is_dir():
        fail(f"missing {platform} artifact addons directory: {artifact}")
    staging = Path(tempfile.mkdtemp(prefix=f".stage-{platform}-", dir=output_dir))
    try:
        game_root = str(config.get("game_root", "")).strip("/")
        base = Path("install") / safe_relative(game_root) if game_root else Path("install")
        shutil.copytree(artifact / "addons", staging / base / "addons", dirs_exist_ok=True)
        for source_rel, destination_rel in config.get("files", {}).items():
            src = ROOT / safe_relative(source_rel)
            dst = staging / safe_relative(destination_rel)
            if src.is_dir():
                shutil.copytree(src, dst, dirs_exist_ok=True)
            elif src.is_file():
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dst)
            else:
                fail(f"missing package input: {src}")
        readme_rel = config.get("readme")
        if readme_rel:
            readme = ROOT / safe_relative(readme_rel)
            if not readme.is_file():
                fail(f"missing package readme: {readme}")
            shutil.copy2(readme, staging / "readme.txt")
        for extra in ("LICENSE",):
            src = ROOT / extra
            if src.is_file():
                shutil.copy2(src, staging / extra)
        extensions = list((staging / base / "addons/sourcemod/extensions").glob("*"))
        if not any(p.name.endswith(".autoload") for p in extensions):
            fail(f"{platform} package is missing template.autoload under {base}/addons/sourcemod/extensions")
        package_path = output_dir / package_name
        if package_name.endswith(".tar.gz"):
            with tarfile.open(package_path, "w:gz") as tar:
                for file_path in sorted(staging.rglob("*")):
                    if file_path.is_file():
                        tar.add(file_path, arcname=file_path.relative_to(staging).as_posix())
        elif package_name.endswith(".zip"):
            with zipfile.ZipFile(package_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                for file_path in sorted(staging.rglob("*")):
                    if file_path.is_file():
                        zf.write(file_path, file_path.relative_to(staging).as_posix())
        else:
            fail(f"unsupported package extension: {package_name}")
        print(f"== {platform} package: {package_path}")
    finally:
        shutil.rmtree(staging, ignore_errors=True)
    return package_path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--layout", default="packaging/extension-layout.json")
    parser.add_argument("--artifacts-dir", default="artifacts")
    parser.add_argument("--output-dir", default="dist/packages")
    parser.add_argument("--linux-package", default="template-linux-cs2-64.tar.gz")
    parser.add_argument("--windows-package", default="template-windows-l4d2-32.zip")
    args = parser.parse_args()
    layout_path = Path(args.layout)
    if not layout_path.is_absolute():
        layout_path = ROOT / layout_path
    try:
        layout = json.loads(layout_path.read_text(encoding="utf-8"))
    except Exception as exc:
        fail(f"invalid layout {layout_path}: {exc}")
    artifacts_dir = Path(args.artifacts_dir)
    if not artifacts_dir.is_absolute():
        artifacts_dir = Path.cwd() / artifacts_dir
    output_dir = Path(args.output_dir)
    if not output_dir.is_absolute():
        output_dir = Path.cwd() / output_dir
    output_dir.mkdir(parents=True, exist_ok=True)
    staged: list[Path] = []
    for platform, package_name in (
        ("linux", args.linux_package),
        ("windows", args.windows_package),
    ):
        config = layout.get(platform, {})
        if not isinstance(config, dict):
            fail(f"layout section {platform} must be an object")
        staged.append(
            stage_platform(
                platform,
                config,
                artifacts_dir,
                output_dir,
                package_name,
                layout_path.parent,
            )
        )
    checksum_lines = [
        f"{sha256_file(path)}  {path.name}" for path in staged
    ]
    (output_dir / "SHA256SUMS").write_text(
        "\n".join(checksum_lines) + "\n", encoding="utf-8"
    )
    print("\n".join(checksum_lines))


if __name__ == "__main__":
    main()
