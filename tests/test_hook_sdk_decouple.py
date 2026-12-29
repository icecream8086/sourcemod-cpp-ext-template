#!/usr/bin/env python3
"""Configure/build gate for the decoupled prebuilt hook SDK asset.

The repository does not ship the binary SafetyHook/Zydis wheel, and it must
not depend on a system-installed hook SDK. This test therefore creates a
throwaway SDK in the system temp directory:

  <tmp>/fake-hook-sdk/
    include/safetyhook.hpp   synthetic namespace safetyhook stub declaration
    include/Zydis.h          synthetic extern "C" stub declaration
    lib/linux32/*.a          empty-ish valid static archives with stub symbols
    lib/linux64/*.a

It then checks, all in temp build trees and without touching the caller's
build tree:

  * TEMPLATE_EXT_HOOK_SDK=ON configures with TEMPLATE_EXT_ENGINE_BINDING=OFF,
    TEMPLATE_BUILD_EXTENSION=OFF and BUILD_TESTING=OFF, exposes the independent
    template_hook_sdk INTERFACE asset, configures the opt-in
    template_ingress_safetyhook provider target (linked only against the hook
    SDK asset, never into template_ext by default), builds the downstream
    template_binding_fixture static library + smoke executable, runs the smoke
    executable, and produces no shared library or SourceMod/template_binding
    dependency;
  * core targets expose no hook SDK include/link/definition;
  * with stub SM/HL2 SDK headers, ENGINE_BINDING=ON still configures
    template_binding as C++23 linking template_hook_sdk when HOOK_SDK=ON, and
    as C++20 without hook includes/definitions when HOOK_SDK=OFF, while
    template_ext stays C++20 with no hook include/definition (configure-only);
  * TEMPLATE_EXT_HOOK_SDK=ON also works with TEMPLATE_BUILD_EXTENSION=ON when
    no SM/HL2 SDK is present (the extension target is skipped normally);
  * missing headers, missing archives and a wrong-architecture SDK fail at
    configure with the real path in the diagnostic;
  * native selects lib/linux64 on a 64-bit host and lib/linux32 on a 32-bit
    host; explicit TEMPLATE_ARCH=32/64 select the matching archive directory
    (non-native selection is configure-only when multilib is unavailable);
  * TEMPLATE_EXT_HOOK_SDK=OFF creates no hook/fixture targets and no hook
    include, library or definition appears in any configured target.

The prebuilt archives are ELF Linux libraries, so other hosts return the CTest
skip code 77. Override the tools with CMAKE/CXX/AR environment variables.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SKIP_RETURN_CODE = 77

# Keep in sync with tests/binding_fixture/binding_fixture_smoke.cpp: the fake
# stubs return 23 (safetyhook) + 7 (Zydis).
SAFETYHOOK_STUB_VERSION = 23
ZYDIS_STUB_VERSION = 7


def fail(message: str) -> None:
    print(f"hook_sdk_decouple: FAIL: {message}", file=sys.stderr)
    raise SystemExit(1)


def tail(text: str, limit: int = 60) -> str:
    return "\n".join(text.splitlines()[-limit:])


def run(cmd: list[object], *, timeout: int = 300) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(part) for part in cmd],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        timeout=timeout,
    )


def find_tool(env_name: str, candidates: tuple[str, ...]) -> str:
    override = os.environ.get(env_name)
    if override:
        path = Path(override)
        if path.is_file():
            return str(path)
        found = shutil.which(override)
        if found:
            return found
        fail(f"{env_name}={override!r} is not an executable")
    for name in candidates:
        found = shutil.which(name)
        if found:
            return found
    fail(f"required tool not found (tried {', '.join(candidates)}; set {env_name})")


def write_file(path: Path, content: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")


def build_fake_sdk(tmp: Path, cxx: str, ar: str) -> Path:
    sdk = tmp / "fake-hook-sdk"
    write_file(
        sdk / "include" / "safetyhook.hpp",
        "#pragma once\n"
        "namespace safetyhook {\n"
        "int fixture_abi_version() noexcept;\n"
        "} // namespace safetyhook\n",
    )
    write_file(
        sdk / "include" / "Zydis.h",
        "#pragma once\n"
        "#ifdef __cplusplus\n"
        'extern "C" {\n'
        "#endif\n"
        "int fixture_zydis_abi_version(void);\n"
        "#ifdef __cplusplus\n"
        "}\n"
        "#endif\n",
    )

    stub_sources = {
        "safetyhook": (
            "safetyhook_stub.cpp",
            "namespace safetyhook {\n"
            f"int fixture_abi_version() noexcept {{ return {SAFETYHOOK_STUB_VERSION}; }}\n"
            "} // namespace safetyhook\n",
        ),
        "Zydis": (
            "zydis_stub.cpp",
            f'extern "C" int fixture_zydis_abi_version(void) {{ return {ZYDIS_STUB_VERSION}; }}\n',
        ),
    }
    source_dir = tmp / "fake-hook-src"
    object_dir = tmp / "fake-hook-obj"
    object_dir.mkdir(parents=True, exist_ok=True)
    for library, (source_name, source_text) in stub_sources.items():
        source = source_dir / source_name
        write_file(source, source_text)
        obj = object_dir / f"{source_name}.o"
        compile_result = run([cxx, "-std=c++20", "-fPIC", "-c", source, "-o", obj])
        if compile_result.returncode != 0:
            fail(
                f"failed to compile fake SDK stub {source_name} "
                f"(exit {compile_result.returncode}):\n{tail(compile_result.stdout)}"
            )
        archive = tmp / f"lib{library}.a"
        ar_result = run([ar, "rcs", archive, obj])
        if ar_result.returncode != 0:
            fail(
                f"failed to archive fake SDK stub {library} "
                f"(exit {ar_result.returncode}):\n{tail(ar_result.stdout)}"
            )
        for arch in ("linux64", "linux32"):
            destination = sdk / "lib" / arch / f"lib{library}.a"
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(archive, destination)
    return sdk


def copy_sdk(source: Path, destination: Path, ignore: tuple[str, ...] = ()) -> Path:
    shutil.copytree(
        source,
        destination,
        ignore=shutil.ignore_patterns(*ignore) if ignore else None,
    )
    return destination


def make_fake_engine_sdks(tmp: Path) -> tuple[Path, Path]:
    """Minimal SDK trees for configure-only reference-binding target checks."""
    sm_sdk = tmp / "fake-sm-sdk"
    hl2sdk = tmp / "fake-hl2sdk"
    write_file(sm_sdk / "public" / "smsdk_ext.h", "// configure-only fake SM SDK header\n")
    write_file(sm_sdk / "public" / "smsdk_ext.cpp", "// configure-only fake SM SDK glue\n")
    write_file(hl2sdk / "public" / "tier1" / "tier1.h", "// configure-only fake HL2SDK header\n")
    return sm_sdk, hl2sdk


def configure(
    tmp: Path,
    name: str,
    *,
    cmake: str,
    cxx: str,
    sdk_dir: Path | None,
    hook_sdk: bool,
    engine_binding: bool = False,
    build_extension: bool = False,
    arch: str = "native",
    expect_ok: bool = True,
    extra_args: tuple[str, ...] = (),
) -> tuple[subprocess.CompletedProcess[str], str, Path]:
    build_dir = tmp / f"build-{name}"
    query = build_dir / ".cmake" / "api" / "v1" / "query" / "codemodel-v2"
    query.parent.mkdir(parents=True, exist_ok=True)
    query.write_text("", encoding="utf-8")
    generator = "Ninja" if shutil.which("ninja") else "Unix Makefiles"
    cmd: list[object] = [
        cmake,
        "-S",
        ROOT,
        "-B",
        build_dir,
        f"--graphviz={build_dir / 'targets.gv'}",
        "-G",
        generator,
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
        f"-DCMAKE_CXX_COMPILER={cxx}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=OFF",
        f"-DTEMPLATE_BUILD_EXTENSION={'ON' if build_extension else 'OFF'}",
        "-DTEMPLATE_BUILD_BENCH=OFF",
        f"-DTEMPLATE_EXT_ENGINE_BINDING={'ON' if engine_binding else 'OFF'}",
        f"-DTEMPLATE_EXT_HOOK_SDK={'ON' if hook_sdk else 'OFF'}",
        f"-DTEMPLATE_ARCH={arch}",
    ]
    if sdk_dir is not None:
        cmd.append(f"-DTEMPLATE_HOOK_SDK_DIR={sdk_dir}")
    cmd.extend(extra_args)
    result = run(cmd)
    write_file(tmp / f"configure-{name}.log", result.stdout)
    if expect_ok and result.returncode != 0:
        fail(
            f"configure '{name}' unexpectedly failed (exit {result.returncode}):\n"
            f"{tail(result.stdout)}"
        )
    if not expect_ok and result.returncode == 0:
        fail(f"configure '{name}' unexpectedly succeeded; expected fail-closed configure")
    return result, result.stdout, build_dir


def load_graph(build_dir: Path) -> tuple[set[str], set[tuple[str, str]], str]:
    path = build_dir / "targets.gv"
    if not path.is_file():
        fail(f"CMake --graphviz output missing: {path}")
    graph = path.read_text(encoding="utf-8")
    labels = set(re.findall(r'label = "([^"]+)"', graph))
    edges = set(
        re.findall(r"//\s*(\S+)\s*->\s*(\S+)\s*$", graph, flags=re.MULTILINE)
    )
    return labels, edges, graph


def load_targets(build_dir: Path) -> dict[str, dict]:
    reply_dir = build_dir / ".cmake" / "api" / "v1" / "reply"
    indexes = sorted(reply_dir.glob("index-*.json"))
    if not indexes:
        fail(f"CMake file API index missing under {reply_dir}")
    index = json.loads(indexes[-1].read_text(encoding="utf-8"))
    target_files: list[str] = []
    for obj in index.get("objects", []):
        if obj.get("kind") != "codemodel":
            continue
        codemodel = json.loads((reply_dir / obj["jsonFile"]).read_text(encoding="utf-8"))
        for configuration in codemodel.get("configurations", []):
            target_files.extend(
                target["jsonFile"] for target in configuration.get("targets", [])
            )
        break
    else:
        fail("CMake file API reply has no codemodel object")
    targets: dict[str, dict] = {}
    for json_file in target_files:
        data = json.loads((reply_dir / json_file).read_text(encoding="utf-8"))
        targets[data["name"]] = data
    return targets


def pointer_bits(build_dir: Path) -> int:
    for path in sorted((build_dir / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake")):
        match = re.search(
            r'set\(CMAKE_CXX_SIZEOF_DATA_PTR\s+"?(\d+)"?\)',
            path.read_text(encoding="utf-8"),
        )
        if match:
            return int(match.group(1)) * 8
    fail(f"could not determine pointer width from {build_dir}/CMakeFiles")


def mentions(target: dict, needles: tuple[str, ...]) -> list[str]:
    text = json.dumps(target).lower()
    return [needle for needle in needles if needle.lower() in text]


def compile_info(target: dict) -> str:
    parts: list[str] = []
    for group in target.get("compileGroups", []):
        parts.extend(
            fragment.get("fragment", "")
            for fragment in group.get("compileCommandFragments", [])
        )
        parts.extend(define.get("define", "") for define in group.get("defines", []))
        parts.extend(include.get("path", "") for include in group.get("includes", []))
    return "\n".join(parts)


def compile_command_for(build_dir: Path, suffix: str) -> str:
    path = build_dir / "compile_commands.json"
    if not path.is_file():
        fail(f"compile_commands.json missing: {path}")
    entries = json.loads(path.read_text(encoding="utf-8"))
    normalized_suffix = suffix.replace("\\", "/")
    for entry in entries:
        source = str(entry.get("file", "")).replace("\\", "/")
        if source.endswith(normalized_suffix):
            return str(entry.get("command", ""))
    fail(f"compile command missing for {suffix} in {path}")


def ninja_link_block(build_dir: Path, target_name: str) -> str:
    path = build_dir / "build.ninja"
    if not path.is_file():
        fail(f"build.ninja missing: {path}")
    text = path.read_text(encoding="utf-8")
    blocks = re.split(r"\n(?=build )", text)
    target_pattern = re.compile(
        rf"^build\s+(?:\S*/)?{re.escape(target_name)}(?:\.exe)?:\s+"
    )
    for block in blocks:
        first_line = block.splitlines()[0] if block.splitlines() else ""
        if target_pattern.match(first_line):
            return block
    fail(f"link block missing for {target_name} in {path}")


def expect_in(text: str, needle: str, context: str) -> None:
    if needle not in text:
        fail(f"{context}: expected {needle!r} in:\n{tail(text, 40)}")


def expect_message(text: str, needle: str, context: str) -> None:
    # CMake wraps long CMake Error/Warning message lines; compare with runs of
    # whitespace collapsed while keeping the message and real paths intact.
    if " ".join(needle.split()) not in " ".join(text.split()):
        fail(f"{context}: expected message {needle!r} in:\n{tail(text, 40)}")


def expect_not_in(text: str, forbidden: tuple[str, ...], context: str) -> None:
    lowered = text.lower()
    for needle in forbidden:
        if needle.lower() in lowered:
            fail(f"{context}: unexpected {needle!r}")


def main() -> int:
    if not sys.platform.startswith("linux"):
        print(
            f"hook_sdk_decouple: SKIP: prebuilt SafetyHook/Zydis archives are "
            f"Linux-only (host {sys.platform})"
        )
        return SKIP_RETURN_CODE

    cmake = find_tool("CMAKE", ("cmake",))
    cxx = find_tool("CXX", ("clang++-strict", "clang++", "g++", "c++"))
    ar = find_tool("AR", ("ar", "llvm-ar", "gcc-ar"))

    with tempfile.TemporaryDirectory(prefix="template-hook-sdk-") as tmp_name:
        tmp = Path(tmp_name)
        sdk = build_fake_sdk(tmp, cxx, ar)
        sdk_lower = str(sdk).lower()
        hook_needles = ("safetyhook", "zydis", "template_hook_sdk", "template_ext_hook_sdk")

        # -- decoupled asset + downstream binding fixture ------------------
        _, configure_log, build_dir = configure(
            tmp,
            "decoupled",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=sdk,
            hook_sdk=True,
        )
        cache = (build_dir / "CMakeCache.txt").read_text(encoding="utf-8")
        for expected in (
            "TEMPLATE_EXT_HOOK_SDK:BOOL=ON",
            "TEMPLATE_EXT_ENGINE_BINDING:BOOL=OFF",
            "TEMPLATE_BUILD_EXTENSION:BOOL=OFF",
            f"TEMPLATE_HOOK_SDK_DIR:PATH={sdk}",
        ):
            expect_in(cache, expected, "decoupled configure cache")
        if "requires TEMPLATE_EXT_ENGINE_BINDING=ON" in configure_log:
            fail("decoupled configure still reports the old ENGINE_BINDING requirement")
        bits = pointer_bits(build_dir)
        if bits not in (32, 64):
            fail(f"unexpected pointer width {bits} in decoupled configure")
        native_arch = "linux64" if bits == 64 else "linux32"

        targets = load_targets(build_dir)
        labels, edges, graph = load_graph(build_dir)
        if "template_hook_sdk" not in labels:
            fail("template_hook_sdk target missing in decoupled target graph")
        if targets.get("template_binding_fixture", {}).get("type") != "STATIC_LIBRARY":
            fail("template_binding_fixture STATIC target missing")
        if targets.get("template_binding_fixture_smoke", {}).get("type") != "EXECUTABLE":
            fail("template_binding_fixture_smoke EXECUTABLE target missing")
        if targets.get("template_ingress_safetyhook", {}).get("type") != "STATIC_LIBRARY":
            fail("template_ingress_safetyhook STATIC target missing")
        if targets.get("template_l4d2_reference", {}).get("type") != "STATIC_LIBRARY":
            fail("template_l4d2_reference STATIC target missing")
        if ("template_ingress_safetyhook", "template_hook_sdk") not in edges:
            fail(
                "template_ingress_safetyhook does not consume template_hook_sdk "
                "in the decoupled target graph"
            )
        if ("template_l4d2_reference", "template_ingress_safetyhook") not in edges:
            fail(
                "template_l4d2_reference does not consume template_ingress_safetyhook "
                "in the decoupled target graph"
            )
        for required in (
            "template_contracts",
            "template_base",
            "template_platform",
            "template_runtime",
            "template_async_log",
        ):
            if required not in labels:
                fail(f"required core target {required} missing from decoupled target graph")
        for absent in ("template_binding", "template_ext"):
            if absent in targets or absent in labels:
                fail(f"{absent} must not be configured with extension/engine binding OFF")
        if ("template_binding_fixture", "template_hook_sdk") not in edges:
            fail("template_binding_fixture does not consume template_hook_sdk in target graph")
        for archive in ("libsafetyhook.a", "libZydis.a"):
            expected = ("template_hook_sdk", str(sdk / "lib" / native_arch / archive))
            if expected not in edges:
                fail(f"template_hook_sdk link edge missing for {archive}: {expected}")
        for core in (
            "template_contracts",
            "template_base",
            "template_platform",
            "template_runtime",
            "template_async_log",
        ):
            if any(
                left == core
                and (
                    right == "template_hook_sdk"
                    or right == "template_l4d2_reference"
                    or right.lower().startswith(sdk_lower)
                )
                for left, right in edges
            ):
                fail(f"core target {core} has a direct hook SDK link edge")
        if any(
            left == "template_binding_fixture"
            and right in {"template_binding", "template_ext", "template_runtime"}
            for left, right in edges
        ):
            fail("template_binding_fixture unexpectedly depends on reference runtime/binding")

        fixture_json = json.dumps(targets["template_binding_fixture"])
        expect_in(fixture_json, str(sdk / "include"), "fixture compile include path")
        expect_in(fixture_json, "TEMPLATE_EXT_HOOK_SDK=1", "fixture compile definition")
        for core in (
            "template_contracts",
            "template_base",
            "template_platform",
            "template_runtime",
            "template_async_log",
        ):
            if core not in targets:
                # INTERFACE targets have no compile group in the CMake file
                # API; their isolation is covered by the graph edges above.
                continue
            leaked = mentions(targets[core], (*hook_needles, sdk_lower))
            if leaked:
                fail(f"core target {core} unexpectedly references hook SDK data: {leaked}")

        build_result = run(
            [
                cmake,
                "--build",
                build_dir,
                "--parallel",
                "2",
                "--target",
                "template_binding_fixture",
                "template_binding_fixture_smoke",
            ]
        )
        write_file(tmp / "build-decoupled.log", build_result.stdout)
        if build_result.returncode != 0:
            fail(
                f"fixture build failed (exit {build_result.returncode}):\n"
                f"{tail(build_result.stdout)}"
            )

        fixture_lib = (
            build_dir / "tests" / "binding_fixture" / "libtemplate_binding_fixture.a"
        )
        smoke = build_dir / "tests" / "binding_fixture" / "template_binding_fixture_smoke"
        if not fixture_lib.is_file():
            fail(f"fixture static library missing: {fixture_lib}")
        if not smoke.is_file():
            fail(f"fixture smoke executable missing: {smoke}")

        smoke_result = run([smoke], timeout=30)
        if smoke_result.returncode != 0:
            fail(
                f"fixture smoke failed (exit {smoke_result.returncode}); "
                f"expected stub version sum {SAFETYHOOK_STUB_VERSION + ZYDIS_STUB_VERSION}:\n"
                f"{tail(smoke_result.stdout)}"
            )

        shared_objects = [
            path
            for path in build_dir.rglob("*")
            if path.is_file() and (path.suffix == ".so" or ".so." in path.name)
        ]
        if shared_objects:
            fail(f"decoupled fixture build produced shared libraries: {shared_objects}")

        fixture_flags_path = (
            build_dir
            / "tests"
            / "binding_fixture"
            / "CMakeFiles"
            / "template_binding_fixture.dir"
            / "flags.make"
        )
        if fixture_flags_path.is_file():
            fixture_flags = fixture_flags_path.read_text(encoding="utf-8")
        else:
            fixture_flags = compile_command_for(
                build_dir, "tests/binding_fixture/binding_fixture.cpp"
            )
        expect_in(fixture_flags, "-isystem", "fixture flags")
        expect_in(fixture_flags, str(sdk / "include"), "fixture flags")
        expect_in(fixture_flags, "TEMPLATE_EXT_HOOK_SDK=1", "fixture flags")
        expect_in(fixture_flags, "-std=c++20", "fixture flags")
        expect_not_in(
            fixture_flags,
            ("smsdk", "sourcemod", "sourcepawn", "hl2sdk", "src/binding"),
            "fixture flags",
        )

        link_txt_path = (
            build_dir
            / "tests"
            / "binding_fixture"
            / "CMakeFiles"
            / "template_binding_fixture_smoke.dir"
            / "link.txt"
        )
        if link_txt_path.is_file():
            link_txt = link_txt_path.read_text(encoding="utf-8")
        else:
            link_txt = ninja_link_block(build_dir, "template_binding_fixture_smoke")
        expect_in(
            link_txt,
            str(sdk / "lib" / native_arch / "libsafetyhook.a"),
            "fixture smoke link line",
        )
        expect_in(
            link_txt,
            str(sdk / "lib" / native_arch / "libZydis.a"),
            "fixture smoke link line",
        )
        expect_in(
            link_txt,
            "libtemplate_binding_fixture.a",
            "fixture smoke link line",
        )
        expect_not_in(
            link_txt,
            (
                "libtemplate_binding.a",
                "template_ext",
                "smsdk",
                "sourcemod",
                "sourcepawn",
                "hl2sdk",
                "src/binding",
            ),
            "fixture smoke link line",
        )

        for core in ("template_base", "template_platform", "template_async_log"):
            flags_path = build_dir / "CMakeFiles" / f"{core}.dir" / "flags.make"
            if flags_path.is_file():
                core_flags = flags_path.read_text(encoding="utf-8")
            else:
                core_flags = compile_info(targets.get(core, {}))
            expect_not_in(
                core_flags,
                (*hook_needles, sdk_lower),
                f"{core} compile flags",
            )
        print(
            "hook_sdk_decouple: decoupled configure/build/fixture probe passed "
            f"(ENGINE_BINDING=OFF, BUILD_EXTENSION=OFF, BUILD_TESTING=OFF, "
            f"native={native_arch})"
        )

        # -- optional reference binding consumer (configure-only) ----------
        # Empty stub SM/HL2 SDK headers are enough to configure the extension
        # targets; they are not real SDKs and this path is never built here.
        sm_sdk, hl2sdk = make_fake_engine_sdks(tmp)
        engine_sdk_args = (
            f"-DSM_SDK_DIR={sm_sdk}",
            f"-DHL2SDK_DIR={hl2sdk}",
            # Some hosts lack libstdc++.a; skip only the static-runtime probe.
            "-DTEMPLATE_STATIC_LIBSTDCXX=OFF",
        )
        _, _, binding_build = configure(
            tmp,
            "binding-consumer",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=sdk,
            hook_sdk=True,
            engine_binding=True,
            build_extension=True,
            extra_args=engine_sdk_args,
        )
        binding_targets = load_targets(binding_build)
        binding_labels, binding_edges, _ = load_graph(binding_build)
        for required in (
            "template_binding",
            "template_hook_sdk",
            "template_ext",
            "template_runtime",
            "template_contracts",
        ):
            if required not in binding_labels:
                fail(f"{required} missing from ENGINE_BINDING=ON + HOOK_SDK=ON graph")
        if ("template_binding", "template_hook_sdk") not in binding_edges:
            fail("template_binding does not link template_hook_sdk when both options are ON")
        if ("template_ext", "template_binding") not in binding_edges:
            fail("template_ext does not link template_binding when ENGINE_BINDING=ON")
        if ("template_ext", "template_hook_sdk") in binding_edges:
            fail("template_ext links template_hook_sdk directly instead of via template_binding")
        if ("template_ext", "template_ingress_safetyhook") in binding_edges:
            fail(
                "template_ext links template_ingress_safetyhook directly; the "
                "typed inline provider must stay an opt-in explicit consumer"
            )
        if ("template_ext", "template_l4d2_reference") in binding_edges:
            fail(
                "template_ext links template_l4d2_reference; the L4D2 reference "
                "binding must stay an independent opt-in consumer"
            )
        for core in (
            "template_contracts",
            "template_base",
            "template_platform",
            "template_runtime",
            "template_async_log",
            "template_ext",
        ):
            if any(
                left == core
                and (
                    right == "template_hook_sdk"
                    or right == "template_l4d2_reference"
                    or right.lower().startswith(sdk_lower)
                )
                for left, right in binding_edges
            ):
                fail(f"{core} has a direct hook SDK link edge with ENGINE_BINDING=ON")

        binding_info = compile_info(binding_targets["template_binding"])
        if "-std=c++23" not in binding_info and "-std=c++2b" not in binding_info:
            fail(
                "template_binding compile flags: expected C++23 "
                f"(-std=c++23 or CMake 3.25 -std=c++2b) in:\n{tail(binding_info, 40)}"
            )
        expect_in(binding_info, "TEMPLATE_EXT_ENGINE_BINDING=1", "template_binding compile flags")
        expect_in(binding_info, "TEMPLATE_EXT_HOOK_SDK=1", "template_binding compile flags")
        expect_in(binding_info, str(sdk / "include"), "template_binding compile flags")
        extension_info = compile_info(binding_targets["template_ext"])
        expect_in(extension_info, "-std=c++20", "template_ext compile flags")
        expect_in(extension_info, "TEMPLATE_EXT_ENGINE_BINDING=1", "template_ext compile flags")
        expect_not_in(
            extension_info,
            ("TEMPLATE_EXT_HOOK_SDK", str(sdk / "include"), "safetyhook", "zydis"),
            "template_ext compile flags",
        )
        print(
            "hook_sdk_decouple: optional template_binding consumer still links "
            "template_hook_sdk as C++23 (configure-only reference binding path)"
        )

        _, _, binding_off_hook_build = configure(
            tmp,
            "binding-without-hook-sdk",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=None,
            hook_sdk=False,
            engine_binding=True,
            build_extension=True,
            extra_args=engine_sdk_args,
        )
        no_hook_targets = load_targets(binding_off_hook_build)
        no_hook_labels, _, _ = load_graph(binding_off_hook_build)
        if "template_binding" not in no_hook_labels or "template_binding" not in no_hook_targets:
            fail("template_binding missing with ENGINE_BINDING=ON and HOOK_SDK=OFF")
        for absent in (
            "template_hook_sdk",
            "template_ingress_safetyhook",
            "template_l4d2_reference",
            "template_binding_fixture",
            "template_binding_fixture_smoke",
        ):
            if absent in no_hook_labels:
                fail(f"{absent} unexpectedly configured with TEMPLATE_EXT_HOOK_SDK=OFF")
        no_hook_binding_info = compile_info(no_hook_targets["template_binding"])
        expect_in(
            no_hook_binding_info,
            "-std=c++20",
            "template_binding compile flags without hook SDK",
        )
        expect_not_in(
            no_hook_binding_info,
            ("TEMPLATE_EXT_HOOK_SDK", "safetyhook", "zydis"),
            "template_binding compile flags without hook SDK",
        )
        print(
            "hook_sdk_decouple: template_binding without hook SDK stays C++20 "
            "and has no hook include/definition (configure-only)"
        )

        # -- extension ON without SM SDK: hook asset is still independent --
        _, extension_log, extension_build = configure(
            tmp,
            "decoupled-extension-on",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=sdk,
            hook_sdk=True,
            build_extension=True,
        )
        expect_message(
            extension_log,
            "SM/HL2/MM SDK not found - extension target skipped",
            "extension-on configure output",
        )
        extension_targets = load_targets(extension_build)
        extension_labels, _, _ = load_graph(extension_build)
        if "template_hook_sdk" not in extension_labels:
            fail("template_hook_sdk missing with BUILD_EXTENSION=ON and no SM SDK")
        if "template_binding_fixture" not in extension_targets:
            fail("template_binding_fixture missing with BUILD_EXTENSION=ON and no SM SDK")
        for absent in ("template_binding", "template_ext"):
            if absent in extension_targets or absent in extension_labels:
                fail(f"{absent} unexpectedly configured without SM SDK")
        print("hook_sdk_decouple: hook asset independent of extension target passed")

        # -- fail-closed validation ---------------------------------------
        missing_header_sdk = copy_sdk(sdk, tmp / "sdk-missing-header")
        (missing_header_sdk / "include" / "safetyhook.hpp").unlink()
        _, log, _ = configure(
            tmp,
            "missing-header",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=missing_header_sdk,
            hook_sdk=True,
            expect_ok=False,
        )
        expect_message(
            log,
            f"TEMPLATE_EXT_HOOK_SDK=ON but {missing_header_sdk}/include/safetyhook.hpp is missing.",
            "missing-header diagnostic",
        )
        expect_message(log, "scripts/build-hook-sdk-image.sh", "missing-header diagnostic")

        missing_zydis_sdk = copy_sdk(sdk, tmp / "sdk-missing-zydis-header")
        (missing_zydis_sdk / "include" / "Zydis.h").unlink()
        _, log, _ = configure(
            tmp,
            "missing-zydis-header",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=missing_zydis_sdk,
            hook_sdk=True,
            expect_ok=False,
        )
        expect_message(
            log,
            f"TEMPLATE_EXT_HOOK_SDK=ON but {missing_zydis_sdk}/include/Zydis.h is missing.",
            "missing-Zydis-header diagnostic",
        )

        missing_lib_sdk = copy_sdk(sdk, tmp / "sdk-missing-lib")
        (missing_lib_sdk / "lib" / native_arch / "libZydis.a").unlink()
        _, log, _ = configure(
            tmp,
            "missing-lib",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=missing_lib_sdk,
            hook_sdk=True,
            expect_ok=False,
        )
        expect_message(
            log,
            f"TEMPLATE_EXT_HOOK_SDK=ON but {missing_lib_sdk}/lib/{native_arch}/libZydis.a is missing.",
            "missing-library diagnostic",
        )
        expect_message(log, "scripts/build-hook-sdk-image.sh", "missing-library diagnostic")
        print("hook_sdk_decouple: missing header/archive fail-closed checks passed")

        # -- architecture selection ---------------------------------------
        native_flag = "64" if native_arch == "linux64" else "32"
        other_arch = "linux32" if native_arch == "linux64" else "linux64"
        other_flag = "32" if other_arch == "linux32" else "64"
        other_arch_only_sdk = copy_sdk(
            sdk, tmp / f"sdk-{other_arch}-only", ignore=(native_arch,)
        )
        for name, arch in (
            ("arch-native-needs-native-libs", "native"),
            (f"arch-{native_flag}-needs-native-libs", native_flag),
        ):
            _, log, _ = configure(
                tmp,
                name,
                cmake=cmake,
                cxx=cxx,
                sdk_dir=other_arch_only_sdk,
                hook_sdk=True,
                arch=arch,
                expect_ok=False,
            )
            expect_message(
                log,
                f"TEMPLATE_EXT_HOOK_SDK=ON but {other_arch_only_sdk}/lib/{native_arch}/libsafetyhook.a is missing.",
                f"architecture diagnostic ({arch})",
            )

        # The non-native arch selection is configure-only: a host may lack the
        # multilib runtime to link a -m32/-m64 fixture executable.
        _, _, other_arch_build = configure(
            tmp,
            f"arch-{other_flag}-selects-{other_arch}",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=other_arch_only_sdk,
            hook_sdk=True,
            arch=other_flag,
        )
        labels_other, edges_other, _ = load_graph(other_arch_build)
        if "template_hook_sdk" not in labels_other:
            fail(
                f"template_hook_sdk missing with TEMPLATE_ARCH={other_flag} and "
                f"lib/{other_arch} only"
            )
        if (
            "template_hook_sdk",
            str(other_arch_only_sdk / "lib" / other_arch / "libsafetyhook.a"),
        ) not in edges_other:
            fail(
                f"TEMPLATE_ARCH={other_flag} did not select "
                f"lib/{other_arch}/libsafetyhook.a"
            )
        print(
            f"hook_sdk_decouple: native/{native_flag} -> {native_arch} and "
            f"{other_flag} -> {other_arch} selection passed "
            "(non-native arch configure-only)"
        )

        # -- hook SDK opt-out ---------------------------------------------
        _, _, build_off = configure(
            tmp,
            "hook-sdk-off",
            cmake=cmake,
            cxx=cxx,
            sdk_dir=None,
            hook_sdk=False,
        )
        targets_off = load_targets(build_off)
        labels_off, _, graph_off = load_graph(build_off)
        for required in (
            "template_contracts",
            "template_base",
            "template_platform",
            "template_runtime",
            "template_async_log",
        ):
            if required not in labels_off:
                fail(f"core target {required} missing with TEMPLATE_EXT_HOOK_SDK=OFF")
        for absent in (
            "template_hook_sdk",
            "template_ingress_safetyhook",
            "template_l4d2_reference",
            "template_binding_fixture",
            "template_binding_fixture_smoke",
            "template_binding",
            "template_ext",
        ):
            if absent in targets_off or absent in labels_off:
                fail(f"{absent} unexpectedly configured with TEMPLATE_EXT_HOOK_SDK=OFF")
        expect_not_in(
            graph_off,
            (*hook_needles, sdk_lower),
            "TEMPLATE_EXT_HOOK_SDK=OFF target graph",
        )
        for name, target in targets_off.items():
            leaked = mentions(target, hook_needles)
            if leaked:
                fail(
                    f"target {name} unexpectedly references hook SDK data with "
                    f"TEMPLATE_EXT_HOOK_SDK=OFF: {leaked}"
                )
        print("hook_sdk_decouple: TEMPLATE_EXT_HOOK_SDK=OFF isolation checks passed")

    print("hook_sdk_decouple: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
