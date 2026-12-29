#!/usr/bin/env python3
"""Pre-release gate for a Windows SourceMod extension artifact.

Verifies the things a successful compile/link does not prove:
  - the artifact is a DLL for the requested machine/PE format;
  - it links the static MSVC/UCRT runtime (no VC runtime DLL imports);
  - it imports KERNEL32 and exports SourceMod's loader entry point;
  - the adjacent SourceMod .autoload marker exists and is empty.

The PE inspection uses only the Python standard library so it works on any
native Windows runner without dumpbin/llvm-readobj.
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

EXPECTED_MACHINE = {32: 0x014C, 64: 0x8664}
EXPECTED_MAGIC = {32: 0x010B, 64: 0x020B}
IMAGE_FILE_DLL = 0x2000
IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE = 0x0040
IMAGE_DLLCHARACTERISTICS_NX_COMPAT = 0x0100
REQUIRED_EXPORT = "GetSMExtAPI"
REQUIRED_IMPORT = "kernel32.dll"
FORBIDDEN_IMPORT_PREFIXES = (
    "vcruntime",
    "msvcp",
    "msvcr",
    "ucrtbase",
    "api-ms-win-crt-",
    "concrt",
)


class ArtifactError(Exception):
    pass


class PeImage:
    def __init__(self, data: bytes) -> None:
        self.data = data
        if len(data) < 0x40 or data[:2] != b"MZ":
            raise ArtifactError("missing DOS MZ header")
        pe_offset = self.u32(0x3C)
        if pe_offset + 24 > len(data) or data[pe_offset : pe_offset + 4] != b"PE\0\0":
            raise ArtifactError("missing PE signature")
        coff = pe_offset + 4
        self.machine = self.u16(coff)
        self.characteristics = self.u16(coff + 18)
        section_count = self.u16(coff + 2)
        optional_size = self.u16(coff + 16)
        optional = coff + 20
        if optional + optional_size > len(data):
            raise ArtifactError("truncated optional header")
        self.magic = self.u16(optional)
        self.dll_characteristics = self.u16(optional + 70)
        directory_offset = optional + (96 if self.magic == 0x010B else 112)
        directory_count = self.u32(optional + (92 if self.magic == 0x010B else 108))
        if (
            directory_count < 2
            or directory_offset + 8 * directory_count > optional + optional_size
        ):
            raise ArtifactError("truncated PE data directories")
        self.directories = [
            (self.u32(directory_offset + 8 * index), self.u32(directory_offset + 8 * index + 4))
            for index in range(min(directory_count, 16))
        ]
        self.sections: list[tuple[int, int, int, int]] = []
        table = optional + optional_size
        if table + section_count * 40 > len(data):
            raise ArtifactError("truncated section table")
        for index in range(section_count):
            entry = table + index * 40
            virtual_size = self.u32(entry + 8)
            virtual_address = self.u32(entry + 12)
            raw_size = self.u32(entry + 16)
            raw_offset = self.u32(entry + 20)
            if raw_size and raw_offset + raw_size > len(data):
                raise ArtifactError("section raw data extends past end of file")
            self.sections.append((virtual_address, max(virtual_size, raw_size), raw_offset, raw_size))

    def u16(self, offset: int) -> int:
        if offset < 0 or offset + 2 > len(self.data):
            raise ArtifactError(f"read past end of file at 0x{offset:x}")
        return struct.unpack_from("<H", self.data, offset)[0]

    def u32(self, offset: int) -> int:
        if offset < 0 or offset + 4 > len(self.data):
            raise ArtifactError(f"read past end of file at 0x{offset:x}")
        return struct.unpack_from("<I", self.data, offset)[0]

    def rva_offset(self, rva: int) -> int:
        for virtual_address, span, raw_offset, raw_size in self.sections:
            if virtual_address <= rva < virtual_address + span:
                delta = rva - virtual_address
                if delta >= raw_size:
                    raise ArtifactError(f"RVA 0x{rva:x} points into uninitialized section data")
                return raw_offset + delta
        raise ArtifactError(f"RVA 0x{rva:x} is not mapped by any section")

    def rva_u32(self, rva: int) -> int:
        return self.u32(self.rva_offset(rva))

    def cstring_rva(self, rva: int) -> str:
        offset = self.rva_offset(rva)
        end = self.data.find(b"\0", offset)
        if end < 0:
            raise ArtifactError(f"unterminated string at RVA 0x{rva:x}")
        return self.data[offset:end].decode("ascii", errors="strict")

    def exports(self) -> list[str]:
        if len(self.directories) < 1:
            return []
        rva, size = self.directories[0]
        if rva == 0 or size == 0:
            return []
        if size < 40:
            raise ArtifactError("export directory is truncated")
        count = self.rva_u32(rva + 24)
        names_rva = self.rva_u32(rva + 32)
        if count > 65536:
            raise ArtifactError("implausible export name count")
        names: list[str] = []
        for index in range(count):
            name_rva = self.rva_u32(names_rva + index * 4)
            names.append(self.cstring_rva(name_rva))
        return names

    def imports(self) -> list[str]:
        if len(self.directories) < 2:
            return []
        rva, size = self.directories[1]
        if rva == 0 or size == 0:
            return []
        names: list[str] = []
        for _ in range(1024):
            offset = self.rva_offset(rva)
            fields = struct.unpack_from("<5I", self.data, offset)
            if not any(fields):
                break
            names.append(self.cstring_rva(fields[3]).lower())
            rva += 20
        else:
            raise ArtifactError("import directory is not terminated")
        return names


def verify(dll: Path, autoload: Path, arch: int) -> str:
    if not dll.is_file():
        raise ArtifactError(f"missing DLL: {dll}")
    image = PeImage(dll.read_bytes())
    expected_machine = EXPECTED_MACHINE[arch]
    expected_magic = EXPECTED_MAGIC[arch]
    if image.machine != expected_machine:
        raise ArtifactError(
            f"machine mismatch: expected 0x{expected_machine:04x} ({arch}-bit), "
            f"got 0x{image.machine:04x}"
        )
    if image.magic != expected_magic:
        raise ArtifactError(
            f"optional-header mismatch: expected 0x{expected_magic:04x}, got 0x{image.magic:04x}"
        )
    if not image.characteristics & IMAGE_FILE_DLL:
        raise ArtifactError("PE image is not marked as a DLL")
    if not image.dll_characteristics & IMAGE_DLLCHARACTERISTICS_NX_COMPAT:
        raise ArtifactError("DLL is missing NX_COMPAT")
    if not image.dll_characteristics & IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE:
        raise ArtifactError("DLL is missing DYNAMIC_BASE (ASLR)")
    exports = image.exports()
    if REQUIRED_EXPORT not in exports:
        raise ArtifactError(f"required export {REQUIRED_EXPORT} is missing (exports: {exports})")
    imports = image.imports()
    if REQUIRED_IMPORT not in imports:
        raise ArtifactError(f"required import {REQUIRED_IMPORT} is missing (imports: {imports})")
    forbidden = [
        name for name in imports if name.startswith(FORBIDDEN_IMPORT_PREFIXES)
    ]
    if forbidden:
        raise ArtifactError(
            "dynamic MSVC/UCRT runtime import found (expected static /MT): "
            + ", ".join(forbidden)
        )
    if not autoload.is_file():
        raise ArtifactError(f"missing SourceMod autoload marker: {autoload}")
    if autoload.stat().st_size != 0:
        raise ArtifactError(f"autoload marker must be empty: {autoload}")
    pe_kind = "PE32" if arch == 32 else "PE32+"
    return (
        f"{arch}-bit {pe_kind} machine=0x{image.machine:04x}, "
        f"exports={','.join(exports)}, imports={','.join(imports)}, "
        f"autoload={autoload.name}"
    )


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dll", required=True, type=Path, help="built extension DLL")
    parser.add_argument("--autoload", required=True, type=Path, help="adjacent .autoload marker")
    parser.add_argument("--arch", required=True, choices=(32, 64), type=int)
    args = parser.parse_args(argv)
    try:
        detail = verify(args.dll, args.autoload, args.arch)
    except (OSError, ArtifactError, UnicodeDecodeError, struct.error) as error:
        print(f"WINDOWS ARTIFACT FAIL: {error}", file=sys.stderr)
        return 1
    print(f"WINDOWS ARTIFACT: OK ({detail})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
