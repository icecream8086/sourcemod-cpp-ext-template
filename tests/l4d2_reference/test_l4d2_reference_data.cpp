// Offline/host tests for the L4D2 reference binding data layer:
//   * real gamedata file parsing and strict rejection of malformed gamedata;
//   * BuildID validation (exact 40-hex match, missing/mismatched/malformed/
//     placeholder fail-closed);
//   * synthetic ELF32 BuildID + local .symtab symbol resolution;
//   * optional read-only verification against a real L4D2 server_srv.so
//     passed on the command line (never hardcoded as a build/run dependency).

#include "l4d2_test_harness.h"

#include "binding/l4d2/l4d2_elf.h"
#include "binding/l4d2/l4d2_gamedata.h"
#include "binding/l4d2/l4d2_reference.h"

#include <array>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <ios>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace
{

using namespace template_ext;
using namespace template_ext::binding::l4d2;
using l4d2_test::ReportFailure;

using Bytes = std::vector<std::uint8_t>;

[[nodiscard]] std::string HexOf(std::span<const std::uint8_t> bytes)
{
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t value : bytes)
    {
        const std::uint32_t byte = static_cast<std::uint32_t>(value);
        out.push_back(kHex.at(static_cast<std::size_t>((byte >> 4u) & 0x0fu)));
        out.push_back(kHex.at(static_cast<std::size_t>(byte & 0x0fu)));
    }
    return out;
}

void PutU16(Bytes& bytes, std::size_t offset, std::uint16_t value)
{
    const std::uint32_t wide = static_cast<std::uint32_t>(value);
    bytes.at(offset) = static_cast<std::uint8_t>(wide & 0xffu);
    bytes.at(offset + 1u) = static_cast<std::uint8_t>((wide >> 8u) & 0xffu);
}

void PutU32(Bytes& bytes, std::size_t offset, std::uint32_t value)
{
    bytes.at(offset) = static_cast<std::uint8_t>(value & 0xffu);
    bytes.at(offset + 1u) = static_cast<std::uint8_t>((value >> 8u) & 0xffu);
    bytes.at(offset + 2u) = static_cast<std::uint8_t>((value >> 16u) & 0xffu);
    bytes.at(offset + 3u) = static_cast<std::uint8_t>((value >> 24u) & 0xffu);
}

void PutBytes(Bytes& bytes, std::size_t offset, std::span<const std::uint8_t> source)
{
    for (std::size_t i = 0; i < source.size(); ++i)
    {
        bytes.at(offset + i) = source.subspan(i, 1u).front();
    }
}

struct SyntheticElfSpec
{
    Bytes build_id{0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                   0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x10, 0x21,
                   0x32, 0x43};
    bool include_build_id = true;
    bool include_symbol = true;
    bool include_extra_symbol = true;
    bool duplicate_symbol = false;
    bool symbol_is_function = true;
    bool symbol_undefined = false;
    bool include_exec_segment = true;
    std::uint32_t symbol_value = 0x1010;
    std::uint8_t elf_class = 1;
    std::uint8_t elf_data = 1;
    std::uint16_t machine = 3;
    std::uint16_t type = 3;
};

constexpr std::string_view kTakeDamageSymbol = "_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo";
constexpr std::string_view kOnTakeDamageSymbol = "_ZN11CBaseEntity12OnTakeDamageERK15CTakeDamageInfo";

void AppendSymbol(Bytes& symtab, std::uint32_t name_offset, std::uint32_t value, std::uint8_t type,
                  bool undefined)
{
    Bytes out = symtab;
    out.push_back(static_cast<std::uint8_t>(name_offset & 0xffu));
    out.push_back(static_cast<std::uint8_t>((name_offset >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((name_offset >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((name_offset >> 24u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
    out.push_back(0x20u); // st_size
    out.push_back(0u);
    out.push_back(0u);
    out.push_back(0u);
    out.push_back(static_cast<std::uint8_t>((0u << 4u) | type)); // STB_LOCAL | type
    out.push_back(0u);                                           // st_other
    out.push_back(undefined ? 0u : 1u);                          // st_shndx
    out.push_back(0u);
    symtab = std::move(out);
}

[[nodiscard]] Bytes BuildSyntheticElf(const SyntheticElfSpec& spec)
{
    constexpr std::size_t kFileSize = 0x600;
    constexpr std::size_t kTextOffset = 0x100;
    constexpr std::size_t kTextSize = 0x40;
    constexpr std::size_t kNoteOffset = 0x140;
    constexpr std::size_t kStrtabOffset = 0x200;
    constexpr std::size_t kSymtabOffset = 0x300;
    constexpr std::size_t kShdrOffset = 0x400;
    constexpr std::size_t kShdrSize = 40;

    Bytes image(kFileSize, 0u);
    image.at(0) = 0x7fu;
    image.at(1) = 'E';
    image.at(2) = 'L';
    image.at(3) = 'F';
    image.at(4) = spec.elf_class;
    image.at(5) = spec.elf_data;
    image.at(6) = 1u;
    PutU16(image, 16u, spec.type);
    PutU16(image, 18u, spec.machine);
    PutU32(image, 20u, 1u);
    PutU32(image, 24u, 0x1010u);
    PutU32(image, 28u, 52u);
    PutU32(image, 32u, static_cast<std::uint32_t>(kShdrOffset));
    PutU16(image, 40u, 52u);
    PutU16(image, 42u, 32u);
    PutU16(image, 44u, 1u);
    PutU16(image, 46u, static_cast<std::uint16_t>(kShdrSize));
    PutU16(image, 48u, 5u);
    PutU16(image, 50u, 0u);

    // One PT_LOAD covering .text (0x1000..0x1040).
    const std::size_t phdr = 52u;
    PutU32(image, phdr + 0u, 1u); // PT_LOAD
    PutU32(image, phdr + 4u, static_cast<std::uint32_t>(kTextOffset));
    PutU32(image, phdr + 8u, 0x1000u);
    PutU32(image, phdr + 12u, 0x1000u);
    PutU32(image, phdr + 16u, static_cast<std::uint32_t>(kTextSize));
    PutU32(image, phdr + 20u, static_cast<std::uint32_t>(kTextSize));
    PutU32(image, phdr + 24u, spec.include_exec_segment ? 5u : 6u);
    PutU32(image, phdr + 28u, 0x1000u);

    for (std::size_t i = 0; i < kTextSize; ++i)
    {
        image.at(kTextOffset + i) = 0x90u;
    }

    Bytes strtab;
    strtab.push_back(0u);
    std::uint32_t take_damage_name = 0;
    std::uint32_t on_take_damage_name = 0;
    if (spec.include_symbol)
    {
        take_damage_name = static_cast<std::uint32_t>(strtab.size());
        for (const char c : kTakeDamageSymbol)
        {
            strtab.push_back(static_cast<std::uint8_t>(c));
        }
        strtab.push_back(0u);
    }
    if (spec.include_extra_symbol)
    {
        on_take_damage_name = static_cast<std::uint32_t>(strtab.size());
        for (const char c : kOnTakeDamageSymbol)
        {
            strtab.push_back(static_cast<std::uint8_t>(c));
        }
        strtab.push_back(0u);
    }
    PutBytes(image, kStrtabOffset, strtab);

    Bytes symtab(16u, 0u); // null symbol
    if (spec.include_symbol)
    {
        AppendSymbol(symtab, take_damage_name, spec.symbol_value,
                     spec.symbol_is_function ? 2u : 1u, spec.symbol_undefined);
    }
    if (spec.duplicate_symbol)
    {
        AppendSymbol(symtab, take_damage_name, spec.symbol_value + 0x10u, 2u, false);
    }
    if (spec.include_extra_symbol)
    {
        AppendSymbol(symtab, on_take_damage_name, 0x1020u, 2u, false);
    }
    PutBytes(image, kSymtabOffset, symtab);

    Bytes note;
    if (spec.include_build_id)
    {
        auto push_u32 = [&note](std::uint32_t value)
        {
            note.push_back(static_cast<std::uint8_t>(value & 0xffu));
            note.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
            note.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
            note.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
        };
        push_u32(4u); // namesz
        push_u32(static_cast<std::uint32_t>(spec.build_id.size())); // descsz
        push_u32(3u); // NT_GNU_BUILD_ID
        note.push_back('G');
        note.push_back('N');
        note.push_back('U');
        note.push_back(0u);
        for (const std::uint8_t value : spec.build_id)
        {
            note.push_back(value);
        }
        while (note.size() % 4u != 0u)
        {
            note.push_back(0u);
        }
        PutBytes(image, kNoteOffset, note);
    }

    auto write_section = [&image](std::size_t index, std::uint32_t type, std::uint32_t offset,
                                  std::uint32_t size, std::uint32_t link, std::uint32_t align,
                                  std::uint32_t entsize)
    {
        const std::size_t base = kShdrOffset + index * kShdrSize;
        PutU32(image, base + 4u, type);
        PutU32(image, base + 16u, offset);
        PutU32(image, base + 20u, size);
        PutU32(image, base + 24u, link);
        PutU32(image, base + 32u, align);
        PutU32(image, base + 36u, entsize);
    };
    // index 0 is the mandatory null section header
    write_section(1u, 1u, static_cast<std::uint32_t>(kTextOffset),
                  static_cast<std::uint32_t>(kTextSize), 0u, 16u, 0u);
    write_section(2u, spec.include_build_id ? 7u : 0u,
                  spec.include_build_id ? static_cast<std::uint32_t>(kNoteOffset) : 0u,
                  spec.include_build_id ? static_cast<std::uint32_t>(note.size()) : 0u, 0u, 4u,
                  0u);
    write_section(3u, 3u, static_cast<std::uint32_t>(kStrtabOffset),
                  static_cast<std::uint32_t>(strtab.size()), 0u, 1u, 0u);
    write_section(4u, 2u, static_cast<std::uint32_t>(kSymtabOffset),
                  static_cast<std::uint32_t>(symtab.size()), 3u, 4u, 16u);
    return image;
}

class TempFile
{
public:
    explicit TempFile(const Bytes& bytes)
    {
        static int counter = 0;
        ++counter;
        path_ = "/tmp/template-l4d2-elf-test-" +
                std::to_string(static_cast<long long>(::getpid())) + "-" +
                std::to_string(counter) + ".elf";
        std::ofstream out(path_, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    ~TempFile() { (void)std::remove(path_.c_str()); }
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    [[nodiscard]] const std::string& path() const noexcept { return path_; }

private:
    std::string path_;
};

// Wraps the CMake-provided gamedata path macro in the strong GamedataPath.
[[nodiscard]] GamedataPath GamedataFile()
{
    auto parsed = GamedataPath::From(TEMPLATE_L4D2_GAMEDATA_FILE);
    if (!parsed)
    {
        ReportFailure(__FILE__, __LINE__, "TEMPLATE_L4D2_GAMEDATA_FILE is not a valid GamedataPath");
        return GamedataPath::From("/nonexistent/l4d2-gamedata.txt").value();
    }
    return *parsed;
}

// Test-only helper: test paths are known-valid absolute strings.
[[nodiscard]] ModulePath ModuleOf(std::string_view text)
{
    auto parsed = ModulePath::From(text);
    if (!parsed)
    {
        ReportFailure(__FILE__, __LINE__, "test path is not a valid ModulePath");
        return ModulePath::From("/nonexistent/l4d2-module.so").value();
    }
    return *parsed;
}

[[nodiscard]] ModulePath ModuleFile(const TempFile& file)
{
    return ModuleOf(file.path());
}

[[nodiscard]] std::string MinimalGamedata()
{
    return R"KV(
"Games"
{
    "left4dead2"
    {
        "Offsets"
        {
            "OnTakeDamage" { "linux" "73" }
        }
        "Signatures"
        {
            "CBaseEntity::TakeDamage"
            {
                "library" "server"
                "linux" "@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo"
            }
        }
    }
}
)KV";
}

void ReplaceOnce(std::string& text, std::string_view from, std::string_view to)
{
    const std::size_t at = text.find(from);
    if (at == std::string::npos)
    {
        ReportFailure(__FILE__, __LINE__, "test helper did not find pattern");
        return;
    }
    text.replace(at, from.size(), to);
}

void ExpectGamedataError(std::string_view text, std::string_view needle)
{
    auto parsed = ParseL4D2Gamedata(text);
    ++l4d2_test::g_checks;
    if (parsed)
    {
        ReportFailure(__FILE__, __LINE__, "gamedata unexpectedly accepted: " + std::string(needle));
        return;
    }
    ++l4d2_test::g_checks;
    if (parsed.error().kind != ErrorKind::InvalidArgument)
    {
        ReportFailure(__FILE__, __LINE__, "wrong gamedata error kind: " + parsed.error().message);
    }
    ++l4d2_test::g_checks;
    if (parsed.error().message.find(needle) == std::string::npos)
    {
        ReportFailure(__FILE__, __LINE__,
                      "missing [" + std::string(needle) + "] in [" + parsed.error().message + "]");
    }
}

void TestGamedataRealFile()
{
    auto loaded = LoadL4D2GamedataFile(GamedataFile());
    CHECK_OK(loaded);
    if (!loaded)
    {
        return;
    }
    CHECK_EQ(loaded->game, std::string("left4dead2"));
    CHECK_EQ(loaded->signatures.size(), std::size_t{1});
    CHECK_EQ(loaded->offsets.size(), std::size_t{2});
    const L4D2GamedataSignature* signature =
        FindL4D2Signature(*loaded, kL4D2TakeDamageSignatureName);
    CHECK(signature != nullptr);
    if (signature != nullptr)
    {
        CHECK_EQ(signature->name, std::string("CBaseEntity::TakeDamage"));
        CHECK_EQ(signature->library, std::string("server"));
        CHECK_EQ(signature->linux_signature,
                 std::string("@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo"));
    }
    CHECK(FindL4D2Signature(*loaded, "CBaseEntity::OnTakeDamage") == nullptr);
    CHECK(FindL4D2Signature(*loaded, "NoSuchHook") == nullptr);
    bool found_on_take_damage = false;
    bool found_on_take_damage_alive = false;
    for (const L4D2GamedataOffset& offset : loaded->offsets)
    {
        if (offset.name == "OnTakeDamage")
        {
            found_on_take_damage = true;
            CHECK_EQ(offset.linux_offset, std::uint32_t{73});
        }
        if (offset.name == "OnTakeDamage_Alive")
        {
            found_on_take_damage_alive = true;
            CHECK_EQ(offset.linux_offset, std::uint32_t{293});
        }
    }
    CHECK(found_on_take_damage);
    CHECK(found_on_take_damage_alive);

    // The same file is parsed by the from-file preparation entry point.
    CHECK_ERR(LoadL4D2GamedataFile(GamedataPath::From("/nonexistent/template-ext-l4d2-gamedata.txt").value()), ErrorKind::Io);
    CHECK_ERR(GamedataPath::From(""), ErrorKind::InvalidArgument);
}

void TestGamedataSyntaxAndSemantics()
{
    auto minimal = ParseL4D2Gamedata(MinimalGamedata());
    CHECK_OK(minimal);
    if (minimal)
    {
        CHECK_EQ(minimal->game, std::string("left4dead2"));
        CHECK_EQ(minimal->signatures.size(), std::size_t{1});
        CHECK_EQ(minimal->offsets.size(), std::size_t{1});
    }

    // Comments, escapes and optional windows/mac fields are accepted.
    const std::string with_optional = R"KV(
        /* leading comment */
        "Games" // root
        {
            "left4dead2"
            {
                "Signatures"
                {
                    "CBaseEntity::TakeDamage"
                    {
                        "library" "server"
                        "linux" "@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo"
                        "windows" "\x55\x8B\xEC\"quoted\""
                        "mac" "symbol"
                    }
                }
            }
        }
    )KV";
    CHECK_OK(ParseL4D2Gamedata(with_optional));

    ExpectGamedataError("", "empty document");
    ExpectGamedataError(R"("Other" { "left4dead2" { "Signatures" {} } })",
                        "root block must be 'Games'");
    ExpectGamedataError(R"("Games" { })", "missing game block");
    ExpectGamedataError(R"("Games" { "cs2" { "Signatures" { "X" { "linux" "@x" "library" "server" } } } })",
                        "unsupported game 'cs2'");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "linux" "@x" "library" "server" } } }
            "cs2" { "Signatures" { "X" { "linux" "@x" "library" "server" } } } })",
        "exactly one game block");
    ExpectGamedataError(R"("Games" { "left4dead2" { } })", "missing Signatures section");
    ExpectGamedataError(R"("Games" { "left4dead2" { "Signatures" { } } })",
                        "Signatures section is empty");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Keys" { "a" "b" } "Signatures" { "X" { "linux" "@x" "library" "server" } } } })",
        "unsupported game section 'Keys'");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "linux" "@x" } } } })",
        "signature 'X' has no library");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" } } } })",
        "signature 'X' has no Linux entry");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "windows" "abc" } } } })",
        "has no Linux entry");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "linux" "not_at_symbol" } } } })",
        "invalid Linux signature");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "linux" "@has space" } } } })",
        "invalid Linux signature");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "linux" "@" } } } })",
        "invalid Linux signature");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "linux" "@x" "bogus" "y" } } } })",
        "unknown key 'bogus'");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "linux" "@x" }
            "X" { "library" "server" "linux" "@x" } } } })",
        "duplicate signature 'X'");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" "scalar" } } })",
        "must be a block");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Offsets" { "O" { "linux" "73x" } }
            "Signatures" { "X" { "library" "server" "linux" "@x" } } } })",
        "invalid numeric value");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Offsets" { "O" { "linux" "-1" } }
            "Signatures" { "X" { "library" "server" "linux" "@x" } } } })",
        "invalid numeric value");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Offsets" { "O" { "linux" "+73" } }
            "Signatures" { "X" { "library" "server" "linux" "@x" } } } })",
        "invalid numeric value");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Offsets" { "O" { "linux" "4294967296" } }
            "Signatures" { "X" { "library" "server" "linux" "@x" } } } })",
        "invalid numeric value");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Offsets" { "O" { "linux" "" } }
            "Signatures" { "X" { "library" "server" "linux" "@x" } } } })",
        "invalid numeric value");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Offsets" { "O" { "windows" "72" } }
            "Signatures" { "X" { "library" "server" "linux" "@x" } } } })",
        "offset 'O' has no Linux entry");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Offsets" { "O" { "linux" "73" }
            "O" { "linux" "74" } }
            "Signatures" { "X" { "library" "server" "linux" "@x" } } } })",
        "duplicate offset 'O'");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "linux" "@x" } } )",
        "unterminated block");
    ExpectGamedataError(R"("Games" { /* unterminated)", "unterminated block comment");
    ExpectGamedataError(R"("Games" { "left4dead2" { "Signatures" { "X" { "linux" "\xZZ" } } } })",
                        "invalid hexadecimal escape");
    ExpectGamedataError(R"("Games" { "left4dead2" { "Signatures" { "X" { "linux" "\q" } } } })",
                        "unsupported escape sequence");
    ExpectGamedataError(
        R"("Games" { "left4dead2" { "Signatures" { "X" { "library" "server" "linux" "@x" } } } } trailing)",
        "unexpected trailing content");
}

void TestBuildIdGate()
{
    const std::string valid = "0123456789abcdef0123456789abcdef01234567";
    auto normalized = NormalizeL4D2ExpectedBuildId(valid);
    CHECK_OK(normalized);
    if (normalized)
    {
        CHECK_EQ(std::string(normalized->Hex()), valid);
    }
    const std::string upper = "0123456789ABCDEF0123456789ABCDEF01234567";
    auto upper_norm = NormalizeL4D2ExpectedBuildId(upper);
    CHECK_OK(upper_norm);
    if (upper_norm)
    {
        CHECK_EQ(std::string(upper_norm->Hex()), valid);
    }

    // Raw-string boundary: the historical L4D2 "l4d2 expected build id ..."
    // InvalidArgument messages are preserved for the four failure reasons.
    CHECK_ERR_CONTAINS(NormalizeL4D2ExpectedBuildId(""), ErrorKind::InvalidArgument, "required");
    CHECK_ERR_CONTAINS(NormalizeL4D2ExpectedBuildId(std::string(39u, 'a')),
                       ErrorKind::InvalidArgument, "40 hexadecimal");
    CHECK_ERR_CONTAINS(NormalizeL4D2ExpectedBuildId(std::string(41u, 'a')),
                       ErrorKind::InvalidArgument, "40 hexadecimal");
    CHECK_ERR_CONTAINS(NormalizeL4D2ExpectedBuildId(std::string(40u, 'g')),
                       ErrorKind::InvalidArgument, "40 hexadecimal");
    CHECK_ERR_CONTAINS(NormalizeL4D2ExpectedBuildId(std::string(40u, '0')),
                       ErrorKind::InvalidArgument, "placeholder");
    CHECK_ERR_CONTAINS(NormalizeL4D2ExpectedBuildId(std::string(40u, 'f')),
                       ErrorKind::InvalidArgument, "placeholder");
    CHECK_ERR_CONTAINS(NormalizeL4D2ExpectedBuildId("PUT_YOUR_L4D2_BUILD_ID_HERE_____________"),
                       ErrorKind::InvalidArgument, "40 hexadecimal");

    // Strong BuildId type: Parse carries the same four reasons with the
    // generic messages; FromBytes accepts only a 20-byte non-placeholder digest.
    auto expected = BuildId::Parse(valid);
    CHECK_OK(expected);
    if (!expected)
    {
        return;
    }
    CHECK_EQ(std::string(expected->Hex()), valid);
    CHECK_EQ(expected->Hex().size(), std::size_t{40});
    auto upper_id = BuildId::Parse(upper);
    CHECK_OK(upper_id);
    if (upper_id)
    {
        CHECK(*upper_id == *expected);
        CHECK_EQ(std::string(upper_id->Hex()), valid);
    }
    CHECK_ERR_CONTAINS(BuildId::Parse(""), ErrorKind::InvalidArgument, "required");
    CHECK_ERR_CONTAINS(BuildId::Parse(std::string(39u, 'a')), ErrorKind::InvalidArgument,
                       "40 hexadecimal");
    CHECK_ERR_CONTAINS(BuildId::Parse(std::string(41u, 'a')), ErrorKind::InvalidArgument,
                       "40 hexadecimal");
    CHECK_ERR_CONTAINS(BuildId::Parse(std::string(40u, 'x')), ErrorKind::InvalidArgument,
                       "40 hexadecimal");
    CHECK_ERR_CONTAINS(BuildId::Parse(std::string(40u, '0')), ErrorKind::InvalidArgument,
                       "placeholder");
    CHECK_ERR_CONTAINS(BuildId::Parse(std::string(40u, 'f')), ErrorKind::InvalidArgument,
                       "placeholder");

    const std::array<std::byte, BuildId::kBytes> digest_bytes{[] {
        std::array<std::byte, BuildId::kBytes> out{};
        for (std::size_t i = 0; i < out.size(); ++i)
        {
            out.at(i) = static_cast<std::byte>(i + 1u);
        }
        return out;
    }()};
    const auto from_bytes = BuildId::FromBytes(digest_bytes);
    CHECK(from_bytes.has_value());
    if (from_bytes)
    {
        auto reparsed = BuildId::Parse(std::string("0123456789abcdef0123456789abcdef01234567"));
        CHECK_OK(reparsed);
        CHECK_EQ(std::string(from_bytes->Hex()), "0102030405060708090a0b0c0d0e0f1011121314");
    }
    std::array<std::byte, BuildId::kBytes - 1> short_bytes{};
    CHECK(!BuildId::FromBytes(short_bytes).has_value());
    std::array<std::byte, BuildId::kBytes + 1> long_bytes{};
    CHECK(!BuildId::FromBytes(long_bytes).has_value());
    std::array<std::byte, BuildId::kBytes> placeholder_bytes{};
    placeholder_bytes.fill(std::byte{0x5a});
    CHECK(!BuildId::FromBytes(placeholder_bytes).has_value());

    const BuildId other = BuildId::Parse("fedcba9876543210fedcba9876543210fedcba98").value();
    CHECK_OK(VerifyL4D2ModuleBuildId(std::optional<BuildId>{*expected}, *expected));
    CHECK_OK(VerifyL4D2ModuleBuildId(std::optional<BuildId>{BuildId::Parse(upper).value()}, *expected));
    CHECK_ERR_CONTAINS(VerifyL4D2ModuleBuildId(std::optional<BuildId>{other}, *expected),
                       ErrorKind::Permission, "does not match");
    CHECK_ERR_CONTAINS(VerifyL4D2ModuleBuildId(std::nullopt, *expected),
                       ErrorKind::Permission, "has no build id");

    // A malformed "actual" build id cannot reach VerifyL4D2ModuleBuildId: it is
    // rejected where the BuildId is constructed (Parse / FromBytes /
    // ReadL4D2ElfBuildId below).
    CHECK(!BuildId::Parse(std::string(32u, 'a')).has_value());
    CHECK(!BuildId::Parse(std::string(40u, 'x')).has_value());
    CHECK(!BuildId::Parse(std::string(40u, '0')).has_value());
}

void TestSyntheticElfBuildIdAndSymbols()
{
    const SyntheticElfSpec spec;
    {
        const Bytes image = BuildSyntheticElf(spec);
        const TempFile file(image);
        auto build_id = ReadL4D2ElfBuildId(ModuleFile(file));
        CHECK_OK(build_id);
        if (build_id)
        {
            CHECK_EQ(std::string(build_id->Hex()), HexOf(spec.build_id));
            CHECK_EQ(build_id->Hex().size(), std::size_t{40});
        }
        auto at_zero = ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol);
        CHECK_OK(at_zero);
        if (at_zero)
        {
            CHECK_EQ(*at_zero, std::uintptr_t{0x1010});
        }
        auto biased = ResolveL4D2ElfSymbol(ModuleFile(file), 0x40000000u, kTakeDamageSymbol);
        CHECK_OK(biased);
        if (biased)
        {
            CHECK_EQ(*biased, std::uintptr_t{0x40001010});
        }
        auto on_take_damage = ResolveL4D2ElfSymbol(ModuleFile(file), 0x40000000u, kOnTakeDamageSymbol);
        CHECK_OK(on_take_damage);
        if (on_take_damage)
        {
            CHECK_EQ(*on_take_damage, std::uintptr_t{0x40001020});
        }
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, "no_such_symbol"),
                           ErrorKind::NotFound, "symbol not found");
        CHECK_ERR(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, ""), ErrorKind::InvalidArgument);

        // A GNU build-id note whose payload is not exactly 20 bytes (or is an
        // all-identical placeholder) is malformed and fails closed at the read
        // boundary with Permission.
        SyntheticElfSpec short_id = spec;
        short_id.build_id = Bytes(16u, 0x5au);
        const TempFile short_file(BuildSyntheticElf(short_id));
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(short_file)), ErrorKind::Permission,
                           "malformed");
        SyntheticElfSpec placeholder_id = spec;
        placeholder_id.build_id = Bytes(20u, 0x5au);
        const TempFile placeholder_file(BuildSyntheticElf(placeholder_id));
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(placeholder_file)), ErrorKind::Permission,
                           "malformed");
    }

    {
        SyntheticElfSpec no_id = spec;
        no_id.include_build_id = false;
        const TempFile file(BuildSyntheticElf(no_id));
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(file)), ErrorKind::NotFound,
                           "no GNU build-id note");
        // Symbol resolution does not require the build-id note.
        CHECK_OK(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol));
    }
    {
        SyntheticElfSpec wrong_class = spec;
        wrong_class.elf_class = 2u;
        const TempFile file(BuildSyntheticElf(wrong_class));
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(file)), ErrorKind::Permission,
                           "32-bit little-endian x86");
    }
    {
        SyntheticElfSpec wrong_data = spec;
        wrong_data.elf_data = 2u;
        const TempFile file(BuildSyntheticElf(wrong_data));
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(file)), ErrorKind::Permission,
                           "32-bit little-endian x86");
    }
    {
        SyntheticElfSpec wrong_machine = spec;
        wrong_machine.machine = 62u; // EM_X86_64
        const TempFile file(BuildSyntheticElf(wrong_machine));
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol),
                           ErrorKind::Permission, "32-bit little-endian x86");
    }
    {
        SyntheticElfSpec wrong_type = spec;
        wrong_type.type = 1u; // ET_REL
        const TempFile file(BuildSyntheticElf(wrong_type));
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(file)), ErrorKind::Permission,
                           "shared object or executable");
    }
    {
        SyntheticElfSpec outside = spec;
        outside.symbol_value = 0x2010u;
        outside.include_extra_symbol = false;
        const TempFile file(BuildSyntheticElf(outside));
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol),
                           ErrorKind::InvalidArgument, "not in an executable PT_LOAD segment");
    }
    {
        SyntheticElfSpec no_exec = spec;
        no_exec.include_exec_segment = false;
        const TempFile file(BuildSyntheticElf(no_exec));
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol),
                           ErrorKind::InvalidArgument, "no executable PT_LOAD segment");
    }
    {
        SyntheticElfSpec duplicate = spec;
        duplicate.include_extra_symbol = false;
        duplicate.duplicate_symbol = true;
        const TempFile file(BuildSyntheticElf(duplicate));
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol),
                           ErrorKind::Conflict, "ambiguous");
    }
    {
        SyntheticElfSpec non_function = spec;
        non_function.include_extra_symbol = false;
        non_function.symbol_is_function = false;
        const TempFile file(BuildSyntheticElf(non_function));
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol),
                           ErrorKind::NotFound, "symbol not found");
    }
    {
        SyntheticElfSpec undefined = spec;
        undefined.include_extra_symbol = false;
        undefined.symbol_undefined = true;
        const TempFile file(BuildSyntheticElf(undefined));
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol),
                           ErrorKind::NotFound, "symbol not found");
    }
    {
        SyntheticElfSpec absent = spec;
        absent.include_symbol = false;
        absent.include_extra_symbol = false;
        const TempFile file(BuildSyntheticElf(absent));
        CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(ModuleFile(file), 0u, kTakeDamageSymbol),
                           ErrorKind::NotFound, "symbol not found");
    }
    {
        Bytes truncated = BuildSyntheticElf(spec);
        truncated.resize(20u);
        const TempFile file(truncated);
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(file)), ErrorKind::InvalidArgument, "truncated");
    }
    {
        Bytes bad_magic = BuildSyntheticElf(spec);
        bad_magic.at(0) = 'X';
        const TempFile file(bad_magic);
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleFile(file)), ErrorKind::InvalidArgument, "malformed");
    }
    {
        const TempFile file(BuildSyntheticElf(spec));
        CHECK_ERR_CONTAINS(ReadL4D2ElfBuildId(ModuleOf(file.path() + ".missing")), ErrorKind::Io,
                           "could not be opened");
    }
    CHECK_ERR(ModulePath::From(""), ErrorKind::InvalidArgument);
    CHECK(!IsReadableExecutableMemory(0u));
}

volatile int g_data_fixture_calls = 0;
int g_data_target_storage = 0;

__attribute__((noinline, optnone)) void DataFixtureTarget(const void* self, const void* info)
{
    (void)self;
    (void)info;
    g_data_fixture_calls = g_data_fixture_calls + 1;
}

class FakeL4D2Environment final : public L4D2Environment
{
public:
    mutable int find_calls = 0;
    mutable int resolve_calls = 0;
    mutable std::string last_symbol;
    bool find_fails = false;
    Error find_error{ErrorKind::NotFound, "fake module missing"};
    std::optional<L4D2ServerModule> module;
    bool resolve_fails = false;
    Error resolve_error{ErrorKind::NotFound, "fake symbol missing"};
    std::uintptr_t resolve_address = 0;

    [[nodiscard]] Result<L4D2ServerModule> FindServerModule() const override
    {
        ++find_calls;
        if (find_fails)
        {
            return Fail(find_error.kind, find_error.message);
        }
        if (!module.has_value())
        {
            return Fail(ErrorKind::NotFound, "fake module missing");
        }
        return *module;
    }

    [[nodiscard]] Result<std::uintptr_t>
    ResolveServerSymbol(const L4D2ServerModule&, std::string_view linux_symbol) const override
    {
        ++resolve_calls;
        last_symbol = std::string(linux_symbol);
        if (resolve_fails)
        {
            return Fail(resolve_error.kind, resolve_error.message);
        }
        return resolve_address;
    }
};

void TestPrepareGateOrdering()
{
    CHECK(IsL4D2SupportedPlatform(L4D2HostPlatform::LinuxI386));
    CHECK(!IsL4D2SupportedPlatform(L4D2HostPlatform::LinuxX86_64));
    CHECK(!IsL4D2SupportedPlatform(L4D2HostPlatform::Other));
#if defined(__linux__) && defined(__i386__) && defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 4
    CHECK(IsL4D2ReferencePlatformSupported());
#else
    CHECK(!IsL4D2ReferencePlatformSupported());
#endif

    // Unconfigured / missing / unreadable server module paths fail closed in
    // the real environment without dereferencing any address.
    {
        SystemL4D2Environment system_env;
        // An empty module path cannot be represented by ModulePath: the raw
        // boundary rejects it before a module value exists.
        CHECK_ERR(ModulePath::From(""), ErrorKind::InvalidArgument);
        const auto valid_id = BuildId::Parse("0123456789abcdef0123456789abcdef01234567");
        CHECK_OK(valid_id);
        if (!valid_id)
        {
            return;
        }
        const L4D2ServerModule missing_file{
            ModuleOf("/nonexistent/l4d2/server_srv.so"), 0,
            std::optional<BuildId>{*valid_id}};
        CHECK_ERR_CONTAINS(system_env.ResolveServerSymbol(missing_file, ""),
                           ErrorKind::InvalidArgument, "symbol name is empty");
        CHECK_ERR_CONTAINS(
            system_env.ResolveServerSymbol(missing_file, kL4D2TakeDamageLinuxSymbol),
            ErrorKind::Io, "could not be opened");
    }

    auto gamedata = LoadL4D2GamedataFile(GamedataFile());
    CHECK_OK(gamedata);
    if (!gamedata)
    {
        return;
    }
    const std::string valid_build_id = "0123456789abcdef0123456789abcdef01234567";
    const std::string other_build_id = "fedcba9876543210fedcba9876543210fedcba98";
    auto parsed_valid = NormalizeL4D2ExpectedBuildId(valid_build_id);
    CHECK_OK(parsed_valid);
    if (!parsed_valid)
    {
        return;
    }
    const BuildId valid_id = *parsed_valid;
    auto parsed_other = NormalizeL4D2ExpectedBuildId(other_build_id);
    CHECK_OK(parsed_other);
    if (!parsed_other)
    {
        return;
    }
    const BuildId other_id = *parsed_other;
    L4D2TakeDamageConfig config{valid_id, 55};
    FakeL4D2Environment env;

    if (!IsL4D2ReferencePlatformSupported())
    {
        auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, env);
        CHECK_ERR_CONTAINS(plan, ErrorKind::Permission, "Linux i386");
        CHECK_EQ(env.find_calls, 0);
        CHECK_EQ(env.resolve_calls, 0);
        return;
    }

    // 1. Expected BuildID validation happens at BuildId construction, before a
    //    typed config can exist (empty/short/non-hex/placeholder all fail
    //    there), so no environment call can observe a malformed expectation.
    CHECK(!BuildId::Parse("").has_value());
    CHECK(!BuildId::Parse(std::string(39u, 'a')).has_value());
    CHECK(!BuildId::Parse(std::string(40u, 'g')).has_value());
    CHECK(!BuildId::Parse(std::string(40u, '0')).has_value());
    CHECK_EQ(env.find_calls, 0);
    CHECK_EQ(env.resolve_calls, 0);

    // 2. Gamedata problems fail before touching the environment.
    {
        std::string missing_hook = MinimalGamedata();
        ReplaceOnce(missing_hook, "\"CBaseEntity::TakeDamage\"", "\"CBaseEntity::OnTakeDamage\"");
        auto parsed = ParseL4D2Gamedata(missing_hook);
        CHECK_OK(parsed);
        if (parsed)
        {
            CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*parsed, config, env),
                               ErrorKind::NotFound, "does not define signature");
        }
        std::string wrong_library = MinimalGamedata();
        ReplaceOnce(wrong_library, "\"library\" \"server\"", "\"library\" \"client\"");
        parsed = ParseL4D2Gamedata(wrong_library);
        CHECK_OK(parsed);
        if (parsed)
        {
            CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*parsed, config, env),
                               ErrorKind::InvalidArgument, "library 'server'");
        }
        std::string wrong_symbol = MinimalGamedata();
        ReplaceOnce(wrong_symbol, "@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo",
                    "@_ZN11CBaseEntity12OnTakeDamageERK15CTakeDamageInfo");
        parsed = ParseL4D2Gamedata(wrong_symbol);
        CHECK_OK(parsed);
        if (parsed)
        {
            CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*parsed, config, env),
                               ErrorKind::InvalidArgument, "does not match the reference symbol");
        }
        CHECK_EQ(env.find_calls, 0);
        CHECK_EQ(env.resolve_calls, 0);
        CHECK_ERR_CONTAINS(
            PrepareL4D2TakeDamageHookFromFile(
                GamedataPath::From("/nonexistent/l4d2-gamedata.txt").value(), config, env),
            ErrorKind::Io, "could not be opened");
        CHECK_EQ(env.find_calls, 0);
        CHECK_EQ(env.resolve_calls, 0);
    }

    const auto configure_env = [&valid_id](FakeL4D2Environment& target)
    {
        target.module = L4D2ServerModule{ModuleOf("/tmp/fake-server_srv.so"), 0x40000000u,
                                         std::optional<BuildId>{valid_id}};
    };
    configure_env(env);

    // 3. Module lookup / BuildID gate failures never invoke the resolver.
    {
        FakeL4D2Environment missing;
        configure_env(missing);
        missing.find_fails = true;
        CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*gamedata, config, missing),
                           ErrorKind::NotFound, "fake module missing");
        CHECK_EQ(missing.find_calls, 1);
        CHECK_EQ(missing.resolve_calls, 0);
    }
    {
        FakeL4D2Environment no_id;
        configure_env(no_id);
        auto& module = no_id.module;
        CHECK(module.has_value());
        if (module)
        {
            module->build_id.reset();
        }
        CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*gamedata, config, no_id),
                           ErrorKind::Permission, "has no build id");
        CHECK_EQ(no_id.find_calls, 1);
        CHECK_EQ(no_id.resolve_calls, 0);
    }
    // A malformed actual BuildID cannot be stored in L4D2ServerModule anymore:
    // it is rejected where the BuildId is constructed (FindServerModule /
    // ReadL4D2ElfBuildId / BuildId::Parse), before the gate can run.
    CHECK(!BuildId::Parse(std::string(32u, 'a')).has_value());
    CHECK(!BuildId::Parse(std::string(40u, 'x')).has_value());
    CHECK(!BuildId::Parse(std::string(40u, '0')).has_value());
    {
        FakeL4D2Environment mismatch;
        configure_env(mismatch);
        L4D2TakeDamageConfig wrong_expected{other_id, 55};
        CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*gamedata, wrong_expected, mismatch),
                           ErrorKind::Permission, "does not match");
        CHECK_EQ(mismatch.find_calls, 1);
        CHECK_EQ(mismatch.resolve_calls, 0);
    }

    // 4. Resolver / target safety failures leave no hook or provider claim.
    {
        FakeL4D2Environment resolve_fail;
        configure_env(resolve_fail);
        resolve_fail.resolve_fails = true;
        CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*gamedata, config, resolve_fail),
                           ErrorKind::NotFound, "fake symbol missing");
        CHECK_EQ(resolve_fail.find_calls, 1);
        CHECK_EQ(resolve_fail.resolve_calls, 1);
        CHECK_EQ(resolve_fail.last_symbol, std::string(kL4D2TakeDamageLinuxSymbol));
    }
    {
        FakeL4D2Environment null_target;
        configure_env(null_target);
        null_target.resolve_address = 0u;
        CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*gamedata, config, null_target),
                           ErrorKind::InvalidArgument, "target address is null");
        CHECK_EQ(null_target.resolve_calls, 1);
    }
    {
        FakeL4D2Environment data_target;
        configure_env(data_target);
        data_target.resolve_address = reinterpret_cast<std::uintptr_t>(&g_data_target_storage);
        CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*gamedata, config, data_target),
                           ErrorKind::InvalidArgument, "not readable executable memory");
        CHECK_EQ(data_target.resolve_calls, 1);
    }
    {
        FakeL4D2Environment unmapped_target;
        configure_env(unmapped_target);
        unmapped_target.resolve_address = 0x1000u;
        CHECK_ERR_CONTAINS(PrepareL4D2TakeDamageHook(*gamedata, config, unmapped_target),
                           ErrorKind::InvalidArgument, "not readable executable memory");
        CHECK_EQ(unmapped_target.resolve_calls, 1);
    }
    CHECK(!IsReadableExecutableMemory(reinterpret_cast<std::uintptr_t>(&g_data_target_storage)));
    CHECK_EQ(g_data_fixture_calls, 0);

    // 5. Positive preparation creates the provider but does not patch yet;
    // destroying the plan releases its claim without touching the target.
    {
        FakeL4D2Environment positive;
        configure_env(positive);
        positive.resolve_address = reinterpret_cast<std::uintptr_t>(&DataFixtureTarget);
        auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, positive);
        CHECK_OK(plan);
        CHECK_EQ(positive.find_calls, 1);
        CHECK_EQ(positive.resolve_calls, 1);
        CHECK_EQ(positive.last_symbol, std::string(kL4D2TakeDamageLinuxSymbol));
        if (plan)
        {
            CHECK(plan->provider != nullptr);
            CHECK_EQ(plan->target_address,
                     reinterpret_cast<std::uintptr_t>(&DataFixtureTarget));
            CHECK(plan->build_id == valid_id);
            const auto target = reinterpret_cast<TypedInlineVoidPtrPtrSignature>(plan->target_address);
            g_data_fixture_calls = 0;
            target(&g_data_target_storage, nullptr);
            CHECK_EQ(g_data_fixture_calls, 1);
        }
    }
    // A failed prepare after the successful plan must not observe a leaked
    // slot claim; preparing again proves the slot was released.
    {
        FakeL4D2Environment positive;
        configure_env(positive);
        positive.resolve_address = reinterpret_cast<std::uintptr_t>(&DataFixtureTarget);
        auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, positive);
        CHECK_OK(plan);
    }
}

struct RealArgs
{
    std::string server_so;
    std::string build_id;
    std::string take_damage_vaddr;
    std::string on_take_damage_vaddr;
    bool any() const noexcept { return !server_so.empty() || !build_id.empty() || !take_damage_vaddr.empty() || !on_take_damage_vaddr.empty(); }
    bool complete() const noexcept { return !server_so.empty() && !build_id.empty() && !take_damage_vaddr.empty() && !on_take_damage_vaddr.empty(); }
};

[[nodiscard]] bool ParseHexU64(std::string_view text, std::uintptr_t& out) noexcept
{
    if (text.size() < 2u || text.size() > 16u)
    {
        return false;
    }
    std::uint64_t value = 0;
    for (const char c : text)
    {
        std::uint64_t digit = 0;
        if (c >= '0' && c <= '9')
        {
            digit = static_cast<std::uint64_t>(c - '0');
        }
        else if (c >= 'a' && c <= 'f')
        {
            digit = static_cast<std::uint64_t>(c - 'a' + 10);
        }
        else if (c >= 'A' && c <= 'F')
        {
            digit = static_cast<std::uint64_t>(c - 'A' + 10);
        }
        else
        {
            return false;
        }
        value = (value << 4u) | digit;
    }
    if (value > static_cast<std::uint64_t>(std::numeric_limits<std::uintptr_t>::max()))
    {
        return false;
    }
    out = static_cast<std::uintptr_t>(value);
    return true;
}

[[nodiscard]] bool ParseRealArgs(std::span<const std::string_view> args, RealArgs& out)
{
    auto it = args.begin();
    for (; it != args.end(); ++it)
    {
        const std::string_view flag = *it;
        auto value = [&]() -> std::string
        {
            if (it + 1 == args.end())
            {
                return {};
            }
            ++it;
            return std::string(*it);
        };
        if (flag == "--server-so")
        {
            out.server_so = value();
        }
        else if (flag == "--build-id")
        {
            out.build_id = value();
        }
        else if (flag == "--take-damage-vaddr")
        {
            out.take_damage_vaddr = value();
        }
        else if (flag == "--on-take-damage-vaddr")
        {
            out.on_take_damage_vaddr = value();
        }
        else
        {
            std::cerr << "unknown argument: " << flag << '\n';
            return false;
        }
    }
    return out.any() ? out.complete() : true;
}

class RealFileEnvironment final : public L4D2Environment
{
public:
    RealFileEnvironment(std::string path, BuildId build_id, std::uintptr_t base)
        : module_{ModulePath::From(path).value(), base, std::optional<BuildId>{build_id}}
    {
    }

    mutable int find_calls = 0;
    mutable int resolve_calls = 0;
    mutable std::uintptr_t last_resolved = 0;
    mutable std::string last_symbol;

    [[nodiscard]] Result<L4D2ServerModule> FindServerModule() const override
    {
        ++find_calls;
        return module_;
    }

    [[nodiscard]] Result<std::uintptr_t>
    ResolveServerSymbol(const L4D2ServerModule& module, std::string_view linux_symbol) const override
    {
        ++resolve_calls;
        last_symbol = std::string(linux_symbol);
        auto resolved = ResolveL4D2ElfSymbol(module.path, module.load_bias, linux_symbol);
        if (resolved)
        {
            last_resolved = *resolved;
        }
        return resolved;
    }

private:
    L4D2ServerModule module_;
};

void TestRealServerBinary(const RealArgs& args)
{
    if (!args.any())
    {
        std::cout << "[SKIP] real server_srv.so not provided (pass --server-so/--build-id/"
                     "--take-damage-vaddr/--on-take-damage-vaddr)\n";
        return;
    }
    if (!args.complete())
    {
        ReportFailure(__FILE__, __LINE__, "incomplete real-binary arguments");
        return;
    }
    auto expected_build = NormalizeL4D2ExpectedBuildId(args.build_id);
    CHECK_OK(expected_build);
    if (!expected_build)
    {
        return;
    }
    std::uintptr_t take_damage_vaddr = 0;
    std::uintptr_t on_take_damage_vaddr = 0;
    CHECK(ParseHexU64(args.take_damage_vaddr, take_damage_vaddr));
    CHECK(ParseHexU64(args.on_take_damage_vaddr, on_take_damage_vaddr));

    const ModulePath server_module = ModulePath::From(args.server_so).value();
    auto build_id = ReadL4D2ElfBuildId(server_module);
    CHECK_OK(build_id);
    if (build_id)
    {
        CHECK(*build_id == *expected_build);
    }
    auto take_damage = ResolveL4D2ElfSymbol(server_module, 0u, kTakeDamageSymbol);
    CHECK_OK(take_damage);
    if (take_damage)
    {
        CHECK_EQ(*take_damage, take_damage_vaddr);
    }
    auto on_take_damage = ResolveL4D2ElfSymbol(server_module, 0u, kOnTakeDamageSymbol);
    CHECK_OK(on_take_damage);
    if (on_take_damage)
    {
        CHECK_EQ(*on_take_damage, on_take_damage_vaddr);
    }
    CHECK_ERR_CONTAINS(ResolveL4D2ElfSymbol(server_module, 0u, "no_such_l4d2_symbol"),
                       ErrorKind::NotFound, "symbol not found");
    std::cout << "real binary: path=" << args.server_so << " build_id=" << expected_build->Hex()
              << " take_damage=0x" << std::hex << take_damage_vaddr
              << " on_take_damage=0x" << on_take_damage_vaddr << std::dec << '\n';

    if (!build_id)
    {
        return;
    }
    CHECK_OK(VerifyL4D2ModuleBuildId(*build_id, *expected_build));
    CHECK_ERR_CONTAINS(
        VerifyL4D2ModuleBuildId(*build_id,
                                BuildId::Parse("fedcba9876543210fedcba9876543210fedcba98").value()),
        ErrorKind::Permission, "does not match");
    CHECK(!BuildId::Parse(std::string(40u, '0')).has_value());

    auto gamedata = LoadL4D2GamedataFile(GamedataFile());
    CHECK_OK(gamedata);
    if (!gamedata)
    {
        return;
    }
    if (!IsL4D2ReferencePlatformSupported())
    {
        RealFileEnvironment env(args.server_so, *build_id, 0u);
        L4D2TakeDamageConfig config{*expected_build};
        auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, env);
        CHECK_ERR_CONTAINS(plan, ErrorKind::Permission, "Linux i386");
        CHECK_EQ(env.find_calls, 0);
        CHECK_EQ(env.resolve_calls, 0);
        return;
    }

    // Wrong expected BuildID: gate fails before the real-file resolver runs.
    {
        RealFileEnvironment env(args.server_so, *build_id, 0u);
        L4D2TakeDamageConfig config{
            BuildId::Parse("fedcba9876543210fedcba9876543210fedcba98").value()};
        auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, env);
        CHECK_ERR_CONTAINS(plan, ErrorKind::Permission, "does not match");
        CHECK_EQ(env.find_calls, 1);
        CHECK_EQ(env.resolve_calls, 0);
    }

    // Correct BuildID + real symbol: resolution reaches the expected address.
    // The address is not mapped in this host test process, so preparation
    // must fail closed at the executable-memory check without creating a
    // provider or installing any hook.
    if (IsReadableExecutableMemory(take_damage_vaddr))
    {
        std::cout << "[SKIP] real TakeDamage vaddr unexpectedly mapped in test process; "
                     "skipping executable-memory fail-closed assertion\n";
        return;
    }
    {
        RealFileEnvironment env(args.server_so, *build_id, 0u);
        L4D2TakeDamageConfig config{*expected_build};
        auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, env);
        CHECK_ERR_CONTAINS(plan, ErrorKind::InvalidArgument, "not readable executable memory");
        CHECK_EQ(env.find_calls, 1);
        CHECK_EQ(env.resolve_calls, 1);
        CHECK_EQ(env.last_symbol, std::string(kL4D2TakeDamageLinuxSymbol));
        CHECK_EQ(env.last_resolved, take_damage_vaddr);
    }
}

} // namespace

int RunReferenceDataTests(int argc, char** argv)
{
    struct TestCase
    {
        const char* name;
        void (*run)();
    };
    const TestCase tests[] = {
        {"gamedata_real_file", TestGamedataRealFile},
        {"gamedata_syntax_and_semantics", TestGamedataSyntaxAndSemantics},
        {"build_id_gate", TestBuildIdGate},
        {"synthetic_elf_build_id_and_symbols", TestSyntheticElfBuildIdAndSymbols},
        {"prepare_gate_ordering", TestPrepareGateOrdering},
    };
    for (const TestCase& test : tests)
    {
        const int failures_before = l4d2_test::g_failures;
        const int checks_before = l4d2_test::g_checks;
        test.run();
        if (l4d2_test::g_failures == failures_before)
        {
            std::cout << "[PASS] " << test.name << " (" << (l4d2_test::g_checks - checks_before)
                      << " checks)\n";
        }
        else
        {
            std::cout << "[FAIL] " << test.name << " ("
                      << (l4d2_test::g_failures - failures_before) << " failures, "
                      << (l4d2_test::g_checks - checks_before) << " checks)\n";
        }
    }

    RealArgs real_args;
    std::vector<std::string_view> arg_views;
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#endif
    for (int i = 1; i < argc; ++i)
    {
        arg_views.emplace_back(argv[i]);
    }
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
    if (!ParseRealArgs(std::span<const std::string_view>(arg_views), real_args))
    {
        ReportFailure(__FILE__, __LINE__, "invalid real-binary command line arguments");
    }
    const int real_failures_before = l4d2_test::g_failures;
    const int real_checks_before = l4d2_test::g_checks;
    TestRealServerBinary(real_args);
    if (l4d2_test::g_failures == real_failures_before)
    {
        std::cout << "[PASS] real_server_binary_if_provided ("
                  << (l4d2_test::g_checks - real_checks_before) << " checks)\n";
    }
    else
    {
        std::cout << "[FAIL] real_server_binary_if_provided ("
                  << (l4d2_test::g_failures - real_failures_before) << " failures, "
                  << (l4d2_test::g_checks - real_checks_before) << " checks)\n";
    }
    L4D2_TEST_RESULT("l4d2_reference_data_tests");
}

int main(int argc, char** argv)
{
    try
    {
        return RunReferenceDataTests(argc, argv);
    }
    catch (const std::exception& error)
    {
        std::cout << "l4d2_reference_data_tests: uncaught exception: " << error.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cout << "l4d2_reference_data_tests: uncaught unknown exception\n";
        return 1;
    }
}
