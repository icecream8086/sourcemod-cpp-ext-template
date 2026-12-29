#pragma once

// Read-only ELF32 (little-endian x86 / i386) helpers for the L4D2 reference
// binding. No byte of the target file is mapped or executed here: these
// functions only parse the file on disk to obtain its GNU BuildID and to
// resolve a local/global FUNC symbol from .symtab (the reference symbols in
// the L4D2 server_srv.so are local `t`, so dlsym cannot see them).
//
// Every offset/size from the file is bounds checked against the whole-file
// image before use; malformed files fail closed. Only SHT_SYMTAB + its linked
// SHT_STRTAB are consulted (no .dynsym fallback), and the resolved st_value
// must lie inside an executable PT_LOAD segment. The caller still checks the
// computed runtime address with IsReadableExecutableMemory() (and the typed
// SafetyHookProvider re-checks it with /proc/self/maps before patching).

#include "template_ext/build_id.h"
#include "template_ext/path_types.h"
#include "template_ext/result.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace template_ext::binding::l4d2
{

// Whole-file image cap; the real 32-bit L4D2 server_srv.so is ~19 MB.
inline constexpr std::size_t kL4D2MaxElfFileBytes = 256u * 1024u * 1024u;

// Returns the GNU BuildID from SHT_NOTE sections (NT_GNU_BUILD_ID) as a
// fixed 40-lowercase-hex BuildId. The note must be exactly 20 bytes and not an
// all-identical placeholder.
// Errors: Io (open/read), InvalidArgument (malformed ELF/file path hygiene),
// Permission (not ELF32/EM_386/little-endian, not ET_DYN/ET_EXEC, or a GNU
// build-id note exists but is not exactly 20 bytes / is a placeholder),
// NotFound (no GNU build-id note).
[[nodiscard]] Result<BuildId> ReadL4D2ElfBuildId(const ModulePath& path);

// Resolves symbol_name from SHT_SYMTAB (defined STT_FUNC entries only) and
// returns load_bias + st_value after verifying st_value is inside an
// executable PT_LOAD segment. Exactly one defined function symbol must match.
// Errors: Io (open/read), InvalidArgument (malformed ELF/overflow/not in an
// executable segment), Permission (wrong architecture/type), NotFound (no
// .symtab or no matching symbol), Conflict (more than one matching symbol).
[[nodiscard]] Result<std::uintptr_t> ResolveL4D2ElfSymbol(const ModulePath& path,
                                                         std::uintptr_t load_bias,
                                                         std::string_view symbol_name);

// True only when address is non-zero and lies in a readable+executable mapping
// of this process according to /proc/self/maps. Never faults; false on error.
[[nodiscard]] bool IsReadableExecutableMemory(std::uintptr_t address) noexcept;

} // namespace template_ext::binding::l4d2
