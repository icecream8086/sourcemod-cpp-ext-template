#!/usr/bin/env python3
"""Architecture gates for the SourceMod C++ extension template.

CMake owns target compile/link resolution. This script enforces the rules
that only make sense across the whole tree:

- template_contracts stays a dependency-free INTERFACE target;
- domain targets (template_base) never link concrete adapters or the runtime
  aggregate;
- template_runtime wires kernel + platform adapters; template_ext links it;
- concrete technology includes stay in their adapter translation units;
- SafetyHook/Zydis/SourceHook/KHook headers and symbols stay in private
  src/binding/** code, except the explicit tests/binding_fixture/** downstream
  consumer fixture; template_hook_sdk is an INTERFACE asset linked only by
  explicit binding consumers;
- public kernel headers never include SourceMod SDK / spdlog / intrinsics;
- kernel and platform code never includes extension-only headers;
- only the composition root (and dispatch itself) calls concrete factories.
- R5: the optional interaction/ MVC layer is isolated from the kernel and
  production targets; it may only use public template_ext ports and its own
  headers, and only tests/interaction/ may consume it.

Run with --self-test to exercise every rule against synthetic good/bad input;
CTest runs both modes, so a broken rule cannot silently pass.
"""

from __future__ import annotations

import json
import re
import subprocess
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
CORE_TARGETS = {
    "template_contracts",
    "template_base",
    "template_platform",
    "template_runtime",
    "template_ext",
    "template_protocol",
    "template_ingress",
    "template_ingress_host",
    "template_hot",
}
# R1: the SDK-free runtime targets may only link their explicit dependency.
STRICT_CORE_LINKS = {
    "template_protocol": {"template_contracts"},
    "template_ingress": {"template_contracts"},
    "template_ingress_host": {"template_ingress"},
    "template_hot": {"template_contracts", "template_protocol"},
}
LINK_KEYWORDS = {"PUBLIC", "PRIVATE", "INTERFACE"}
HOOK_SDK_TARGET = "template_hook_sdk"
# The prebuilt hook SDK asset is consumed only by explicit binding targets:
# the optional reference binding and the test-only downstream fixture.
HOOK_SDK_CONSUMERS = {
    "template_binding",
    "template_binding_fixture",
    "template_ingress_safetyhook",
}
L4D2_REFERENCE_TARGET = "template_l4d2_reference"
OPTIONAL_HOOK_LIBRARIES = {
    "template_ingress_safetyhook",
    L4D2_REFERENCE_TARGET,
}

# R5: the optional interaction/ MVC layer must never leak into the kernel,
# protocol, binding, extension, or any production library target. Source code
# under interaction/ (and its host test) may only include standard library
# headers, its own headers and non-adapter public template_ext ports.
INTERACTION_ROOT = "interaction/"
INTERACTION_TEST_ROOT = "tests/interaction/"
INTERACTION_TEST_TARGET = "template_interaction_tests"
INTERACTION_FORBIDDEN_PORTS = {
    "async_log.h",
    "worker_pool.h",
    "system_clock.h",
    "sourcemod_paths.h",
}
INTERACTION_BANNED_STD_HEADERS = {
    "filesystem",
    "thread",
    "mutex",
    "future",
    "condition_variable",
    "shared_mutex",
}
# Legacy C headers that are still valid standard-library includes.
INTERACTION_C_STD_HEADERS = {
    "assert.h",
    "ctype.h",
    "errno.h",
    "inttypes.h",
    "limits.h",
    "math.h",
    "stdbool.h",
    "stddef.h",
    "stdint.h",
    "stdio.h",
    "stdlib.h",
    "string.h",
    "time.h",
}
SPDLOG_SYMBOL = re.compile(r"\bspdlog\s*::")
SDK_SYMBOL = re.compile(
    r"\b(?:ISourceMod|SDKExtension|SMEXT_[A-Z0-9_]+|g_pSM)\b"
)

# R9 (finalized): hot-path source discipline. The scanner covers
# src/hot/** except src/hot/cold/**, include/template_ext/hot_*.h and
# src/runtime/ingress/hot_dispatch.{h,cpp}. Cold files may allocate, format
# strings and catch bad_alloc. Noise words in comments and string literals are
# stripped before code scanning; includes are parsed after comment stripping.
#
# Deliberate, self-tested exceptions (never a whole-file or whole-wildcard
# bypass):
#   1. std::vector is allowed only as cold-created fixed-capacity storage in
#      src/hot/world_hot_impl.h (members only; growth/mutation calls are
#      banned everywhere there) and src/runtime/ingress/hot_dispatch.h.
#   2. In hot_dispatch.h only, the control-plane maintenance method bodies
#      listed in HOT_R9_HOT_DISPATCH_COLD_METHODS may call vector
#      growth/mutation operations (assign/swap/emplace_back/push_back/clear).
#      Hot lookups and every other construct remain fully scanned there.
#   3. The move-only pimpl std::unique_ptr<Impl> is allowed only in
#      hot_world.h (declaration/private member) and world_hot.cpp (constructor
#      move); no other unique_ptr/make_unique use is allowed in scope.
HOT_R9_QUOTED_INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"]+)"')
HOT_R9_ANGLE_INCLUDE = re.compile(r'^\s*#\s*include\s*<([^>]+)>')
HOT_R9_BANNED_INCLUDES = frozenset(
    {
        "any",
        "atomic",
        "barrier",
        "chrono",
        "condition_variable",
        "cstdio",
        "cstdlib",
        "ctime",
        "deque",
        "exception",
        "filesystem",
        "format",
        "forward_list",
        "fstream",
        "functional",
        "future",
        "iostream",
        "latch",
        "list",
        "map",
        "memory",
        "mutex",
        "new",
        "optional",
        "print",
        "queue",
        "semaphore",
        "set",
        "shared_mutex",
        "sstream",
        "stack",
        "stdexcept",
        "stop_token",
        "string",
        "string_view",
        "thread",
        "unordered_map",
        "unordered_set",
        "valarray",
        "variant",
        "vector",
    }
)
HOT_R9_BANNED_INCLUDE_PREFIX = re.compile(
    r"^(?:spdlog/|safetyhook(?:\.hpp|/)|zydis(?:\.h|/)|"
    r"sourcehook(?:\.h|/)|khook(?:\.h|\.hpp|/)|"
    r"tier[01]/|vstdlib/|engine/|sourcepawn/)"
)
HOT_R9_BASE_ALLOWED_QUOTED_INCLUDES = frozenset(
    {
        "template_ext/hot_view.h",
        "template_ext/hot_world.h",
        "template_ext/protocol.h",
        "template_ext/protocol_types.h",
        "template_ext/result.h",
        "template_ext/lifetime.hpp",
        "world_hot_impl.h",
        "hot_columns.h",
        "command_buffer.h",
        "tick_arena.h",
        "flat_command_sort.h",
        "timer_wheel.h",
        "tick_pipeline.h",
        "hot_view_access.h",
    }
)
HOT_R9_FILE_QUOTED_INCLUDES = {
    # Hot dispatch implements the IngressHandlerRef trampoline contract
    # declared by the public ingress port; no other hot file may include it.
    "src/runtime/ingress/hot_dispatch.h": frozenset(
        {"template_ext/engine_ingress.h"}
    ),
}
HOT_R9_BASE_ALLOWED_ANGLE_INCLUDES = frozenset(
    {
        "algorithm",
        "array",
        "concepts",
        "cstddef",
        "cstdint",
        "limits",
        "ranges",
        "span",
        "type_traits",
        "utility",
    }
)
HOT_R9_FILE_ANGLE_INCLUDES = {
    # Public facade owns the cold pimpl through std::unique_ptr<Impl>.
    "include/template_ext/hot_world.h": frozenset({"memory"}),
    # Private implementation holds cold-created fixed-capacity vector storage
    # and needs the complete Impl type for the pimpl special members.
    "src/hot/world_hot_impl.h": frozenset({"memory", "vector"}),
    # Derived dispatch tables; vector only, growth restricted below.
    "src/runtime/ingress/hot_dispatch.h": frozenset({"vector"}),
}
HOT_R9_VECTOR_STORAGE_FILES = frozenset(
    {
        "src/hot/world_hot_impl.h",
        "src/runtime/ingress/hot_dispatch.h",
    }
)
HOT_R9_PIMPL_FILES = frozenset(
    {
        "include/template_ext/hot_world.h",
        "src/hot/world_hot.cpp",
    }
)
HOT_R9_HOT_DISPATCH_FILE = "src/runtime/ingress/hot_dispatch.h"
# Control-plane maintenance bodies in hot_dispatch.h. These run only on the
# owning thread outside dispatch (successful install/subscribe/uninstall/
# reset); the hot lookup methods are intentionally absent.
HOT_R9_HOT_DISPATCH_COLD_METHODS = (
    "EnsureCapacityForInsert",
    "Rehash",
    "Insert",
    "InsertNoGrow",
    "Erase",
    "Clear",
    "AddInstall",
    "AppendHandler",
    "ClearHandlers",
    "Quarantine",
    "RemoveInstall",
    "Reset",
    "CreateGroup",
)
HOT_R9_CODE_PATTERNS = (
    (
        "node/dynamic container",
        re.compile(
            r"\bstd::(?:map|multimap|set|multiset|unordered_map|"
            r"unordered_multimap|unordered_set|unordered_multiset|list|"
            r"forward_list|deque|queue|stack|priority_queue|valarray)\b"
        ),
    ),
    (
        "std::string/string_view",
        re.compile(
            r"\bstd::(?:basic_string|basic_string_view|string|string_view|"
            r"wstring|u16string|u32string|u8string|to_string|to_wstring)\b"
        ),
    ),
    ("std::function", re.compile(r"\bstd::(?:function|move_only_function)\b")),
    (
        "shared_ptr",
        re.compile(r"\bstd::(?:shared_ptr|make_shared|enable_shared_from_this)\b"),
    ),
    ("weak_ptr", re.compile(r"\bstd::weak_ptr\b")),
    ("make_unique", re.compile(r"\bstd::make_unique\b")),
    ("std::optional", re.compile(r"\bstd::(?:optional|nullopt)\b")),
    (
        "virtual/polymorphism",
        re.compile(r"\b(?:virtual|dynamic_cast|typeid)\b"),
    ),
    (
        "exception type",
        re.compile(
            r"\bstd::(?:exception|terminate|bad_alloc|bad_cast|bad_typeid|"
            r"bad_array_new_length|runtime_error|logic_error|invalid_argument|"
            r"out_of_range|length_error|overflow_error|underflow_error)\b"
        ),
    ),
    ("try", re.compile(r"\btry\b")),
    ("catch", re.compile(r"\bcatch\b")),
    ("throw", re.compile(r"\bthrow\b")),
    ("new", re.compile(r"\bnew\b")),
    (
        "malloc/calloc/realloc/free",
        re.compile(
            r"\b(?:malloc|calloc|realloc|free|aligned_alloc|posix_memalign|"
            r"memalign|valloc|alloca|strdup|strndup)\s*\("
        ),
    ),
    (
        "allocation",
        re.compile(r"\b(?:std::allocator(?:_traits)?|operator\s+delete)\b"),
    ),
    (
        "thread/atomic/sync",
        re.compile(
            r"\bstd::(?:thread|jthread|atomic(?:_flag|_ref)?|mutex|"
            r"recursive_mutex|timed_mutex|recursive_timed_mutex|shared_mutex|"
            r"shared_timed_mutex|lock_guard|unique_lock|scoped_lock|"
            r"shared_lock|condition_variable(?:_any)?|future|shared_future|"
            r"promise|async|call_once|once_flag|this_thread|stop_token|"
            r"stop_source|stop_callback|latch|barrier|counting_semaphore|"
            r"binary_semaphore)\b|\b(?:pthread_[A-Za-z0-9_]+|thread_local|"
            r"_Atomic)\b"
        ),
    ),
    (
        "printf/fopen/getenv",
        re.compile(
            r"\b(?:printf|fprintf|sprintf|snprintf|vprintf|vfprintf|"
            r"vsprintf|vsnprintf|puts|putchar|fputs|fputc|fopen|freopen|"
            r"fclose|fread|fwrite|fflush|perror|getenv|setenv|unsetenv|"
            r"putenv|system|exit|abort|atexit|gettimeofday|clock_gettime|"
            r"time|localtime|gmtime|strftime|clock|sleep|usleep|nanosleep)"
            r"\s*\("
        ),
    ),
    (
        "std::cout/std::cerr",
        re.compile(r"\bstd::(?:cout|cerr|clog|cin|wcout|wcerr|wclog|win)\b"),
    ),
    (
        "std::chrono/gettimeofday/clock_gettime",
        re.compile(
            r"\b(?:std::chrono|std::filesystem|std::format|std::format_to|"
            r"std::vformat|std::print|std::println|gettimeofday|"
            r"clock_gettime)\b"
        ),
    ),
    (
        "std::sort/std::stable_sort",
        re.compile(r"\bstd::(?:ranges::)?(?:stable_sort|sort)\b"),
    ),
    (
        "logging/execution boundary type",
        re.compile(
            r"\b(?:AsyncLog|EventSink|WorkerPool|TaskExecutor|TaskHandle|"
            r"TaskScope|Clock|SystemClock|LogEvent|ProgressEvent|TraceEvent|"
            r"TraceEvent)\b"
        ),
    ),
)
HOT_R9_VECTOR_MUTATION_PATTERNS = (
    (
        "vector growth",
        re.compile(
            r"\.\s*(?:push_back|emplace_back|pop_back|reserve|resize|"
            r"shrink_to_fit|insert)\s*\("
        ),
    ),
    (
        "vector mutation",
        re.compile(r"\.\s*(?:assign|swap|clear|erase|emplace)\s*\("),
    ),
)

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
        ("src/binding/build_info.h", "src/binding/l4d2/"),
    ),
)

PUBLIC_HEADER_FORBIDDEN = re.compile(
    r"^\s*#\s*include\s*[<\"](?:spdlog/|immintrin\.h|smsdk_ext\.h|"
    r"sp_vm_api\.h|ISmmPlugin\.h|sourcepawn/|cpuid\.h|intrin\.h|"
    r"(?i:safetyhook\.hpp|safetyhook/|zydis\.h|zydis/|isourcehook|"
    r"sourcehook|khook))"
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

# R3: adapter headers are only consumable from their implementation TU, the
# composition root and tests. engine_binding.h keeps its existing kernel ban
# (the whitelist only narrows the three technology adapters).
ADAPTER_HEADER_WHITELIST = {
    "template_ext/async_log.h": (
        "src/platform/async_log.cpp",
        "src/extension/composition_root.cpp",
        "tests/",
    ),
    "template_ext/worker_pool.h": (
        "src/platform/worker_pool.cpp",
        "src/extension/composition_root.cpp",
        "tests/",
    ),
    "template_ext/system_clock.h": (
        "src/extension/composition_root.cpp",
        "tests/",
    ),
}

# R2: public kernel headers never pull in technology headers. The listed
# exceptions are the existing adapter headers (worker_pool/system_clock) and
# the explicit sourcemod_paths.h test helper; every other public header
# (including build_id.h, path_types.h, event_sink.h, executor.h, ...) stays
# free of these includes and of raw std::thread/std::jthread usage.
PUBLIC_TOP_LEVEL_HEADER = re.compile(r"^include/template_ext/[^/]+\.h$")
PUBLIC_HEADER_BANNED_TECH = (
    "filesystem",
    "thread",
    "mutex",
    "future",
    "condition_variable",
)
PUBLIC_HEADER_TECH_ALLOWED = {
    "include/template_ext/worker_pool.h": frozenset(
        {"thread", "mutex", "condition_variable"}
    ),
    "include/template_ext/system_clock.h": frozenset({"thread"}),
    "include/template_ext/sourcemod_paths.h": frozenset({"filesystem"}),
}
PUBLIC_HEADER_RAW_THREAD_ALLOWED = {"include/template_ext/worker_pool.h"}
PUBLIC_HEADER_RAW_THREAD = re.compile(r"\bstd::(?:j?thread)\b")

# R4: raw revoke/unwatch primitives are reserved to the ingress runtime and
# its internal provider seam. Audited exceptions require both an explicit
# `// AUDITED_RAW_REVOKE: <reason>` annotation and an entry in the registry below
# (kept empty unless a reviewed call site is added).
RAW_REVOKE = re.compile(
    r"(?:\.|->)\s*(?:Uninstall|Unsubscribe|UnwatchEvents)\s*\("
)
RAW_REVOKE_WHITELIST = {
    "src/runtime/ingress/ingress_runtime.cpp",
    "src/binding/sourcemod_engine_binding.cpp",
    "src/runtime/ingress/provider.h",
}
# (relative path, compiled line regex, audited reason)
RAW_REVOKE_AUDITED_EXCEPTIONS: tuple[tuple[str, re.Pattern[str], str], ...] = ()
AUDITED_RAW_REVOKE = re.compile(r"//\s*AUDITED_RAW_REVOKE:\s*(\S.*)")

OWNERS_FILE = ROOT / "docs/architecture/MODULE-OWNERS.json"
GATES_FILE = ROOT / "docs/architecture/GATES-BASELINE.json"
TIDY_COVERAGE_FILE = ROOT / "docs/architecture/TIDY-COVERAGE.json"
CODEOWNERS_FILE = ROOT / "CODEOWNERS"
PROJECT_CMAKE_FILES = (
    "CMakeLists.txt",
    "tests/binding_fixture/CMakeLists.txt",
)
OWNED_ROOTS = (
    "include",
    "src",
    "tests",
    "interaction",
    "formal",
    "docs",
    "scripts",
    "cmake",
    ".github",
    "containers",
    "gamedata",
    "packaging",
    "plugins",
    "bench",
    "verify",
)
OWNED_ROOT_FILES = (
    "CMakeLists.txt",
    "CMakePresets.json",
    "CODEOWNERS",
    ".clang-tidy",
    "README.md",
    "AGENTS.md",
)
ROLE_HANDLE = re.compile(
    r"^@[A-Za-z0-9][A-Za-z0-9_-]*(?:/[A-Za-z0-9][A-Za-z0-9_.-]*)?$"
)
NOLINT = re.compile(r"\bNOLINT[A-Z]*\b")


def adapter_header_for(include_target: str) -> str | None:
    if include_target in ADAPTER_HEADERS:
        return include_target
    if "/" in include_target and not include_target.startswith("template_ext/"):
        return None
    basename = include_target.rsplit("/", 1)[-1]
    for header in ADAPTER_HEADERS:
        if header.rsplit("/", 1)[-1] == basename:
            return header
    return None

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
    r"tier[01]/|engine/|vstdlib/|eiface\.h)$"
)
ENGINE_SYMBOL = re.compile(
    r"\b(?:g_pCVar|ICvar|IConVar|ConVar|playerhelpers|gameconfs|"
    r"InstallGlobalChangeCallback|RemoveGlobalChangeCallback|FindVar|"
    r"CreateTimer|KillTimer)\b"
)

# SafetyHook, Zydis, SourceHook and KHook are hook-backend implementation
# details. Production code may use their headers/symbols only in private
# translation units under src/binding/**. The one explicit test exception is
# the standalone downstream binding fixture (tests/binding_fixture/**), which
# links the fake SDK stub target and is never compiled into the extension.
HOOK_INCLUDE = re.compile(
    r"^(?:safetyhook\.hpp|safetyhook/.*|zydis\.h|zydis/.*|"
    r"isourcehook\.h|sourcehook\.h|sourcehook/.*|"
    r"khook\.h|khook\.hpp|khook/.*)$",
    re.IGNORECASE,
)
HOOK_ALLOWED_PREFIXES = ("src/binding/", "tests/binding_fixture/")
HOOK_SYMBOL = re.compile(
    r"\b(?:safetyhook\s*::|SafetyHook\b|Zydis[A-Z][A-Za-z0-9_]*\b|"
    r"Zydis::|ZYAN_[A-Za-z0-9_]*\b|ISourceHook\b|SourceHook\b|"
    r"g_SourceHook\b|SH_(?:ADD|REMOVE|DECL|CALL|START|END)[A-Z0-9_]*\b|"
    r"IKHook\b|KHook[A-Za-z0-9_]*\b|g_KHook\b)"
)


def rel(path: Path) -> str:
    return path.relative_to(ROOT).as_posix()


def source_files() -> list[Path]:
    files: list[Path] = []
    for base in ("include", "src", "tests", "interaction"):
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
    definitions: dict[str, list[list[str]]] = {}
    for args in cmake_calls(normalized, "target_compile_definitions"):
        definitions.setdefault(args[0], []).append(args[1:])
    return libraries, links, includes, definitions


def parse_cmake_targets(cmake_text: str) -> set[str]:
    normalized = strip_cmake_comments(cmake_text)
    targets: set[str] = set()
    for call in ("add_library", "add_executable"):
        for args in cmake_calls(normalized, call):
            if args:
                targets.add(args[0])
    return targets


def check_target_links(cmake_text: str) -> list[str]:
    violations: list[str] = []
    libraries, links, includes, definitions = parse_cmake(cmake_text)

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
            "template_ingress_host",
            "template_hook_sdk",
        }
        for linked in sorted(links.get("template_binding", set()) - allowed_links):
            violations.append(
                f"CMake: template_binding may only link template_contracts, got {linked}"
            )

    # Hook SDK asset boundaries. template_hook_sdk is an INTERFACE asset over
    # prebuilt static archives (never a shared library). Only explicit binding
    # consumers (reference template_binding and the test fixture) may link it;
    # core/runtime targets never gain its includes, links or definitions.
    if HOOK_SDK_TARGET in libraries:
        if libraries[HOOK_SDK_TARGET] != "INTERFACE":
            violations.append(
                "CMake: template_hook_sdk must remain an INTERFACE target"
            )
        for args in includes.get(HOOK_SDK_TARGET, []):
            if "SYSTEM" not in args or "INTERFACE" not in args:
                violations.append(
                    "CMake: template_hook_sdk include dirs must be SYSTEM INTERFACE"
                )
        for target in sorted(links):
            if (
                target not in HOOK_SDK_CONSUMERS
                and HOOK_SDK_TARGET in links.get(target, set())
            ):
                violations.append(
                    f"CMake: {target} links template_hook_sdk outside explicit "
                    "binding consumers"
                )
    if "template_binding_fixture" in libraries:
        allowed_links = {
            "PUBLIC",
            "PRIVATE",
            "INTERFACE",
            HOOK_SDK_TARGET,
        }
        for linked in sorted(
            links.get("template_binding_fixture", set()) - allowed_links
        ):
            violations.append(
                "CMake: template_binding_fixture may only link "
                f"template_hook_sdk, got {linked}"
            )
    # The L4D2 reference binding is an independent optional hook library: it
    # may only depend on the typed safetyhook provider and the SDK-free ingress
    # runtime. Core/extension targets never gain it.
    if L4D2_REFERENCE_TARGET in libraries:
        allowed_links = {
            "PUBLIC",
            "PRIVATE",
            "INTERFACE",
            "template_ingress_safetyhook",
            "template_ingress",
            "template_contracts",
        }
        for linked in sorted(
            links.get(L4D2_REFERENCE_TARGET, set()) - allowed_links
        ):
            violations.append(
                f"CMake: {L4D2_REFERENCE_TARGET} may only link the typed "
                f"hook provider/ingress layer, got {linked}"
            )
    for target in sorted(CORE_TARGETS):
        for linked in sorted(links.get(target, set()) & OPTIONAL_HOOK_LIBRARIES):
            violations.append(
                f"CMake: core target {target} links optional hook library {linked}"
            )
    for target in sorted(CORE_TARGETS):
        for args in includes.get(target, []):
            if any(
                "TEMPLATE_HOOK_SDK_DIR" in token
                or "safetyhook" in token.lower()
                or "zydis" in token.lower()
                for token in args
            ):
                violations.append(
                    f"CMake: core target {target} exposes hook SDK include path"
                )
        for args in definitions.get(target, []):
            if any("TEMPLATE_EXT_HOOK_SDK" in token for token in args):
                violations.append(
                    f"CMake: core target {target} receives TEMPLATE_EXT_HOOK_SDK "
                    "definition"
                )

    # R1: protocol/ingress/ingress_host are core targets with an explicit link
    # and include whitelist. They may never gain hook, optional adapter,
    # logger, runtime or binding dependencies.
    for target, allowed_links in sorted(STRICT_CORE_LINKS.items()):
        if target not in libraries:
            violations.append(f"CMake: required core target missing: {target}")
            continue
        linked_tokens = links.get(target, set())
        linked_libraries = linked_tokens - LINK_KEYWORDS
        for linked in sorted(linked_libraries - allowed_links):
            violations.append(
                f"CMake: core target {target} links disallowed library {linked} "
                f"(allowed: {', '.join(sorted(allowed_links))})"
            )
        for required in sorted(allowed_links - linked_libraries):
            violations.append(
                f"CMake: core target {target} does not link {required}"
            )
        if "PUBLIC" not in linked_tokens:
            violations.append(
                f"CMake: core target {target} must link its dependency PUBLIC"
            )
        for args in includes.get(target, []):
            if not args:
                continue
            visibility = args[0] if args[0] in LINK_KEYWORDS else "PLAIN"
            tokens = args[1:] if args[0] in LINK_KEYWORDS else args
            for token in tokens:
                if visibility != "PRIVATE" and (
                    "include/extension" in token
                    or token in {"src", "include/src"}
                ):
                    violations.append(
                        f"CMake: core target {target} exposes private include "
                        f"root {token}"
                    )
    violations.extend(interaction_target_violations(cmake_text))
    return violations


def is_interaction_path(token: str) -> bool:
    clean = token.replace("\\", "/")
    return (
        clean == "interaction"
        or clean.startswith(INTERACTION_ROOT)
        or f"/{INTERACTION_ROOT}" in clean
    )


def interaction_include_allowed(include_target: str) -> tuple[bool, str]:
    clean = include_target.replace("\\", "/").strip()
    if clean.startswith(INTERACTION_ROOT):
        return True, ""
    if clean.startswith("template_ext/"):
        rest = clean[len("template_ext/") :]
        if "/" in rest or rest in INTERACTION_FORBIDDEN_PORTS:
            return False, f"is outside the public-port allowlist ({include_target})"
        return True, ""
    if clean in INTERACTION_BANNED_STD_HEADERS:
        return False, f"uses forbidden threading/FS header ({include_target})"
    if "/" not in clean and not clean.endswith((".h", ".hpp")):
        return True, ""
    if clean in INTERACTION_C_STD_HEADERS:
        return True, ""
    return False, f"is outside the public-port allowlist ({include_target})"


def interaction_target_violations(cmake_text: str) -> list[str]:
    """R5 CMake guard: no production/library target links or compiles the
    optional interaction example, and the layer never becomes a library."""
    violations: list[str] = []
    text = strip_cmake_comments(cmake_text)
    libraries, links, includes, _definitions = parse_cmake(text)
    for call in ("add_library", "add_executable"):
        for args in cmake_calls(text, call):
            if not args:
                continue
            name = args[0]
            sources = args[2:] if call == "add_library" else args[1:]
            has_interaction_source = any(
                is_interaction_path(token) for token in sources
            )
            if call == "add_library":
                if "interaction" in name.lower():
                    violations.append(
                        "CMake: interaction example must not produce library "
                        f"target {name}"
                    )
                if has_interaction_source:
                    violations.append(
                        f"CMake: target {name} must not compile interaction "
                        f"source (only {INTERACTION_TEST_TARGET} may)"
                    )
            elif has_interaction_source and name != INTERACTION_TEST_TARGET:
                violations.append(
                    f"CMake: target {name} must not compile interaction source "
                    f"(only {INTERACTION_TEST_TARGET} may)"
                )
    for args in cmake_calls(text, "target_sources"):
        if (
            args
            and args[0] != INTERACTION_TEST_TARGET
            and any(is_interaction_path(token) for token in args[1:])
        ):
            violations.append(
                f"CMake: target {args[0]} must not compile interaction source "
                f"(only {INTERACTION_TEST_TARGET} may)"
            )
    for target in sorted(links):
        for dep in sorted(links[target]):
            if dep in LINK_KEYWORDS or "interaction" not in dep.lower():
                continue
            if target == INTERACTION_TEST_TARGET:
                violations.append(
                    f"CMake: {target} compiles interaction sources directly "
                    f"and must not link interaction target {dep}"
                )
            elif target in libraries and target.startswith("template_"):
                violations.append(
                    f"CMake: template_* library target {target} must not link "
                    f"interaction target {dep}"
                )
            else:
                violations.append(
                    f"CMake: target {target} must not link interaction target {dep}"
                )
    for target in sorted(includes):
        if target == INTERACTION_TEST_TARGET:
            continue
        for args in includes[target]:
            for token in args:
                if "interaction" in token.lower():
                    violations.append(
                        f"CMake: target {target} must not expose interaction "
                        f"include path {token}"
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
    violations: list[str] = []
    # Tests deliberately exercise third-party headers and every include root,
    # but hook SDK headers are only allowed in production src/binding/** or the
    # explicitly listed downstream binding fixture.
    is_test_or_vendor = relative.startswith(("tests/", "third_party/"))
    public_kernel_header = relative.startswith("include/template_ext/") and not relative.startswith(
        "include/template_ext/extension/"
    )
    public_header = bool(PUBLIC_TOP_LEVEL_HEADER.match(relative))
    interaction_owner = relative.startswith(INTERACTION_ROOT)
    interaction_test = relative.startswith(INTERACTION_TEST_ROOT)
    interaction_scoped = interaction_owner or interaction_test
    for number, line in enumerate(text.splitlines(), 1):
        match = INCLUDE_LINE.match(line)
        if match is not None:
            include_target = match.group(1)
            if HOOK_INCLUDE.match(include_target) and not relative.startswith(
                HOOK_ALLOWED_PREFIXES
            ):
                violations.append(
                    f"{relative}:{number}: hook SDK header outside src/binding "
                    f"or tests/binding_fixture ({include_target})"
                )
            # R5: only interaction/ and tests/interaction/ may include the
            # optional layer; those files in turn may only include standard
            # library headers, their own headers and public ports.
            if interaction_scoped:
                allowed_include, reason = interaction_include_allowed(
                    include_target
                )
                if not allowed_include:
                    violations.append(
                        f"{relative}:{number}: interaction layer include "
                        f"{reason}"
                    )
            elif is_interaction_path(include_target):
                violations.append(
                    f"{relative}:{number}: interaction layer include is only "
                    f"allowed from interaction/ or tests/interaction/ "
                    f"({include_target})"
                )
        if is_test_or_vendor:
            # The downstream binding fixture may include fake hook SDK headers,
            # but it must not pull in SourceMod/engine SDK headers either.
            if relative.startswith("tests/binding_fixture/") and match is not None:
                for label, pattern, _allowed in TECHNOLOGY_INCLUDE_RULES:
                    if pattern.search(include_target):
                        violations.append(
                            f"{relative}:{number}: {label} include outside its "
                            f"adapter ({include_target})"
                        )
                if ENGINE_INCLUDE.search(include_target):
                    violations.append(
                        f"{relative}:{number}: engine/SDK header outside src/binding "
                        f"({include_target})"
                    )
            continue
        if public_kernel_header and PUBLIC_HEADER_FORBIDDEN.search(line):
            violations.append(
                f"{relative}:{number}: concrete technology in public kernel header"
            )
        if not match:
            continue
        include_target = match.group(1)

        # R2: public headers stay free of technology includes. Adapter
        # headers are the only documented standard-library exceptions.
        if public_header:
            allowed_tech = PUBLIC_HEADER_TECH_ALLOWED.get(relative, frozenset())
            if include_target in PUBLIC_HEADER_BANNED_TECH:
                if include_target not in allowed_tech:
                    violations.append(
                        f"{relative}:{number}: public header includes forbidden "
                        f"technology header <{include_target}>"
                    )
            if include_target.rsplit("/", 1)[-1] == "sourcemod_paths.h":
                violations.append(
                    f"{relative}:{number}: public header includes forbidden "
                    f"path header {include_target}"
                )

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

        if include_target.rsplit("/", 1)[-1] == "sourcemod_paths.h" and not (
            relative.startswith("tests/")
            or relative == "include/template_ext/sourcemod_paths.h"
        ):
            violations.append(
                f"{relative}:{number}: sourcemod_paths.h is restricted to tests "
                f"({include_target})"
            )

        adapter = adapter_header_for(include_target)
        if adapter is not None:
            if is_kernel_file(relative):
                if public_header:
                    violations.append(
                        f"{relative}:{number}: public header includes adapter "
                        f"header {adapter}"
                    )
                else:
                    violations.append(
                        f"{relative}:{number}: kernel code includes adapter "
                        f"header {include_target}"
                    )
            # R3: adapter headers are whitelisted per implementation TU.
            if adapter in ADAPTER_HEADER_WHITELIST:
                allowed_prefixes = ADAPTER_HEADER_WHITELIST[adapter]
                if not any(
                    relative == prefix or relative.startswith(prefix)
                    for prefix in allowed_prefixes
                ):
                    violations.append(
                        f"{relative}:{number}: adapter header {adapter} outside "
                        "its usage whitelist"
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
    if public_header and relative not in PUBLIC_HEADER_RAW_THREAD_ALLOWED:
        for number, line in enumerate(strip_comments(text).splitlines(), 1):
            if PUBLIC_HEADER_RAW_THREAD.search(line):
                violations.append(
                    f"{relative}:{number}: public header uses raw "
                    "std::thread/std::jthread"
                )
    if interaction_scoped:
        for number, line in enumerate(strip_comments(text).splitlines(), 1):
            if ENGINE_SYMBOL.search(line):
                violations.append(
                    f"{relative}:{number}: interaction code uses engine-owned "
                    "symbol"
                )
            if HOOK_SYMBOL.search(line):
                violations.append(
                    f"{relative}:{number}: interaction code uses hook SDK symbol"
                )
            if SPDLOG_SYMBOL.search(line):
                violations.append(
                    f"{relative}:{number}: interaction code uses spdlog symbol"
                )
            if SDK_SYMBOL.search(line):
                violations.append(
                    f"{relative}:{number}: interaction code uses SourceMod SDK "
                    "symbol"
                )
            if RAW_THREAD.search(line):
                violations.append(
                    f"{relative}:{number}: interaction code uses raw "
                    "std::thread/std::jthread"
                )
    return violations


def raw_revoke_violations(
    relative: str,
    text: str,
    audited_exceptions: tuple[tuple[str, re.Pattern[str], str], ...] = (),
) -> list[str]:
    if not relative.startswith("src/"):
        return []
    if relative in RAW_REVOKE_WHITELIST:
        return []
    violations: list[str] = []
    raw_lines = text.splitlines()
    for number, line in enumerate(strip_comments(text).splitlines(), 1):
        match = RAW_REVOKE.search(line)
        if match is None:
            continue
        annotated = False
        for probe in (number, number - 1):
            if 1 <= probe <= len(raw_lines):
                marker = AUDITED_RAW_REVOKE.search(raw_lines[probe - 1])
                if marker is not None and marker.group(1).strip():
                    annotated = True
                    break
        audited = annotated and any(
            relative == path and pattern.search(line)
            for path, pattern, _reason in audited_exceptions
        )
        if audited:
            continue
        violations.append(
            f"{relative}:{number}: raw revoke call {match.group(0).strip()} "
            "outside the ingress/binding owner whitelist (use a lease/"
            "Release(); audited exceptions require AUDITED_RAW_REVOKE + registry)"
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
    if relative.startswith(
        ("tests/", "third_party/", "src/binding/", INTERACTION_ROOT)
    ):
        return None
    if ENGINE_SYMBOL.search(line):
        return "engine-owned symbol outside src/binding"
    return None


def hook_symbol_violation(relative: str, line: str) -> str | None:
    if relative.startswith(
        HOOK_ALLOWED_PREFIXES + (INTERACTION_ROOT, INTERACTION_TEST_ROOT)
    ):
        return None
    if HOOK_SYMBOL.search(line):
        return "hook SDK symbol outside src/binding or tests/binding_fixture"
    return None


def strip_comments(text: str) -> str:
    def replace(match: re.Match[str]) -> str:
        token = match.group(0)
        if token.startswith("//"):
            return ""
        return "\n" * token.count("\n")

    return re.sub(r"/\*.*?\*/|//[^\n]*", replace, text, flags=re.DOTALL)


def is_hot_discipline_path(relative: str) -> bool:
    if relative.startswith("src/hot/"):
        return not relative.startswith("src/hot/cold/")
    if re.match(r"^include/template_ext/hot_[^/]+\.h$", relative) is not None:
        return True
    return relative in {
        "src/runtime/ingress/hot_dispatch.h",
        "src/runtime/ingress/hot_dispatch.cpp",
    }


def strip_comments_and_strings(text: str) -> str:
    """Blank comments and string/char literals while preserving line count."""
    out: list[str] = []
    i = 0
    length = len(text)
    raw_prefixes = ('u8R"', 'uR"', 'UR"', 'LR"', 'R"')
    while i < length:
        char = text[i]
        if char == "/" and i + 1 < length and text[i + 1] == "/":
            out.append(" ")
            out.append(" ")
            i += 2
            while i < length and text[i] != "\n":
                out.append(" ")
                i += 1
            continue
        if char == "/" and i + 1 < length and text[i + 1] == "*":
            out.append(" ")
            out.append(" ")
            i += 2
            while i < length:
                if text[i] == "*" and i + 1 < length and text[i + 1] == "/":
                    out.append(" ")
                    out.append(" ")
                    i += 2
                    break
                out.append("\n" if text[i] == "\n" else " ")
                i += 1
            continue
        raw_prefix = next(
            (prefix for prefix in raw_prefixes if text.startswith(prefix, i)),
            None,
        )
        if raw_prefix is not None:
            delimiter_start = i + len(raw_prefix)
            paren = text.find("(", delimiter_start)
            if paren != -1 and paren - delimiter_start <= 16:
                delimiter = text[delimiter_start:paren]
                closing = ")" + delimiter + '"'
                end = text.find(closing, paren + 1)
                if end != -1:
                    end += len(closing)
                    out.extend(
                        "\n" if text[index] == "\n" else " "
                        for index in range(i, end)
                    )
                    i = end
                    continue
        # C++14 digit separators (1'000) are not character literals.
        is_digit_separator = (
            char == "'"
            and i > 0
            and text[i - 1].isdigit()
            and i + 1 < length
            and text[i + 1].isalnum()
        )
        if (char == '"' or char == "'") and not is_digit_separator:
            quote = char
            out.append(" ")
            i += 1
            while i < length:
                current = text[i]
                if current == "\\" and i + 1 < length:
                    out.append(" ")
                    out.append("\n" if text[i + 1] == "\n" else " ")
                    i += 2
                    continue
                if current == quote:
                    out.append(" ")
                    i += 1
                    break
                out.append("\n" if current == "\n" else " ")
                i += 1
            continue
        out.append(char)
        i += 1
    return "".join(out)


def _hot_r9_matching_delimiter(
    text: str, open_index: int, open_char: str, close_char: str
) -> int | None:
    depth = 0
    for index in range(open_index, len(text)):
        if text[index] == open_char:
            depth += 1
        elif text[index] == close_char:
            depth -= 1
            if depth == 0:
                return index
    return None


def hot_r9_hot_dispatch_cold_lines(relative: str, code: str) -> set[int]:
    """Line numbers of hot_dispatch.h control-plane maintenance bodies."""
    if relative != HOT_R9_HOT_DISPATCH_FILE:
        return set()
    allowed: set[int] = set()
    for method in HOT_R9_HOT_DISPATCH_COLD_METHODS:
        for match in re.finditer(rf"\b{re.escape(method)}\s*\(", code):
            open_paren = match.end() - 1
            close_paren = _hot_r9_matching_delimiter(code, open_paren, "(", ")")
            if close_paren is None:
                continue
            brace = code.find("{", close_paren + 1)
            if brace == -1:
                continue
            # Reject calls/conditions (e.g. `if (x.Insert()) {`) and
            # declarations: only a direct method signature may precede `{`.
            between = code[close_paren + 1 : brace]
            if re.search(r"[()=;{}]", between) or len(between) > 160:
                continue
            close_brace = _hot_r9_matching_delimiter(code, brace, "{", "}")
            if close_brace is None:
                continue
            first_line = code.count("\n", 0, brace) + 1
            last_line = code.count("\n", 0, close_brace) + 1
            allowed.update(range(first_line, last_line + 1))
    return allowed


def hot_discipline_violations(relative: str, text: str) -> list[str]:
    if not is_hot_discipline_path(relative):
        return []
    violations: list[str] = []
    allowed_quoted = HOT_R9_BASE_ALLOWED_QUOTED_INCLUDES | HOT_R9_FILE_QUOTED_INCLUDES.get(
        relative, frozenset()
    )
    allowed_angle = HOT_R9_BASE_ALLOWED_ANGLE_INCLUDES | HOT_R9_FILE_ANGLE_INCLUDES.get(
        relative, frozenset()
    )
    for number, line in enumerate(strip_comments(text).splitlines(), 1):
        quoted = HOT_R9_QUOTED_INCLUDE.match(line)
        if quoted is not None:
            target = quoted.group(1)
            if target not in allowed_quoted:
                violations.append(
                    f"{relative}:{number}: R9 hot path includes non-allowlisted "
                    f"quoted header {target}"
                )
            continue
        angle = HOT_R9_ANGLE_INCLUDE.match(line)
        if angle is not None:
            target = angle.group(1)
            forbidden = (
                target in HOT_R9_BANNED_INCLUDES
                or HOT_R9_BANNED_INCLUDE_PREFIX.match(target) is not None
                or HOOK_INCLUDE.match(target) is not None
                or ENGINE_INCLUDE.match(target) is not None
            )
            if target not in allowed_angle:
                if forbidden:
                    violations.append(
                        f"{relative}:{number}: R9 hot path includes forbidden "
                        f"header <{target}>"
                    )
                else:
                    violations.append(
                        f"{relative}:{number}: R9 hot path includes "
                        f"non-allowlisted header <{target}>"
                    )
    code = strip_comments_and_strings(text)
    cold_vector_lines = hot_r9_hot_dispatch_cold_lines(relative, code)
    for number, line in enumerate(code.splitlines(), 1):
        for label, pattern in HOT_R9_CODE_PATTERNS:
            if pattern.search(line):
                violations.append(
                    f"{relative}:{number}: R9 hot path uses forbidden "
                    f"construct {label}"
                )
        vector_use = re.search(r"\bstd::vector\b", line)
        if vector_use is not None and relative not in HOT_R9_VECTOR_STORAGE_FILES:
            violations.append(
                f"{relative}:{number}: R9 hot path uses forbidden construct "
                "std::vector outside fixed-storage files"
            )
        for match in re.finditer(r"\bdelete\b", line):
            prefix = line[: match.start()].rstrip()
            if not prefix.endswith("="):
                violations.append(
                    f"{relative}:{number}: R9 hot path uses forbidden "
                    "construct delete"
                )
        if number not in cold_vector_lines:
            for label, pattern in HOT_R9_VECTOR_MUTATION_PATTERNS:
                if pattern.search(line):
                    violations.append(
                        f"{relative}:{number}: R9 hot path uses forbidden "
                        f"construct {label}"
                    )
        for match in re.finditer(r"\b(?:std::)?unique_ptr\b", line):
            remainder = line[match.end() :]
            pimpl_ok = (
                relative in HOT_R9_PIMPL_FILES
                and match.group(0) == "std::unique_ptr"
                and re.match(r"\s*<\s*Impl\s*>", remainder) is not None
            )
            if not pimpl_ok:
                violations.append(
                    f"{relative}:{number}: R9 hot path uses forbidden "
                    "construct unique_ptr"
                )
        if SPDLOG_SYMBOL.search(line) or SDK_SYMBOL.search(line):
            violations.append(
                f"{relative}:{number}: R9 hot path uses third-party/SDK symbol"
            )
        if HOOK_SYMBOL.search(line) or ENGINE_SYMBOL.search(line):
            violations.append(
                f"{relative}:{number}: R9 hot path uses engine/hook symbol"
            )
    return violations


def check_sources() -> list[str]:
    violations: list[str] = []
    for path in source_files():
        name = rel(path)
        text = path.read_text(encoding="utf-8", errors="replace")
        violations.extend(include_violations(name, text))
        violations.extend(hot_discipline_violations(name, text))
        violations.extend(raw_revoke_violations(name, text))
        for number, line in enumerate(strip_comments(text).splitlines(), 1):
            factory = factory_call_violation(name, line)
            if factory:
                violations.append(f"{name}:{number}: {factory}")
            engine = engine_symbol_violation(name, line)
            if engine:
                violations.append(f"{name}:{number}: {engine}")
            hook = hook_symbol_violation(name, line)
            if hook:
                violations.append(f"{name}:{number}: {hook}")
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
    add_library(template_hook_sdk INTERFACE)
    target_include_directories(template_hook_sdk SYSTEM INTERFACE "${TEMPLATE_HOOK_SDK_DIR}/include")
    target_link_libraries(template_hook_sdk INTERFACE "${TEMPLATE_HOOK_SDK_DIR}/lib/linux64/libsafetyhook.a" "${TEMPLATE_HOOK_SDK_DIR}/lib/linux64/libZydis.a")
    add_library(template_base STATIC a.cpp)
    target_link_libraries(template_base PUBLIC template_contracts)
    add_library(template_platform STATIC p.cpp)
    target_link_libraries(template_platform PUBLIC template_contracts)
    add_library(template_async_log STATIC l.cpp)
    target_link_libraries(template_async_log PUBLIC template_contracts)
    add_library(template_protocol STATIC proto.cpp)
    target_link_libraries(template_protocol PUBLIC template_contracts)
    add_library(template_ingress STATIC ing.cpp)
    target_link_libraries(template_ingress PUBLIC template_contracts)
    add_library(template_ingress_host STATIC host.cpp)
    target_link_libraries(template_ingress_host PUBLIC template_ingress)
    add_library(template_hot STATIC hot.cpp)
    target_link_libraries(template_hot PUBLIC template_contracts template_protocol)
    add_library(template_binding STATIC b.cpp)
    target_link_libraries(template_binding PUBLIC template_contracts PRIVATE template_hook_sdk)
    add_library(template_binding_fixture STATIC f.cpp)
    target_link_libraries(template_binding_fixture PRIVATE template_hook_sdk)
    add_library(template_ingress_safetyhook STATIC s.cpp)
    target_link_libraries(template_ingress_safetyhook PUBLIC template_contracts PRIVATE template_hook_sdk)
    add_library(template_l4d2_reference STATIC l.cpp)
    target_link_libraries(template_l4d2_reference PUBLIC template_ingress_safetyhook PRIVATE template_ingress)
    add_library(template_runtime INTERFACE)
    target_link_libraries(template_runtime INTERFACE template_base template_platform)
    add_library(template_ext SHARED e.cpp)
    target_link_libraries(template_ext PRIVATE template_runtime)
"""


def _load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def _glob_regex(pattern: str) -> re.Pattern[str]:
    out = ["^"]
    index = 0
    while index < len(pattern):
        if pattern.startswith("**", index):
            out.append(".*")
            index += 2
        elif pattern[index] == "*":
            out.append("[^/]*")
            index += 1
        elif pattern[index] == "?":
            out.append("[^/]")
            index += 1
        else:
            out.append(re.escape(pattern[index]))
            index += 1
    out.append("$")
    return re.compile("".join(out))


def path_matches(pattern: str, path: str) -> bool:
    return bool(_glob_regex(pattern).match(path))


def generate_codeowners(owners: dict) -> str:
    roles = owners.get("roles", {})
    modules = owners.get("modules", [])
    entries: list[tuple[str, list[str]]] = []
    seen: dict[str, str] = {}
    if not isinstance(roles, dict) or not isinstance(modules, list):
        raise ValueError("MODULE-OWNERS.json must contain roles and modules")
    for module in modules:
        if not isinstance(module, dict):
            raise ValueError("MODULE-OWNERS.json module entry must be an object")
        module_id = str(module.get("id", "<unknown>"))
        role = roles.get(module.get("owner"), {})
        handles = role.get("handles", []) if isinstance(role, dict) else []
        clean_handles = [
            str(handle).strip()
            for handle in handles
            if isinstance(handle, str) and handle.strip()
        ]
        for pattern in module.get("paths", []) or []:
            pattern = str(pattern).strip()
            if not pattern:
                continue
            if pattern in seen and seen[pattern] != module_id:
                raise ValueError(
                    f"duplicate owner path {pattern} in {seen[pattern]} and {module_id}"
                )
            seen[pattern] = module_id
            entries.append((pattern, clean_handles))

    def sort_key(item: tuple[str, list[str]]) -> tuple[int, int, str]:
        pattern = item[0]
        if pattern.endswith("/**"):
            return (0, len(pattern) - 3, pattern)
        return (1, len(pattern), pattern)

    entries.sort(key=sort_key)
    lines = [
        "# Generated by scripts/check_module_boundaries.py --owners --write-codeowners",
        "# Source of truth: docs/architecture/MODULE-OWNERS.json. Do not edit by hand.",
        "# Less specific patterns are listed first; later matching patterns win.",
        "",
    ]
    for pattern, handles in entries:
        lines.append(f"{pattern} {' '.join(handles)}".rstrip())
    return "\n".join(lines) + "\n"


def parse_codeowners(text: str):
    entries: list[tuple[int, str, list[str]]] = []
    errors: list[str] = []
    for number, line in enumerate(text.splitlines(), 1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        parts = stripped.split()
        if len(parts) < 2:
            errors.append(f"CODEOWNERS:{number}: pattern without owner: {stripped}")
            continue
        entries.append((number, parts[0], parts[1:]))
    return entries, errors


def owner_patterns(owners: dict) -> list[tuple[str, str]]:
    patterns: list[tuple[str, str]] = []
    for module in owners.get("modules", []) or []:
        if not isinstance(module, dict):
            continue
        module_id = str(module.get("id", "<unknown>"))
        for pattern in module.get("paths", []) or []:
            if isinstance(pattern, str) and pattern.strip():
                patterns.append((pattern.strip(), module_id))
    return patterns


def validate_owners(
    owners: dict,
    cmake_targets: set[str],
    tracked_files: list[str],
    public_headers: list[str],
    codeowners_text: str,
) -> list[str]:
    violations: list[str] = []
    if not isinstance(owners, dict):
        return ["MODULE-OWNERS.json root must be an object"]
    if owners.get("schema") != 1:
        violations.append("MODULE-OWNERS.json schema must be 1")
    roles = owners.get("roles")
    if not isinstance(roles, dict) or not roles:
        violations.append("MODULE-OWNERS.json roles must be a non-empty object")
        roles = {}
    valid_roles: set[str] = set()
    for role_id, role in sorted(roles.items()):
        if not isinstance(role, dict):
            violations.append(f"owner role {role_id} must be an object")
            continue
        handles = role.get("handles")
        if not isinstance(handles, list) or not handles:
            violations.append(f"owner role {role_id} has no handles")
            continue
        role_ok = True
        for handle in handles:
            if not isinstance(handle, str) or ROLE_HANDLE.match(handle) is None:
                violations.append(
                    f"owner role {role_id} has invalid handle {handle!r} "
                    "(expected @user or @org/team)"
                )
                role_ok = False
        if role_ok:
            valid_roles.add(role_id)
    modules = owners.get("modules")
    if not isinstance(modules, list) or not modules:
        violations.append("MODULE-OWNERS.json modules must be a non-empty list")
        modules = []
    module_ids: set[str] = set()
    target_to_modules: dict[str, list[str]] = {}
    all_patterns: list[str] = []
    pattern_seen: dict[str, str] = {}
    contracts = None
    for module in modules:
        if not isinstance(module, dict):
            violations.append("MODULE-OWNERS.json module entry must be an object")
            continue
        module_id = module.get("id")
        if not isinstance(module_id, str) or not module_id:
            violations.append("MODULE-OWNERS.json module id must be a non-empty string")
            module_id = "<missing>"
        elif module_id in module_ids:
            violations.append(f"MODULE-OWNERS.json duplicate module id {module_id}")
        module_ids.add(module_id)
        owner = module.get("owner")
        if not isinstance(owner, str) or not owner:
            violations.append(f"module {module_id} has no owner")
        elif owner not in roles:
            violations.append(f"module {module_id} owner {owner} is not a role")
        elif owner not in valid_roles:
            violations.append(
                f"module {module_id} owner role {owner} has no valid handles"
            )
        backup = module.get("backup")
        if backup is not None and (
            not isinstance(backup, str)
            or backup not in roles
            or backup not in valid_roles
        ):
            violations.append(f"module {module_id} backup {backup!r} is not a valid role")
        paths = module.get("paths")
        if not isinstance(paths, list) or not paths:
            violations.append(f"module {module_id} paths must be a non-empty list")
            paths = []
        clean_paths: list[str] = []
        for pattern in paths:
            if not isinstance(pattern, str) or not pattern.strip():
                violations.append(f"module {module_id} has an empty path pattern")
                continue
            pattern = pattern.strip()
            if pattern in pattern_seen and pattern_seen[pattern] != module_id:
                violations.append(
                    f"owner path {pattern} mapped to multiple modules: "
                    f"{pattern_seen[pattern]}, {module_id}"
                )
            pattern_seen[pattern] = module_id
            clean_paths.append(pattern)
            all_patterns.append(pattern)
        targets = module.get("targets")
        if not isinstance(targets, list):
            violations.append(f"module {module_id} targets must be a list")
            targets = []
        for target in targets:
            if not isinstance(target, str) or not target:
                violations.append(f"module {module_id} has an invalid target entry")
                continue
            target_to_modules.setdefault(target, []).append(module_id)
            if target not in cmake_targets:
                violations.append(
                    f"MODULE-OWNERS.json lists unknown target {target} in module {module_id}"
                )
        if module_id == "contracts":
            contracts = clean_paths
    for target in sorted(cmake_targets):
        owners_for_target = target_to_modules.get(target, [])
        if not owners_for_target:
            violations.append(
                f"CMake target {target} has no owner in MODULE-OWNERS.json"
            )
        elif len(owners_for_target) > 1:
            violations.append(
                f"CMake target {target} mapped to multiple modules: "
                + ", ".join(owners_for_target)
            )
    required_files: list[str] = []
    for tracked in tracked_files:
        top = tracked.split("/", 1)[0]
        if "/" in tracked and top in OWNED_ROOTS:
            required_files.append(tracked)
        elif tracked in OWNED_ROOT_FILES:
            required_files.append(tracked)
    for tracked in sorted(set(required_files)):
        if not any(path_matches(pattern, tracked) for pattern in all_patterns):
            violations.append(
                f"tracked file {tracked} is not matched by any module path"
            )
    for pattern in sorted(set(all_patterns)):
        if not any(path_matches(pattern, tracked) for tracked in tracked_files):
            violations.append(
                f"owner path pattern matches no tracked file (zombie rule): {pattern}"
            )
    entries, parse_errors = parse_codeowners(codeowners_text)
    violations.extend(parse_errors)
    for number, pattern, handles in entries:
        if not any(path_matches(pattern.lstrip("/"), tracked) for tracked in tracked_files):
            violations.append(
                f"CODEOWNERS:{number}: zombie pattern matches no tracked file: {pattern}"
            )
        for handle in handles:
            if ROLE_HANDLE.match(handle) is None:
                violations.append(
                    f"CODEOWNERS:{number}: invalid owner handle {handle!r}"
                )
    try:
        generated = generate_codeowners(owners)
    except ValueError as error:
        violations.append(str(error))
    else:
        if generated != codeowners_text:
            violations.append(
                "CODEOWNERS is out of date with MODULE-OWNERS.json "
                "(run scripts/check_module_boundaries.py --write-codeowners)"
            )
    if contracts is None:
        violations.append("MODULE-OWNERS.json is missing the contracts module")
    else:
        for header in public_headers:
            if not any(path_matches(pattern, header) for pattern in contracts):
                violations.append(
                    f"public header {header} is not covered by the contracts module"
                )
    return violations


def validate_tidy_coverage(coverage: dict, cpp_files: list[str]) -> list[str]:
    violations: list[str] = []
    if not isinstance(coverage, dict):
        return ["TIDY-COVERAGE.json root must be an object"]
    if coverage.get("schema") != 1:
        violations.append("TIDY-COVERAGE.json schema must be 1")
    scopes = coverage.get("scopes")
    if not isinstance(scopes, dict):
        return violations + ["TIDY-COVERAGE.json scopes must be an object"]
    required_scopes = {"host", "binding", "hook"}
    for missing in sorted(required_scopes - set(scopes)):
        violations.append(f"TIDY-COVERAGE.json missing scope {missing}")
    for extra in sorted(set(scopes) - required_scopes):
        violations.append(f"TIDY-COVERAGE.json has unknown scope {extra}")
    known_cpp = set(cpp_files)
    file_scope: dict[str, str] = {}
    for scope in sorted(scopes):
        entry = scopes[scope]
        if not isinstance(entry, dict):
            violations.append(f"TIDY-COVERAGE.json scope {scope} must be an object")
            continue
        targets = entry.get("targets")
        if (
            not isinstance(targets, list)
            or not targets
            or any(not isinstance(t, str) or not t for t in targets)
        ):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} targets must be a non-empty "
                "list of target names"
            )
        elif len(set(targets)) != len(targets):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} has duplicate targets"
            )
        files = entry.get("files")
        if (
            not isinstance(files, list)
            or not files
            or any(not isinstance(f, str) or not f for f in files)
        ):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} files must be a non-empty list"
            )
            continue
        optional_targets = entry.get("optional_targets", [])
        if (
            not isinstance(optional_targets, list)
            or any(not isinstance(t, str) or not t for t in optional_targets)
        ):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} optional_targets must be a list "
                "of target names"
            )
            optional_targets = []
        elif len(set(optional_targets)) != len(optional_targets):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} has duplicate optional targets"
            )
        optional_files = entry.get("optional_files", [])
        if (
            not isinstance(optional_files, list)
            or any(not isinstance(f, str) or not f for f in optional_files)
        ):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} optional_files must be a list "
                "of paths"
            )
            optional_files = []
        elif len(set(optional_files)) != len(optional_files):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} has duplicate optional files"
            )
        if scope != "host" and (optional_targets or optional_files):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} cannot list optional entries; "
                "only host optional interaction entries are supported"
            )
        for target in optional_targets:
            if target != "template_interaction_tests":
                violations.append(
                    f"TIDY-COVERAGE.json scope {scope} optional target {target} is "
                    "not a supported optional interaction target"
                )
        for rel in optional_files:
            if not rel.startswith(("interaction/", "tests/interaction/")):
                violations.append(
                    f"TIDY-COVERAGE.json scope {scope} optional file {rel} must be "
                    "under interaction/ or tests/interaction/"
                )
        if isinstance(targets, list) and set(optional_targets) & {
            t for t in targets if isinstance(t, str)
        }:
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} lists a target as both "
                "required and optional"
            )
        if set(optional_files) & set(files):
            violations.append(
                f"TIDY-COVERAGE.json scope {scope} lists a file as both "
                "required and optional"
            )
        for rel in files + optional_files:
            if rel.startswith("/") or ".." in rel.split("/"):
                violations.append(
                    f"TIDY-COVERAGE.json scope {scope} has invalid path {rel}"
                )
                continue
            if not rel.endswith(".cpp"):
                violations.append(
                    f"TIDY-COVERAGE.json scope {scope} entry is not a C++ TU: {rel}"
                )
            if rel not in known_cpp:
                violations.append(
                    f"TIDY-COVERAGE.json scope {scope} lists missing file {rel}"
                )
            if rel in file_scope:
                violations.append(
                    f"TIDY-COVERAGE.json file {rel} listed in multiple scopes: "
                    f"{file_scope[rel]}, {scope}"
                )
            file_scope[rel] = scope
    uncovered = coverage.get("uncovered", [])
    uncovered_patterns: list[str] = []
    if not isinstance(uncovered, list):
        violations.append("TIDY-COVERAGE.json uncovered must be a list")
        uncovered = []
    for index, entry in enumerate(uncovered):
        if not isinstance(entry, dict):
            violations.append(
                f"TIDY-COVERAGE.json uncovered[{index}] must be an object"
            )
            continue
        paths = entry.get("paths")
        reason = entry.get("reason")
        if (
            not isinstance(paths, list)
            or not paths
            or any(not isinstance(p, str) or not p for p in paths)
        ):
            violations.append(
                f"TIDY-COVERAGE.json uncovered[{index}] needs a non-empty paths list"
            )
            continue
        if not isinstance(reason, str) or not reason.strip():
            violations.append(
                f"TIDY-COVERAGE.json uncovered[{index}] needs a reason"
            )
        for pattern in paths:
            if not any(path_matches(pattern, rel) for rel in cpp_files):
                violations.append(
                    f"TIDY-COVERAGE.json uncovered pattern matches no source TU: "
                    f"{pattern}"
                )
            uncovered_patterns.append(pattern)
    for rel in sorted(cpp_files):
        if rel in file_scope:
            continue
        if any(path_matches(pattern, rel) for pattern in uncovered_patterns):
            continue
        violations.append(
            f"source TU {rel} is neither in a tidy scope nor declared uncovered"
        )
    return violations


def parse_clang_tidy_config(text: str) -> tuple[list[str], dict[str, str]]:
    checks: list[str] = []
    scalars: dict[str, str] = {}
    lines = text.splitlines()
    index = 0
    key_line = re.compile(r"^([A-Za-z][A-Za-z0-9]*):\s*(.*)$")
    while index < len(lines):
        match = key_line.match(lines[index])
        if match is None:
            index += 1
            continue
        key = match.group(1)
        value = match.group(2).strip()
        if key == "Checks":
            parts = [value]
            index += 1
            while index < len(lines) and key_line.match(lines[index]) is None:
                parts.append(lines[index].strip())
                index += 1
            joined = " ".join(parts).strip()
            joined = re.sub(r"^(?:>[-+]?|\|[-+]?)\s*", "", joined).strip()
            for token in re.split(r"[,\s]+", joined):
                token = token.strip().strip("'\"")
                if token:
                    checks.append(token)
            continue
        scalars[key] = value.strip("'\"")
        index += 1
    return checks, scalars


def validate_clang_tidy_config(text: str, gates: dict) -> list[str]:
    violations: list[str] = []
    checks, scalars = parse_clang_tidy_config(text)
    tidy = gates.get("clang_tidy", {})
    if "-*" not in checks:
        violations.append(".clang-tidy must keep the -* disable prefix")
    for check in tidy.get("checks", []):
        if check not in checks:
            violations.append(f".clang-tidy is missing baseline check {check}")
    expected = tidy.get("warnings_as_errors", "*")
    if scalars.get("WarningsAsErrors") != expected:
        violations.append(
            f".clang-tidy WarningsAsErrors must stay {expected!r}, got "
            f"{scalars.get('WarningsAsErrors')!r}"
        )
    header_filter = scalars.get("HeaderFilterRegex", "")
    try:
        compiled = re.compile(header_filter)
    except re.error as error:
        violations.append(f".clang-tidy HeaderFilterRegex is not valid: {error}")
    else:
        for sample in (
            "include/template_ext/sample.h",
            "src/sample.cpp",
            "tests/sample.h",
            "tests/sample.cpp",
        ):
            if compiled.match(sample) is None:
                violations.append(
                    ".clang-tidy HeaderFilterRegex is weaker than the baseline: "
                    f"does not match {sample}"
                )
    return violations


def validate_nolint_baseline(
    file_texts: list[tuple[str, str]], gates: dict
) -> list[str]:
    baseline = int(gates.get("nolint_baseline", 0))
    count = 0
    hits: list[str] = []
    for rel_file, text in file_texts:
        for number, line in enumerate(text.splitlines(), 1):
            found = NOLINT.findall(line)
            if found:
                count += len(found)
                hits.append(f"{rel_file}:{number}")
    if count > baseline:
        return [
            f"NOLINT count {count} exceeds baseline {baseline}: "
            + ", ".join(hits[:8])
        ]
    return []


def validate_workflow(workflow_text: str, gates: dict) -> list[str]:
    violations: list[str] = []
    stripped = "\n".join(
        line.split("#", 1)[0] for line in workflow_text.splitlines()
    )
    for fragment in gates.get("required_ci_fragments", []):
        if fragment not in stripped:
            violations.append(
                f"architecture.yml is missing required CI fragment: {fragment}"
            )
    for fragment in gates.get("clang_tidy", {}).get(
        "forbidden_workflow_fragments", []
    ):
        if fragment in stripped:
            violations.append(
                f"architecture.yml contains forbidden fragment {fragment!r} "
                "(tidy/gates must not be bypassed)"
            )
    return violations


def validate_tidy_runner(script_text: str, gates: dict) -> list[str]:
    violations: list[str] = []
    required = list(gates.get("required_tidy_args", []))
    required.extend(
        gates.get("clang_tidy", {}).get("required_invocation_args", [])
    )
    for argument in dict.fromkeys(required):
        if argument not in script_text:
            violations.append(
                f"run_clang_tidy.py is missing required clang-tidy argument {argument}"
            )
    for fragment in gates.get("clang_tidy", {}).get(
        "forbidden_workflow_fragments", []
    ):
        if fragment in script_text:
            violations.append(
                f"run_clang_tidy.py contains forbidden fragment {fragment!r}"
            )
    return violations


def registered_test_targets(cmake_text: str) -> tuple[set[str], set[str]]:
    normalized = strip_cmake_comments(cmake_text)
    executables = parse_cmake_targets(cmake_text)
    registered: set[str] = set()
    names: set[str] = set()
    pattern = re.compile(
        r"add_test\s*\(\s*NAME\s+(\S+)\s+COMMAND\s+([A-Za-z_][A-Za-z0-9_]*)"
    )
    for match in pattern.finditer(normalized):
        names.add(match.group(1))
        if match.group(2) in executables:
            registered.add(match.group(2))
    return registered, names


def validate_cmake_gates(
    cmake_lists: str,
    checks_cmake: str,
    options: str,
    compiler: str,
    clang_strict: str,
    gates: dict,
    extra_cmake: str = "",
    presets: str = "",
) -> list[str]:
    violations: list[str] = []
    strict = gates.get("strict_requirements", {})
    werror_default = strict.get("template_werror_default", "ON")
    if re.search(
        rf'option\(\s*TEMPLATE_WERROR\s+"[^"]*"\s+{re.escape(werror_default)}\s*\)',
        options,
    ) is None:
        violations.append(
            f"cmake/TemplateOptions.cmake must keep TEMPLATE_WERROR default {werror_default}"
        )
    lifetime_option = strict.get("lifetime_full_option", "TEMPLATE_LIFETIME_FULL")
    if lifetime_option not in options:
        violations.append(
            f"cmake/TemplateOptions.cmake is missing strict option {lifetime_option}"
        )
    strict_symbol = strict.get(
        "strict_find_program_symbol", "TEMPLATE_DEFAULT_STRICT_CXX"
    )
    strict_compiler = strict.get("strict_compiler", "clang++-strict")
    for token in (strict_symbol, strict_compiler, "FATAL_ERROR"):
        if token not in cmake_lists:
            violations.append(
                f"CMakeLists.txt is missing strict compiler requirement fragment {token}"
            )
    bounds_flag = strict.get("bounds_flag", "-Wunsafe-buffer-usage")
    if bounds_flag not in compiler:
        violations.append(
            f"cmake/TemplateCompiler.cmake is missing bounds flag {bounds_flag}"
        )
    lifetime_flag = strict.get("lifetime_flag", "-Wlifetime-safety")
    if lifetime_flag not in clang_strict:
        violations.append(
            f"scripts/clang-strict.sh is missing lifetime flag {lifetime_flag}"
        )
    minimum_bounds = int(strict.get("bounds_enforced_call_sites_min", 0))
    bounds_sites = (cmake_lists + "\n" + extra_cmake).count(
        "template_bounds_enforced("
    )
    if bounds_sites < minimum_bounds:
        violations.append(
            f"template_bounds_enforced call sites dropped below baseline: "
            f"{bounds_sites} < {minimum_bounds}"
        )
    if (
        "CMAKE_EXPORT_COMPILE_COMMANDS" not in cmake_lists
        and "CMAKE_EXPORT_COMPILE_COMMANDS" not in presets
    ):
        violations.append(
            "CMAKE_EXPORT_COMPILE_COMMANDS must be enabled for the tidy scopes"
        )
    all_cmake = cmake_lists + "\n" + extra_cmake
    registered, names = registered_test_targets(all_cmake)
    for required_test in list(gates.get("required_tests", [])) + list(
        gates.get("required_hook_tests", [])
    ):
        if required_test not in names:
            violations.append(
                f"required CTest entry is not registered: {required_test}"
            )
    for target in sorted(registered):
        if (
            re.search(
                rf"(?<![A-Za-z0-9_]){re.escape(target)}(?![A-Za-z0-9_])",
                checks_cmake,
            )
            is None
        ):
            violations.append(
                f"_template_test_targets/check_all test list is missing {target}"
            )
    compact_checks = checks_cmake.replace(" ", "")
    if "add_custom_target(check_all" not in compact_checks:
        violations.append("check_all target is missing")
    if "template_add_check_all()" not in cmake_lists:
        violations.append("CMakeLists.txt does not call template_add_check_all()")
    dep_match = re.search(
        r"foreach\(\s*_dep\s+IN\s+ITEMS\s+([^)]*)\)", checks_cmake
    )
    deps = set(dep_match.group(1).split()) if dep_match else set()
    for target in gates.get("required_cmake_targets", []):
        if f"add_custom_target({target}" not in compact_checks:
            violations.append(f"required CMake check target is missing: {target}")
        if target not in deps:
            violations.append(f"check_all does not depend on {target}")
    return violations


def repo_tracked_files() -> list[str]:
    result = subprocess.run(
        [
            "git",
            "-c",
            f"safe.directory={ROOT}",
            "-C",
            str(ROOT),
            "ls-files",
            "--cached",
            "--others",
            "--exclude-standard",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or "git ls-files failed")
    return [line.strip() for line in result.stdout.splitlines() if line.strip()]


def check_owners_default() -> list[str]:
    try:
        owners = _load_json(OWNERS_FILE)
    except (OSError, json.JSONDecodeError) as error:
        return [f"cannot read MODULE-OWNERS.json: {error}"]
    cmake_text = "\n".join(
        (ROOT / name).read_text(encoding="utf-8")
        for name in PROJECT_CMAKE_FILES
        if (ROOT / name).exists()
    )
    targets = parse_cmake_targets(cmake_text)
    try:
        tracked = repo_tracked_files()
    except (OSError, RuntimeError) as error:
        return [f"cannot enumerate tracked files for owner checks: {error}"]
    public_headers = sorted(
        path.relative_to(ROOT).as_posix()
        for path in (ROOT / "include/template_ext").glob("*.h")
    )
    codeowners_text = (
        CODEOWNERS_FILE.read_text(encoding="utf-8")
        if CODEOWNERS_FILE.exists()
        else ""
    )
    return validate_owners(
        owners, targets, tracked, public_headers, codeowners_text
    )


def check_gates_default() -> list[str]:
    try:
        gates = _load_json(GATES_FILE)
    except (OSError, json.JSONDecodeError) as error:
        return [f"cannot read GATES-BASELINE.json: {error}"]
    violations: list[str] = []
    try:
        violations.extend(
            validate_clang_tidy_config(
                (ROOT / ".clang-tidy").read_text(encoding="utf-8"), gates
            )
        )
        nolint_texts: list[tuple[str, str]] = []
        for root_name in gates.get("nolint_roots", ["include", "src", "tests"]):
            root_path = ROOT / root_name
            if not root_path.exists():
                continue
            for path in sorted(root_path.rglob("*")):
                if path.is_file() and path.suffix in {".cpp", ".h", ".hpp"}:
                    nolint_texts.append(
                        (
                            rel(path),
                            path.read_text(encoding="utf-8", errors="replace"),
                        )
                    )
        violations.extend(validate_nolint_baseline(nolint_texts, gates))
        violations.extend(
            validate_workflow(
                (ROOT / ".github/workflows/architecture.yml").read_text(
                    encoding="utf-8"
                ),
                gates,
            )
        )
        runner = ROOT / "scripts/run_clang_tidy.py"
        violations.extend(
            validate_tidy_runner(
                runner.read_text(encoding="utf-8") if runner.exists() else "",
                gates,
            )
        )
        project_texts = {
            name: (ROOT / name).read_text(encoding="utf-8")
            for name in PROJECT_CMAKE_FILES
            if (ROOT / name).exists()
        }
        violations.extend(
            validate_cmake_gates(
                project_texts.get("CMakeLists.txt", ""),
                (ROOT / "cmake/TemplateChecks.cmake").read_text(encoding="utf-8"),
                (ROOT / "cmake/TemplateOptions.cmake").read_text(encoding="utf-8"),
                (ROOT / "cmake/TemplateCompiler.cmake").read_text(encoding="utf-8"),
                (ROOT / "scripts/clang-strict.sh").read_text(encoding="utf-8"),
                gates,
                extra_cmake="\n".join(
                    text
                    for name, text in project_texts.items()
                    if name != "CMakeLists.txt"
                ),
                presets=(ROOT / "CMakePresets.json").read_text(encoding="utf-8"),
            )
        )
        coverage_path = ROOT / "docs/architecture/TIDY-COVERAGE.json"
        coverage = _load_json(coverage_path)
        cpp_files = sorted(
            rel(path)
            for base in ("src", "tests", "interaction")
            for path in (ROOT / base).rglob("*.cpp")
        )
        violations.extend(validate_tidy_coverage(coverage, cpp_files))
    except (OSError, json.JSONDecodeError, KeyError) as error:
        violations.append(f"gate baseline validation failed to load inputs: {error}")
    return violations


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

    hook_core_link = VALID_CMAKE.replace(
        "target_link_libraries(template_base PUBLIC template_contracts)",
        "target_link_libraries(template_base PUBLIC template_contracts PRIVATE template_hook_sdk)",
    )
    if not any(
        "template_base links template_hook_sdk outside explicit binding consumers" in item
        for item in check_target_links(hook_core_link)
    ):
        failures.append("self-test: core target hook SDK link not detected")

    hook_runtime_link = VALID_CMAKE.replace(
        "target_link_libraries(template_runtime INTERFACE template_base template_platform)",
        "target_link_libraries(template_runtime INTERFACE template_base template_platform template_hook_sdk)",
    )
    if not any(
        "template_runtime links template_hook_sdk outside explicit binding consumers" in item
        for item in check_target_links(hook_runtime_link)
    ):
        failures.append("self-test: runtime hook SDK link not detected")

    hook_provider_ok = VALID_CMAKE.replace(
        "add_library(template_platform STATIC p.cpp)",
        "add_library(template_platform STATIC p.cpp)\n"
        "add_library(template_ingress_safetyhook STATIC s.cpp)\n"
        "target_link_libraries(template_ingress_safetyhook PUBLIC template_contracts "
        "PRIVATE template_hook_sdk)",
    )
    if check_target_links(hook_provider_ok):
        failures.append(
            "self-test: explicit template_ingress_safetyhook hook SDK consumer "
            "was rejected"
        )

    hook_ingress_core_link = VALID_CMAKE.replace(
        "add_library(template_platform STATIC p.cpp)",
        "add_library(template_platform STATIC p.cpp)\n"
        "add_library(template_ingress STATIC i.cpp)\n"
        "target_link_libraries(template_ingress PUBLIC template_contracts "
        "PRIVATE template_hook_sdk)",
    )
    if not any(
        "template_ingress links template_hook_sdk outside explicit binding consumers" in item
        for item in check_target_links(hook_ingress_core_link)
    ):
        failures.append("self-test: ingress core hook SDK link not detected")

    l4d2_core_link = VALID_CMAKE.replace(
        "target_link_libraries(template_base PUBLIC template_contracts)",
        "target_link_libraries(template_base PUBLIC template_contracts template_l4d2_reference)",
    )
    if not any(
        "core target template_base links optional hook library template_l4d2_reference" in item
        for item in check_target_links(l4d2_core_link)
    ):
        failures.append("self-test: core L4D2 reference link not detected")

    l4d2_bad_link = VALID_CMAKE.replace(
        "target_link_libraries(template_l4d2_reference PUBLIC template_ingress_safetyhook PRIVATE template_ingress)",
        "target_link_libraries(template_l4d2_reference PUBLIC template_ingress_safetyhook template_ext)",
    )
    if not any(
        "template_l4d2_reference may only link" in item
        for item in check_target_links(l4d2_bad_link)
    ):
        failures.append("self-test: L4D2 reference bad link not detected")

    hook_core_include = VALID_CMAKE.replace(
        "add_library(template_base STATIC a.cpp)",
        'add_library(template_base STATIC a.cpp)\ntarget_include_directories(template_base PUBLIC "${TEMPLATE_HOOK_SDK_DIR}/include")',
    )
    if not any(
        "core target template_base exposes hook SDK include path" in item
        for item in check_target_links(hook_core_include)
    ):
        failures.append("self-test: core hook SDK include leak not detected")

    hook_core_define = VALID_CMAKE.replace(
        "add_library(template_base STATIC a.cpp)",
        "add_library(template_base STATIC a.cpp)\ntarget_compile_definitions(template_base PRIVATE TEMPLATE_EXT_HOOK_SDK=1)",
    )
    if not any(
        "core target template_base receives TEMPLATE_EXT_HOOK_SDK definition" in item
        for item in check_target_links(hook_core_define)
    ):
        failures.append("self-test: core hook SDK definition leak not detected")

    hook_wrong_type = VALID_CMAKE.replace(
        "add_library(template_hook_sdk INTERFACE)",
        "add_library(template_hook_sdk STATIC h.cpp)",
    )
    if not any(
        "template_hook_sdk must remain an INTERFACE target" in item
        for item in check_target_links(hook_wrong_type)
    ):
        failures.append("self-test: non-INTERFACE hook SDK asset not detected")

    hook_public_include = VALID_CMAKE.replace(
        'target_include_directories(template_hook_sdk SYSTEM INTERFACE "${TEMPLATE_HOOK_SDK_DIR}/include")',
        'target_include_directories(template_hook_sdk INTERFACE "${TEMPLATE_HOOK_SDK_DIR}/include")',
    )
    if not any(
        "template_hook_sdk include dirs must be SYSTEM INTERFACE" in item
        for item in check_target_links(hook_public_include)
    ):
        failures.append("self-test: non-SYSTEM hook SDK include not detected")

    fixture_depends_binding = VALID_CMAKE.replace(
        "target_link_libraries(template_binding_fixture PRIVATE template_hook_sdk)",
        "target_link_libraries(template_binding_fixture PRIVATE template_hook_sdk template_binding)",
    )
    if not any(
        "template_binding_fixture may only link template_hook_sdk, got template_binding" in item
        for item in check_target_links(fixture_depends_binding)
    ):
        failures.append("self-test: fixture binding dependency not detected")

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

    elf_leak = include_violations(
        "src/base/leak.cpp", "#include <elf.h>\n"
    )
    if not any("elf-loader include outside its adapter" in item for item in elf_leak):
        failures.append("self-test: ELF header outside binding not detected")
    if include_violations(
        "src/binding/l4d2/l4d2_elf.cpp", "#include <elf.h>\n"
    ):
        failures.append("self-test: ELF header in L4D2 binding falsely rejected")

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

    for header in (
        "safetyhook.hpp",
        "safetyhook/safetyhook.hpp",
        "Zydis.h",
        "ISourceHook.h",
        "khook.h",
    ):
        for where in (
            "src/base/leak.cpp",
            "include/template_ext/leak.h",
            "tests/test_contracts.cpp",
        ):
            leaked_hook = include_violations(where, f"#include <{header}>\n")
            if not any(
                "hook SDK header outside src/binding" in item for item in leaked_hook
            ):
                failures.append(
                    f"self-test: hook header {header} in {where} not detected"
                )
        for where in (
            "src/binding/sourcemod_engine_binding.cpp",
            "tests/binding_fixture/binding_fixture.cpp",
        ):
            if include_violations(where, f"#include <{header}>\n"):
                failures.append(
                    f"self-test: hook header {header} in {where} falsely rejected"
                )

    fixture_sdk_leak = include_violations(
        "tests/binding_fixture/binding_fixture.cpp", "#include <smsdk_ext.h>\n"
    )
    if not any(
        "sourcemod-sdk include outside its adapter" in item
        for item in fixture_sdk_leak
    ):
        failures.append("self-test: fixture SourceMod SDK include not detected")
    fixture_engine_leak = include_violations(
        "tests/binding_fixture/binding_fixture.cpp", "#include <icvar.h>\n"
    )
    if not any(
        "engine/SDK header outside src/binding" in item
        for item in fixture_engine_leak
    ):
        failures.append("self-test: fixture engine header not detected")

    for where, line in (
        ("src/base/leak.cpp", "auto h = safetyhook::InlineHook{};"),
        ("include/template_ext/leak.h", "ZydisDecoder decoder;"),
        ("src/extension/extension.cpp", "SH_ADD_HOOK(IServerGameDLL, x);"),
        ("src/platform/worker_pool.cpp", "g_KHook->Install();"),
        ("tests/test_contracts.cpp", "safetyhook::fixture_abi_version();"),
    ):
        if hook_symbol_violation(where, line) is None:
            failures.append(
                f"self-test: hook SDK symbol in {where} not detected"
            )
    for where in (
        "src/binding/sourcemod_engine_binding.cpp",
        "tests/binding_fixture/binding_fixture.cpp",
    ):
        if hook_symbol_violation(where, "safetyhook::fixture_abi_version();") is not None:
            failures.append(
                f"self-test: hook SDK symbol in {where} falsely rejected"
            )

    failures.extend(self_test_extended())
    return failures


def self_test_extended() -> list[str]:
    failures: list[str] = []

    def expect(items: list[str], needle: str, label: str) -> None:
        if not any(needle in item for item in items):
            failures.append(
                f"self-test: {label} not detected (expected {needle!r}, got {items!r})"
            )

    def expect_clean(items: list[str], label: str) -> None:
        if items:
            failures.append(f"self-test: {label} falsely rejected: {items!r}")

    # ---- R1: strict core targets -------------------------------------------
    expect_clean(check_target_links(VALID_CMAKE), "R1 valid core link graph")
    bad = VALID_CMAKE.replace(
        "target_link_libraries(template_protocol PUBLIC template_contracts)",
        "target_link_libraries(template_protocol PUBLIC template_contracts PRIVATE template_platform)",
    )
    expect(
        check_target_links(bad),
        "core target template_protocol links disallowed library template_platform",
        "R1 protocol links platform",
    )
    bad = VALID_CMAKE.replace(
        "target_link_libraries(template_ingress_host PUBLIC template_ingress)",
        "target_link_libraries(template_ingress_host PUBLIC template_ingress PRIVATE template_hook_sdk)",
    )
    expect(
        check_target_links(bad),
        "core target template_ingress_host links disallowed library template_hook_sdk",
        "R1 ingress_host links hook SDK",
    )
    bad = VALID_CMAKE.replace(
        "target_link_libraries(template_ingress PUBLIC template_contracts)",
        "target_link_libraries(template_ingress PUBLIC template_contracts PRIVATE template_async_log)",
    )
    expect(
        check_target_links(bad),
        "core target template_ingress links disallowed library template_async_log",
        "R1 ingress links async_log",
    )
    bad = VALID_CMAKE.replace(
        "target_link_libraries(template_hot PUBLIC template_contracts template_protocol)",
        "target_link_libraries(template_hot PUBLIC template_contracts template_protocol template_ingress)",
    )
    expect(
        check_target_links(bad),
        "core target template_hot links disallowed library template_ingress",
        "R1 hot links ingress",
    )
    bad = VALID_CMAKE.replace(
        "add_library(template_ingress STATIC ing.cpp)",
        "add_library(template_ingress STATIC ing.cpp)\n"
        "target_include_directories(template_ingress PUBLIC include/extension)",
    )
    expect(
        check_target_links(bad),
        "core target template_ingress exposes private include root include/extension",
        "R1 ingress public extension include",
    )
    ok = VALID_CMAKE.replace(
        "add_library(template_ingress_host STATIC host.cpp)",
        "add_library(template_ingress_host STATIC host.cpp)\n"
        "target_include_directories(template_ingress_host PRIVATE src src/runtime)",
    )
    expect_clean(check_target_links(ok), "R1 ingress_host private src include")
    bad = VALID_CMAKE.replace(
        "target_link_libraries(template_protocol PUBLIC template_contracts)",
        "target_link_libraries(template_protocol PRIVATE template_contracts)",
    )
    expect(
        check_target_links(bad),
        "core target template_protocol must link its dependency PUBLIC",
        "R1 non-public core link",
    )

    # ---- R2: public header technology bans --------------------------------
    for header in ("build_id.h", "path_types.h", "event_sink.h", "executor.h"):
        expect_clean(
            include_violations(
                f"include/template_ext/{header}",
                '#include "template_ext/result.h"\n#include <array>\n',
            ),
            f"R2 compliant public header {header}",
        )
    expect_clean(
        include_violations(
            "include/template_ext/worker_pool.h",
            "#include <thread>\n#include <mutex>\n#include <condition_variable>\n"
            "std::vector<std::jthread> workers_;\n",
        ),
        "R2 worker_pool.h adapter exception",
    )
    expect_clean(
        include_violations(
            "include/template_ext/system_clock.h", "#include <thread>\n"
        ),
        "R2 system_clock.h adapter exception",
    )
    expect_clean(
        include_violations(
            "include/template_ext/sourcemod_paths.h", "#include <filesystem>\n"
        ),
        "R2 sourcemod_paths.h filesystem exception",
    )
    expect(
        include_violations(
            "include/template_ext/new_header.h", "#include <filesystem>\n"
        ),
        "public header includes forbidden technology header <filesystem>",
        "R2 filesystem in new public header",
    )
    expect(
        include_violations(
            "include/template_ext/foo.h",
            '#include "template_ext/engine_ingress.h"\n'
            '#include "template_ext/async_log.h"\n',
        ),
        "public header includes adapter header template_ext/async_log.h",
        "R2 adapter header in public header",
    )
    expect(
        include_violations(
            "include/template_ext/foo.h",
            '#include "template_ext/sourcemod_paths.h"\n',
        ),
        "public header includes forbidden path header",
        "R2 sourcemod_paths in public header",
    )
    expect(
        include_violations(
            "include/template_ext/foo.h", "void f() { std::thread worker; }\n"
        ),
        "public header uses raw std::thread/std::jthread",
        "R2 raw std::thread in public header",
    )
    expect(
        include_violations("include/template_ext/foo.h", "#include <mutex>\n"),
        "public header includes forbidden technology header <mutex>",
        "R2 mutex in public header",
    )

    # ---- R3: adapter header usage whitelist --------------------------------
    expect(
        include_violations(
            "src/extension/extension.cpp",
            '#include "template_ext/async_log.h"\n',
        ),
        "adapter header template_ext/async_log.h outside its usage whitelist",
        "R3 async_log in extension.cpp",
    )
    expect(
        include_violations(
            "src/binding/ingress/host_callback_provider.cpp",
            '#include "template_ext/worker_pool.h"\n',
        ),
        "adapter header template_ext/worker_pool.h outside its usage whitelist",
        "R3 worker_pool in host_callback_provider.cpp",
    )
    expect(
        include_violations(
            "src/platform/async_log.cpp",
            '#include "template_ext/system_clock.h"\n',
        ),
        "adapter header template_ext/system_clock.h outside its usage whitelist",
        "R3 system_clock in async_log.cpp",
    )
    expect_clean(
        include_violations(
            "src/platform/async_log.cpp",
            '#include "template_ext/async_log.h"\n',
        ),
        "R3 async_log implementation whitelist",
    )
    expect_clean(
        include_violations(
            "src/platform/worker_pool.cpp",
            '#include "template_ext/worker_pool.h"\n',
        ),
        "R3 worker_pool implementation whitelist",
    )
    expect_clean(
        include_violations(
            "src/extension/composition_root.cpp",
            '#include "template_ext/async_log.h"\n'
            '#include "template_ext/worker_pool.h"\n'
            '#include "template_ext/system_clock.h"\n',
        ),
        "R3 composition root whitelist",
    )
    expect_clean(
        include_violations(
            "tests/test_async_log.cpp",
            '#include "template_ext/async_log.h"\n'
            '#include "template_ext/worker_pool.h"\n'
            '#include "template_ext/system_clock.h"\n',
        ),
        "R3 tests whitelist",
    )

    # ---- R4: raw revoke calls in production src ----------------------------
    expect(
        raw_revoke_violations(
            "src/extension/extension.cpp",
            "const auto r = runtime->ingress->Uninstall(tok);\n",
        ),
        "raw revoke call",
        "R4 Uninstall in extension.cpp",
    )
    expect(
        raw_revoke_violations(
            "src/binding/l4d2/l4d2_reference.cpp",
            "binding_->UnwatchEvents(id);\n",
        ),
        "raw revoke call",
        "R4 UnwatchEvents in l4d2 reference",
    )
    expect(
        raw_revoke_violations(
            "src/extension/extension.cpp",
            "runtime->ingress.Unsubscribe(token, handler);\n",
        ),
        "raw revoke call",
        "R4 Unsubscribe in extension.cpp",
    )
    expect_clean(
        raw_revoke_violations(
            "src/runtime/ingress/ingress_runtime.cpp",
            "return impl_->Uninstall(token);\n",
        ),
        "R4 whitelisted ingress_runtime.cpp",
    )
    expect_clean(
        raw_revoke_violations(
            "src/binding/sourcemod_engine_binding.cpp",
            "binding_->UnwatchEvents(id);\n",
        ),
        "R4 whitelisted sourcemod_engine_binding.cpp",
    )
    expect_clean(
        raw_revoke_violations(
            "src/extension/extension.cpp",
            "// runtime->ingress->Uninstall(tok);\nlease.Release();\n",
        ),
        "R4 commented call / lease Release",
    )
    audited = (
        (
            "src/extension/relay.cpp",
            re.compile(r"relay->UnwatchEvents\("),
            "reviewed legacy relay",
        ),
    )
    expect_clean(
        raw_revoke_violations(
            "src/extension/relay.cpp",
            "relay->UnwatchEvents(handle); // AUDITED_RAW_REVOKE: reviewed legacy relay\n",
            audited,
        ),
        "R4 annotated audited exception",
    )
    expect(
        raw_revoke_violations(
            "src/extension/relay.cpp",
            "relay->UnwatchEvents(handle);\n",
            audited,
        ),
        "raw revoke call",
        "R4 audited registry without annotation",
    )

    # ---- R6 / R8: ownership metadata, CODEOWNERS and public headers ------
    owners = {
        "schema": 1,
        "roles": {
            "core": {"title": "core", "handles": ["@owner"]},
            "verify": {"title": "verify", "handles": ["@owner"]},
        },
        "modules": [
            {
                "id": "contracts",
                "owner": "core",
                "backup": "verify",
                "paths": ["include/template_ext/**"],
                "targets": ["template_contracts"],
            },
            {
                "id": "tests",
                "owner": "verify",
                "backup": "core",
                "paths": ["tests/**"],
                "targets": ["template_tests"],
            },
        ],
    }
    tracked = ["include/template_ext/a.h", "tests/test_a.cpp"]
    targets = {"template_contracts", "template_tests"}
    public_headers = ["include/template_ext/a.h"]
    codeowners_text = generate_codeowners(owners)
    expect_clean(
        validate_owners(
            owners, targets, tracked, public_headers, codeowners_text
        ),
        "R6 valid ownership metadata",
    )
    bad_targets = set(targets) | {"template_extra"}
    expect(
        validate_owners(
            owners, bad_targets, tracked, public_headers, codeowners_text
        ),
        "has no owner in MODULE-OWNERS.json",
        "R6 unmapped target",
    )
    duplicate = json.loads(json.dumps(owners))
    duplicate["modules"][0]["targets"].append("template_tests")
    expect(
        validate_owners(
            duplicate, targets, tracked, public_headers, codeowners_text
        ),
        "mapped to multiple modules",
        "R6 duplicate target mapping",
    )
    zombie = json.loads(json.dumps(owners))
    zombie["modules"][1]["paths"].append("ghost/**")
    zombie_text = generate_codeowners(zombie)
    expect(
        validate_owners(zombie, targets, tracked, public_headers, zombie_text),
        "zombie pattern matches no tracked file",
        "R6 zombie CODEOWNERS pattern",
    )
    no_handle = json.loads(json.dumps(owners))
    no_handle["roles"]["core"]["handles"] = []
    expect(
        validate_owners(
            no_handle, targets, tracked, public_headers, codeowners_text
        ),
        "owner role core has no handles",
        "R6 role without handle",
    )
    bad_handle = json.loads(json.dumps(owners))
    bad_handle["roles"]["core"]["handles"] = ["owner"]
    expect(
        validate_owners(
            bad_handle, targets, tracked, public_headers, codeowners_text
        ),
        "has invalid handle",
        "R6 invalid handle",
    )
    bad_backup = json.loads(json.dumps(owners))
    bad_backup["modules"][0]["backup"] = "ghost-role"
    expect(
        validate_owners(
            bad_backup, targets, tracked, public_headers, codeowners_text
        ),
        "backup 'ghost-role' is not a valid role",
        "R6 invalid backup role",
    )
    expect(
        validate_owners(
            owners,
            targets,
            tracked + ["include/other/new.h"],
            public_headers,
            codeowners_text,
        ),
        "is not matched by any module path",
        "R6 uncovered header path",
    )
    expect(
        validate_owners(
            owners,
            targets,
            tracked,
            public_headers + ["include/other/new.h"],
            codeowners_text,
        ),
        "is not covered by the contracts module",
        "R8 public header outside contracts",
    )
    drift = codeowners_text + "include/template_ext/** @owner\n"
    expect(
        validate_owners(owners, targets, tracked, public_headers, drift),
        "CODEOWNERS is out of date",
        "R6 CODEOWNERS drift",
    )
    zombie_only = codeowners_text + "stale/** @owner\n"
    expect(
        validate_owners(
            owners, targets, tracked, public_headers, zombie_only
        ),
        "zombie pattern matches no tracked file: stale/**",
        "R6 stale CODEOWNERS extra pattern",
    )
    unknown_listed = json.loads(json.dumps(owners))
    unknown_listed["modules"][0]["targets"].append("ghost_lib")
    expect(
        validate_owners(
            unknown_listed, targets, tracked, public_headers, codeowners_text
        ),
        "lists unknown target ghost_lib",
        "R6 module lists nonexistent target",
    )

    # ---- R7 / GATES-BASELINE: tidy, workflow, CMake, tests, coverage ------
    gates = {
        "schema": 1,
        "clang_tidy": {
            "checks": [
                "bugprone-exception-escape",
                "bugprone-use-after-move",
                "clang-analyzer-core.*",
            ],
            "warnings_as_errors": "*",
            "header_filter_baseline": "^(include|src)/.*",
            "header_filter": "^(include|src|tests)/.*",
            "required_invocation_args": [
                "--quiet",
                "--warnings-as-errors=*",
                "--extra-arg=-Wno-unknown-warning-option",
            ],
            "forbidden_workflow_fragments": ["continue-on-error"],
        },
        "nolint_baseline": 0,
        "nolint_roots": ["include", "src", "tests"],
        "strict_requirements": {
            "template_werror_default": "ON",
            "strict_compiler": "clang++-strict",
            "strict_find_program_symbol": "TEMPLATE_DEFAULT_STRICT_CXX",
            "bounds_flag": "-Wunsafe-buffer-usage",
            "bounds_enforced_call_sites_min": 1,
            "lifetime_flag": "-Wlifetime-safety",
            "lifetime_full_option": "TEMPLATE_LIFETIME_FULL",
        },
        "required_tests": ["contracts"],
        "required_hook_tests": [],
        "required_cmake_targets": [
            "check_tidy_host",
            "check_tidy_binding",
            "check_tidy_hook",
        ],
        "required_ci_fragments": [
            "module-boundaries",
            "clang-tidy-host",
            "clang-tidy-binding",
            "clang-tidy-hook",
            "python3 scripts/run_clang_tidy.py --scope host",
            "python3 scripts/run_clang_tidy.py --scope binding",
            "python3 scripts/run_clang_tidy.py --scope hook",
            "vars.SM_CPP_HOOK_SDK_IMAGE != ''",
            "timeout-minutes: 25",
            "timeout-minutes: 35",
            "timeout-minutes: 30",
        ],
        "required_tidy_args": [
            "--quiet",
            "--warnings-as-errors=*",
            "--extra-arg=-Wno-unknown-warning-option",
        ],
    }
    tidy_ok = (
        "Checks: >-\n"
        "  -*,\n"
        "  bugprone-exception-escape,\n"
        "  bugprone-use-after-move,\n"
        "  clang-analyzer-core.*\n"
        "WarningsAsErrors: '*'\n"
        "HeaderFilterRegex: '^(include|src|tests)/.*'\n"
    )
    expect_clean(
        validate_clang_tidy_config(tidy_ok, gates), "R7 valid .clang-tidy"
    )
    expect(
        validate_clang_tidy_config(
            tidy_ok.replace("  bugprone-use-after-move,\n", ""), gates
        ),
        "missing baseline check bugprone-use-after-move",
        "R7 removed check",
    )
    expect(
        validate_clang_tidy_config(
            tidy_ok.replace("WarningsAsErrors: '*'", "WarningsAsErrors: ''"),
            gates,
        ),
        "WarningsAsErrors must stay",
        "R7 cleared WarningsAsErrors",
    )
    expect(
        validate_clang_tidy_config(
            tidy_ok.replace("^(include|src|tests)/.*", "^(include|src)/.*"),
            gates,
        ),
        "HeaderFilterRegex is weaker than the baseline",
        "R7 weakened HeaderFilterRegex",
    )
    expect(
        validate_nolint_baseline(
            [("src/foo.cpp", "int x = 0; // NOLINT\n")], gates
        ),
        "NOLINT count 1 exceeds baseline 0",
        "R7 new NOLINT",
    )
    workflow_ok = (
        "jobs:\n"
        "  module-boundaries:\n"
        "    timeout-minutes: 10\n"
        "  clang-tidy-host:\n"
        "    timeout-minutes: 25\n"
        "    steps:\n"
        "      - run: python3 scripts/run_clang_tidy.py --scope host\n"
        "  clang-tidy-binding:\n"
        "    timeout-minutes: 35\n"
        "    steps:\n"
        "      - run: python3 scripts/run_clang_tidy.py --scope binding\n"
        "  clang-tidy-hook:\n"
        "    if: ${{ vars.SM_CPP_HOOK_SDK_IMAGE != '' }}\n"
        "    timeout-minutes: 30\n"
        "    steps:\n"
        "      - run: python3 scripts/run_clang_tidy.py --scope hook\n"
    )
    expect_clean(
        validate_workflow(workflow_ok, gates), "R7 valid workflow"
    )
    expect(
        validate_workflow(
            workflow_ok.replace("  clang-tidy-hook:\n", ""), gates
        ),
        "missing required CI fragment: clang-tidy-hook",
        "R7 removed tidy job",
    )
    expect(
        validate_workflow(
            workflow_ok.replace(
                "      - run: python3 scripts/run_clang_tidy.py --scope host\n",
                "      - run: python3 scripts/run_clang_tidy.py --scope host\n"
                "        continue-on-error: true\n",
            ),
            gates,
        ),
        "forbidden fragment 'continue-on-error'",
        "R7 continue-on-error",
    )
    runner_ok = (
        'args = ["--quiet", "--warnings-as-errors=*", '
        '"--extra-arg=-Wno-unknown-warning-option"]\n'
    )
    expect_clean(
        validate_tidy_runner(runner_ok, gates), "R7 valid tidy runner"
    )
    expect(
        validate_tidy_runner(
            runner_ok.replace('"--warnings-as-errors=*", ', ""), gates
        ),
        "missing required clang-tidy argument --warnings-as-errors=*",
        "R7 runner without warnings-as-errors",
    )
    options_ok = (
        'option(TEMPLATE_WERROR "Treat project warnings as errors" ON)\n'
        'option(TEMPLATE_LIFETIME_FULL "Lifetime inference" OFF)\n'
    )
    compiler_ok = 'set(FLAGS "-Wunsafe-buffer-usage")\n'
    strict_ok = "FLAGS=(-Werror -Wlifetime-safety)\n"
    cmake_ok = (
        "find_program(TEMPLATE_DEFAULT_STRICT_CXX NAMES clang++-strict)\n"
        'if(NOT TEMPLATE_DEFAULT_STRICT_CXX)\n message(FATAL_ERROR "strict")\nendif()\n'
        "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n"
        "add_executable(contract_tests tests/test_contracts.cpp)\n"
        "add_test(NAME contracts COMMAND contract_tests)\n"
        "template_bounds_enforced(tests/test_contracts.cpp)\n"
        "template_add_check_all()\n"
    )
    checks_ok = (
        "function(template_add_check_all)\n"
        " foreach(_candidate IN ITEMS contract_tests)\n endforeach()\n"
        " add_custom_target(check_tidy_host COMMAND true)\n"
        " add_custom_target(check_tidy_binding COMMAND true)\n"
        " add_custom_target(check_tidy_hook COMMAND true)\n"
        " add_custom_target(check_all COMMAND true)\n"
        " foreach(_dep IN ITEMS check_isa check_tidy_host check_tidy_binding check_tidy_hook)\n"
        " endforeach()\n"
        "endfunction()\n"
    )
    expect_clean(
        validate_cmake_gates(
            cmake_ok, checks_ok, options_ok, compiler_ok, strict_ok, gates
        ),
        "R7 valid CMake gates",
    )
    expect(
        validate_cmake_gates(
            cmake_ok,
            checks_ok,
            options_ok.replace(" ON)", " OFF)"),
            compiler_ok,
            strict_ok,
            gates,
        ),
        "must keep TEMPLATE_WERROR default ON",
        "R7 TEMPLATE_WERROR off",
    )
    expect(
        validate_cmake_gates(
            cmake_ok,
            checks_ok,
            options_ok,
            compiler_ok.replace("-Wunsafe-buffer-usage", ""),
            strict_ok,
            gates,
        ),
        "missing bounds flag -Wunsafe-buffer-usage",
        "R7 bounds flag removed",
    )
    expect(
        validate_cmake_gates(
            cmake_ok,
            checks_ok,
            options_ok,
            compiler_ok,
            strict_ok.replace("-Wlifetime-safety", ""),
            gates,
        ),
        "missing lifetime flag -Wlifetime-safety",
        "R7 lifetime flag removed",
    )
    expect(
        validate_cmake_gates(
            cmake_ok.replace("template_bounds_enforced(tests/test_contracts.cpp)\n", ""),
            checks_ok,
            options_ok,
            compiler_ok,
            strict_ok,
            gates,
        ),
        "template_bounds_enforced call sites dropped below baseline",
        "R7 bounds enforcement removed",
    )
    expect(
        validate_cmake_gates(
            cmake_ok,
            checks_ok.replace(" contract_tests)", ")"),
            options_ok,
            compiler_ok,
            strict_ok,
            gates,
        ),
        "test list is missing contract_tests",
        "R7 missing test target in check_all list",
    )
    expect(
        validate_cmake_gates(
            cmake_ok,
            checks_ok.replace(" check_tidy_hook)\n", ")\n"),
            options_ok,
            compiler_ok,
            strict_ok,
            gates,
        ),
        "check_all does not depend on check_tidy_hook",
        "R7 check_all misses tidy hook",
    )
    expect(
        validate_cmake_gates(
            cmake_ok.replace(
                "add_test(NAME contracts COMMAND contract_tests)\n", ""
            ),
            checks_ok,
            options_ok,
            compiler_ok,
            strict_ok,
            gates,
        ),
        "required CTest entry is not registered: contracts",
        "R7 removed required test registration",
    )
    coverage_ok = {
        "schema": 1,
        "scopes": {
            "host": {
                "targets": ["template_tests"],
                "files": ["src/a.cpp", "tests/test_a.cpp"],
                "optional_targets": ["template_interaction_tests"],
                "optional_files": ["tests/interaction/test_a.cpp"],
            },
            "binding": {"targets": ["template_ext"], "files": ["src/extension/d.cpp"]},
            "hook": {"targets": ["template_ingress_safetyhook"], "files": ["src/binding/h.cpp"]},
        },
        "uncovered": [
            {
                "paths": ["tests/opt_in/**"],
                "reason": "opt-in harness",
            }
        ],
    }
    cpp_files = [
        "src/a.cpp",
        "tests/test_a.cpp",
        "src/extension/d.cpp",
        "src/binding/h.cpp",
        "tests/opt_in/smoke.cpp",
        "tests/interaction/test_a.cpp",
    ]
    expect_clean(
        validate_tidy_coverage(coverage_ok, cpp_files),
        "R7 valid TIDY-COVERAGE",
    )
    missing_file = json.loads(json.dumps(coverage_ok))
    missing_file["scopes"]["host"]["files"].remove("tests/test_a.cpp")
    expect(
        validate_tidy_coverage(missing_file, cpp_files),
        "tests/test_a.cpp is neither in a tidy scope nor declared uncovered",
        "R7 uncovered TU",
    )
    dup = json.loads(json.dumps(coverage_ok))
    dup["scopes"]["binding"]["files"].append("src/a.cpp")
    expect(
        validate_tidy_coverage(dup, cpp_files),
        "listed in multiple scopes",
        "R7 duplicate coverage mapping",
    )
    no_reason = json.loads(json.dumps(coverage_ok))
    no_reason["uncovered"][0]["reason"] = ""
    expect(
        validate_tidy_coverage(no_reason, cpp_files),
        "needs a reason",
        "R7 uncovered without reason",
    )
    missing_tu = json.loads(json.dumps(coverage_ok))
    missing_tu["scopes"]["host"]["files"].append("src/ghost.cpp")
    expect(
        validate_tidy_coverage(missing_tu, cpp_files),
        "lists missing file src/ghost.cpp",
        "R7 coverage lists missing file",
    )
    optional_duplicate = json.loads(json.dumps(coverage_ok))
    optional_duplicate["scopes"]["host"]["optional_files"].append(
        "tests/interaction/test_a.cpp"
    )
    expect(
        validate_tidy_coverage(optional_duplicate, cpp_files),
        "has duplicate optional files",
        "R7 duplicate optional coverage entry",
    )
    optional_overlap = json.loads(json.dumps(coverage_ok))
    optional_overlap["scopes"]["host"]["optional_targets"].append("template_tests")
    expect(
        validate_tidy_coverage(optional_overlap, cpp_files),
        "lists a target as both required and optional",
        "R7 required/optional overlap",
    )
    optional_missing = json.loads(json.dumps(coverage_ok))
    optional_missing["scopes"]["host"]["optional_files"] = ["tests/interaction/absent.cpp"]
    expect(
        validate_tidy_coverage(optional_missing, cpp_files),
        "lists missing file tests/interaction/absent.cpp",
        "R7 optional coverage lists missing file",
    )
    optional_unknown = json.loads(json.dumps(coverage_ok))
    optional_unknown["scopes"]["host"]["optional_targets"] = ["template_other"]
    expect(
        validate_tidy_coverage(optional_unknown, cpp_files),
        "is not a supported optional interaction target",
        "R7 unknown optional target",
    )
    optional_wrong_path = json.loads(json.dumps(coverage_ok))
    optional_wrong_path["scopes"]["host"]["optional_files"] = ["tests/other/test_a.cpp"]
    expect(
        validate_tidy_coverage(optional_wrong_path, cpp_files),
        "must be under interaction/ or tests/interaction/",
        "R7 optional file outside interaction",
    )

    # ---- R5: optional interaction/ MVC layer isolation ----------------------
    r5_cmake = (
        VALID_CMAKE
        + "\nadd_executable(template_interaction_tests "
        "tests/interaction/test_interaction_example.cpp "
        "interaction/example/status_example.cpp)\n"
        "target_include_directories(template_interaction_tests PRIVATE "
        '"${CMAKE_CURRENT_SOURCE_DIR}")\n'
        "target_link_libraries(template_interaction_tests PRIVATE "
        "template_contracts)\n"
    )
    expect_clean(
        check_target_links(r5_cmake),
        "R5 valid optional interaction test target",
    )
    r5_bad_library = r5_cmake.replace(
        "add_library(template_ext SHARED e.cpp)",
        "add_library(template_ext SHARED e.cpp)\n"
        "add_library(template_interaction_example STATIC "
        "interaction/example/status_example.cpp)\n"
        "target_link_libraries(template_ext PRIVATE "
        "template_interaction_example)",
    )
    expect(
        check_target_links(r5_bad_library),
        "interaction example must not produce library target "
        "template_interaction_example",
        "R5 interaction library target",
    )
    expect(
        check_target_links(r5_bad_library),
        "template_* library target template_ext must not link interaction "
        "target template_interaction_example",
        "R5 template library links interaction example",
    )
    r5_runtime_link = VALID_CMAKE.replace(
        "target_link_libraries(template_runtime INTERFACE template_base "
        "template_platform)",
        "target_link_libraries(template_runtime INTERFACE template_base "
        "template_platform template_interaction_example)",
    )
    expect(
        check_target_links(r5_runtime_link),
        "template_* library target template_runtime must not link interaction "
        "target template_interaction_example",
        "R5 runtime links interaction example",
    )
    r5_ext_source = VALID_CMAKE.replace(
        "add_library(template_ext SHARED e.cpp)",
        "add_library(template_ext SHARED e.cpp "
        "interaction/example/status_example.cpp)",
    )
    expect(
        check_target_links(r5_ext_source),
        "target template_ext must not compile interaction source",
        "R5 extension compiles interaction source",
    )
    r5_ext_include = VALID_CMAKE.replace(
        "add_library(template_base STATIC a.cpp)",
        "add_library(template_base STATIC a.cpp)\n"
        "target_include_directories(template_base PUBLIC interaction)",
    )
    expect(
        check_target_links(r5_ext_include),
        "target template_base must not expose interaction include path "
        "interaction",
        "R5 kernel exposes interaction include",
    )
    r5_test_link = r5_cmake.replace(
        "target_link_libraries(template_interaction_tests PRIVATE "
        "template_contracts)",
        "target_link_libraries(template_interaction_tests PRIVATE "
        "template_contracts template_interaction_example)",
    )
    expect(
        check_target_links(r5_test_link),
        "template_interaction_tests compiles interaction sources directly and "
        "must not link interaction target template_interaction_example",
        "R5 test target links interaction library",
    )
    for where in (
        "src/extension/extension.cpp",
        "include/template_ext/leak.h",
        "src/base/leak.cpp",
        "src/runtime/ingress/ingress_runtime.cpp",
        "tests/test_contracts.cpp",
    ):
        expect(
            include_violations(
                where,
                '#include "interaction/application/status_application.h"\n',
            ),
            "interaction layer include is only allowed",
            f"R5 interaction include from {where}",
        )
    expect_clean(
        include_violations(
            "tests/interaction/test_interaction_example.cpp",
            '#include "interaction/application/status_application.h"\n'
            '#include "interaction/example/status_example.h"\n'
            '#include "template_ext/clock.h"\n'
            '#include "template_ext/event_sink.h"\n'
            '#include "template_ext/result.h"\n'
            "#include <chrono>\n#include <vector>\n",
        ),
        "R5 tests/interaction allowed includes",
    )
    expect_clean(
        include_violations(
            "interaction/application/status_application.h",
            '#include "interaction/viewmodel/status_view_model.h"\n'
            '#include "template_ext/clock.h"\n'
            '#include "template_ext/event_sink.h"\n'
            '#include "template_ext/result.h"\n'
            '#include "template_ext/lifetime.hpp"\n'
            "#include <chrono>\n#include <cstdint>\n",
        ),
        "R5 interaction public-port includes",
    )
    for header in (
        "template_ext/async_log.h",
        "template_ext/worker_pool.h",
        "template_ext/system_clock.h",
        "template_ext/sourcemod_paths.h",
        "template_ext/extension/native_args.h",
        "src/platform/worker_pool.cpp",
        "spdlog/spdlog.h",
        "icvar.h",
        "safetyhook.hpp",
        "smsdk_ext.h",
        "thread",
        "filesystem",
    ):
        expect(
            include_violations(
                "interaction/application/app.cpp",
                f"#include <{header}>\n",
            ),
            "interaction layer include",
            f"R5 interaction forbidden include <{header}>",
        )
        expect(
            include_violations(
                "tests/interaction/test_interaction_example.cpp",
                f'#include "{header}"\n',
            ),
            "interaction layer include",
            f"R5 interaction test forbidden include {header}",
        )
    expect(
        include_violations(
            "interaction/application/app.cpp",
            "void f() { (void)g_pCVar; }\n",
        ),
        "interaction code uses engine-owned symbol",
        "R5 interaction engine symbol",
    )
    expect(
        include_violations(
            "tests/interaction/test_interaction_example.cpp",
            "void f() { safetyhook::InlineHook hook; }\n",
        ),
        "interaction code uses hook SDK symbol",
        "R5 interaction test hook symbol",
    )
    expect(
        include_violations(
            "interaction/application/app.cpp",
            "void f() { std::thread worker; }\n",
        ),
        "interaction code uses raw std::thread/std::jthread",
        "R5 interaction raw thread",
    )
    expect(
        include_violations(
            "interaction/application/app.cpp",
            'void f() { spdlog::info("x"); }\n',
        ),
        "interaction code uses spdlog symbol",
        "R5 interaction spdlog symbol",
    )
    expect(
        include_violations(
            "interaction/application/app.cpp",
            "void f() { (void)g_pSM; }\n",
        ),
        "interaction code uses SourceMod SDK symbol",
        "R5 interaction SourceMod SDK symbol",
    )
    expect_clean(
        include_violations(
            "interaction/application/app.cpp",
            "// g_pCVar->FindVar, safetyhook::InlineHook, spdlog::info, "
            "std::thread, g_pSM\n",
        ),
        "R5 interaction symbols only in comments",
    )

    # ---- R9: hot-path discipline (final suite below) ---------------------
    failures.extend(self_test_r9())
    return failures


def self_test_r9() -> list[str]:
    failures: list[str] = []

    def expect(items: list[str], needle: str, label: str) -> None:
        if not any(needle in item for item in items):
            failures.append(
                f"self-test: {label} not detected (expected {needle!r}, got {items!r})"
            )

    def expect_clean(items: list[str], label: str) -> None:
        if items:
            failures.append(f"self-test: {label} falsely rejected: {items!r}")

    hot_clean = (
        '#include "template_ext/hot_world.h"\n'
        "#include <cstdint>\n"
        "namespace hot_detail { struct S { std::uint32_t x; }; }\n"
        "static_assert(sizeof(hot_detail::S) == 4);\n"
        "inline std::uint32_t Add(std::uint32_t a, std::uint32_t b) noexcept "
        "{ return a + b; }\n"
    )
    expect_clean(
        hot_discipline_violations("src/hot/tick_pipeline.cpp", hot_clean),
        "R9 clean hot source",
    )
    expect_clean(
        hot_discipline_violations(
            "include/template_ext/hot_view.h",
            '#include "template_ext/protocol.h"\n'
            "#include <span>\n"
            "struct V { const std::uint32_t* rows; std::uint32_t count; };\n"
            "using Callback = void (*)(void*, const V&, std::uint32_t&) noexcept;\n"
            "inline std::uint32_t Read(std::span<const std::uint32_t> s, "
            "std::uint32_t i) noexcept { return i < s.size() ? s[i] : 0; }\n",
        ),
        "R9 allowed span/fixed-pointer/function-pointer positive",
    )
    expect_clean(
        hot_discipline_violations(
            "include/template_ext/hot_world.h",
            '#include "template_ext/hot_view.h"\n'
            "#include <memory>\n"
            "class W { struct Impl; explicit W(std::unique_ptr<Impl> p) noexcept; "
            "std::unique_ptr<Impl> impl_; };\n",
        ),
        "R9 pimpl unique_ptr<Impl> in hot_world.h",
    )
    expect_clean(
        hot_discipline_violations(
            "src/hot/world_hot.cpp",
            "W::W(std::unique_ptr<Impl> p) noexcept : impl_(std::move(p)) {}\n",
        ),
        "R9 pimpl unique_ptr<Impl> in world_hot.cpp",
    )
    expect_clean(
        hot_discipline_violations(
            "src/hot/world_hot_impl.h",
            "// std::string, virtual, try/catch, std::function, new, delete\n"
            "#include <memory>\n"
            "#include <vector>\n"
            "struct S { std::vector<int> v; };\n"
            "inline void f() = delete;\n",
        ),
        "R9 fixed std::vector storage and = delete in world_hot_impl.h",
    )
    expect_clean(
        hot_discipline_violations(
            "src/hot/world_hot_impl.h",
            "void g(std::vector<int>& v, std::size_t n) {\n"
            "  const auto size = v.size();\n"
            "  auto span = std::span<int>(v.data(), size);\n"
            "  (void)span; (void)n;\n"
            "}\n",
        ),
        "R9 fixed vector read-only access (size/data/span)",
    )
    expect_clean(
        hot_discipline_violations(
            "src/hot/cold/world_hot_create.cpp",
            '#include <vector>\n#include <string>\n#include <map>\n'
            '#include "spdlog/spdlog.h"\n'
            "void f() { try { std::string s; new int(1); "
            "std::map<int, int> m; std::vector<int> v; v.push_back(1); "
            "} catch (...) {} }\n",
        ),
        "R9 cold file exempt",
    )
    outside_blob = (
        '#include "spdlog/spdlog.h"\n'
        "#include <map>\n#include <thread>\n#include <vector>\n"
        "void f() { try { std::string s; std::map<int, int> m; "
        "std::vector<int> v; v.push_back(1); new int(1); "
        "} catch (...) {} }\n"
    )
    for outside in (
        "src/runtime/ingress/ingress_runtime.cpp",
        "src/runtime/ingress/provider.h",
        "src/runtime/ingress/other.cpp",
        "tests/hot/test_hot_scenarios.cpp",
        "tests/ingress/test_ingress_runtime.cpp",
        "include/template_ext/protocol.h",
        "include/template_ext/hot/sub/x.h",
        "include/template_ext/not_hot.h",
        "src/hot/cold/helper.h",
        "src/hot_other/file.cpp",
    ):
        expect_clean(
            hot_discipline_violations(outside, outside_blob),
            f"R9 out-of-scope {outside}",
        )
    for inside in (
        "src/hot/world_hot.cpp",
        "src/hot/nested/private.h",
        "include/template_ext/hot_view.h",
        "include/template_ext/hot_new_name.h",
        "src/runtime/ingress/hot_dispatch.h",
        "src/runtime/ingress/hot_dispatch.cpp",
    ):
        expect(
            hot_discipline_violations(inside, outside_blob),
            "R9 hot path uses forbidden construct",
            f"R9 in-scope {inside}",
        )
    for header in sorted(HOT_R9_BANNED_INCLUDES):
        expect(
            hot_discipline_violations(
                "src/hot/tick_pipeline.cpp", f"#include <{header}>\n"
            ),
            "R9 hot path includes forbidden header",
            f"R9 banned header <{header}>",
        )
    for header in sorted(HOT_R9_BASE_ALLOWED_ANGLE_INCLUDES):
        expect_clean(
            hot_discipline_violations(
                "src/hot/tick_pipeline.cpp", f"#include <{header}>\n"
            ),
            f"R9 allowed base header <{header}>",
        )
    expect_clean(
        hot_discipline_violations(
            "src/hot/world_hot_impl.h",
            "#include <memory>\n#include <vector>\n",
        ),
        "R9 world_hot_impl.h memory/vector include exception",
    )
    expect_clean(
        hot_discipline_violations(
            "src/runtime/ingress/hot_dispatch.h",
            '#include "template_ext/engine_ingress.h"\n'
            "#include <cstddef>\n#include <cstdint>\n#include <limits>\n"
            "#include <span>\n#include <vector>\n",
        ),
        "R9 hot_dispatch.h include allowlist",
    )
    for forbidden_file in (
        "src/hot/tick_pipeline.cpp",
        "include/template_ext/hot_view.h",
        "include/template_ext/hot_world.h",
    ):
        expect(
            hot_discipline_violations(forbidden_file, "#include <vector>\n"),
            "R9 hot path includes forbidden header",
            f"R9 vector include outside storage files ({forbidden_file})",
        )
    expect(
        hot_discipline_violations(
            "include/template_ext/hot_view.h",
            '#include "template_ext/engine_ingress.h"\n',
        ),
        "R9 hot path includes non-allowlisted quoted header",
        "R9 engine_ingress.h quoted only in hot_dispatch.h",
    )
    expect(
        hot_discipline_violations(
            "include/template_ext/hot_view.h",
            '#include "spdlog/spdlog.h"\n',
        ),
        "R9 hot path includes non-allowlisted quoted header",
        "R9 non-allowlisted quoted header",
    )
    expect(
        hot_discipline_violations(
            "include/template_ext/hot_view.h",
            '#include "../src/binding/x.h"\n',
        ),
        "R9 hot path includes non-allowlisted quoted header",
        "R9 relative adapter quoted header",
    )
    for header in (
        "omp.h",
        "safetyhook.hpp",
        "spdlog/spdlog.h",
        "icvar.h",
        "strings.h",
    ):
        expect(
            hot_discipline_violations(
                "include/template_ext/hot_view.h", f"#include <{header}>\n"
            ),
            "R9 hot path includes ",
            f"R9 non-allowlisted/third-party angle header <{header}>",
        )
    expect(
        hot_discipline_violations(
            "src/hot/tick_pipeline.cpp", "#include <safetyhook.hpp>\n"
        ),
        "R9 hot path includes forbidden header <safetyhook.hpp>",
        "R9 third-party angle header",
    )
    expect_clean(
        hot_discipline_violations(
            "src/hot/tick_pipeline.cpp",
            "// #include <thread>\n"
            "/* #include <map>\n   std::string virtual try new std::function */\n"
            "// std::string, virtual, try/catch, std::function, new, delete\n"
            'inline const char* text = "std::string virtual try new std::map";\n'
            'inline const char* raw = R"tag(std::string try new std::vector)tag";\n'
            "inline int thousands = 1'000'000;\n",
        ),
        "R9 forbidden words only in comments/string/raw-string literals",
    )
    line_items = hot_discipline_violations(
        "src/hot/tick_pipeline.cpp",
        "/*\n std::string\n*/\nvoid f() { std::cout << 1; }\n",
    )
    expect(
        line_items,
        "src/hot/tick_pipeline.cpp:4: R9 hot path uses forbidden construct",
        "R9 line numbers preserved after block comments",
    )
    for snippet, label in (
        ("void f() { std::map<int, int> m; }", "node/dynamic container"),
        ("void f() { std::unordered_map<int, int> m; }", "node/dynamic container"),
        ("void f() { std::set<int> s; }", "node/dynamic container"),
        ("void f() { std::unordered_set<int> s; }", "node/dynamic container"),
        ("void f() { std::multimap<int, int> m; }", "node/dynamic container"),
        ("void f() { std::list<int> l; }", "node/dynamic container"),
        ("void f() { std::deque<int> d; }", "node/dynamic container"),
        ("void f() { std::string s; }", "std::string/string_view"),
        ("void f() { std::string_view s; }", "std::string/string_view"),
        ("auto s = std::to_string(1);", "std::string/string_view"),
        ("void f() { std::function<void()> g; }", "std::function"),
        ("void f() { std::move_only_function<void()> g; }", "std::function"),
        ("auto p = std::shared_ptr<int>{};", "shared_ptr"),
        ("auto p = std::make_shared<int>(1);", "shared_ptr"),
        ("auto p = std::weak_ptr<int>{};", "weak_ptr"),
        ("auto p = std::make_unique<int>(1);", "make_unique"),
        ("auto p = std::optional<int>{};", "std::optional"),
        ("virtual void f();", "virtual/polymorphism"),
        ("void f(void* p) { (void)dynamic_cast<int*>(p); }", "virtual/polymorphism"),
        ("void f() { throw 1; }", "throw"),
        ("void f() { try { } catch (...) { } }", "try"),
        ("void f() { try { } catch (...) { } }", "catch"),
        ("void f() { std::exception e; }", "exception type"),
        ("void f() { std::runtime_error e(\"x\"); }", "exception type"),
        ("auto p = new int(1);", "new"),
        ("void f(int* p) { delete p; }", "delete"),
        ("void f() { auto p = std::malloc(8); }", "malloc/calloc/realloc/free"),
        ("void f() { auto p = std::calloc(1, 8); }", "malloc/calloc/realloc/free"),
        ("void f() { auto p = std::realloc(nullptr, 8); }", "malloc/calloc/realloc/free"),
        ("void f() { std::free(nullptr); }", "malloc/calloc/realloc/free"),
        ("void f() { auto p = aligned_alloc(8, 8); }", "malloc/calloc/realloc/free"),
        ("void f() { std::thread t; }", "thread/atomic/sync"),
        ("void f() { std::jthread t; }", "thread/atomic/sync"),
        ("void f() { std::atomic<int> a{0}; }", "thread/atomic/sync"),
        ("void f() { std::mutex m; }", "thread/atomic/sync"),
        ("void f() { std::condition_variable c; }", "thread/atomic/sync"),
        ("void f() { std::future<int> f; }", "thread/atomic/sync"),
        ("void f() { pthread_create(nullptr, nullptr, nullptr, nullptr); }", "thread/atomic/sync"),
        ("void f() { std::printf(\"x\"); }", "printf/fopen/getenv"),
        ("void f() { std::fopen(\"x\", \"r\"); }", "printf/fopen/getenv"),
        ("void f() { auto p = std::getenv(\"X\"); }", "printf/fopen/getenv"),
        ("void f() { std::cout << 1; }", "std::cout/std::cerr"),
        ("auto t = std::chrono::steady_clock::now();", "std::chrono/gettimeofday/clock_gettime"),
        ("auto t = gettimeofday(nullptr, nullptr);", "gettimeofday"),
        ("auto t = clock_gettime(0, nullptr);", "clock_gettime"),
        ("void f(EventSink& sink) {}", "logging/execution boundary type"),
        ("void f(WorkerPool& pool) {}", "logging/execution boundary type"),
        ("void f(TaskExecutor& exec) {}", "logging/execution boundary type"),
        ("void f(AsyncLog& log) {}", "logging/execution boundary type"),
        ("void f(Vec& a) { std::sort(a.begin(), a.end()); }", "std::sort/std::stable_sort"),
        ("void f(Vec& a) { std::ranges::sort(a); }", "std::sort/std::stable_sort"),
        ("void f() { std::vector<int> v; }", "std::vector outside fixed-storage files"),
    ):
        expect(
            hot_discipline_violations("src/hot/timer_wheel.cpp", snippet + "\n"),
            "R9 hot path uses forbidden construct",
            f"R9 code construct {label} ({snippet})",
        )
    for snippet, needle, label in (
        (
            "void f() { auto x = spdlog::info(\"x\"); }",
            "R9 hot path uses third-party/SDK symbol",
            "R9 spdlog symbol",
        ),
        (
            "void f() { (void)g_pSM; }",
            "R9 hot path uses third-party/SDK symbol",
            "R9 SourceMod SDK symbol",
        ),
        (
            "void f() { (void)g_pCVar; }",
            "R9 hot path uses engine/hook symbol",
            "R9 engine symbol",
        ),
        (
            "void f() { safetyhook::InlineHook h; }",
            "R9 hot path uses engine/hook symbol",
            "R9 hook symbol",
        ),
    ):
        expect(
            hot_discipline_violations("src/hot/timer_wheel.cpp", snippet + "\n"),
            needle,
            label,
        )
    for operation in (
        "push_back(1)",
        "emplace_back(1)",
        "reserve(4)",
        "resize(4)",
        "shrink_to_fit()",
        "insert(1)",
        "pop_back()",
    ):
        expect(
            hot_discipline_violations(
                "src/hot/world_hot_impl.h", f"void f(Vec& v) {{ v.{operation}; }}\n"
            ),
            "R9 hot path uses forbidden construct vector growth",
            f"R9 fixed vector growth {operation}",
        )
    for operation in ("assign(1, 0)", "swap(other)", "clear()", "erase(1)", "emplace(1)"):
        expect(
            hot_discipline_violations(
                "src/hot/world_hot_impl.h", f"void f(Vec& v) {{ v.{operation}; }}\n"
            ),
            "R9 hot path uses forbidden construct vector mutation",
            f"R9 fixed vector mutation {operation}",
        )
    expect(
        hot_discipline_violations(
            "src/hot/tick_pipeline.cpp", "void f(Vec& v) { v.clear(); }\n"
        ),
        "R9 hot path uses forbidden construct vector mutation",
        "R9 clear outside hot_dispatch cold methods",
    )
    for snippet, label in (
        (
            "void AddInstall(HotIndex slot) {\n"
            "  slots_.emplace_back(slot);\n"
            "}\n",
            "R9 hot_dispatch cold AddInstall emplace_back exception",
        ),
        (
            "void AppendHandler(Group& group) {\n"
            "  group.handlers.push_back(handler);\n"
            "}\n",
            "R9 hot_dispatch cold AppendHandler push_back exception",
        ),
        (
            "void Rehash(std::size_t n) {\n"
            "  std::vector<Entry> old;\n"
            "  old.swap(table_);\n"
            "  table_.assign(n, Entry{});\n"
            "}\n",
            "R9 hot_dispatch cold Rehash swap/assign exception",
        ),
        (
            "void ClearHandlers(HotIndex slot) noexcept {\n"
            "  group.handlers.clear();\n"
            "}\n",
            "R9 hot_dispatch cold ClearHandlers clear exception",
        ),
        (
            "void Reset() noexcept {\n"
            "  slots_.clear();\n"
            "  groups_.clear();\n"
            "  // table_.push_back(1) in a comment is ignored\n"
            '  const char* text = "table_.push_back(1)"; (void)text;\n'
            "}\n",
            "R9 hot_dispatch cold Reset clear exception",
        ),
    ):
        expect_clean(
            hot_discipline_violations(
                "src/runtime/ingress/hot_dispatch.h",
                '#include "template_ext/engine_ingress.h"\n'
                "#include <vector>\n"
                + snippet,
            ),
            label,
        )
    for snippet, needle, label in (
        (
            "void FindSlot() {\n  slots_.push_back(1);\n}\n",
            "vector growth",
            "R9 hot_dispatch hot lookup vector growth still rejected",
        ),
        (
            "void Helper() {\n  slots_.clear();\n}\n",
            "vector mutation",
            "R9 hot_dispatch unlisted helper vector mutation rejected",
        ),
        (
            "void AddInstall(HotIndex slot) {\n  new int(1);\n}\n",
            "construct new",
            "R9 hot_dispatch cold method new still rejected",
        ),
        (
            "void AddInstall(HotIndex slot) {\n  std::map<int, int> m;\n}\n",
            "node/dynamic container",
            "R9 hot_dispatch cold method map still rejected",
        ),
        (
            "void AddInstall(HotIndex slot) {\n  try { } catch (...) { }\n}\n",
            "construct try",
            "R9 hot_dispatch cold method try still rejected",
        ),
        (
            "void AddInstall(HotIndex slot) {\n  virtual void f();\n}\n",
            "virtual/polymorphism",
            "R9 hot_dispatch cold method virtual still rejected",
        ),
    ):
        expect(
            hot_discipline_violations(
                "src/runtime/ingress/hot_dispatch.h", snippet
            ),
            needle,
            label,
        )
    expect(
        hot_discipline_violations(
            "src/runtime/ingress/hot_dispatch.cpp",
            "void AddInstall(HotIndex slot) { slots_.emplace_back(slot); }\n",
        ),
        "vector growth",
        "R9 hot_dispatch.cpp does not inherit .h cold-method exception",
    )
    expect_clean(
        hot_discipline_violations(
            "src/hot/timer_wheel.cpp",
            "void f() { auto x = std::uint32_t{0}; }\n",
        ),
        "R9 plain fixed-width value positive",
    )
    expect_clean(
        hot_discipline_violations(
            "src/hot/world_hot_impl.h",
            "inline void f() = delete;\n",
        ),
        "R9 deleted function syntax is not operator delete",
    )
    expect(
        hot_discipline_violations(
            "include/template_ext/hot_world.h",
            "void f() { std::unique_ptr<int> p; }\n",
        ),
        "unique_ptr",
        "R9 unique_ptr non-Impl rejected",
    )
    expect(
        hot_discipline_violations(
            "src/hot/world_hot_impl.h",
            "void f(std::unique_ptr<Impl>& p) {}\n",
        ),
        "unique_ptr",
        "R9 unique_ptr<Impl> outside pimpl files rejected",
    )
    expect(
        hot_discipline_violations(
            "include/template_ext/hot_world.h",
            "void f() { auto p = std::make_unique<Impl>(); }\n",
        ),
        "make_unique",
        "R9 make_unique rejected",
    )
    expect(
        hot_discipline_violations(
            "include/template_ext/hot_world.h",
            "void f() { std::shared_ptr<Impl> p; }\n",
        ),
        "shared_ptr",
        "R9 shared_ptr in public hot facade rejected",
    )
    return failures


def main() -> int:
    args = sys.argv[1:]
    if "--self-test" in args:
        failures = self_test()
        if failures:
            for item in failures:
                print(f"SELF-TEST: {item}", file=sys.stderr)
            return 1
        print("module boundary checker self-test passed")
        return 0

    if "--write-codeowners" in args:
        try:
            owners = _load_json(OWNERS_FILE)
            text = generate_codeowners(owners)
        except (OSError, json.JSONDecodeError, ValueError) as error:
            print(f"BOUNDARY: cannot generate CODEOWNERS: {error}", file=sys.stderr)
            return 1
        CODEOWNERS_FILE.write_text(text, encoding="utf-8", newline="\n")
        print(f"wrote {rel(CODEOWNERS_FILE)} from docs/architecture/MODULE-OWNERS.json")
        return 0

    if "--list-tidy-scope" in args:
        index = args.index("--list-tidy-scope")
        if index + 1 >= len(args):
            print("usage: --list-tidy-scope host|binding|hook", file=sys.stderr)
            return 2
        scope = args[index + 1]
        try:
            coverage = _load_json(TIDY_COVERAGE_FILE)
            files = coverage["scopes"][scope]["files"]
        except (OSError, json.JSONDecodeError, KeyError, TypeError) as error:
            print(f"BOUNDARY: cannot list tidy scope {scope!r}: {error}", file=sys.stderr)
            return 1
        for name in files:
            print(name)
        return 0

    unknown = [arg for arg in args if arg not in {"--owners"}]
    if unknown:
        print(f"usage: check_module_boundaries.py [--owners] [--self-test] "
              f"[--write-codeowners] [--list-tidy-scope host|binding|hook]; "
              f"unexpected arguments: {' '.join(unknown)}", file=sys.stderr)
        return 2

    cmake_path = ROOT / "CMakeLists.txt"
    violations = check_target_links(cmake_path.read_text(encoding="utf-8"))
    violations.extend(check_sources())
    violations.extend(check_owners_default())
    violations.extend(check_gates_default())
    if violations:
        for item in violations:
            print(f"BOUNDARY: {item}", file=sys.stderr)
        return 1
    print("module boundary checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
