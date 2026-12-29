// Compile-time and runtime tests for the strong identity,
// BuildId, path and protocol-view types.
//
// Covers the strong-identity contract plus the
// lead-approved Epoch / handle_of corrections:
//   * the identity StrongIds cannot be default constructed, stay trivially
//     copyable/standard-layout/Rep-sized, reject raw 0 via TryFromValue and
//     round-trip valid values through Valid/value()/bit_cast/containers;
//   * Epoch is a dedicated zero-based strong counter (0 legal, no default ctor);
//   * HookToken/EntityHandle cannot be default constructed and keep the
//     32/64-bit golden size/offsetof layout;
//   * BuildId Parse/FromBytes/Hex boundaries and negative cases;
//   * PathType empty/NUL/4095/4096 boundaries, byte-exact View() and tag
//     separation for LogPath/GamedataPath/ModulePath;
//   * protocol views map every previously zero-sentinel field to std::optional,
//     while epoch()/snapshot().epoch stay non-optional Epoch values (0 is the
//     legal initial epoch) and handle_of() returns ok(nullopt) for a
//     never-bound slot;
//   * EntityRef keeps its zero-valid POD shape.

#include "template_ext/build_id.h"
#include "template_ext/engine_ingress.h"
#include "template_ext/entity_ref.h"
#include "template_ext/path_types.h"
#include "template_ext/protocol.h"
#include "template_ext/protocol_types.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

using namespace template_ext;

int g_Failures = 0;

void Check(bool condition, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << what << '\n';
        ++g_Failures;
    }
}

void CheckContains(std::string_view message, std::string_view needle, const char *what)
{
    if (message.find(needle) == std::string_view::npos)
    {
        std::cerr << "FAIL: " << what << " (message: " << message << ")\n";
        ++g_Failures;
    }
}

// ---------------------------------------------------------------------------
// Compile-time layout / interface contracts.
// ---------------------------------------------------------------------------

template <typename Id, typename Rep>
constexpr bool IsCompactStrongId() noexcept
{
    return !std::is_default_constructible_v<Id> && std::is_trivially_copyable_v<Id> &&
           std::is_standard_layout_v<Id> && sizeof(Id) == sizeof(Rep);
}

static_assert(IsCompactStrongId<PluginId, std::uint32_t>());
static_assert(IsCompactStrongId<SessionGeneration, std::uint64_t>());
static_assert(IsCompactStrongId<ResourceSlotId, std::uint32_t>());
static_assert(IsCompactStrongId<EntitySlotId, std::uint32_t>());
static_assert(IsCompactStrongId<EntityGeneration, std::uint64_t>());
static_assert(IsCompactStrongId<JobId, std::uint32_t>());
static_assert(IsCompactStrongId<JobTicket, std::uint64_t>());
static_assert(IsCompactStrongId<HookPointId, std::uint32_t>());
static_assert(IsCompactStrongId<InstallGeneration, std::uint64_t>());
static_assert(IsCompactStrongId<EventKind, std::uint32_t>());
static_assert(std::is_same_v<PluginId::rep_type, std::uint32_t>);
static_assert(std::is_same_v<JobTicket::rep_type, std::uint64_t>);

// Private constructors: no direct construction from the representation and no
// aggregate/initializer-list construction either.
static_assert(!std::is_constructible_v<PluginId, std::uint32_t>);
static_assert(!std::is_constructible_v<HookPointId, std::uint32_t>);
static_assert(!std::is_constructible_v<Epoch, std::uint64_t>);
static_assert(!std::is_aggregate_v<PluginId>);
static_assert(!std::is_aggregate_v<Epoch>);

// Epoch: dedicated zero-based strong counter.
static_assert(!std::is_default_constructible_v<Epoch>);
static_assert(std::is_trivially_copyable_v<Epoch>);
static_assert(std::is_standard_layout_v<Epoch>);
static_assert(sizeof(Epoch) == sizeof(std::uint64_t));

// HookToken / EntityHandle: no default state, unchanged field order/width.
static_assert(!std::is_default_constructible_v<EventKind>);
static_assert(!std::is_default_constructible_v<HookToken>);
static_assert(!std::is_default_constructible_v<EntityHandle>);
static_assert(std::is_trivially_copyable_v<HookToken>);
static_assert(std::is_trivially_copyable_v<EntityHandle>);
static_assert(std::is_standard_layout_v<HookToken>);
static_assert(std::is_standard_layout_v<EntityHandle>);
static_assert(sizeof(HookToken) == (sizeof(void *) == 8 ? 24u : 20u));
static_assert(offsetof(HookToken, point) == 0u);
static_assert(offsetof(HookToken, session) == (sizeof(void *) == 8 ? 8u : 4u));
static_assert(offsetof(HookToken, install) == (sizeof(void *) == 8 ? 16u : 12u));
static_assert(sizeof(EntityHandle) == (sizeof(void *) == 8 ? 24u : 20u));
static_assert(offsetof(EntityHandle, slot) == 0u);
static_assert(offsetof(EntityHandle, generation) == (sizeof(void *) == 8 ? 8u : 4u));
static_assert(offsetof(EntityHandle, epoch) == (sizeof(void *) == 8 ? 16u : 12u));

// Ingress aggregate types built on the strong ids lose their default state.
static_assert(!std::is_default_constructible_v<IngressCapability>);
static_assert(!std::is_default_constructible_v<IngressEvent>);
static_assert(!std::is_default_constructible_v<IngressInstallRequest>);
static_assert(std::is_trivially_copyable_v<IngressCapability>);
static_assert(std::is_trivially_copyable_v<IngressEvent>);
static_assert(std::is_aggregate_v<IngressEvent>);
static_assert(std::is_aggregate_v<IngressInstallRequest>);

// BuildId.
static_assert(BuildId::kHexDigits == 40u);
static_assert(BuildId::kBytes == 20u);
static_assert(sizeof(BuildId) == BuildId::kHexDigits);
static_assert(!std::is_default_constructible_v<BuildId>);
static_assert(std::is_trivially_copyable_v<BuildId>);
static_assert(std::is_standard_layout_v<BuildId>);
static_assert(!std::is_constructible_v<BuildId, std::string_view>);
static_assert(!std::is_constructible_v<BuildId, std::array<char, 40>>);

// Path types: distinct tags, no default state, not mutually convertible.
static_assert(LogPath::kMaxBytes == 4095u);
static_assert(GamedataPath::kMaxBytes == 4095u);
static_assert(ModulePath::kMaxBytes == 4095u);
static_assert(!std::is_default_constructible_v<LogPath>);
static_assert(!std::is_default_constructible_v<GamedataPath>);
static_assert(!std::is_default_constructible_v<ModulePath>);
static_assert(!std::is_same_v<LogPath, GamedataPath>);
static_assert(!std::is_same_v<LogPath, ModulePath>);
static_assert(!std::is_same_v<GamedataPath, ModulePath>);
static_assert(!std::is_convertible_v<LogPath, GamedataPath>);
static_assert(!std::is_convertible_v<GamedataPath, ModulePath>);
static_assert(!std::is_convertible_v<ModulePath, LogPath>);
static_assert(!std::is_constructible_v<GamedataPath, LogPath>);
static_assert(!std::is_constructible_v<ModulePath, GamedataPath>);
static_assert(!std::is_constructible_v<LogPath, std::string_view>);

// EntityRef is the documented exception: a zero-valid POD.
static_assert(std::is_default_constructible_v<EntityRef>);
static_assert(std::is_trivially_copyable_v<EntityRef>);
static_assert(std::is_standard_layout_v<EntityRef>);
static_assert(sizeof(EntityRef) == 2u * sizeof(std::uint32_t));

// ---------------------------------------------------------------------------
// StrongId runtime behaviour.
// ---------------------------------------------------------------------------

template <typename Id, typename Rep>
void TestStrongId(const char *name)
{
    const std::optional<Id> zero = Id::TryFromValue(Rep{0});
    Check(!zero.has_value(), name);

    constexpr Rep kSample = 42;
    const std::optional<Id> parsed = Id::TryFromValue(kSample);
    Check(parsed.has_value(), name);
    if (parsed.has_value())
    {
        Check(parsed->value() == kSample, name);
        Check(parsed->valid(), name);
        Check(std::bit_cast<Rep>(*parsed) == kSample, name);
        const Id trusted = Id::Valid(kSample);
        Check(trusted.value() == kSample, name);
        Check(trusted.valid(), name);
        Check(trusted == *parsed, name);
        Check(!(trusted != *parsed), name);
        Check(!(trusted < *parsed), name);
        Check(!(trusted > *parsed), name);

        const Id next = Id::Valid(static_cast<Rep>(kSample + 1));
        Check(trusted < next, name);
        Check(next > trusted, name);
        Check(trusted <= *parsed, name);

        std::vector<Id> ids;
        ids.push_back(trusted);
        ids.emplace_back(next);
        Check(ids.size() == 2u && ids.at(0) == trusted && ids.at(1) == next, name);

        std::map<Id, int> ordered;
        ordered.emplace(trusted, 7);
        ordered.emplace(next, 8);
        Check(ordered.size() == 2u, name);
        Check(ordered.find(trusted) != ordered.end(), name);
        Check(ordered.find(trusted)->second == 7, name);
        Check(ordered.at(next) == 8, name);
        Check(ordered.begin()->first == trusted, name);

        std::optional<Id> optional = trusted;
        Check(optional.has_value() && *optional == trusted, name);
    }

    const std::optional<Id> max = Id::TryFromValue(~Rep{0});
    Check(max.has_value() && max->value() == ~Rep{0}, name);
}

void TestStrongIds()
{
    TestStrongId<PluginId, std::uint32_t>("PluginId");
    TestStrongId<SessionGeneration, std::uint64_t>("SessionGeneration");
    TestStrongId<ResourceSlotId, std::uint32_t>("ResourceSlotId");
    TestStrongId<EntitySlotId, std::uint32_t>("EntitySlotId");
    TestStrongId<EntityGeneration, std::uint64_t>("EntityGeneration");
    TestStrongId<JobId, std::uint32_t>("JobId");
    TestStrongId<JobTicket, std::uint64_t>("JobTicket");
    TestStrongId<HookPointId, std::uint32_t>("HookPointId");
    TestStrongId<InstallGeneration, std::uint64_t>("InstallGeneration");
    TestStrongId<EventKind, std::uint32_t>("EventKind");

    // Epoch: zero is legal; ordering/bit_cast/optional work like any value.
    const Epoch initial = Epoch::FromValue(0);
    Check(initial.value() == 0u, "Epoch zero");
    Check(std::bit_cast<std::uint64_t>(initial) == 0u, "Epoch zero bit_cast");
    const Epoch first = Epoch::FromValue(1);
    Check(initial < first && first > initial, "Epoch ordering");
    Check(initial == Epoch::FromValue(0), "Epoch equality");
    Check(!(initial == first), "Epoch inequality");
    Check(std::bit_cast<std::uint64_t>(first) == 1u, "Epoch bit_cast");
    std::optional<Epoch> optional_epoch = initial;
    Check(optional_epoch.has_value() && optional_epoch->value() == 0u, "Epoch optional");
}

void TestCompositeValues()
{
    const HookToken token{HookPointId::Valid(3), SessionGeneration::Valid(5),
                          InstallGeneration::Valid(7)};
    const HookToken same{HookPointId::Valid(3), SessionGeneration::Valid(5),
                         InstallGeneration::Valid(7)};
    const HookToken other{HookPointId::Valid(3), SessionGeneration::Valid(5),
                          InstallGeneration::Valid(8)};
    Check(token.valid(), "HookToken valid");
    Check(token.point.value() == 3u && token.session.value() == 5u && token.install.value() == 7u,
          "HookToken fields");
    Check(token == same && !(token == other) && token < other, "HookToken comparison");
    Check(std::bit_cast<HookToken>(token) == token, "HookToken bit_cast round-trip");

    const EntityHandle handle{EntitySlotId::Valid(1), EntityGeneration::Valid(2),
                              Epoch::FromValue(0)};
    const EntityHandle same_handle{EntitySlotId::Valid(1), EntityGeneration::Valid(2),
                                   Epoch::FromValue(0)};
    const EntityHandle next_epoch{EntitySlotId::Valid(1), EntityGeneration::Valid(2),
                                  Epoch::FromValue(1)};
    Check(handle == same_handle, "EntityHandle equality");
    Check(!(handle == next_epoch), "EntityHandle epoch comparison");
    Check(handle.slot.value() == 1u && handle.generation.value() == 2u &&
              handle.epoch.value() == 0u,
          "EntityHandle fields (epoch 0 is legal)");
    Check(std::bit_cast<EntityHandle>(handle) == handle, "EntityHandle bit_cast round-trip");

    // Absence is std::optional, never a zero-valued token/handle.
    const std::optional<HookToken> absent_token;
    Check(!absent_token.has_value(), "optional HookToken absence");
    const std::optional<EntityHandle> absent_handle;
    Check(!absent_handle.has_value(), "optional EntityHandle absence");
    const std::optional<EntityHandle> present_handle = handle;
    Check(present_handle.has_value() && *present_handle == handle, "optional EntityHandle value");

    const IngressEvent event{token, event_kinds::Damage, IngressMode::Intercept};
    Check(event.token == token && event.kind == event_kinds::Damage &&
              event.mode == IngressMode::Intercept && event.arg_count == 0u &&
              event.data_size == 0u,
          "IngressEvent aggregate initialisation");
    IngressEvent copy = event;
    copy.sequence = 11u;
    Check(!(copy == event), "IngressEvent defaulted equality tracks fields");
    copy.sequence = event.sequence;
    Check(copy == event, "IngressEvent equality");

    const IngressCapability capability{event_kinds::GameFrame, IngressMode::Observe, false};
    Check(capability.event_kind == event_kinds::GameFrame &&
              capability.mode == IngressMode::Observe && !capability.synchronous,
          "IngressCapability aggregate initialisation");

    const IngressInstallRequest request{HookPointId::Valid(1), SessionGeneration::Valid(2),
                                        std::span<const IngressCapability>(&capability, 1u),
                                        nullptr};
    Check(request.hook_point.value() == 1u && request.session.value() == 2u &&
              request.capabilities.size() == 1u && request.handler == nullptr,
          "IngressInstallRequest aggregate initialisation");
}

// ---------------------------------------------------------------------------
// BuildId.
// ---------------------------------------------------------------------------

std::array<std::byte, 20> BytesOf(std::uint8_t start)
{
    std::array<std::byte, 20> bytes{};
    for (std::size_t index = 0; index < bytes.size(); ++index)
    {
        bytes.at(index) = static_cast<std::byte>(
            static_cast<unsigned>(start) + static_cast<unsigned>(index));
    }
    return bytes;
}

void TestBuildId()
{
    const std::string valid = "0123456789abcdef0123456789abcdef01234567";
    auto parsed = BuildId::Parse(valid);
    Check(parsed.has_value(), "BuildId::Parse valid lowercase");
    if (parsed.has_value())
    {
        Check(parsed->Hex() == valid, "BuildId::Hex round-trip");
        Check(parsed->Hex().size() == BuildId::kHexDigits, "BuildId::Hex length");
        auto again = BuildId::Parse(parsed->Hex());
        Check(again.has_value() && *again == *parsed, "BuildId::Parse(Hex()) idempotent");
    }

    auto upper = BuildId::Parse("0123456789ABCDEF0123456789ABCDEF01234567");
    Check(upper.has_value(), "BuildId::Parse uppercase");
    if (parsed.has_value() && upper.has_value())
    {
        Check(*upper == *parsed, "BuildId case-insensitive equality");
        Check(upper->Hex() == valid, "BuildId normalized to lowercase");
    }

    // Negative cases and their stable InvalidArgument messages.
    auto check_parse_error = [](std::string_view text, std::string_view needle, const char *what) {
        auto result = BuildId::Parse(text);
        Check(!result.has_value(), what);
        if (!result.has_value())
        {
            Check(result.error().kind == ErrorKind::InvalidArgument, what);
            CheckContains(result.error().message, needle, what);
        }
    };
    check_parse_error("", "required", "BuildId empty");
    check_parse_error(std::string(39u, 'a'), "40 hexadecimal", "BuildId length 39");
    check_parse_error(std::string(41u, 'a'), "40 hexadecimal", "BuildId length 41");
    check_parse_error(std::string(40u, 'g'), "40 hexadecimal", "BuildId non-hex");
    check_parse_error(std::string(40u, '0'), "placeholder", "BuildId all-zero placeholder");
    check_parse_error(std::string(40u, 'f'), "placeholder", "BuildId all-f placeholder");
    // Embedded NUL / whitespace are simply non-hex characters.
    std::string with_nul = valid;
    with_nul.at(10) = '\0';
    check_parse_error(with_nul, "40 hexadecimal", "BuildId embedded NUL");

    auto bytes = BytesOf(0x01u);
    const auto from_bytes = BuildId::FromBytes(bytes);
    Check(from_bytes.has_value(), "BuildId::FromBytes 20 bytes");
    if (from_bytes.has_value())
    {
        Check(from_bytes->Hex().size() == BuildId::kHexDigits,
              "BuildId::FromBytes hex length");
        Check(from_bytes->Hex() == "0102030405060708090a0b0c0d0e0f1011121314",
              "BuildId::FromBytes lowercase hex encoding");
    }

    std::array<std::byte, 19> short_bytes{};
    Check(!BuildId::FromBytes(short_bytes).has_value(), "BuildId::FromBytes 19 bytes");
    std::array<std::byte, 21> long_bytes{};
    Check(!BuildId::FromBytes(long_bytes).has_value(), "BuildId::FromBytes 21 bytes");
    std::array<std::byte, 20> placeholder_bytes{};
    placeholder_bytes.fill(std::byte{0x00});
    Check(!BuildId::FromBytes(placeholder_bytes).has_value(), "BuildId::FromBytes all-zero");
    placeholder_bytes.fill(std::byte{0xff});
    Check(!BuildId::FromBytes(placeholder_bytes).has_value(), "BuildId::FromBytes all-ff");
    std::array<std::byte, 20> first_zero{};
    first_zero.at(1) = std::byte{0x01};
    const auto first_zero_id = BuildId::FromBytes(first_zero);
    Check(first_zero_id.has_value() &&
              first_zero_id->Hex() == "0001000000000000000000000000000000000000",
          "BuildId::FromBytes only all-identical bytes are rejected");

    if (parsed.has_value() && from_bytes.has_value())
    {
        Check(*parsed != *from_bytes, "BuildId inequality");
        Check((*parsed < *from_bytes) != (*from_bytes < *parsed), "BuildId ordering total");
        std::optional<BuildId> optional = *parsed;
        Check(optional.has_value() && *optional == *parsed, "BuildId optional");
    }
}

// ---------------------------------------------------------------------------
// PathType / LogPath / GamedataPath / ModulePath.
// ---------------------------------------------------------------------------

template <typename Path>
void TestPathType(const char *name)
{
    auto empty = Path::From("");
    Check(!empty.has_value(), name);
    if (!empty.has_value())
    {
        Check(empty.error().kind == ErrorKind::InvalidArgument, name);
        Check(empty.error().message == "path is empty", name);
    }

    const std::string max_bytes(Path::kMaxBytes, 'a');
    auto at_limit = Path::From(max_bytes);
    Check(at_limit.has_value(), name);
    if (at_limit.has_value())
    {
        Check(at_limit->View().size() == Path::kMaxBytes, name);
        Check(at_limit->View() == max_bytes, name);
    }
    const std::string too_long(Path::kMaxBytes + 1u, 'a');
    auto over_limit = Path::From(too_long);
    Check(!over_limit.has_value(), name);
    if (!over_limit.has_value())
    {
        Check(over_limit.error().kind == ErrorKind::InvalidArgument, name);
        Check(over_limit.error().message == "path is too long", name);
    }

    const std::string with_nul("a/b\0c", 5u);
    auto nul = Path::From(with_nul);
    Check(!nul.has_value(), name);
    if (!nul.has_value())
    {
        Check(nul.error().kind == ErrorKind::InvalidArgument, name);
        Check(nul.error().message == "path contains NUL", name);
    }

    // No normalization: separators, dots, spaces, backslashes and trailing
    // separators are stored byte-for-byte.
    const std::string raw = " ./a//b/../c\\d/ ";
    auto exact = Path::From(raw);
    Check(exact.has_value() && exact->View() == raw, name);
    if (exact.has_value())
    {
        auto copy = *exact;
        Check(copy == *exact, name);
        Check(copy.View().data() != exact->View().data(), name);
        auto same = Path::From(raw);
        Check(same.has_value() && *same == *exact, name);
        auto different = Path::From(raw + "x");
        Check(different.has_value() && !(*different == *exact), name);
    }
}

void TestPaths()
{
    TestPathType<LogPath>("LogPath");
    TestPathType<GamedataPath>("GamedataPath");
    TestPathType<ModulePath>("ModulePath");

    // The three tags are independent strong types (see compile-time asserts).
    auto log = LogPath::From("/tmp/template.log");
    auto gamedata = GamedataPath::From("gamedata/template.ext.l4d2.txt");
    auto module = ModulePath::From("/game/bin/server_srv.so");
    Check(log.has_value() && gamedata.has_value() && module.has_value(),
          "tagged paths construct");
    if (log.has_value())
    {
        Check(log->View() == "/tmp/template.log", "LogPath view");
    }
}

// ---------------------------------------------------------------------------
// Protocol kernel: optional views, non-optional Epoch, optional handle_of.
// ---------------------------------------------------------------------------

struct SmallMemory
{
    std::int64_t value = 0;
};

struct SmallOp
{
    std::int64_t delta = 0;

    friend constexpr bool operator==(SmallOp, SmallOp) noexcept = default;
};

struct SmallCommit
{
    [[nodiscard]] SmallMemory operator()(const SmallOp &op, const SmallMemory &mem) const noexcept
    {
        return SmallMemory{mem.value + op.delta};
    }
};

void TestProtocolViews()
{
    using Kernel = ProtocolKernel<SmallMemory, SmallOp, SmallCommit>;
    using Snapshot = ProtocolSnapshot<SmallMemory, SmallOp>;

    const PluginId plugin = PluginId::Valid(1);
    const ResourceSlotId resource = ResourceSlotId::Valid(1);
    const EntitySlotId slot = EntitySlotId::Valid(1);
    const EntitySlotId never_bound = EntitySlotId::Valid(2);
    const JobId job = JobId::Valid(1);

    ProtocolConfig config;
    config.enable_direct_write = true;
    config.max_sess_gen = 8;
    config.max_slot_gen = 8;
    config.max_epoch = 8;
    config.max_ticket = 8;
    ProtocolLayout layout{{plugin}, {resource}, {slot, never_bound}, {JobBinding{job, plugin}}};
    auto made = MakeProtocolKernel<SmallMemory, SmallOp>(config, std::move(layout), SmallMemory{},
                                                         SmallCommit{});
    Check(made.has_value(), "kernel create");
    if (!made.has_value())
    {
        return;
    }
    Kernel &kernel = *made;

    // epoch()/snapshot().epoch are non-optional Epoch values; 0 is the legal
    // initial epoch and every zero-sentinel view field is nullopt.
    const Snapshot initial = kernel.snapshot();
    Check(kernel.epoch() == Epoch::FromValue(0), "kernel.epoch() initial zero");
    Check(initial.epoch == Epoch::FromValue(0), "snapshot.epoch initial zero");
    Check(initial.sessions.size() == 1u && initial.handles.size() == 2u &&
              initial.jobs.size() == 1u,
          "snapshot shapes");
    Check(!initial.sessions.at(0).active.has_value(), "session.active initial nullopt");
    Check(!initial.sessions.at(0).sess_gen.has_value(), "session.sess_gen initial nullopt");
    Check(!initial.sessions.at(0).last_writer.has_value(), "session.last_writer initial nullopt");
    Check(initial.sessions.at(0).draining.empty() && initial.sessions.at(0).dead.empty(),
          "session sets initial empty");
    Check(initial.sessions.at(0).resources.size() == 1u &&
              initial.sessions.at(0).resources.at(0).resource == resource &&
              !initial.sessions.at(0).resources.at(0).generation.has_value(),
          "resource view initial nullopt");
    Check(initial.handles.at(0).slot == slot && !initial.handles.at(0).live &&
              !initial.handles.at(0).generation.has_value(),
          "handle view initial nullopt");
    Check(initial.handles.at(1).slot == never_bound &&
              !initial.handles.at(1).generation.has_value(),
          "never-bound handle view nullopt");
    Check(!initial.jobs.at(0).owner_gen.has_value(), "job.owner_gen initial nullopt");
    Check(!initial.jobs.at(0).owner_handle.has_value(), "job.owner_handle initial nullopt");
    Check(!initial.jobs.at(0).ticket.has_value(), "job.ticket initial nullopt");
    Check(!initial.jobs.at(0).confirmed_ticket.has_value(), "job.confirmed_ticket initial nullopt");
    Check(!initial.jobs.at(0).payload.has_value(), "job.payload initial nullopt");
    Check(!initial.last_commit.has_value() && !initial.handle_last_write.has_value(),
          "ghosts initial nullopt");

    // handle_of: unknown slot -> InvalidArgument; never bound -> ok(nullopt).
    const auto unknown = kernel.handle_of(EntitySlotId::Valid(99));
    Check(!unknown.has_value() && unknown.error().kind == ErrorKind::InvalidArgument,
          "handle_of unknown slot");
    const auto absent = kernel.handle_of(never_bound);
    Check(absent.has_value() && !absent->has_value(), "handle_of never-bound is ok(nullopt)");

    const auto attached = kernel.attach(plugin);
    Check(attached.has_value(), "attach");
    if (!attached.has_value())
    {
        return;
    }
    const SessionGeneration generation = *attached;
    Check(kernel.register_resource(plugin, generation, resource).has_value(), "register_resource");
    const auto bound = kernel.bind_handle(slot);
    Check(bound.has_value(), "bind_handle");

    // Epoch 0 handle: legal initial epoch, valid handle, accepted by try_write.
    const auto h0_result = kernel.handle_of(slot);
    Check(h0_result.has_value() && h0_result->has_value(), "handle_of after bind");
    if (!h0_result.has_value())
    {
        return;
    }
    const std::optional<EntityHandle>& h0_token = *h0_result;
    if (!h0_token.has_value())
    {
        return;
    }
    const EntityHandle h0 = *h0_token;
    Check(h0.slot == slot && h0.generation.value() == 1u && h0.epoch == Epoch::FromValue(0),
          "epoch-0 handle issued");
    Check(kernel.valid_handle(h0), "epoch-0 handle is valid");
    Check(kernel.try_write(plugin, generation, h0, SmallOp{2}).has_value(),
          "epoch-0 handle accepted by try_write");
    Check(kernel.memory().value == 2, "epoch-0 handle wrote memory");

    auto session = kernel.session(plugin);
    Check(session.has_value(), "session view");
    if (session.has_value())
    {
        Check(session->active == generation && session->sess_gen == generation,
              "session active/sess_gen values");
        Check(session->last_writer == generation, "session last_writer set");
        Check(session->resources.at(0).generation == generation, "resource generation value");
        Check(session->draining.empty() && session->dead.empty(), "session sets empty");
    }
    auto handle_view = kernel.snapshot();
    Check(handle_view.handles.at(0).live && handle_view.handles.at(0).generation ==
              EntityGeneration::Valid(1),
          "bound handle view generation");
    Check(!handle_view.handles.at(1).generation.has_value(), "unbound handle still nullopt");

    const auto ticket = kernel.submit(plugin, generation, h0, job);
    Check(ticket.has_value(), "submit with epoch-0 handle");
    if (!ticket.has_value())
    {
        return;
    }
    auto pending_job = kernel.job(job);
    Check(pending_job.has_value(), "job view pending");
    if (pending_job.has_value())
    {
        Check(pending_job->owner_gen == generation, "job.owner_gen value");
        Check(pending_job->owner_handle == std::optional<EntityHandle>{h0}, "job.owner_handle value");
        Check(pending_job->ticket == std::optional<JobTicket>{*ticket}, "job.ticket value");
        Check(!pending_job->confirmed_ticket.has_value(), "pending job confirmed nullopt");
        Check(!pending_job->payload.has_value(), "pending job payload nullopt");
    }

    Check(kernel.complete(job, *ticket, SmallOp{5}).has_value(), "complete");
    auto done_job = kernel.job(job);
    Check(done_job.has_value(), "job view done");
    if (done_job.has_value())
    {
        Check(done_job->payload == std::optional<SmallOp>{SmallOp{5}}, "done job payload");
        Check(done_job->confirmed_ticket == std::optional<JobTicket>{*ticket},
              "done job confirmed_ticket");
    }
    Check(kernel.try_commit(plugin, generation, job).has_value(), "try_commit");
    Check(kernel.memory().value == 7, "commit applied payload");

    const Snapshot committed = kernel.snapshot();
    Check(committed.last_commit.has_value(), "last_commit present");
    if (committed.last_commit.has_value())
    {
        Check(committed.last_commit->plugin == plugin &&
                  committed.last_commit->generation == generation &&
                  committed.last_commit->handle == h0,
              "commit record fields");
    }
    Check(committed.handle_last_write == std::optional<EntityHandle>{h0}, "handle_last_write");
    Check(committed.sessions.at(0).last_writer == generation, "last_writer after commit");
    Check(committed.jobs.at(0).state == JobState::Idle, "job idle after commit");
    Check(committed.jobs.at(0).ticket == std::optional<JobTicket>{*ticket},
          "job ticket high-water retained");
    Check(!committed.jobs.at(0).owner_gen.has_value(), "idle job owner_gen nullopt");
    Check(!committed.jobs.at(0).owner_handle.has_value(), "idle job owner_handle nullopt");
    Check(!committed.jobs.at(0).confirmed_ticket.has_value(),
          "idle job confirmed_ticket nullopt");
    Check(!committed.jobs.at(0).payload.has_value(), "idle job payload nullopt");

    // new_epoch(): epoch() is still a non-optional Epoch; old handle rejected.
    Check(kernel.new_epoch().has_value(), "new_epoch");
    Check(kernel.epoch() == Epoch::FromValue(1), "epoch() after new_epoch");
    Check(kernel.snapshot().epoch == Epoch::FromValue(1), "snapshot epoch after new_epoch");
    Check(!kernel.valid_handle(h0), "old epoch handle invalid");
    const auto rotated_result = kernel.handle_of(slot);
    Check(rotated_result.has_value() && rotated_result->has_value(), "rotated handle_of");
    if (rotated_result.has_value())
    {
        const std::optional<EntityHandle>& rotated_token = *rotated_result;
        if (rotated_token.has_value())
        {
            const EntityHandle rotated = *rotated_token;
            Check(rotated.generation == h0.generation &&
                      rotated.epoch == Epoch::FromValue(1),
                  "rotated handle epoch");
            Check(kernel.valid_handle(rotated), "rotated handle valid");
        }
    }

    // Detach keeps the issued generation in the view; a never-bound slot stays
    // ok(nullopt) for handle_of.
    Check(kernel.detach_handle(slot, EntityGeneration::Valid(1)).has_value(), "detach_handle");
    const auto dead_view = kernel.snapshot();
    Check(!dead_view.handles.at(0).live &&
              dead_view.handles.at(0).generation == EntityGeneration::Valid(1),
          "dead handle view retains generation");
    const auto dead_handle = kernel.handle_of(slot);
    Check(dead_handle.has_value() && dead_handle->has_value(), "dead slot still returns token");
    if (dead_handle.has_value())
    {
        const std::optional<EntityHandle>& dead_token = *dead_handle;
        if (dead_token.has_value())
        {
            Check(!kernel.valid_handle(*dead_token), "dead slot token is invalid");
        }
    }
    const auto still_absent = kernel.handle_of(never_bound);
    Check(still_absent.has_value() && !still_absent->has_value(),
          "never-bound slot stays ok(nullopt)");

    // Detach session: active becomes nullopt, draining holds the generation.
    Check(kernel.detach_session(plugin, generation).has_value(), "detach_session");
    auto draining = kernel.session(plugin);
    Check(draining.has_value(), "session view after detach");
    if (draining.has_value())
    {
        Check(!draining->active.has_value(), "detached session active nullopt");
        Check(draining->sess_gen == generation, "detached session sess_gen retained");
        Check(!draining->last_writer.has_value(), "detached session last_writer nullopt");
        Check(!draining->resources.at(0).generation.has_value(),
              "detached session resource released");
        Check(draining->draining == std::vector<SessionGeneration>{generation},
              "detached session draining set");
    }
    Check(kernel.self_check(), "kernel invariants");
}

void TestEntityRefException()
{
    const EntityRef world{};
    Check(world.index == 0u && world.serial == 0u, "EntityRef zero value is legal");
    const EntityRef other{0u, 1u};
    Check(world != other && world == EntityRef{}, "EntityRef comparison");
    const EntityRef copied = world;
    Check(copied == world, "EntityRef copy");
}

// Test-only forge of a raw zero id (normal construction cannot produce it).
template <typename Id>
[[nodiscard]] Id ForgedZero() noexcept
{
    using Rep = typename Id::rep_type;
    return std::bit_cast<Id>(Rep{0});
}

// The kernel/entry runtime zero checks were kept as defensive guards even
// though the strong types make zero unreachable through normal construction.
// Forged raw values (bit_cast) prove those branches still reject.
void TestDefensiveRuntimeZeroChecks()
{
    ProtocolConfig config;
    auto check_layout_rejected = [&config](ProtocolLayout layout, std::string_view needle,
                                           const char *what) {
        auto made = MakeProtocolKernel<SmallMemory, SmallOp>(config, std::move(layout),
                                                             SmallMemory{}, SmallCommit{});
        Check(!made.has_value(), what);
        if (!made.has_value())
        {
            Check(made.error().kind == ErrorKind::InvalidArgument, what);
            CheckContains(made.error().message, needle, what);
        }
    };

    const PluginId plugin = PluginId::Valid(1);
    const JobId job = JobId::Valid(1);
    check_layout_rejected(ProtocolLayout{{ForgedZero<PluginId>()}, {}, {}, {}},
                          "layout contains plugin id 0 (reserved)", "forged zero plugin id");
    check_layout_rejected(
        ProtocolLayout{{plugin}, {ForgedZero<ResourceSlotId>()}, {}, {}},
        "layout contains resource slot id 0 (reserved)", "forged zero resource slot id");
    check_layout_rejected(
        ProtocolLayout{{plugin}, {}, {ForgedZero<EntitySlotId>()}, {}},
        "layout contains entity slot id 0 (reserved)", "forged zero entity slot id");
    check_layout_rejected(
        ProtocolLayout{{plugin}, {}, {}, {JobBinding{ForgedZero<JobId>(), plugin}}},
        "layout contains job id 0 (reserved)", "forged zero job id");
    check_layout_rejected(
        ProtocolLayout{{plugin}, {}, {}, {JobBinding{job, ForgedZero<PluginId>()}}},
        "job layout references an unregistered plugin id",
        "forged zero job-binding plugin id");

    ProtocolLayout valid_layout{{plugin}, {}, {EntitySlotId::Valid(1)},
                                {JobBinding{job, plugin}}};
    auto made = MakeProtocolKernel<SmallMemory, SmallOp>(config, std::move(valid_layout),
                                                         SmallMemory{}, SmallCommit{});
    Check(made.has_value(), "valid forged-check kernel");
    if (made.has_value())
    {
        const EntityHandle forged_handle{ForgedZero<EntitySlotId>(),
                                         ForgedZero<EntityGeneration>(), Epoch::FromValue(0)};
        Check(!made->valid_handle(forged_handle), "forged zero handle is invalid");
        const auto forged_session = made->attach(ForgedZero<PluginId>());
        Check(!forged_session.has_value() &&
                  forged_session.error().kind == ErrorKind::InvalidArgument,
              "forged zero plugin id is unknown");
        const auto forged_slot = made->bind_handle(ForgedZero<EntitySlotId>());
        Check(!forged_slot.has_value() &&
                  forged_slot.error().kind == ErrorKind::InvalidArgument,
              "forged zero entity slot id is unknown");
        Check(!made->has_plugin(ForgedZero<PluginId>()), "forged zero plugin not inserted");
    }
}

} // namespace

int main()
{
    TestStrongIds();
    TestCompositeValues();
    TestBuildId();
    TestPaths();
    TestProtocolViews();
    TestEntityRefException();
    TestDefensiveRuntimeZeroChecks();

    if (g_Failures != 0)
    {
        std::printf("%d failure(s)\n", g_Failures);
        return 1;
    }
    std::printf("strong type tests passed\n");
    return 0;
}
