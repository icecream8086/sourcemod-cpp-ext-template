#!/usr/bin/env python3
"""Architecture gates for the SourceMod C++ extension template.

CMake owns target compile/link resolution. This script enforces the rules
that only make sense across the whole tree:

- template_contracts stays a dependency-free INTERFACE target;
- domain targets (template_base) never link concrete adapters or the runtime
  aggregate;
- template_runtime wires kernel + platform adapters; template_ext links it;
- concrete technology includes stay in their adapter translation units;
- public kernel headers never include SourceMod SDK / spdlog / intrinsics;
- kernel and platform code never includes extension-only headers;
- only the composition root (and dispatch itself) calls concrete factories.

Run with --self-test to exercise every rule against synthetic good/bad input;
CTest runs both modes, so a broken rule cannot silently pass.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

PROTECTED_TARGETS = {"template_contracts", "template_base"}
CONCRETE_ADAPTER_TARGETS = {
    "template_async_log",
    "template_binding",
    "template_hook_sdk",
    "template_platform",
    "template_ext",
}
RUNTIME_TARGET = "template_runtime"
REQUIRED_RUNTIME_LINKS = {"template_base", "template_platform"}
REQUIRED_EXTENSION_LINKS = {RUNTIME_TARGET}

# Each rule is (label, regex, allowed relative prefixes). Patterns match the
# include target without angle brackets or quotes.
TECHNOLOGY_INCLUDE_RULES = (
    (
        "spdlog",
        re.compile(r"^spdlog/"),
        ("src/platform/async_log.cpp",),
    ),
    (
        "immintrin",
        re.compile(r"^immintrin\.h$"),
        ("src/isa/avx2/",),
    ),
    (
        "cpuid",
        re.compile(r"^cpuid\.h$"),
        ("src/dispatch.cpp",),
    ),
    (
        "msvc-intrinsics",
        re.compile(r"^intrin\.h$"),
        ("src/dispatch.cpp",),
    ),
    (
        "sourcemod-sdk",
        re.compile(
            r"^(?:smsdk_ext\.h|sp_vm_api\.h|ISmmPlugin\.h|sourcepawn/.*)$"
        ),
        ("src/binding/", "src/extension/", "include/extension/"),
    ),
    (
        "elf-loader",
        re.compile(r"^(?:elf\.h|link\.h)$"),
        ("src/binding/build_info.h",),
    ),
)

PUBLIC_HEADER_FORBIDDEN = re.compile(
    r"^\s*#\s*include\s*[<\"](?:spdlog/|immintrin\.h|smsdk_ext\.h|"
    r"sp_vm_api\.h|ISmmPlugin\.h|sourcepawn/|cpuid\.h|intrin\.h)"
)

INCLUDE_LINE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]')

# Adapter headers are only for src/extension and src/platform implementations;
# kernel code must depend on the port header (executor.h/clock.h/event_sink.h).
ADAPTER_HEADERS = {
    "template_ext/async_log.h",
    "template_ext/engine_binding.h",
    "template_ext/system_clock.h",
    "template_ext/worker_pool.h",
}

FACTORY_CALL = re.compile(
    r"\b(?:DetectCpuFeatures|DefaultDistanceBatchFn)\s*\("
)
FACTORY_ALLOWED = {
    "src/dispatch.cpp",
    "src/extension/composition_root.cpp",
}

RAW_THREAD = re.compile(r"\bstd::(?:j?thread)\b")
RAW_THREAD_ALLOWED = ("src/platform/",)

# Engine ABI/state/callback symbols and engine headers are only for the
# concrete binding translation units in src/binding/. SourceMod's own
# SDKExtension/SMEXT glue stays in src/extension, but must not touch engine
# globals or engine-owned headers such as ICvar/playerhelpers/gameevents.
ENGINE_INCLUDE = re.compile(
    r"^(?:icvar\.h|IGameConfigs\.h|IPlayerHelpers\.h|ITimerSystem\.h|"
    r"IMemoryUtils\.h|ISourceMod\.h|IShareSys\.h|IExtensionSys\.h|"
    r"tier[01]/|engine/|vstdlib/|eiface\.h|safetyhook\.hpp|safetyhook/.*|"
    r"Zydis\.h)$"
)
ENGINE_SYMBOL = re.compile(
    r"\b(?:g_pCVar|ICvar|IConVar|ConVar|playerhelpers|gameconfs|"
    r"InstallGlobalChangeCallback|RemoveGlobalChangeCallback|FindVar|"
    r"CreateTimer|KillTimer)\b"
)


def rel(path: Path) -> str:
    return path.relative_to(ROOT).as_posix()


def source_files() -> list[Path]:
    files: list[Path] = []
    for base in ("include", "src", "tests"):
        root = ROOT / base
        if root.exists():
            files.extend(
                path
                for path in root.rglob("*")
                if path.suffix in {".cpp", ".h", ".hpp"}
            )
    return sorted(files)


def strip_cmake_comments(text: str) -> str:
    return "\n".join(line.split("#", 1)[0] for line in text.splitlines())


def cmake_calls(text: str, name: str) -> list[list[str]]:
    calls: list[list[str]] = []
    pattern = re.compile(rf"(?ms)^\s*{re.escape(name)}\s*\(([^)]*)\)")
    for match in pattern.finditer(text):
        args = [token.strip('"') for token in match.group(1).split()]
        if args:
            calls.append(args)
    return calls


def parse_cmake(cmake_text: str):
    normalized = strip_cmake_comments(cmake_text)
    libraries = {
        args[0]: (args[1] if len(args) > 1 else "")
        for args in cmake_calls(normalized, "add_library")
    }
    links: dict[str, set[str]] = {}
    for args in cmake_calls(normalized, "target_link_libraries"):
        links.setdefault(args[0], set()).update(args[1:])
    includes: dict[str, list[list[str]]] = {}
    for args in cmake_calls(normalized, "target_include_directories"):
        includes.setdefault(args[0], []).append(args[1:])
    return libraries, links, includes


def check_target_links(cmake_text: str) -> list[str]:
    violations: list[str] = []
    libraries, links, includes = parse_cmake(cmake_text)

    for target in sorted(PROTECTED_TARGETS | {RUNTIME_TARGET, "template_ext"}):
        if target not in libraries:
            violations.append(f"CMake: required target missing: {target}")

    if libraries.get("template_contracts") != "INTERFACE":
        violations.append(
            "CMake: template_contracts must be a header-only INTERFACE target"
        )
    if links.get("template_contracts"):
        violations.append(
            "CMake: template_contracts must remain dependency-free"
        )

    adapters = CONCRETE_ADAPTER_TARGETS | {RUNTIME_TARGET}
    for target in sorted(PROTECTED_TARGETS - {"template_contracts"}):
        for linked in sorted(links.get(target, set()) & adapters):
            kind = "concrete adapter" if linked in CONCRETE_ADAPTER_TARGETS else "runtime aggregate"
            violations.append(
                f"CMake: protected target {target} links {kind} {linked}"
            )

    for target in ("template_runtime", "template_ext"):
        if target not in libraries:
            continue
        required = (
            REQUIRED_RUNTIME_LINKS
            if target == RUNTIME_TARGET
            else REQUIRED_EXTENSION_LINKS
        )
        for linked in sorted(required - links.get(target, set())):
            violations.append(f"CMake: {target} does not link {linked}")

    # Protected targets may only expose the kernel include root. The
    # extension-only root (SDK headers, SourceMod callbacks) is private to
    # template_ext and the extension adapter sources.
    for target in sorted(PROTECTED_TARGETS):
        for args in includes.get(target, []):
            for token in args:
                if "include/extension" in token or token in {"src", "include/src"}:
                    violations.append(
                        f"CMake: protected target {target} exposes private include root {token}"
                    )

    # A public adapter header must not make spdlog part of every consumer's
    # include path.
    for args in includes.get("template_async_log", []):
        if "spdlog" in " ".join(args) and "PUBLIC" in args:
            violations.append(
                "CMake: template_async_log exposes spdlog as PUBLIC include"
            )

    # The binding may only depend on the contracts port.
    if "template_binding" in libraries:
        allowed_links = {
            "PUBLIC",
            "PRIVATE",
            "INTERFACE",
            "template_contracts",
            "template_hook_sdk",
        }
        for linked in sorted(links.get("template_binding", set()) - allowed_links):
            violations.append(
                f"CMake: template_binding may only link template_contracts, got {linked}"
            )
    return violations


def is_kernel_file(relative: str) -> bool:
    if relative.startswith(("src/base/", "src/isa/")):
        return True
    if relative == "src/dispatch.cpp":
        return True
    return (
        relative.startswith("include/template_ext/")
        and relative not in {f"include/{name}" for name in ADAPTER_HEADERS}
    )


def include_violations(relative: str, text: str) -> list[str]:
    # Tests deliberately exercise third-party headers and every include root.
    if relative.startswith(("tests/", "third_party/")):
        return []

    violations: list[str] = []
    public_kernel_header = relative.startswith("include/template_ext/") and not relative.startswith(
        "include/template_ext/extension/"
    )
    for number, line in enumerate(text.splitlines(), 1):
        if public_kernel_header and PUBLIC_HEADER_FORBIDDEN.search(line):
            violations.append(
                f"{relative}:{number}: concrete technology in public kernel header"
            )
        match = INCLUDE_LINE.match(line)
        if not match:
            continue
        include_target = match.group(1)

        is_extension_file = relative.startswith("src/extension/") or relative.startswith(
            "include/extension/"
        )
        if not is_extension_file and (
            include_target.startswith("template_ext/extension/")
            or include_target.startswith("extension/")
            or include_target.startswith("src/extension/")
        ):
            violations.append(
                f"{relative}:{number}: kernel/platform code includes private extension header "
                f"{include_target}"
            )

        if include_target in {"binding/build_info.h", "build_info.h"} and not relative.startswith(
            "src/binding/"
        ):
            violations.append(
                f"{relative}:{number}: private build_info helper outside src/binding"
            )

        if is_kernel_file(relative) and include_target in ADAPTER_HEADERS:
            violations.append(
                f"{relative}:{number}: kernel code includes adapter header {include_target}"
            )

        for label, pattern, allowed in TECHNOLOGY_INCLUDE_RULES:
            if pattern.search(include_target) and not relative.startswith(allowed):
                violations.append(
                    f"{relative}:{number}: {label} include outside its adapter ({include_target})"
                )
        if ENGINE_INCLUDE.search(include_target) and not relative.startswith(
            "src/binding/"
        ):
            violations.append(
                f"{relative}:{number}: engine/SDK header outside src/binding ({include_target})"
            )
    return violations


def factory_call_violation(relative: str, line: str) -> str | None:
    if relative.startswith(("tests/", "third_party/")):
        return None
    if relative in FACTORY_ALLOWED:
        return None
    if relative.startswith("src/") and FACTORY_CALL.search(line):
        return "concrete factory call outside composition root"
    return None


def engine_symbol_violation(relative: str, line: str) -> str | None:
    if relative.startswith(("tests/", "third_party/", "src/binding/")):
        return None
    if ENGINE_SYMBOL.search(line):
        return "engine-owned symbol outside src/binding"
    return None


def strip_comments(text: str) -> str:
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.DOTALL)


def check_sources() -> list[str]:
    violations: list[str] = []
    for path in source_files():
        name = rel(path)
        text = path.read_text(encoding="utf-8", errors="replace")
        violations.extend(include_violations(name, text))
        for number, line in enumerate(strip_comments(text).splitlines(), 1):
            factory = factory_call_violation(name, line)
            if factory:
                violations.append(f"{name}:{number}: {factory}")
            engine = engine_symbol_violation(name, line)
            if engine:
                violations.append(f"{name}:{number}: {engine}")
            if (
                name.startswith("src/")
                and not name.startswith(RAW_THREAD_ALLOWED)
                and RAW_THREAD.search(line)
            ):
                violations.append(
                    f"{name}:{number}: raw std::thread outside platform adapter"
                )
    return violations


VALID_CMAKE = """
    add_library(template_contracts INTERFACE)
    add_library(template_base STATIC a.cpp)
    target_link_libraries(template_base PUBLIC template_contracts)
    add_library(template_platform STATIC p.cpp)
    target_link_libraries(template_platform PUBLIC template_contracts)
    add_library(template_async_log STATIC l.cpp)
    target_link_libraries(template_async_log PUBLIC template_contracts)
    add_library(template_runtime INTERFACE)
    target_link_libraries(template_runtime INTERFACE template_base template_platform)
    add_library(template_ext SHARED e.cpp)
    target_link_libraries(template_ext PRIVATE template_runtime)
"""


def self_test() -> list[str]:
    failures: list[str] = []

    if check_target_links(VALID_CMAKE):
        failures.append("self-test: valid target graph was rejected")

    bad_link = VALID_CMAKE.replace(
        "target_link_libraries(template_base PUBLIC template_contracts)",
        "target_link_libraries(template_base PUBLIC template_contracts template_async_log)",
    )
    if not any(
        "protected target template_base links concrete adapter template_async_log" in item
        for item in check_target_links(bad_link)
    ):
        failures.append("self-test: concrete adapter link not detected")

    dependent_contracts = VALID_CMAKE.replace(
        "add_library(template_contracts INTERFACE)",
        "add_library(template_contracts INTERFACE)\ntarget_link_libraries(template_contracts PUBLIC template_base)",
    )
    if not any(
        "template_contracts must remain dependency-free" in item
        for item in check_target_links(dependent_contracts)
    ):
        failures.append("self-test: contracts dependency not detected")

    missing_platform = VALID_CMAKE.replace(
        "target_link_libraries(template_runtime INTERFACE template_base template_platform)",
        "target_link_libraries(template_runtime INTERFACE template_base)",
    )
    if not any(
        "template_runtime does not link template_platform" in item
        for item in check_target_links(missing_platform)
    ):
        failures.append("self-test: missing runtime adapter not detected")

    public_include = VALID_CMAKE.replace(
        "add_library(template_base STATIC a.cpp)",
        "add_library(template_base STATIC a.cpp)\ntarget_include_directories(template_base PUBLIC include/extension)",
    )
    if not any(
        "exposes private include root" in item
        for item in check_target_links(public_include)
    ):
        failures.append("self-test: public extension include root not detected")

    leaked = include_violations(
        "src/base/download/leak.cpp", "#include <spdlog/spdlog.h>\n"
    )
    if not any("spdlog include outside its adapter" in item for item in leaked):
        failures.append("self-test: spdlog include outside adapter not detected")

    allowed = include_violations(
        "src/platform/async_log.cpp", "#include <spdlog/spdlog.h>\n"
    )
    if allowed:
        failures.append("self-test: adapter spdlog include falsely rejected")

    public_leak = include_violations(
        "include/template_ext/leak.h", "#include <smsdk_ext.h>\n"
    )
    if not any("concrete technology in public kernel header" in item for item in public_leak):
        failures.append("self-test: public header technology leak not detected")

    extension_leak = include_violations(
        "src/base/leak.cpp",
        '#include "template_ext/extension/native_args.h"\n',
    )
    if not any("includes private extension header" in item for item in extension_leak):
        failures.append("self-test: kernel to extension include not detected")

    adapter_leak = include_violations(
        "src/base/leak.cpp", '#include "template_ext/worker_pool.h"\n'
    )
    if not any("includes adapter header" in item for item in adapter_leak):
        failures.append("self-test: kernel to adapter header include not detected")

    sdk_in_kernel = include_violations(
        "src/base/leak.cpp", "#include <smsdk_ext.h>\n"
    )
    if not any("sourcemod-sdk include outside its adapter" in item for item in sdk_in_kernel):
        failures.append("self-test: SDK include in kernel not detected")

    sdk_ok = include_violations(
        "src/extension/extension.cpp", "#include <smsdk_ext.h>\n"
    )
    if sdk_ok:
        failures.append("self-test: SDK include in extension adapter falsely rejected")

    engine_leak = include_violations(
        "src/extension/extension.cpp", "#include <icvar.h>\n"
    )
    if not any("engine/SDK header outside src/binding" in item for item in engine_leak):
        failures.append("self-test: engine header outside binding not detected")
    engine_ok = include_violations(
        "src/binding/sourcemod_engine_binding.cpp", "#include <icvar.h>\n"
    )
    if engine_ok:
        failures.append("self-test: binding engine header falsely rejected")
    if engine_symbol_violation(
        "src/extension/composition_root.cpp", "g_pCVar->FindVar(\"x\");"
    ) is None:
        failures.append("self-test: engine symbol outside binding not detected")
    if engine_symbol_violation(
        "src/binding/sourcemod_engine_binding.cpp", "playerhelpers->AddClientListener(h);"
    ) is not None:
        failures.append("self-test: binding engine symbol falsely rejected")
    build_info_leak = include_violations(
        "src/extension/composition_root.cpp", '#include "binding/build_info.h"\n'
    )
    if not any("private build_info helper" in item for item in build_info_leak):
        failures.append("self-test: build_info access outside binding not detected")

    if factory_call_violation(
        "src/base/leak.cpp", "auto f = DetectCpuFeatures();"
    ) is None:
        failures.append("self-test: concrete factory call not detected")
    if factory_call_violation(
        "src/extension/composition_root.cpp",
        "runtime.features = DetectCpuFeatures();",
    ) is not None:
        failures.append("self-test: composition root factory call falsely rejected")
    if factory_call_violation("src/extension/extension.cpp", "auto r = MakeRuntime();") is not None:
        failures.append("self-test: plain MakeRuntime call falsely rejected")

    return failures


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        failures = self_test()
        if failures:
            for item in failures:
                print(f"SELF-TEST: {item}", file=sys.stderr)
            return 1
        print("module boundary checker self-test passed")
        return 0

    cmake_path = ROOT / "CMakeLists.txt"
    violations = check_target_links(cmake_path.read_text(encoding="utf-8"))
    violations.extend(check_sources())
    if violations:
        for item in violations:
            print(f"BOUNDARY: {item}", file=sys.stderr)
        return 1
    print("module boundary checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
