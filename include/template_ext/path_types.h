#pragma once

// Validated, OS-agnostic string path value types.
//
// PathType<Tag> is a small "already checked string" wrapper for values that
// live in long-lived configuration/state and must never be empty, contain an
// embedded NUL or exceed a bounded size. It deliberately does NOT carry OS
// path semantics: it knows nothing about '/' versus '\\', drive letters,
// encodings, '.'/'..', relative versus absolute paths, symbolic links or
// existence. Those belong to the adapter that consumes View() (for example
// the spdlog file sink or the L4D2 binding's file reader).
//
// The three tags keep paths from different trust domains apart:
//   * LogPath      - configured log destination (owned by the async logger);
//   * GamedataPath - repository/gamedata file read by the L4D2 binding;
//   * ModulePath   - loaded module image path reported by the dynamic loader.
// Mixing them up (for example reading a module path as gamedata) is a compile
// error instead of a runtime mistake.
//
// This header has no <filesystem>, thread, SDK, hook or logging dependency:
// it only uses Result/ErrorKind and the standard string vocabulary.

#include "template_ext/result.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace template_ext
{

template <typename Tag>
class PathType
{
public:
    static constexpr std::size_t kMaxBytes = 4095;

    // A path is never absent: there is no default-constructed empty value.
    PathType() = delete;

    // Construction-time hygiene only: non-empty, at most kMaxBytes bytes and
    // no embedded NUL. Nothing is normalized or interpreted. Errors:
    //   InvalidArgument - "path is empty" / "path is too long" /
    //                     "path contains NUL"
    //   Internal        - allocating the owned copy failed
    [[nodiscard]] static Result<PathType> From(std::string_view text);

    // Exact stored bytes; lifetime is that of this object. No normalization.
    [[nodiscard]] std::string_view View() const noexcept { return value_; }

    friend bool operator==(const PathType&, const PathType&) noexcept = default;

private:
    explicit PathType(std::string value) noexcept : value_(std::move(value)) {}

    std::string value_;
};

template <typename Tag>
[[nodiscard]] Result<PathType<Tag>> PathType<Tag>::From(std::string_view text)
{
    if (text.empty())
    {
        return Fail(ErrorKind::InvalidArgument, "path is empty");
    }
    if (text.size() > kMaxBytes)
    {
        return Fail(ErrorKind::InvalidArgument, "path is too long");
    }
    if (text.find('\0') != std::string_view::npos)
    {
        return Fail(ErrorKind::InvalidArgument, "path contains NUL");
    }
    try
    {
        return PathType<Tag>(std::string(text));
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "path allocation failed");
    }
}

struct LogPathTag;
struct GamedataPathTag;
struct ModulePathTag;

using LogPath = PathType<LogPathTag>;
using GamedataPath = PathType<GamedataPathTag>;
using ModulePath = PathType<ModulePathTag>;

} // namespace template_ext
