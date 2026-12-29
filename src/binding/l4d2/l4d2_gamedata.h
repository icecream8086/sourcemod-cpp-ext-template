#pragma once

// Minimal, fail-closed parser for the L4D2 reference gamedata subset.
//
// The parser understands only the small SourceMod KeyValues shape used by
// gamedata/template.ext.l4d2.txt:
//
//   "Games"
//   {
//       "left4dead2"
//       {
//           "Offsets"    { "<name>" { "linux" "<uint32>" ... } ... }
//           "Signatures" { "<name>" { "library" "server"
//                                     "linux" "@<mangled-symbol>" ... } ... }
//       }
//   }
//
// Supported syntax: `{`/`}`, quoted strings with \" \\ \n \r \t \xHH escapes,
// // line comments and /* ... */ block comments. Exactly one game block
// ("left4dead2") and exactly one Signatures section are required. Unknown
// sections/keys, duplicate names, missing library/Linux entries, non-numeric
// or out-of-range offsets, and malformed Linux signatures are rejected with
// ErrorKind::InvalidArgument; no partial model is returned on any error.
//
// Only Linux entries are consumed. Optional "windows"/"mac" scalar entries
// are tolerated (and must be non-empty) for compatibility with real SourceMod
// gamedata, but are never interpreted or used as hook targets.

#include "template_ext/lifetime.hpp"
#include "template_ext/path_types.h"
#include "template_ext/result.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace template_ext::binding::l4d2
{

inline constexpr std::string_view kL4D2GamedataGame = "left4dead2";
inline constexpr std::size_t kL4D2MaxGamedataBytes = 256u * 1024u;

struct L4D2GamedataSignature
{
    std::string name;
    std::string library;
    // Raw "linux" value from gamedata, including the leading '@' symbol marker
    // (for example "@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo").
    std::string linux_signature;
};

struct L4D2GamedataOffset
{
    std::string name;
    std::uint32_t linux_offset = 0;
};

struct L4D2Gamedata
{
    std::string game;
    std::vector<L4D2GamedataSignature> signatures;
    std::vector<L4D2GamedataOffset> offsets;
};

// Parses one complete gamedata document. Never returns a partial model.
[[nodiscard]] Result<L4D2Gamedata> ParseL4D2Gamedata(std::string_view text);

// Bounded file read (at most kL4D2MaxGamedataBytes) followed by
// ParseL4D2Gamedata. Missing/unreadable files return ErrorKind::Io.
[[nodiscard]] Result<L4D2Gamedata> LoadL4D2GamedataFile(const GamedataPath& path);

// Exact name lookup in a parsed model. Returns nullptr when absent. The
// result points into gamedata and follows its lifetime.
[[nodiscard]] const L4D2GamedataSignature*
FindL4D2Signature(const L4D2Gamedata& gamedata STRICT_LIFETIMEBOUND, std::string_view name) noexcept;

} // namespace template_ext::binding::l4d2
