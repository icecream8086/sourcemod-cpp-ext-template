#pragma once

// Fail-closed module/build-id discovery for gamedata-backed engine access.
//
// A module offset must never be dereferenced just because it was correct on
// one machine. Pair every offset with a gamedata entry and require the exact
// server build id before reading. Unknown builds return nullopt / false.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

#include <elf.h>
#include <link.h>

namespace template_ext::build_info
{
struct Module
{
    std::uintptr_t base = 0;
    std::array<char, 256> path{};
    std::array<char, 41> build_id{}; // 40 hex chars + NUL

    [[nodiscard]] bool HasBuildId() const noexcept { return build_id.front() != '\0'; }
};

namespace detail
{
constexpr std::size_t Align4(std::size_t value) noexcept
{
    return (value + 3u) & ~std::size_t{3u};
}

// ELF note parsing is a loader ABI boundary: the dynamic loader hands us
// (pointer, size) pairs for its own phdr table and note segments. The extents
// are trusted kernel/loader data and cannot be expressed as C++ containers
// before the pointers exist, so this one function opts out of the bounds
// warning; everything above it stays span-checked.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#endif
inline bool ParseNotes(const dl_phdr_info &info, std::array<char, 41> &out) noexcept
{
    for (ElfW(Half) i = 0; i < info.dlpi_phnum; ++i)
    {
        const ElfW(Phdr) &phdr = info.dlpi_phdr[i];
        if (phdr.p_type != PT_NOTE || phdr.p_memsz == 0)
        {
            continue;
        }
        const auto *base = reinterpret_cast<const std::byte *>(
            info.dlpi_addr + static_cast<std::uintptr_t>(phdr.p_vaddr));
        const std::span<const std::byte> notes(base, phdr.p_memsz);
        std::size_t offset = 0;
        while (offset < notes.size() &&
               notes.size() - offset >= sizeof(ElfW(Nhdr)))
        {
            ElfW(Nhdr) header{};
            std::memcpy(&header, notes.subspan(offset, sizeof(header)).data(),
                        sizeof(header));
            const std::size_t name_offset = offset + sizeof(header);
            const std::size_t desc_offset = Align4(name_offset + header.n_namesz);
            const std::size_t next = Align4(desc_offset + header.n_descsz);
            if (desc_offset < name_offset || desc_offset > notes.size() ||
                header.n_descsz > notes.size() - desc_offset || next <= offset)
            {
                break;
            }
            const auto name = notes.subspan(name_offset);
            const auto desc = notes.subspan(desc_offset, header.n_descsz);
            if (header.n_type == NT_GNU_BUILD_ID && header.n_namesz == 4 &&
                name.size() >= 3 && std::memcmp(name.data(), "GNU", 3) == 0 &&
                header.n_descsz > 0 && header.n_descsz <= 20)
            {
                static constexpr std::array<char, 16> kHex = {
                    '0', '1', '2', '3', '4', '5', '6', '7',
                    '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
                std::size_t cursor = 0;
                for (const std::byte value : desc)
                {
                    const auto byte = std::to_integer<unsigned>(value);
                    out.at(cursor++) = kHex.at((byte >> 4u) & 0xfu);
                    out.at(cursor++) = kHex.at(byte & 0xfu);
                }
                out.at(cursor) = '\0';
                return true;
            }
            offset = next;
        }
    }
    return false;
}
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

struct Search
{
    std::string_view needle;
    Module result;
    bool found = false;
};

inline int Callback(dl_phdr_info *info, std::size_t, void *data) noexcept
{
    auto *search = static_cast<Search *>(data);
    if (info == nullptr || info->dlpi_name == nullptr || info->dlpi_name[0] == '\0')
    {
        return 0;
    }
    const std::string_view name(info->dlpi_name);
    if (!search->needle.empty() && name.find(search->needle) == std::string_view::npos)
    {
        return 0;
    }
    search->result.base = static_cast<std::uintptr_t>(info->dlpi_addr);
    const std::size_t copied = std::min(name.size(), search->result.path.size() - 1);
    std::copy_n(name.begin(), copied, search->result.path.begin());
    search->result.path.at(copied) = '\0';
    ParseNotes(*info, search->result.build_id);
    search->found = true;
    return 1;
}
} // namespace detail

[[nodiscard]] inline std::optional<Module> FindModule(std::string_view needle) noexcept
{
    detail::Search search{};
    search.needle = needle;
    dl_iterate_phdr(detail::Callback, &search);
    if (!search.found)
    {
        return std::nullopt;
    }
    return search.result;
}

[[nodiscard]] inline bool BuildIdMatches(const Module &module,
                                         std::string_view expected) noexcept
{
    return module.HasBuildId() && expected.size() == 40 &&
           std::string_view(module.build_id.data(), 40) == expected;
}
} // namespace template_ext::build_info
