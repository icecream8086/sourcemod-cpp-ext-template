#pragma once

// Compact protocol outcome vocabulary.
//
// The hot protocol paths (`InPlaceProtocolKernel::try_write` / `try_commit` and
// the cold control commands of the in-place kernel) report a `ProtocolOutcome`
// instead of constructing an `Error` string: one status byte plus one domain
// code byte, no allocation and trivially copyable. `ToError` is the cold
// boundary that maps an outcome back to the exact `ErrorKind`/message of the
// baseline `BasicProtocolKernel` failures; it may allocate and must never be
// called from the hot path.
//
// This header only depends on `result.h` and the C++20 standard library.

#include "template_ext/result.h"

#include <cstdint>
#include <type_traits>
#include <utility>

namespace template_ext
{

// Compact status code (one byte, no strings, no allocation). The enumeration
// order carries no semantic meaning; values are frozen so a future ABI can
// carry them. Ok == 0.
enum class ProtocolStatus : std::uint8_t
{
    Ok = 0,
    UnknownPlugin,
    UnknownResource,
    UnknownEntitySlot,
    UnknownJob,
    SessionAlreadyActive,
    SessionGenerationExhausted,
    SessionMustDrain,
    SessionInactive,
    ResourceBusy,
    ResourceOwnerMismatch,
    JobOwnerMismatch,
    NotDraining,
    SlotLive,
    StaleHandle,
    JobBusy,
    InvalidHandle,
    JobNotPending,
    StaleTicket,
    JobNotDone,
    MissingPayload,
    DirectWriteDisabled,
    EntityGenerationExhausted,
    EpochExhausted,
    JobTicketExhausted,
    DomainRejected,     // Domain::Validate returned non-zero; code in `domain`
    DomainCommitThrew,  // legacy copy-commit path only (commit threw)
    AllocationFailed,
    InvariantViolation,
};

static_assert(sizeof(ProtocolStatus) == 1,
              "ProtocolStatus must stay a one-byte status code");
static_assert(static_cast<std::uint8_t>(ProtocolStatus::Ok) == 0,
              "ProtocolStatus::Ok must be 0");
static_assert(
    static_cast<std::uint8_t>(ProtocolStatus::InvariantViolation) == 28,
    "ProtocolStatus enumeration must list exactly the 29 designed entries");

// Two bytes, trivially copyable. `domain` is defined only when
// `status == ProtocolStatus::DomainRejected`; every other status leaves it 0.
struct ProtocolOutcome
{
    ProtocolStatus status = ProtocolStatus::Ok;
    std::uint8_t domain = 0;

    [[nodiscard]] constexpr bool ok() const noexcept
    {
        return status == ProtocolStatus::Ok;
    }

    friend constexpr bool operator==(ProtocolOutcome, ProtocolOutcome) noexcept = default;
};

static_assert(sizeof(ProtocolOutcome) == 2,
              "ProtocolOutcome must stay two bytes");
static_assert(std::is_trivially_copyable_v<ProtocolOutcome>,
              "ProtocolOutcome must be trivially copyable");
static_assert(std::is_nothrow_destructible_v<ProtocolOutcome>,
              "ProtocolOutcome must be nothrow destructible");

namespace protocol_detail
{

// Cold mapping of a non-domain status to the exact baseline ErrorKind/message
// table (see the header comment of protocol.h). May allocate the message
// string; only called after a failure, never on the hot path.
[[nodiscard]] inline Error ProtocolStatusToError(ProtocolStatus status)
{
    switch (status)
    {
    case ProtocolStatus::Ok:
        return Error{ErrorKind::Other, "protocol: outcome is not an error"};
    case ProtocolStatus::UnknownPlugin:
        return Error{ErrorKind::InvalidArgument, "protocol: unknown plugin id"};
    case ProtocolStatus::UnknownResource:
        return Error{ErrorKind::InvalidArgument, "protocol: unknown resource slot"};
    case ProtocolStatus::UnknownEntitySlot:
        return Error{ErrorKind::InvalidArgument, "protocol: unknown entity slot"};
    case ProtocolStatus::UnknownJob:
        return Error{ErrorKind::InvalidArgument, "protocol: unknown job id"};
    case ProtocolStatus::SessionAlreadyActive:
        return Error{ErrorKind::Conflict, "protocol: session already active"};
    case ProtocolStatus::SessionGenerationExhausted:
        return Error{ErrorKind::Conflict,
                     "protocol: session generation bound exhausted"};
    case ProtocolStatus::SessionMustDrain:
        return Error{ErrorKind::Conflict,
                     "protocol: session must drain before attach"};
    case ProtocolStatus::SessionInactive:
        return Error{ErrorKind::Conflict, "protocol: session is not active"};
    case ProtocolStatus::ResourceBusy:
        return Error{ErrorKind::Conflict,
                     "protocol: resource slot already owned"};
    case ProtocolStatus::ResourceOwnerMismatch:
        return Error{ErrorKind::Permission, "protocol: resource owner mismatch"};
    case ProtocolStatus::JobOwnerMismatch:
        return Error{ErrorKind::Permission, "protocol: job owner mismatch"};
    case ProtocolStatus::NotDraining:
        return Error{ErrorKind::NotFound,
                     "protocol: session generation is not draining"};
    case ProtocolStatus::SlotLive:
        return Error{ErrorKind::Conflict, "protocol: entity slot already live"};
    case ProtocolStatus::StaleHandle:
        return Error{ErrorKind::Conflict, "protocol: handle is stale"};
    case ProtocolStatus::JobBusy:
        return Error{ErrorKind::Conflict, "protocol: job is busy"};
    case ProtocolStatus::InvalidHandle:
        return Error{ErrorKind::Conflict, "protocol: handle is invalid"};
    case ProtocolStatus::JobNotPending:
        return Error{ErrorKind::Conflict, "protocol: job is not pending"};
    case ProtocolStatus::StaleTicket:
        return Error{ErrorKind::Conflict, "protocol: ticket is stale"};
    case ProtocolStatus::JobNotDone:
        return Error{ErrorKind::Conflict, "protocol: job is not done"};
    case ProtocolStatus::MissingPayload:
        return Error{ErrorKind::NotFound,
                     "protocol: accepted payload missing"};
    case ProtocolStatus::DirectWriteDisabled:
        return Error{ErrorKind::Permission,
                     "protocol: direct write is disabled"};
    case ProtocolStatus::EntityGenerationExhausted:
        return Error{ErrorKind::Conflict,
                     "protocol: entity generation bound exhausted"};
    case ProtocolStatus::EpochExhausted:
        return Error{ErrorKind::Conflict, "protocol: epoch bound exhausted"};
    case ProtocolStatus::JobTicketExhausted:
        return Error{ErrorKind::Conflict,
                     "protocol: job ticket bound exhausted"};
    case ProtocolStatus::DomainRejected:
        // A domain rejection has no baseline message; callers that want a
        // domain-specific ErrorKind/message use the formatter overload below.
        return Error{ErrorKind::Internal, "protocol: domain rejected"};
    case ProtocolStatus::DomainCommitThrew:
        return Error{ErrorKind::Internal, "protocol: domain commit threw"};
    case ProtocolStatus::AllocationFailed:
        return Error{ErrorKind::Internal, "protocol: allocation failed"};
    case ProtocolStatus::InvariantViolation:
        // check_invariants() builds the detailed `protocol invariant: ...`
        // message itself (ProtocolTables/typed core); this is the generic
        // status-level fallback.
        return Error{ErrorKind::Internal,
                     "protocol invariant: unspecified violation"};
    }
    return Error{ErrorKind::Internal, "protocol: unknown protocol status"};
}

} // namespace protocol_detail

// Cold formatting. Generates the same ErrorKind/message as the baseline
// `Error` table for every non-domain status. `DomainRejected` gets the generic
// `Internal` / "protocol: domain rejected" fallback here; use the formatter
// overload for a domain-specific ErrorKind/message.
[[nodiscard]] inline Error ToError(ProtocolOutcome outcome)
{
    if (outcome.status == ProtocolStatus::DomainRejected)
    {
        return Error{ErrorKind::Internal, "protocol: domain rejected"};
    }
    return protocol_detail::ProtocolStatusToError(outcome.status);
}

// Cold formatting with a domain formatter: `format(std::uint8_t code)` returns
// the Error for `DomainRejected`. Any other status is mapped exactly as the
// non-formatter overload (the formatter is not invoked). May allocate.
template <typename Formatter>
    requires std::is_invocable_r_v<Error, Formatter &, std::uint8_t>
[[nodiscard]] inline Error ToError(ProtocolOutcome outcome, Formatter &&format)
{
    if (outcome.status == ProtocolStatus::DomainRejected)
    {
        return std::forward<Formatter>(format)(outcome.domain);
    }
    return ToError(outcome);
}

} // namespace template_ext
