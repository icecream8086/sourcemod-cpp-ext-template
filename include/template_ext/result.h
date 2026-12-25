#pragma once

#include <tl/expected.hpp>

#include <cstdint>
#include <string>
#include <utility>

namespace template_ext
{

// Stable error vocabulary shared by kernel, application and adapter modules.
// Keep this header free of any concrete technology: adapters translate their
// native failures (errno, SDK return codes, CURLcode, ...) into these kinds at
// the module boundary.
enum class ErrorKind : std::uint8_t
{
    Other,
    InvalidArgument,
    NotFound,
    Conflict,
    Permission,
    Timeout,
    Cancelled,
    Io,
    Internal,
};

struct Error
{
    ErrorKind kind = ErrorKind::Other;
    std::string message;

    [[nodiscard]] std::string Format() const { return message; }
};

// Every fallible operation that crosses a module boundary returns Result<T>.
// bool remains only for predicates and for the ISA primitive's input-validity
// contract. tl::expected is a header-only C++11 backport of std::expected and
// fits the C++20 baseline without raising the language level.
template <typename T> using Result = tl::expected<T, Error>;

[[nodiscard]] inline tl::unexpected<Error> Fail(ErrorKind kind,
                                                std::string message)
{
    return tl::make_unexpected(Error{kind, std::move(message)});
}

[[nodiscard]] inline tl::unexpected<Error> Fail(std::string message)
{
    return Fail(ErrorKind::Other, std::move(message));
}

[[nodiscard]] inline tl::unexpected<Error> Fail(Error error)
{
    return tl::make_unexpected(std::move(error));
}

} // namespace template_ext
