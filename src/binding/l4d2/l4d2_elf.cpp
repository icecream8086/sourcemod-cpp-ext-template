#include "binding/l4d2/l4d2_elf.h"

#include <elf.h>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ios>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace template_ext::binding::l4d2
{
namespace
{

using Image = std::vector<std::uint8_t>;

[[nodiscard]] std::uint8_t ByteAt(std::span<const std::uint8_t> bytes,
                                  std::size_t index) noexcept
{
    return bytes.subspan(index, 1u).front();
}

[[nodiscard]] bool ReadU16(std::span<const std::uint8_t> bytes, std::size_t offset,
                           std::uint16_t& out) noexcept
{
    if (offset > bytes.size() || bytes.size() - offset < 2u)
    {
        return false;
    }
    out = static_cast<std::uint16_t>(static_cast<std::uint16_t>(ByteAt(bytes, offset)) |
                                     static_cast<std::uint16_t>(
                                         static_cast<std::uint16_t>(ByteAt(bytes, offset + 1u)) << 8u));
    return true;
}

[[nodiscard]] bool ReadU32(std::span<const std::uint8_t> bytes, std::size_t offset,
                           std::uint32_t& out) noexcept
{
    if (offset > bytes.size() || bytes.size() - offset < 4u)
    {
        return false;
    }
    out = static_cast<std::uint32_t>(ByteAt(bytes, offset)) |
          (static_cast<std::uint32_t>(ByteAt(bytes, offset + 1u)) << 8u) |
          (static_cast<std::uint32_t>(ByteAt(bytes, offset + 2u)) << 16u) |
          (static_cast<std::uint32_t>(ByteAt(bytes, offset + 3u)) << 24u);
    return true;
}

[[nodiscard]] bool RangeInImage(std::size_t image_size, std::uint32_t offset,
                                std::uint32_t size) noexcept
{
    return static_cast<std::uint64_t>(offset) + static_cast<std::uint64_t>(size) <=
           static_cast<std::uint64_t>(image_size);
}

[[nodiscard]] std::uint64_t Align4(std::uint64_t value) noexcept
{
    return (value + 3u) & ~std::uint64_t{3u};
}

[[nodiscard]] Result<Image> LoadElfImage(const ModulePath& path)
{
    try
    {
        // ModulePath is non-empty by construction; keep the defensive raw
        // check for forged values.
        if (path.View().empty())
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 ELF path is empty");
        }
        std::ifstream stream(std::string(path.View()), std::ios::binary | std::ios::ate);
        if (!stream.is_open())
        {
            return Fail(ErrorKind::Io,
                        "l4d2 ELF file could not be opened: " + std::string(path.View()));
        }
        const std::streampos end = stream.tellg();
        if (end <= std::streampos(0))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 ELF file size is invalid: " + std::string(path.View()));
        }
        const auto size = static_cast<std::uint64_t>(static_cast<std::streamoff>(end));
        if (size > static_cast<std::uint64_t>(kL4D2MaxElfFileBytes))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "l4d2 ELF file is too large: " + std::string(path.View()));
        }
        Image image(static_cast<std::size_t>(size));
        stream.seekg(0, std::ios::beg);
        stream.read(reinterpret_cast<char*>(image.data()), static_cast<std::streamsize>(size));
        if (!stream)
        {
            return Fail(ErrorKind::Io,
                        "l4d2 ELF file could not be read: " + std::string(path.View()));
        }
        return image;
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 ELF file load threw an exception");
    }
}

struct ElfLayout
{
    bool is_dyn = false;
    std::uint32_t shoff = 0;
    std::uint16_t shentsize = 0;
    std::uint16_t shnum = 0;
    std::uint32_t phoff = 0;
    std::uint16_t phentsize = 0;
    std::uint16_t phnum = 0;
};

[[nodiscard]] Result<ElfLayout> ParseLayout(std::span<const std::uint8_t> image)
{
    if (image.size() < EI_NIDENT ||
        ByteAt(image, 0) != static_cast<std::uint8_t>(ELFMAG0) ||
        ByteAt(image, 1) != static_cast<std::uint8_t>(ELFMAG1) ||
        ByteAt(image, 2) != static_cast<std::uint8_t>(ELFMAG2) ||
        ByteAt(image, 3) != static_cast<std::uint8_t>(ELFMAG3))
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF header is malformed");
    }
    if (ByteAt(image, EI_CLASS) != ELFCLASS32 || ByteAt(image, EI_DATA) != ELFDATA2LSB)
    {
        return Fail(ErrorKind::Permission,
                    "l4d2 ELF target must be a 32-bit little-endian x86 ELF image");
    }
    if (ByteAt(image, EI_VERSION) != EV_CURRENT)
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF header is malformed");
    }
    if (image.size() < sizeof(Elf32_Ehdr))
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF header is truncated");
    }
    std::uint16_t type = 0;
    std::uint16_t machine = 0;
    std::uint32_t version = 0;
    std::uint16_t ehsize = 0;
    ElfLayout layout;
    if (!ReadU16(image, 16u, type) || !ReadU16(image, 18u, machine) ||
        !ReadU32(image, 20u, version) || !ReadU32(image, 28u, layout.phoff) ||
        !ReadU32(image, 32u, layout.shoff) || !ReadU16(image, 40u, ehsize) ||
        !ReadU16(image, 42u, layout.phentsize) || !ReadU16(image, 44u, layout.phnum) ||
        !ReadU16(image, 46u, layout.shentsize) || !ReadU16(image, 48u, layout.shnum))
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF header is malformed");
    }
    if (machine != EM_386)
    {
        return Fail(ErrorKind::Permission,
                    "l4d2 ELF target must be a 32-bit little-endian x86 ELF image");
    }
    if (type != ET_DYN && type != ET_EXEC)
    {
        return Fail(ErrorKind::Permission,
                    "l4d2 ELF target must be a shared object or executable");
    }
    if (version != EV_CURRENT || ehsize != sizeof(Elf32_Ehdr))
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF header is malformed");
    }
    if (layout.shentsize != sizeof(Elf32_Shdr) || layout.shnum == 0u || layout.shoff == 0u ||
        layout.shoff > image.size() ||
        static_cast<std::size_t>(layout.shnum) >
            (image.size() - static_cast<std::size_t>(layout.shoff)) /
                static_cast<std::size_t>(layout.shentsize))
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF section table is malformed");
    }
    if (layout.phentsize != sizeof(Elf32_Phdr) || layout.phnum == 0u || layout.phoff == 0u ||
        layout.phoff > image.size() ||
        static_cast<std::size_t>(layout.phnum) >
            (image.size() - static_cast<std::size_t>(layout.phoff)) /
                static_cast<std::size_t>(layout.phentsize))
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF program table is malformed");
    }
    layout.is_dyn = type == ET_DYN;
    return layout;
}

struct SectionView
{
    std::uint32_t type = 0;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    std::uint32_t link = 0;
    std::uint32_t entsize = 0;
};

[[nodiscard]] bool ReadSection(std::span<const std::uint8_t> image, const ElfLayout& layout,
                               std::uint32_t index, SectionView& out) noexcept
{
    if (index >= layout.shnum)
    {
        return false;
    }
    const std::size_t base = static_cast<std::size_t>(layout.shoff) +
                             static_cast<std::size_t>(index) *
                                 static_cast<std::size_t>(layout.shentsize);
    return ReadU32(image, base + 4u, out.type) && ReadU32(image, base + 16u, out.offset) &&
           ReadU32(image, base + 20u, out.size) && ReadU32(image, base + 24u, out.link) &&
           ReadU32(image, base + 36u, out.entsize);
}

[[nodiscard]] Result<BuildId> ExtractBuildId(std::span<const std::uint8_t> image,
                                             const ElfLayout& layout)
{
    bool found = false;
    std::optional<BuildId> build_id;
    for (std::uint32_t index = 0; index < layout.shnum; ++index)
    {
        SectionView section;
        if (!ReadSection(image, layout, index, section))
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 ELF section table is malformed");
        }
        if (section.type != SHT_NOTE)
        {
            continue;
        }
        if (!RangeInImage(image.size(), section.offset, section.size))
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 ELF note section is out of bounds");
        }
        const std::span<const std::uint8_t> notes =
            image.subspan(static_cast<std::size_t>(section.offset),
                          static_cast<std::size_t>(section.size));
        std::size_t pos = 0;
        while (pos < notes.size())
        {
            if (notes.size() - pos < 12u)
            {
                return Fail(ErrorKind::InvalidArgument, "l4d2 ELF note header is truncated");
            }
            std::uint32_t namesz = 0;
            std::uint32_t descsz = 0;
            std::uint32_t type = 0;
            if (!ReadU32(notes, pos, namesz) || !ReadU32(notes, pos + 4u, descsz) ||
                !ReadU32(notes, pos + 8u, type))
            {
                return Fail(ErrorKind::InvalidArgument, "l4d2 ELF note header is malformed");
            }
            const std::uint64_t name_start = static_cast<std::uint64_t>(pos) + 12u;
            const std::uint64_t desc_start = Align4(name_start + static_cast<std::uint64_t>(namesz));
            const std::uint64_t next = Align4(desc_start + static_cast<std::uint64_t>(descsz));
            if (name_start + static_cast<std::uint64_t>(namesz) > notes.size() ||
                desc_start > notes.size() ||
                static_cast<std::uint64_t>(descsz) > notes.size() - desc_start ||
                next > notes.size() || next <= pos)
            {
                return Fail(ErrorKind::InvalidArgument, "l4d2 ELF note is out of bounds");
            }
            const bool is_gnu_name = namesz == 4u &&
                                     ByteAt(notes, static_cast<std::size_t>(name_start)) == 'G' &&
                                     ByteAt(notes, static_cast<std::size_t>(name_start) + 1u) == 'N' &&
                                     ByteAt(notes, static_cast<std::size_t>(name_start) + 2u) == 'U' &&
                                     ByteAt(notes, static_cast<std::size_t>(name_start) + 3u) == 0u;
            if (is_gnu_name && type == static_cast<std::uint32_t>(NT_GNU_BUILD_ID))
            {
                // A GNU build-id note exists but is not the exact 20-byte
                // SHA-1 form (or is an all-identical placeholder): the ELF is
                // well-formed, the build id payload is malformed.
                if (descsz != BuildId::kBytes)
                {
                    return Fail(ErrorKind::Permission,
                                "l4d2 server_srv.so build id is malformed");
                }
                const auto raw = notes.subspan(static_cast<std::size_t>(desc_start),
                                               static_cast<std::size_t>(descsz));
                auto parsed = BuildId::FromBytes(std::as_bytes(raw));
                if (!parsed)
                {
                    return Fail(ErrorKind::Permission,
                                "l4d2 server_srv.so build id is malformed");
                }
                if (found)
                {
                    return Fail(ErrorKind::InvalidArgument,
                                "l4d2 ELF file has multiple GNU build-id notes");
                }
                found = true;
                build_id = *parsed;
            }
            pos = static_cast<std::size_t>(next);
        }
    }
    if (!found || !build_id.has_value())
    {
        return Fail(ErrorKind::NotFound, "l4d2 ELF file has no GNU build-id note");
    }
    return *build_id;
}

[[nodiscard]] bool NameEquals(std::span<const std::uint8_t> strings, std::uint32_t offset,
                              std::string_view wanted) noexcept
{
    const std::size_t start = static_cast<std::size_t>(offset);
    if (start >= strings.size())
    {
        return false;
    }
    if (wanted.size() >= strings.size() - start)
    {
        return false;
    }
    for (std::size_t i = 0; i < wanted.size(); ++i)
    {
        if (static_cast<char>(ByteAt(strings, start + i)) != wanted.at(i))
        {
            return false;
        }
    }
    return ByteAt(strings, start + wanted.size()) == 0u;
}

struct ExecutableRange
{
    std::uint32_t vaddr = 0;
    std::uint32_t memsz = 0;
};

[[nodiscard]] Result<std::uintptr_t> ResolveSymbol(std::span<const std::uint8_t> image,
                                                   const ElfLayout& layout,
                                                   std::uintptr_t load_bias,
                                                   std::string_view symbol_name)
{
    if (symbol_name.empty())
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF symbol name is empty");
    }
    std::vector<ExecutableRange> executable_ranges;
    for (std::uint32_t index = 0; index < layout.phnum; ++index)
    {
        const std::size_t base = static_cast<std::size_t>(layout.phoff) +
                                 static_cast<std::size_t>(index) *
                                     static_cast<std::size_t>(layout.phentsize);
        std::uint32_t p_type = 0;
        std::uint32_t p_vaddr = 0;
        std::uint32_t p_memsz = 0;
        std::uint32_t p_flags = 0;
        if (!ReadU32(image, base + 0u, p_type) || !ReadU32(image, base + 8u, p_vaddr) ||
            !ReadU32(image, base + 20u, p_memsz) || !ReadU32(image, base + 24u, p_flags))
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 ELF program header is malformed");
        }
        if (p_type == PT_LOAD && (p_flags & PF_X) != 0u && p_memsz > 0u)
        {
            executable_ranges.push_back(ExecutableRange{p_vaddr, p_memsz});
        }
    }
    if (executable_ranges.empty())
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 ELF file has no executable PT_LOAD segment");
    }

    bool saw_symtab = false;
    std::size_t matches = 0;
    std::uint32_t matched_value = 0;
    for (std::uint32_t index = 0; index < layout.shnum; ++index)
    {
        SectionView symbols;
        if (!ReadSection(image, layout, index, symbols))
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 ELF section table is malformed");
        }
        if (symbols.type != SHT_SYMTAB)
        {
            continue;
        }
        saw_symtab = true;
        if (symbols.entsize != sizeof(Elf32_Sym) || symbols.size % sizeof(Elf32_Sym) != 0u ||
            !RangeInImage(image.size(), symbols.offset, symbols.size))
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 ELF symbol table is malformed");
        }
        SectionView strings;
        if (!ReadSection(image, layout, symbols.link, strings) || strings.type != SHT_STRTAB ||
            !RangeInImage(image.size(), strings.offset, strings.size))
        {
            return Fail(ErrorKind::InvalidArgument, "l4d2 ELF string table is malformed");
        }
        const std::span<const std::uint8_t> symtab =
            image.subspan(static_cast<std::size_t>(symbols.offset),
                          static_cast<std::size_t>(symbols.size));
        const std::span<const std::uint8_t> strtab =
            image.subspan(static_cast<std::size_t>(strings.offset),
                          static_cast<std::size_t>(strings.size));
        const std::size_t count = symtab.size() / sizeof(Elf32_Sym);
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::size_t base = i * sizeof(Elf32_Sym);
            std::uint32_t st_name = 0;
            std::uint32_t st_value = 0;
            std::uint16_t st_shndx = 0;
            if (!ReadU32(symtab, base + 0u, st_name) || !ReadU32(symtab, base + 4u, st_value) ||
                !ReadU16(symtab, base + 14u, st_shndx))
            {
                return Fail(ErrorKind::InvalidArgument, "l4d2 ELF symbol is malformed");
            }
            if (st_name == 0u || st_shndx == SHN_UNDEF)
            {
                continue;
            }
            const std::uint8_t st_info = ByteAt(symtab, base + 12u);
            if (static_cast<std::uint8_t>(st_info & 0x0fu) != STT_FUNC)
            {
                continue;
            }
            if (!NameEquals(strtab, st_name, symbol_name))
            {
                continue;
            }
            ++matches;
            matched_value = st_value;
        }
    }
    if (!saw_symtab)
    {
        return Fail(ErrorKind::NotFound, "l4d2 ELF file has no symbol table");
    }
    if (matches == 0u)
    {
        return Fail(ErrorKind::NotFound,
                    "l4d2 ELF symbol not found: " + std::string(symbol_name));
    }
    if (matches > 1u)
    {
        return Fail(ErrorKind::Conflict,
                    "l4d2 ELF symbol is ambiguous: " + std::string(symbol_name));
    }
    bool in_executable_segment = false;
    for (const ExecutableRange& range : executable_ranges)
    {
        if (matched_value >= range.vaddr &&
            static_cast<std::uint64_t>(matched_value - range.vaddr) <
                static_cast<std::uint64_t>(range.memsz))
        {
            in_executable_segment = true;
            break;
        }
    }
    if (!in_executable_segment)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "l4d2 ELF symbol is not in an executable PT_LOAD segment: " +
                        std::string(symbol_name));
    }
    const auto bias = static_cast<std::uint64_t>(load_bias);
    if (bias > std::numeric_limits<std::uintptr_t>::max() - matched_value)
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF symbol address overflows");
    }
    const auto address = static_cast<std::uintptr_t>(bias + matched_value);
    if (address == 0u)
    {
        return Fail(ErrorKind::InvalidArgument, "l4d2 ELF symbol address is null");
    }
    return address;
}

} // namespace

Result<BuildId> ReadL4D2ElfBuildId(const ModulePath& path)
{
    try
    {
        auto image = LoadElfImage(path);
        if (!image)
        {
            return Fail(image.error());
        }
        const std::span<const std::uint8_t> view(*image);
        auto layout = ParseLayout(view);
        if (!layout)
        {
            return Fail(layout.error());
        }
        return ExtractBuildId(view, *layout);
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 ELF build-id extraction threw an exception");
    }
}

Result<std::uintptr_t> ResolveL4D2ElfSymbol(const ModulePath& path, std::uintptr_t load_bias,
                                            std::string_view symbol_name)
{
    try
    {
        auto image = LoadElfImage(path);
        if (!image)
        {
            return Fail(image.error());
        }
        const std::span<const std::uint8_t> view(*image);
        auto layout = ParseLayout(view);
        if (!layout)
        {
            return Fail(layout.error());
        }
        return ResolveSymbol(view, *layout, load_bias, symbol_name);
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "l4d2 ELF symbol resolution threw an exception");
    }
}

bool IsReadableExecutableMemory(std::uintptr_t address) noexcept
{
    if (address == 0u)
    {
        return false;
    }
    try
    {
        std::ifstream maps("/proc/self/maps");
        if (!maps.is_open())
        {
            return false;
        }
        std::string line;
        while (std::getline(maps, line))
        {
            std::istringstream stream(line);
            std::uintptr_t start = 0;
            std::uintptr_t end = 0;
            char dash = '\0';
            std::string perms;
            if (!(stream >> std::hex >> start >> dash >> end >> perms))
            {
                continue;
            }
            if (dash != '-' || perms.size() < 4u)
            {
                continue;
            }
            if (address >= start && address < end)
            {
                return perms.at(0) == 'r' && perms.at(2) == 'x';
            }
        }
        return false;
    }
    catch (...)
    {
        return false;
    }
}

} // namespace template_ext::binding::l4d2
