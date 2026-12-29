#pragma once

// SDK-free strong identifier types shared by the C++ hot-path protocol kernel
// and EngineIngress. A zero value is reserved as "invalid/absent" and is not
// representable by the identity types below: they cannot be default
// constructed, the only checked factories are TryFromValue (0 -> nullopt) and
// Valid (trusted non-zero constant; Debug assert, no Release branch). The
// single data member is still the raw Rep, so sizeof/alignof, trivial
// copyability and standard-layout stay identical to the baseline integer and
// the value/ordering semantics of every non-zero id are unchanged.
//
// These are protocol-level identifiers only; they contain no engine pointers,
// SourceMod types, hook-library types, or machine-integer proof claims.
//
// `Epoch` is deliberately NOT one of the non-zero identities: the formal
// handle model (formal/handles/SPEC.md) defines the epoch as a zero-based
// round/map counter whose initial value 0 is a legal epoch carried by valid
// handles. It is a dedicated strong type that still cannot be default
// constructed (only Epoch::FromValue, 0 allowed) and keeps the same 8-byte
// trivial layout.

#include <cassert>
#include <compare>
#include <cstdint>
#include <optional>

namespace template_ext
{

template <typename Tag, typename Rep>
class StrongId
{
public:
    using rep_type = Rep;

    // Zero is never a valid identity: there is no default-constructed state.
    StrongId() = delete;

    // The single raw boundary funnel: 0 -> nullopt, non-zero -> valid id.
    [[nodiscard]] static constexpr std::optional<StrongId>
    TryFromValue(Rep value) noexcept
    {
        if (value == 0)
        {
            return std::nullopt;
        }
        return StrongId(value, ValidTag{});
    }

    // Trusted constants / already validated values. Precondition: value != 0
    // (Debug assert; no release branch). Callers that decode raw input must
    // use TryFromValue and map nullopt to their error vocabulary.
    [[nodiscard]] static constexpr StrongId Valid(Rep value) noexcept
    {
        assert(value != 0);
        return StrongId(value, ValidTag{});
    }

    [[nodiscard]] constexpr Rep value() const noexcept { return value_; }

    // Retained for existing call sites / invariant checks: a constructed id
    // is always valid (zero is not representable).
    [[nodiscard]] constexpr bool valid() const noexcept { return true; }

    friend constexpr bool operator==(StrongId, StrongId) noexcept = default;
    friend constexpr auto operator<=>(StrongId, StrongId) noexcept = default;

private:
    struct ValidTag {};
    constexpr StrongId(Rep value, ValidTag) noexcept : value_(value) {}

    Rep value_;
};

struct PluginIdTag;
struct SessionGenerationTag;
struct ResourceSlotIdTag;
struct EntitySlotIdTag;
struct EntityGenerationTag;
struct JobIdTag;
struct JobTicketTag;
struct HookPointIdTag;
struct InstallGenerationTag;

using PluginId = StrongId<PluginIdTag, std::uint32_t>;
using SessionGeneration = StrongId<SessionGenerationTag, std::uint64_t>;
using ResourceSlotId = StrongId<ResourceSlotIdTag, std::uint32_t>;
using EntitySlotId = StrongId<EntitySlotIdTag, std::uint32_t>;
using EntityGeneration = StrongId<EntityGenerationTag, std::uint64_t>;
using JobId = StrongId<JobIdTag, std::uint32_t>;
using JobTicket = StrongId<JobTicketTag, std::uint64_t>;
using HookPointId = StrongId<HookPointIdTag, std::uint32_t>;
using InstallGeneration = StrongId<InstallGenerationTag, std::uint64_t>;

// Round/map epoch counter: 0 is the legal initial epoch (formal Handles
// model), so Epoch permits 0 but still has no default-constructed state.
// Non-zero epochs are issued by ProtocolKernel::new_epoch(). Use
// std::optional<Epoch> only where an API needs "no value" as a distinct
// state; the protocol kernel's epoch()/snapshot() always return an Epoch.
class Epoch
{
public:
    Epoch() = delete;

    // 0 is a valid epoch (initial round); every uint64_t is representable.
    [[nodiscard]] static constexpr Epoch FromValue(std::uint64_t value) noexcept
    {
        return Epoch(value, ValueTag{});
    }

    [[nodiscard]] constexpr std::uint64_t value() const noexcept { return value_; }

    friend constexpr bool operator==(Epoch, Epoch) noexcept = default;
    friend constexpr auto operator<=>(Epoch, Epoch) noexcept = default;

private:
    struct ValueTag {};
    constexpr Epoch(std::uint64_t value, ValueTag) noexcept : value_(value) {}

    std::uint64_t value_;
};

struct EntityHandle
{
    EntitySlotId slot;
    EntityGeneration generation;
    Epoch epoch;

    EntityHandle() = delete;
    constexpr EntityHandle(EntitySlotId slot_, EntityGeneration generation_,
                           Epoch epoch_) noexcept
        : slot(slot_), generation(generation_), epoch(epoch_) {}

    friend constexpr bool operator==(EntityHandle, EntityHandle) noexcept = default;
};

} // namespace template_ext
