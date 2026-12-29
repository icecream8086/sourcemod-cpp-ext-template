#pragma once

// Fixed-size GNU BuildID value type: exactly 20 bytes / 40 lowercase hex
// characters. SDK-free, allocation-free representation and no ELF dependency:
// raw note bytes and hex text enter through checked factories only, so an
// empty, short, over-long, non-hex or placeholder ("0000..."/"ffff...") build
// id can never be default-constructed or carried around as an unchecked
// string.
//
// The stored form is the 40 normalized lowercase hex characters (not the 20
// binary bytes): diagnostics, tests and ELF note hex output align with it
// without conversion and Hex() is a zero-copy view. The type is trivially
// copyable and has no empty/absent state; "the module has no build id" is
// expressed by callers as std::optional<BuildId>.
//
// Game-specific policy (for example L4D2's permission/not-found error kinds
// and its module/mismatch messages) stays in the binding that consumes this
// type, not here.

#include "template_ext/result.h"

#include <array>
#include <compare>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>

namespace template_ext
{

class BuildId
{
public:
    static constexpr std::size_t kHexDigits = 40;
    static constexpr std::size_t kBytes = 20;

    BuildId() = delete;

    // Case-insensitive 40-character hex input, normalized to lowercase.
    // Errors (ErrorKind::InvalidArgument):
    //   empty                                  -> "build id is required"
    //   length != 40 or any non-hex character  -> "build id must be exactly 40 hexadecimal characters"
    //   all 40 characters identical           -> "build id must not be a placeholder"
    // Allocation failure while building the error message surfaces as the
    // usual Result exception; no other exception escapes.
    [[nodiscard]] static Result<BuildId> Parse(std::string_view text);

    // Raw 20-byte digest (for example an ELF GNU build-id note): returns
    // nullopt when the size is not exactly kBytes or all bytes are identical
    // (a placeholder digest); otherwise encodes lowercase hex. Never throws.
    [[nodiscard]] static std::optional<BuildId>
    FromBytes(std::span<const std::byte> bytes) noexcept;

    // 40 lowercase hex characters; the view's lifetime is that of *this.
    [[nodiscard]] std::string_view Hex() const noexcept { return std::string_view(hex_.data(), hex_.size()); }

    friend bool operator==(const BuildId&, const BuildId&) noexcept = default;
    friend auto operator<=>(const BuildId&, const BuildId&) noexcept = default;

private:
    struct Tag {};
    constexpr BuildId(std::array<char, kHexDigits> hex, Tag) noexcept : hex_(hex) {}

    std::array<char, kHexDigits> hex_;
};

inline Result<BuildId> BuildId::Parse(std::string_view text)
{
    if (text.empty())
    {
        return Fail(ErrorKind::InvalidArgument, "build id is required");
    }
    if (text.size() != kHexDigits)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "build id must be exactly 40 hexadecimal characters");
    }
    std::array<char, kHexDigits> hex{};
    bool all_same = true;
    char first = '\0';
    for (std::size_t index = 0; index < kHexDigits; ++index)
    {
        const char c = text.at(index);
        char lower = c;
        if (c >= 'A' && c <= 'F')
        {
            lower = static_cast<char>(c - 'A' + 'a');
        }
        else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "build id must be exactly 40 hexadecimal characters");
        }
        if (index == 0)
        {
            first = lower;
        }
        else if (lower != first)
        {
            all_same = false;
        }
        hex.at(index) = lower;
    }
    if (all_same)
    {
        return Fail(ErrorKind::InvalidArgument, "build id must not be a placeholder");
    }
    return BuildId(hex, Tag{});
}

inline std::optional<BuildId> BuildId::FromBytes(std::span<const std::byte> bytes) noexcept
{
    if (bytes.size() != kBytes)
    {
        return std::nullopt;
    }
    static constexpr std::array<char, 16> kHex = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    std::array<char, kHexDigits> hex{};
    std::size_t cursor = 0;
    bool all_same = true;
    unsigned first_byte = 0;
    bool have_first = false;
    for (const std::byte value : bytes)
    {
        const auto byte = std::to_integer<unsigned>(value);
        if (!have_first)
        {
            first_byte = byte;
            have_first = true;
        }
        else if (byte != first_byte)
        {
            all_same = false;
        }
        hex.at(cursor++) = kHex.at((byte >> 4u) & 0x0fu);
        hex.at(cursor++) = kHex.at((byte >> 0u) & 0x0fu);
    }
    if (all_same)
    {
        return std::nullopt;
    }
    return BuildId(hex, Tag{});
}

static_assert(std::is_trivially_copyable_v<BuildId>);
static_assert(sizeof(BuildId) == BuildId::kHexDigits);
static_assert(!std::is_default_constructible_v<BuildId>);

} // namespace template_ext
