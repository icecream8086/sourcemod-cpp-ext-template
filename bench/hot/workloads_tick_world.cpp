#include "workloads_tick_world.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "fake_provider.h"
#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"
#include "template_ext/hot_world.h"
#include "template_ext/protocol.h"
#include "template_ext/protocol_types.h"

namespace p4bench
{
namespace
{

using template_ext::BasicProtocolKernel;
using template_ext::EntityHandle;
using template_ext::EntitySlotId;
using template_ext::Epoch;
using template_ext::EventKind;
using template_ext::HotColumn;
using template_ext::HotCommand;
using template_ext::HotCommandSink;
using template_ext::HotOpcode;
using template_ext::HotPhase;
using template_ext::HotStatus;
using template_ext::HotTickArena;
using template_ext::HotTickContext;
using template_ext::HotTickReport;
using template_ext::HotTimerAddResult;
using template_ext::HotView;
using template_ext::HotWorld;
using template_ext::HotWorldConfig;
using template_ext::HookPointId;
using template_ext::HookToken;
using template_ext::IngressCapability;
using template_ext::IngressDecision;
using template_ext::IngressEvent;
using template_ext::IngressHandler;
using template_ext::IngressHandlerRef;
using template_ext::IngressInstallLease;
using template_ext::IngressInstallRequest;
using template_ext::IngressMode;
using template_ext::IngressRuntime;
using template_ext::IngressStatus;
using template_ext::IngressSubscription;
using template_ext::IngressVerdict;
using template_ext::JobId;
using template_ext::PluginId;
using template_ext::ProtocolConfig;
using template_ext::ProtocolLayout;
using template_ext::Result;
using template_ext::ResourceSlotId;
using template_ext::SessionGeneration;
using template_ext::SlotMeta;
using template_ext::ingress_detail::IngressRuntimeDependencies;
using template_ext::ingress_detail::MakeIngressRuntime;
using template_ext::test::FakeIngressProvider;
using template_ext::test::FakeProviderState;

constexpr std::uint32_t kWorldEventKind = 101;
constexpr std::uint64_t kTickNanos = 10'000'000ULL;
constexpr std::uint64_t kArenaPerTickBytes = 64ULL;

struct WorldCommand
{
    std::uint32_t row = 0;
    std::uint32_t add = 0;
};
static_assert(sizeof(WorldCommand) == 8, "WorldCommand must stay 8 bytes");

// 4096-byte protocol world-state proxy used only by legacy_shape.
struct WorldState
{
    std::array<std::uint64_t, 512> words{};
};
static_assert(sizeof(WorldState) == 4096, "WorldState proxy must be 4096 bytes");
static_assert(std::is_nothrow_move_constructible_v<WorldState> &&
                  std::is_nothrow_move_assignable_v<WorldState>,
              "WorldState must be nothrow movable");

struct WorldOp
{
    std::uint64_t add = 1;
};

struct WorldCommit
{
    // noinline prevents the optimizer from eliding the full 4096-byte copy
    // (only words[0] changes, but the workload must pay for the copy-commit).
#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    [[nodiscard]] WorldState operator()(const WorldOp& op,
                                        const WorldState& state) const noexcept
    {
        WorldState next = state;
        next.words[0] += op.add;
        return next;
    }
};

using WorldKernel = BasicProtocolKernel<WorldState, WorldOp, WorldCommit>;

[[nodiscard]] std::uint64_t SaturatingAdd(std::uint64_t value, std::uint64_t add) noexcept
{
    if (value > std::numeric_limits<std::uint64_t>::max() - add)
    {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return value + add;
}

void SetupWorldColumns(std::uint32_t players, std::uint32_t entities, std::uint64_t seed,
                       std::vector<std::uint32_t>& flags, std::vector<std::int32_t>& health,
                       std::vector<std::uint64_t>& damage,
                       std::vector<WorldCommand>& commands)
{
    const std::size_t rows = static_cast<std::size_t>(players) +
                             static_cast<std::size_t>(entities);
    std::mt19937_64 rng(seed);
    flags.resize(rows);
    health.resize(rows);
    damage.assign(rows, 0ULL);
    commands.resize(rows);
    for (std::size_t row = 0; row < rows; ++row)
    {
        flags[row] = static_cast<std::uint32_t>(rng() & 0x0FU);
        health[row] = static_cast<std::int32_t>(rng() % 201ULL);
        commands[row] = WorldCommand{static_cast<std::uint32_t>(row), 1U};
    }
}

// ---------------------------------------------------------------------------
// reference_floor: benchmark-local hand-written dense columns, no protocol
// and no ingress dependency. This is an idealized lower-bound reference, not
// a production baseline.
// ---------------------------------------------------------------------------

struct ReferenceWorld
{
    std::uint32_t players = 0;
    std::uint32_t entities = 0;
    std::uint32_t handlers = 0;
    std::uint32_t rows = 0;
    std::vector<std::uint32_t> flags;
    std::vector<std::int32_t> health;
    std::vector<std::uint64_t> damage;
    std::vector<WorldCommand> commands;
    std::uint64_t sink = 0;
    std::uint64_t handler_calls = 0;
    std::uint64_t tick = 0;
    std::uint64_t game_time = 0;
    std::uint64_t arena_allocations = 0;

    void Tick()
    {
        // Step 1: P synchronous Observe events, H handlers each. Each
        // handler reads Flags and Health for its player row and branches.
        for (std::uint32_t row = 0; row < players; ++row)
        {
            for (std::uint32_t handler = 0; handler < handlers; ++handler)
            {
                ++handler_calls;
                const std::uint32_t flag = flags[row];
                const std::int32_t hp = health[row];
                if ((flag & 1U) != 0U && hp > 0)
                {
                    sink += static_cast<std::uint64_t>(flag) +
                            static_cast<std::uint64_t>(hp);
                }
            }
        }
        // Step 2: collect one command per live row, then apply in row order.
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            commands[row].row = row;
            commands[row].add = 1U;
        }
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            const WorldCommand& command = commands[row];
            damage[command.row] =
                SaturatingAdd(damage[command.row], static_cast<std::uint64_t>(command.add));
        }
        // Step 3: traverse all live rows and read Flags + DamageTaken.
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            sink += static_cast<std::uint64_t>(flags[row]) + damage[row];
        }
        // Step 4: equivalent no-op arena record + logical game time.
        ++arena_allocations;
        ++tick;
        game_time += kTickNanos;
    }
};

// ---------------------------------------------------------------------------
// legacy_shape: IngressRuntime per-event EmitEvent +
// BasicProtocolKernel try_write on a 4096-byte state proxy per row + ordinary
// reference traversal. Proxy baseline, not an end-to-end production path.
// ---------------------------------------------------------------------------

class WorldObserveHandler final : public IngressHandler
{
public:
    WorldObserveHandler(const std::vector<std::uint32_t>* flags,
                        const std::vector<std::int32_t>* health, std::uint64_t* sink,
                        std::uint64_t* calls) noexcept
        : flags_(flags), health_(health), sink_(sink), calls_(calls)
    {
    }

    IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++(*calls_);
        const std::size_t row = static_cast<std::size_t>(event.args[0]);
        if (row >= flags_->size())
        {
            return IngressVerdict{IngressDecision::Ignore, 0};
        }
        const std::uint32_t flag = (*flags_)[row];
        const std::int32_t hp = (*health_)[row];
        if ((flag & 1U) != 0U && hp > 0)
        {
            *sink_ += static_cast<std::uint64_t>(flag) + static_cast<std::uint64_t>(hp);
        }
        return IngressVerdict{IngressDecision::Ignore, 0};
    }

private:
    const std::vector<std::uint32_t>* flags_ = nullptr;
    const std::vector<std::int32_t>* health_ = nullptr;
    std::uint64_t* sink_ = nullptr;
    std::uint64_t* calls_ = nullptr;
};

struct LegacyWorld
{
    std::uint32_t players = 0;
    std::uint32_t entities = 0;
    std::uint32_t handlers = 0;
    std::uint32_t rows = 0;
    std::vector<std::uint32_t> flags;
    std::vector<std::int32_t> health;
    std::vector<std::uint64_t> damage;
    std::vector<WorldCommand> commands;
    std::vector<EntityHandle> handles;
    std::unique_ptr<WorldKernel> kernel;
    std::uint64_t sink = 0;
    std::uint64_t handler_calls = 0;
    std::uint64_t tick = 0;
    std::uint64_t game_time = 0;
    std::uint64_t arena_allocations = 0;

    // Ingress runtime members: destroyed before the arrays/handlers they point
    // at (handlers only hold raw pointers to the vectors above).
    std::shared_ptr<FakeProviderState> state;
    std::vector<std::unique_ptr<WorldObserveHandler>> observe_handlers;
    FakeIngressProvider* provider = nullptr;
    std::unique_ptr<IngressRuntime> runtime;
    std::optional<IngressInstallLease> install_lease;
    std::vector<IngressSubscription> subscriptions;
    std::optional<HookToken> token;
    std::optional<IngressCapability> capability;
    std::vector<IngressEvent> events;
    ProtocolLayout layout;
    SessionGeneration session = SessionGeneration::Valid(1);

    ~LegacyWorld()
    {
        subscriptions.clear();
        install_lease.reset();
        runtime.reset();
        observe_handlers.clear();
    }

    void Tick()
    {
        // Step 1: P synchronous Observe events through IngressRuntime.
        for (auto& event : events)
        {
            (void)runtime->EmitEvent(event);
        }
        // Step 2: collect one command per live row, then apply in row order
        // through BasicProtocolKernel::try_write (copy-commit of the
        // 4096-byte world-state proxy).
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            commands[row].row = row;
            commands[row].add = 1U;
        }
        const WorldOp op{1};
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            const WorldCommand& command = commands[row];
            (void)kernel->try_write(PluginId::Valid(1), session, handles[command.row], op);
        }
        // Step 3: ordinary reference traversal of the reference columns.
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            sink += static_cast<std::uint64_t>(flags[row]) + damage[row];
        }
        // Step 4: equivalent no-op arena record + logical game time.
        ++arena_allocations;
        ++tick;
        game_time += kTickNanos;
    }
};

[[nodiscard]] ProtocolConfig MakeWorldProtocolConfig()
{
    ProtocolConfig config{};
    config.allow_overlap = false;
    config.enable_direct_write = true;
    config.max_sess_gen = 1'000'000;
    config.max_slot_gen = 1'000'000;
    config.max_epoch = 1'000;
    config.max_ticket = 1'000'000;
    return config;
}

[[nodiscard]] ProtocolLayout MakeWorldLayout(std::uint32_t rows, std::uint32_t* slot_ids_ok)
{
    ProtocolLayout layout;
    layout.plugins.push_back(PluginId::Valid(1));
    layout.resources.push_back(ResourceSlotId::Valid(1));
    layout.entity_slots.reserve(rows);
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        layout.entity_slots.push_back(EntitySlotId::Valid(row + 1U));
    }
    if (slot_ids_ok != nullptr)
    {
        *slot_ids_ok = static_cast<std::uint32_t>(layout.entity_slots.size());
    }
    return layout;
}

[[nodiscard]] bool SetupLegacyWorld(std::uint32_t players, std::uint32_t entities,
                                    std::uint32_t handlers, std::uint64_t seed,
                                    std::unique_ptr<LegacyWorld>& world, std::string& error)
{
    world = std::make_unique<LegacyWorld>();
    LegacyWorld& w = *world;
    w.players = players;
    w.entities = entities;
    w.handlers = handlers;
    w.rows = players + entities;
    SetupWorldColumns(players, entities, seed, w.flags, w.health, w.damage, w.commands);

    std::uint32_t laid_out_slots = 0;
    w.layout = MakeWorldLayout(w.rows, &laid_out_slots);
    if (laid_out_slots != w.rows)
    {
        error = "world layout slot count mismatch";
        return false;
    }
    auto kernel_result = template_ext::MakeProtocolKernel<WorldState, WorldOp>(
        MakeWorldProtocolConfig(), w.layout, WorldState{}, WorldCommit{});
    if (!kernel_result)
    {
        error = "world protocol kernel Create failed: " + kernel_result.error().message;
        return false;
    }
    w.kernel = std::make_unique<WorldKernel>(std::move(*kernel_result));
    const auto session_result = w.kernel->attach(PluginId::Valid(1));
    if (!session_result)
    {
        error = "world protocol attach failed: " + session_result.error().message;
        return false;
    }
    w.session = *session_result;
    w.handles.reserve(w.rows);
    for (std::uint32_t row = 0; row < w.rows; ++row)
    {
        const EntitySlotId slot = EntitySlotId::Valid(row + 1U);
        const auto bound = w.kernel->bind_handle(slot);
        if (!bound)
        {
            error = "world bind_handle failed: " + bound.error().message;
            return false;
        }
        const auto handle = w.kernel->handle_of(slot);
        if (!handle || !*handle)
        {
            error = "world handle_of failed after bind_handle";
            return false;
        }
        w.handles.push_back(**handle);
    }

    // Ingress runtime setup (capability kind=101, Observe, synchronous=true).
    w.capability.emplace(IngressCapability{EventKind::Valid(kWorldEventKind),
                                           IngressMode::Observe, true});
    w.state = std::make_shared<FakeProviderState>();
    w.state->status = template_ext::IngressStatus{true, true, "tick_world fake provider ready"};
    w.state->capabilities = {*w.capability};
    auto provider = std::make_unique<FakeIngressProvider>(w.state);
    w.provider = provider.get();
    IngressRuntimeDependencies dependencies;
    dependencies.config.queue_capacity = 64;
    dependencies.providers.push_back(std::move(provider));
    w.runtime = MakeIngressRuntime(std::move(dependencies));

    w.observe_handlers.reserve(handlers);
    for (std::uint32_t index = 0; index < handlers; ++index)
    {
        w.observe_handlers.push_back(std::make_unique<WorldObserveHandler>(
            &w.flags, &w.health, &w.sink, &w.handler_calls));
    }
    const IngressCapability capability = *w.capability;
    IngressInstallRequest request{HookPointId::Valid(1), SessionGeneration::Valid(1),
                                  std::span<const IngressCapability>(&capability, 1), nullptr};
    auto install = w.runtime->Install(request);
    if (!install)
    {
        error = "world ingress Install failed: " + install.error().message;
        return false;
    }
    w.install_lease.emplace(std::move(*install));
    const std::optional<HookToken> token = w.install_lease->Token();
    if (!token)
    {
        error = "world ingress install lease has no token";
        return false;
    }
    w.token = *token;
    w.subscriptions.reserve(handlers);
    for (auto& handler : w.observe_handlers)
    {
        auto subscription = w.runtime->Subscribe(*token, *w.capability, handler.get());
        if (!subscription)
        {
            error = "world ingress Subscribe failed: " + subscription.error().message;
            return false;
        }
        w.subscriptions.push_back(std::move(*subscription));
    }
    if (w.runtime->SubscriberCount(HookPointId::Valid(1)) != handlers)
    {
        error = "world ingress subscriber count mismatch";
        return false;
    }
    w.events.reserve(players);
    for (std::uint32_t player = 0; player < players; ++player)
    {
        IngressEvent event{*token, EventKind::Valid(kWorldEventKind), IngressMode::Observe};
        event.arg_count = 1;
        event.args = {static_cast<std::uint64_t>(player), 0ULL, 0ULL, 0ULL};
        event.data_size = 0;
        w.events.push_back(event);
    }
    return true;
}

[[nodiscard]] std::string TickParamsJson(std::uint32_t players, std::uint32_t entities,
                                         std::uint32_t handlers, const char* mode,
                                         std::uint64_t seed, std::uint64_t warmup_ticks,
                                         int samples, std::uint64_t rows)
{
    std::string out = "{\"P\":";
    out += std::to_string(players);
    out += ",\"E\":";
    out += std::to_string(entities);
    out += ",\"H\":";
    out += std::to_string(handlers);
    out += ",\"rows\":";
    out += std::to_string(rows);
    out += ",\"mode\":\"";
    out += mode;
    out += "\",\"warmup_ticks\":";
    out += std::to_string(warmup_ticks);
    out += ",\"samples_ticks\":";
    out += std::to_string(samples);
    out += ",\"seed\":";
    out += std::to_string(seed);
    out += ",\"tick_ns\":";
    out += std::to_string(kTickNanos);
    out += ",\"arena_bytes_per_tick\":";
    out += std::to_string(kArenaPerTickBytes);
    out += ",\"event_kind\":";
    out += std::to_string(kWorldEventKind);
    out += ",\"world_hot\":\"available\"}";
    return out;
}

[[nodiscard]] ConfigResult RunReferenceConfig(const BenchContext& context, std::uint32_t players,
                                              std::uint32_t entities, std::uint32_t handlers)
{
    ConfigResult result;
    result.workload = "tick_world";
    result.config_id = "reference_floor_P" + std::to_string(players) + "_E" +
                       std::to_string(entities) + "_H" + std::to_string(handlers);
    result.unit = "tick";
    result.workload_id = static_cast<std::uint32_t>(WorkloadId::TickWorld);
    result.seed = context.options.seed_base + result.workload_id;
    const std::uint64_t warmup_ticks = context.options.smoke ? 3ULL : 100ULL;

    ReferenceWorld world;
    world.players = players;
    world.entities = entities;
    world.handlers = handlers;
    world.rows = players + entities;
    SetupWorldColumns(players, entities, result.seed, world.flags, world.health, world.damage,
                      world.commands);

    MeasureSamples(context, warmup_ticks, 1ULL, result, [&]() { world.Tick(); });

    const std::uint64_t total_ticks =
        warmup_ticks + static_cast<std::uint64_t>(context.options.samples);
    bool ok = true;
    std::string detail;
    if (world.tick != total_ticks || world.game_time != total_ticks * kTickNanos ||
        world.arena_allocations != total_ticks)
    {
        ok = false;
        detail += "tick/game_time/arena counters mismatch; ";
    }
    const std::uint64_t expected_handler_calls =
        total_ticks * static_cast<std::uint64_t>(players) * static_cast<std::uint64_t>(handlers);
    if (world.handler_calls != expected_handler_calls)
    {
        ok = false;
        detail += "handler_calls=" + std::to_string(world.handler_calls) +
                  " expected=" + std::to_string(expected_handler_calls) + "; ";
    }
    for (std::uint32_t row = 0; row < world.rows; ++row)
    {
        if (world.damage[row] != total_ticks)
        {
            ok = false;
            detail += "damage row mismatch; ";
            break;
        }
    }
    if (result.alloc_count_total != 0 || result.alloc_bytes_total != 0)
    {
        ok = false;
        detail += "nonzero allocation in timed region: " +
                  std::to_string(result.alloc_count_total) + "/" +
                  std::to_string(result.alloc_bytes_total) + "; ";
    }
    if (ok)
    {
        detail = "ticks=" + std::to_string(total_ticks) +
                 " handler_calls=" + std::to_string(world.handler_calls) +
                 " damage_all_equal_ticks=true alloc=0 sink=" +
                 std::to_string(world.sink);
    }
    result.validation_ok = ok;
    result.validation_detail = detail;

    const std::uint64_t rows = world.rows;
    result.params_json = TickParamsJson(players, entities, handlers, "reference_floor",
                                        result.seed, warmup_ticks, context.options.samples,
                                        rows);
    result.working_set_bytes = rows * (sizeof(std::uint32_t) + sizeof(std::int32_t) +
                                       sizeof(std::uint64_t)) +
                               rows * sizeof(WorldCommand) + kArenaPerTickBytes;
    result.stream_bytes_per_unit =
        rows * (sizeof(std::uint32_t) + sizeof(std::uint64_t)) +
        static_cast<std::uint64_t>(players) * handlers * 8ULL +
        rows * sizeof(WorldCommand);
    result.extra_metrics.emplace_back("rows", std::to_string(rows));
    result.extra_metrics.emplace_back("ticks_total", std::to_string(total_ticks));
    result.extra_metrics.emplace_back("handler_calls", std::to_string(world.handler_calls));
    result.extra_metrics.emplace_back("world_sink", std::to_string(world.sink));
    result.extra_metrics.emplace_back("arena_allocations",
                                      std::to_string(world.arena_allocations));
    result.extra_metrics.emplace_back("copy_bytes_per_tick_estimate", "0");
    result.extra_metrics.emplace_back(
        "working_set_formula",
        "\"rows*(uint32 Flags + int32 Health + uint64 DamageTaken) + rows*8 old "
        "WorldCommandDraft + 64B arena; harness formula, not hardware\"");
    result.note = "Reference floor: hand-written dense array columns in bench; no protocol/"
                  "ingress dependency; NOT a production baseline.";
    return result;
}

[[nodiscard]] ConfigResult RunLegacyConfig(const BenchContext& context, std::uint32_t players,
                                           std::uint32_t entities, std::uint32_t handlers)
{
    ConfigResult result;
    result.workload = "tick_world";
    result.config_id = "legacy_shape_P" + std::to_string(players) + "_E" +
                       std::to_string(entities) + "_H" + std::to_string(handlers);
    result.unit = "tick";
    result.workload_id = static_cast<std::uint32_t>(WorkloadId::TickWorld);
    result.seed = context.options.seed_base + result.workload_id;
    const std::uint64_t warmup_ticks = context.options.smoke ? 3ULL : 100ULL;

    std::unique_ptr<LegacyWorld> world;
    std::string error;
    if (!SetupLegacyWorld(players, entities, handlers, result.seed, world, error))
    {
        result.validation_ok = false;
        result.validation_detail = "fixture setup failed: " + error;
        return result;
    }
    MeasureSamples(context, warmup_ticks, 1ULL, result, [&]() { world->Tick(); });

    const std::uint64_t total_ticks =
        warmup_ticks + static_cast<std::uint64_t>(context.options.samples);
    bool ok = true;
    std::string detail;
    if (world->tick != total_ticks || world->game_time != total_ticks * kTickNanos ||
        world->arena_allocations != total_ticks)
    {
        ok = false;
        detail += "tick/game_time/arena counters mismatch; ";
    }
    const std::uint64_t expected_handler_calls =
        total_ticks * static_cast<std::uint64_t>(players) * static_cast<std::uint64_t>(handlers);
    if (world->handler_calls != expected_handler_calls)
    {
        ok = false;
        detail += "handler_calls=" + std::to_string(world->handler_calls) +
                  " expected=" + std::to_string(expected_handler_calls) + "; ";
    }
    const std::uint64_t expected_commits =
        total_ticks * static_cast<std::uint64_t>(world->rows);
    if (world->kernel->memory().words[0] != expected_commits)
    {
        ok = false;
        detail += "protocol_words0=" + std::to_string(world->kernel->memory().words[0]) +
                  " expected=" + std::to_string(expected_commits) + "; ";
    }
    for (std::size_t word = 1;
         word < world->kernel->memory().words.size(); ++word)
    {
        if (world->kernel->memory().words[word] != 0)
        {
            ok = false;
            detail += "unexpected non-zero world state word; ";
            break;
        }
    }
    const auto invariants = world->kernel->check_invariants();
    if (!invariants)
    {
        ok = false;
        detail += "check_invariants failed: " + invariants.error().message + "; ";
    }
    if (result.alloc_count_total != 0 || result.alloc_bytes_total != 0)
    {
        ok = false;
        detail += "nonzero allocation in timed region: " +
                  std::to_string(result.alloc_count_total) + "/" +
                  std::to_string(result.alloc_bytes_total) + "; ";
    }
    if (ok)
    {
        detail = "ticks=" + std::to_string(total_ticks) +
                 " handler_calls=" + std::to_string(world->handler_calls) +
                 " protocol_words0=" + std::to_string(expected_commits) +
                 " invariants=ok alloc=0 sink=" + std::to_string(world->sink);
    }
    result.validation_ok = ok;
    result.validation_detail = detail;

    const std::uint64_t rows = world->rows;
    result.params_json = TickParamsJson(players, entities, handlers, "legacy_shape",
                                        result.seed, warmup_ticks, context.options.samples,
                                        rows);
    const std::uint64_t columns_bytes =
        rows * (sizeof(std::uint32_t) + sizeof(std::int32_t) + sizeof(std::uint64_t));
    const std::uint64_t handle_bytes = rows * sizeof(EntityHandle);
    const std::uint64_t proxy_bytes = 2ULL * sizeof(WorldState);
    result.working_set_bytes =
        columns_bytes + handle_bytes + proxy_bytes + rows * sizeof(WorldCommand) +
        kArenaPerTickBytes;
    const std::uint64_t copy_bytes_per_tick = rows * 2ULL * sizeof(WorldState);
    result.stream_bytes_per_unit =
        rows * (sizeof(std::uint32_t) + sizeof(std::uint64_t)) +
        static_cast<std::uint64_t>(players) * handlers * 8ULL + copy_bytes_per_tick +
        static_cast<std::uint64_t>(players) * sizeof(IngressEvent);
    result.extra_metrics.emplace_back("rows", std::to_string(rows));
    result.extra_metrics.emplace_back("ticks_total", std::to_string(total_ticks));
    result.extra_metrics.emplace_back("handler_calls", std::to_string(world->handler_calls));
    result.extra_metrics.emplace_back("world_sink", std::to_string(world->sink));
    result.extra_metrics.emplace_back("arena_allocations",
                                      std::to_string(world->arena_allocations));
    result.extra_metrics.emplace_back("entity_handle_bytes",
                                      std::to_string(sizeof(EntityHandle)));
    result.extra_metrics.emplace_back("protocol_state_proxy_bytes",
                                      std::to_string(sizeof(WorldState)));
    result.extra_metrics.emplace_back("copy_bytes_per_tick_estimate",
                                      std::to_string(copy_bytes_per_tick));
    result.extra_metrics.emplace_back(
        "working_set_formula",
        "\"reference columns + rows*sizeof(EntityHandle) + 2*4096B protocol proxy + "
        "rows*8 old WorldCommandDraft + 64B arena; harness formula, not hardware\"");
    result.note = "Legacy shape proxy: existing IngressRuntime per-event EmitEvent + "
                  "BasicProtocolKernel try_write on a 4096B state proxy per row + ordinary "
                  "reference traversal; NOT an end-to-end production path.";
    return result;
}

// ---------------------------------------------------------------------------
// world_hot: production template_hot pipeline driven through the public
// HotWorld facade. Seed values are written through production commands during
// two unmeasured setup ticks (no direct column writes), then each measured
// tick runs:
//   1. P synchronous Observe events through IngressRuntime to H
//      IngressHandlerRef handlers that read player Flags/Health via HotView;
//   2. BeginTick -> ApplyCommands (stable row sort, validation, writes,
//      optional 32 rearming timers) -> RunObservers (S2 aggregate observer
//      reads 4 columns, pushes AddDamageTaken(row,1) for every live row and
//      allocates 64B from the arena) -> EndTick.
// The timed region includes ingress dispatch and the whole hot tick.
// ---------------------------------------------------------------------------

struct WorldHotObserverContext
{
    HotWorld* world = nullptr;
    std::uint64_t checksum = 0;
    std::uint32_t calls = 0;
    std::uint32_t push_failures = 0;
    bool arena_ok = true;
};

void WorldHotObserver(void* context, const HotView& view,
                      HotCommandSink& sink, HotTickArena& arena) noexcept
{
    WorldHotObserverContext& ctx =
        *static_cast<WorldHotObserverContext*>(context);
    ++ctx.calls;
    const std::span<const std::uint32_t> flags =
        view.Column<std::uint32_t>(HotColumn::Flags);
    const std::span<const std::int32_t> health =
        view.Column<std::int32_t>(HotColumn::Health);
    const std::span<const std::uint64_t> taken =
        view.Column<std::uint64_t>(HotColumn::DamageTaken);
    const std::span<const std::uint32_t> last =
        view.Column<std::uint32_t>(HotColumn::LastEventTick);
    std::uint64_t checksum = 0;
    const std::uint64_t epoch = view.CurrentEpoch().value();
    for (std::uint32_t row = 0; row < view.RowCount(); ++row)
    {
        if (!view.Live(row))
        {
            continue;
        }
        checksum += static_cast<std::uint64_t>(flags[row]);
        checksum += static_cast<std::uint64_t>(
            static_cast<std::int64_t>(health[row]));
        checksum += taken[row];
        checksum += static_cast<std::uint64_t>(last[row]);
        HotCommand command{};
        command.expected_generation = view.Generation(row);
        command.expected_epoch = epoch;
        command.a = 1;
        command.row = row;
        command.opcode = HotOpcode::AddDamageTaken;
        if (!sink.Push(command))
        {
            ++ctx.push_failures;
        }
    }
    ctx.checksum = checksum;
    if (arena.Alloc(64, 8).size() != 64)
    {
        ctx.arena_ok = false;
    }
}

struct WorldHotTimerContext
{
    HotWorld* world = nullptr;
    std::uint64_t sink = 0;
    std::uint32_t calls = 0;
    std::uint32_t rearm_failures = 0;
};

void WorldHotTimer(void* context, std::uint64_t payload, const HotView& view,
                   HotCommandSink& /*sink*/, HotTickArena& /*arena*/) noexcept
{
    WorldHotTimerContext& ctx =
        *static_cast<WorldHotTimerContext*>(context);
    ++ctx.calls;
    const std::span<const std::uint32_t> flags =
        view.Column<std::uint32_t>(HotColumn::Flags);
    if (!flags.empty())
    {
        ctx.sink += static_cast<std::uint64_t>(flags[0]);
    }
    const HotTimerAddResult rearm =
        ctx.world->AddTimer(1, WorldHotTimer, &ctx, payload + 1U);
    if (rearm.status != HotStatus::Ok)
    {
        ++ctx.rearm_failures;
    }
}

struct WorldHotHandlerContext
{
    HotWorld* world = nullptr;
    std::uint64_t sink = 0;
    std::uint32_t calls = 0;
};

IngressVerdict WorldHotObserveHandler(void* context,
                                      const IngressEvent& event) noexcept
{
    WorldHotHandlerContext& ctx =
        *static_cast<WorldHotHandlerContext*>(context);
    ++ctx.calls;
    const HotView view = ctx.world->View();
    const std::uint32_t row = static_cast<std::uint32_t>(event.args[0]);
    if (row < view.RowCount() && view.Live(row))
    {
        const std::uint32_t flag =
            view.Column<std::uint32_t>(HotColumn::Flags)[row];
        const std::int32_t hp =
            view.Column<std::int32_t>(HotColumn::Health)[row];
        if ((flag & 1U) != 0U && hp > 0)
        {
            ctx.sink += static_cast<std::uint64_t>(flag) +
                        static_cast<std::uint64_t>(
                            static_cast<std::int64_t>(hp));
        }
    }
    return IngressVerdict{IngressDecision::Ignore, 0};
}

struct WorldHotFixture
{
    std::uint32_t players = 0;
    std::uint32_t entities = 0;
    std::uint32_t handlers = 0;
    std::uint32_t rows = 0;
    std::uint64_t seed = 0;
    std::uint64_t start_tick = 2;
    std::uint64_t measured_ticks = 0;
    std::uint64_t game_time = 0;
    std::uint32_t tick_errors = 0;
    std::uint32_t dispatch_errors = 0;
    bool with_timers = false;
    std::uint64_t base_checksum = 0;
    std::vector<std::uint32_t> seed_flags;
    std::vector<std::int32_t> seed_health;
    std::vector<std::uint32_t> player_rows;
    std::unique_ptr<WorldKernel> kernel;
    std::unique_ptr<HotWorld> hot;
    WorldHotObserverContext observer_ctx;
    WorldHotTimerContext timer_ctx;
    WorldHotHandlerContext handler_ctx;
    std::optional<IngressCapability> capability;
    std::shared_ptr<FakeProviderState> state;
    std::unique_ptr<IngressRuntime> runtime;
    std::optional<IngressInstallLease> install_lease;
    std::vector<IngressSubscription> subscriptions;
    std::optional<HookToken> token;
    std::vector<IngressEvent> events;
};

[[nodiscard]] bool SetupWorldHot(std::uint32_t players,
                                 std::uint32_t entities,
                                 std::uint32_t handlers, std::uint64_t seed,
                                 bool with_timers, WorldHotFixture& world,
                                 std::string& error)
{
    world.players = players;
    world.entities = entities;
    world.handlers = handlers;
    world.rows = players + entities;
    world.seed = seed;
    world.with_timers = with_timers;
    const std::uint32_t rows = world.rows;
    world.seed_flags.resize(rows);
    world.seed_health.resize(rows);
    std::mt19937_64 rng(seed);
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        world.seed_flags[row] = static_cast<std::uint32_t>(rng() & 0x0FU);
        world.seed_health[row] = static_cast<std::int32_t>(rng() % 201ULL);
        world.base_checksum +=
            static_cast<std::uint64_t>(world.seed_flags[row]) +
            static_cast<std::uint64_t>(
                static_cast<std::int64_t>(world.seed_health[row]));
    }
    std::uint32_t laid_out_slots = 0;
    ProtocolLayout layout = MakeWorldLayout(rows, &laid_out_slots);
    if (laid_out_slots != rows)
    {
        error = "world_hot layout slot count mismatch";
        return false;
    }
    auto kernel_result = template_ext::MakeProtocolKernel<WorldState, WorldOp>(
        MakeWorldProtocolConfig(), std::move(layout), WorldState{},
        WorldCommit{});
    if (!kernel_result)
    {
        error = "world_hot protocol kernel Create failed: " +
                kernel_result.error().message;
        return false;
    }
    world.kernel = std::make_unique<WorldKernel>(std::move(*kernel_result));
    const auto session = world.kernel->attach(PluginId::Valid(1));
    if (!session)
    {
        error = "world_hot protocol attach failed: " + session.error().message;
        return false;
    }
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        const auto bound =
            world.kernel->bind_handle(EntitySlotId::Valid(row + 1U));
        if (!bound)
        {
            error = "world_hot bind_handle failed: " + bound.error().message;
            return false;
        }
    }
    world.player_rows.resize(players);
    std::iota(world.player_rows.begin(), world.player_rows.end(), 0U);
    HotWorldConfig config{};
    config.max_commands = std::max<std::uint32_t>(rows, 1U);
    config.arena_bytes = 64;
    config.max_timers = 256;
    config.timer_buckets = 100;
    config.max_observers = 1;
    config.column_mask = 0;
    Result<HotWorld> hot =
        HotWorld::Create(config, *world.kernel, world.player_rows);
    if (!hot)
    {
        error = "world_hot HotWorld::Create failed: " + hot.error().message;
        return false;
    }
    world.hot = std::make_unique<HotWorld>(std::move(*hot));
    world.observer_ctx.world = world.hot.get();
    world.timer_ctx.world = world.hot.get();
    world.handler_ctx.world = world.hot.get();

    {
        HotCommandSink sink = world.hot->Sink();
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            HotCommand command{};
            command.expected_generation = 1;
            command.expected_epoch = 0;
            command.a = world.seed_flags[row];
            command.row = row;
            command.opcode = HotOpcode::SetFlags;
            if (!sink.Push(command))
            {
                error = "world_hot seed flags push failed";
                return false;
            }
        }
    }
    const auto run_setup_tick = [&](std::uint64_t tick) -> bool {
        HotTickContext ctx{};
        ctx.tick = tick;
        ctx.game_time = world.game_time;
        ctx.phase = HotPhase::Idle;
        if (world.hot->BeginTick(ctx, Epoch::FromValue(0)) != HotStatus::Ok ||
            world.hot->ApplyCommands() != HotStatus::Ok ||
            world.hot->RunObservers() != HotStatus::Ok ||
            world.hot->EndTick() != HotStatus::Ok)
        {
            return false;
        }
        world.game_time += kTickNanos;
        return true;
    };
    if (!run_setup_tick(1))
    {
        error = "world_hot setup tick 1 failed";
        return false;
    }
    {
        HotCommandSink sink = world.hot->Sink();
        for (std::uint32_t row = 0; row < rows; ++row)
        {
            HotCommand command{};
            command.expected_generation = 1;
            command.expected_epoch = 0;
            command.a = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(world.seed_health[row]));
            command.row = row;
            command.opcode = HotOpcode::SetHealth;
            if (!sink.Push(command))
            {
                error = "world_hot seed health push failed";
                return false;
            }
        }
    }
    if (!run_setup_tick(2))
    {
        error = "world_hot setup tick 2 failed";
        return false;
    }
    world.start_tick = 2;
    world.measured_ticks = 0;
    if (world.hot->RegisterObserver(WorldHotObserver, &world.observer_ctx) !=
        HotStatus::Ok)
    {
        error = "world_hot RegisterObserver failed";
        return false;
    }
    if (with_timers)
    {
        for (std::uint32_t index = 0; index < 32; ++index)
        {
            const HotTimerAddResult added = world.hot->AddTimer(
                1, WorldHotTimer, &world.timer_ctx, index);
            if (added.status != HotStatus::Ok)
            {
                error = "world_hot AddTimer setup failed";
                return false;
            }
        }
    }
    world.capability.emplace(IngressCapability{
        EventKind::Valid(kWorldEventKind), IngressMode::Observe, true});
    world.state = std::make_shared<FakeProviderState>();
    world.state->status =
        IngressStatus{true, true, "tick_world world_hot fake provider ready"};
    world.state->capabilities = {*world.capability};
    auto provider = std::make_unique<FakeIngressProvider>(world.state);
    IngressRuntimeDependencies dependencies;
    dependencies.config.queue_capacity = 64;
    dependencies.providers.push_back(std::move(provider));
    world.runtime = MakeIngressRuntime(std::move(dependencies));
    const std::array<IngressCapability, 1> caps = {*world.capability};
    IngressInstallRequest request{HookPointId::Valid(1),
                                  SessionGeneration::Valid(1),
                                  std::span<const IngressCapability>(caps),
                                  nullptr};
    auto install = world.runtime->Install(request);
    if (!install)
    {
        error = "world_hot ingress Install failed: " +
                install.error().message;
        return false;
    }
    world.install_lease.emplace(std::move(*install));
    const std::optional<HookToken> token = world.install_lease->Token();
    if (!token)
    {
        error = "world_hot ingress install lease has no token";
        return false;
    }
    world.token = *token;
    world.subscriptions.reserve(handlers);
    for (std::uint32_t index = 0; index < handlers; ++index)
    {
        auto subscription = world.runtime->Subscribe(
            *world.token, *world.capability,
            IngressHandlerRef{&world.handler_ctx, &WorldHotObserveHandler});
        if (!subscription)
        {
            error = "world_hot ingress SubscribeRef failed: " +
                    subscription.error().message;
            return false;
        }
        world.subscriptions.push_back(std::move(*subscription));
    }
    if (world.runtime->SubscriberCount(HookPointId::Valid(1)) != handlers)
    {
        error = "world_hot ingress subscriber count mismatch";
        return false;
    }
    world.events.reserve(players);
    for (std::uint32_t player = 0; player < players; ++player)
    {
        IngressEvent event{*world.token,
                           EventKind::Valid(kWorldEventKind),
                           IngressMode::Observe};
        event.arg_count = 1;
        event.args = {static_cast<std::uint64_t>(player), 0ULL, 0ULL, 0ULL};
        event.data_size = 0;
        world.events.push_back(event);
    }
    return true;
}

void WorldHotTick(WorldHotFixture& world)
{
    for (const IngressEvent& event : world.events)
    {
        if (!world.runtime->EmitEvent(event))
        {
            ++world.dispatch_errors;
        }
    }
    HotTickContext ctx{};
    ctx.tick = world.start_tick + world.measured_ticks + 1U;
    ctx.game_time = world.game_time;
    ctx.phase = HotPhase::Idle;
    if (world.hot->BeginTick(ctx, Epoch::FromValue(0)) != HotStatus::Ok)
    {
        ++world.tick_errors;
    }
    if (world.hot->ApplyCommands() != HotStatus::Ok)
    {
        ++world.tick_errors;
    }
    if (world.hot->RunObservers() != HotStatus::Ok)
    {
        ++world.tick_errors;
    }
    if (world.hot->EndTick() != HotStatus::Ok)
    {
        ++world.tick_errors;
    }
    world.game_time += kTickNanos;
    ++world.measured_ticks;
}

[[nodiscard]] std::string
WorldHotParamsJson(std::uint32_t players, std::uint32_t entities,
                   std::uint32_t handlers, const char* mode, bool with_timers,
                   std::uint64_t seed, std::uint64_t warmup_ticks, int samples,
                   std::uint64_t rows)
{
    std::string out = "{\"P\":";
    out += std::to_string(players);
    out += ",\"E\":";
    out += std::to_string(entities);
    out += ",\"H\":";
    out += std::to_string(handlers);
    out += ",\"rows\":";
    out += std::to_string(rows);
    out += ",\"mode\":\"";
    out += mode;
    out += "\",\"world_hot\":\"production_pipeline\",\"setup_ticks\":2";
    out += ",\"warmup_ticks\":";
    out += std::to_string(warmup_ticks);
    out += ",\"samples_ticks\":";
    out += std::to_string(samples);
    out += ",\"seed\":";
    out += std::to_string(seed);
    out += ",\"tick_ns\":";
    out += std::to_string(kTickNanos);
    out += ",\"arena_bytes_per_tick\":";
    out += std::to_string(kArenaPerTickBytes);
    out += ",\"event_kind\":";
    out += std::to_string(kWorldEventKind);
    out += ",\"timers_per_tick\":";
    out += with_timers ? "32" : "0";
    out += "}";
    return out;
}

[[nodiscard]] ConfigResult RunWorldHotConfig(const BenchContext& context,
                                             std::uint32_t players,
                                             std::uint32_t entities,
                                             std::uint32_t handlers,
                                             bool with_timers)
{
    ConfigResult result;
    result.workload = "tick_world";
    const std::string suffix =
        std::string("_P") + std::to_string(players) + "_E" +
        std::to_string(entities) + "_H" + std::to_string(handlers);
    result.config_id = (with_timers ? "world_hot_timer32" : "world_hot") +
                       suffix;
    result.unit = "tick";
    result.workload_id = static_cast<std::uint32_t>(WorkloadId::TickWorld);
    result.seed = context.options.seed_base + result.workload_id;
    const std::uint64_t warmup_ticks =
        context.options.smoke ? 3ULL : 100ULL;
    WorldHotFixture world;
    std::string error;
    if (!SetupWorldHot(players, entities, handlers, result.seed, with_timers,
                       world, error))
    {
        result.validation_ok = false;
        result.validation_detail = "fixture setup failed: " + error;
        return result;
    }
    MeasureSamples(context, warmup_ticks, 1ULL, result,
                   [&]() { WorldHotTick(world); });
    const std::uint64_t total_ticks =
        warmup_ticks + static_cast<std::uint64_t>(context.options.samples);
    bool ok = true;
    std::string detail;
    if (world.measured_ticks != total_ticks ||
        world.game_time != (2ULL + total_ticks) * kTickNanos)
    {
        ok = false;
        detail += "tick/game_time counters mismatch; ";
    }
    if (world.tick_errors != 0 || world.dispatch_errors != 0)
    {
        ok = false;
        detail += "hot/ingress tick errors; ";
    }
    const std::uint64_t expected_handler_calls =
        total_ticks * static_cast<std::uint64_t>(players) *
        static_cast<std::uint64_t>(handlers);
    if (world.handler_ctx.calls != expected_handler_calls ||
        world.observer_ctx.calls != total_ticks)
    {
        ok = false;
        detail += "handler/observer call count mismatch; ";
    }
    if (world.observer_ctx.push_failures != 0 || !world.observer_ctx.arena_ok)
    {
        ok = false;
        detail += "observer push/arena failure; ";
    }
    const std::uint64_t expected_damage = total_ticks - 1U;
    const std::uint64_t expected_checksum =
        world.base_checksum +
        static_cast<std::uint64_t>(world.rows) * expected_damage;
    if (world.observer_ctx.checksum != expected_checksum)
    {
        ok = false;
        detail += "observer checksum mismatch; ";
    }
    const HotTickReport report = world.hot->TickReport();
    if (report.tick != 2ULL + total_ticks ||
        report.commands_applied != world.rows ||
        report.commands_dropped_stale != 0 ||
        report.commands_dropped_invalid != 0 ||
        report.commands_dropped_overflow != 0 ||
        report.timers_fired != (with_timers ? 32U : 0U) ||
        report.arena_allocations != 1 || report.arena_overflow != 0 ||
        report.observers_run != 1 || report.rows_reset != 0)
    {
        ok = false;
        detail += "steady-state tick report mismatch; ";
    }
    if (with_timers)
    {
        if (world.timer_ctx.calls != 32ULL * total_ticks ||
            world.timer_ctx.rearm_failures != 0)
        {
            ok = false;
            detail += "timer calls/rearm mismatch; ";
        }
    }
    const HotView view = world.hot->View();
    const std::span<const std::uint32_t> flags =
        view.Column<std::uint32_t>(HotColumn::Flags);
    const std::span<const std::int32_t> health =
        view.Column<std::int32_t>(HotColumn::Health);
    const std::span<const std::uint64_t> taken =
        view.Column<std::uint64_t>(HotColumn::DamageTaken);
    const std::span<const std::uint32_t> last =
        view.Column<std::uint32_t>(HotColumn::LastEventTick);
    const std::span<const std::uint8_t> life =
        view.Column<std::uint8_t>(HotColumn::LifeState);
    const std::span<const std::uint64_t> dealt =
        view.Column<std::uint64_t>(HotColumn::DamageDealt);
    for (std::uint32_t row = 0; row < world.rows; ++row)
    {
        if (flags[row] != world.seed_flags[row] ||
            health[row] != world.seed_health[row] ||
            taken[row] != expected_damage || last[row] != 0 ||
            life[row] != 0 || dealt[row] != 0)
        {
            ok = false;
            detail += "column value mismatch; ";
            break;
        }
    }
    if (result.alloc_count_total != 0 || result.alloc_bytes_total != 0)
    {
        ok = false;
        detail += "nonzero allocation in timed region: " +
                  std::to_string(result.alloc_count_total) + "/" +
                  std::to_string(result.alloc_bytes_total) + "; ";
    }
    if (ok)
    {
        detail = "ticks=" + std::to_string(total_ticks) +
                 " setup_ticks=2 handler_calls=" +
                 std::to_string(world.handler_ctx.calls) +
                 " timers_fired_last=" + std::to_string(report.timers_fired) +
                 " damage_all_equal_ticks-1=true alloc=0 sink=" +
                 std::to_string(world.observer_ctx.checksum);
    }
    result.validation_ok = ok;
    result.validation_detail = detail;

    const std::uint64_t rows = world.rows;
    const std::uint64_t max_commands = std::max<std::uint64_t>(rows, 1ULL);
    result.params_json = WorldHotParamsJson(
        players, entities, handlers,
        with_timers ? "world_hot_timer32" : "world_hot", with_timers,
        result.seed, warmup_ticks, context.options.samples, rows);
    const std::uint64_t columns_bytes = rows * 29ULL;
    const std::uint64_t stamp_bytes = rows * 16ULL;
    const std::uint64_t player_bytes = static_cast<std::uint64_t>(players) * 4ULL;
    const std::uint64_t command_bytes = 2ULL * max_commands * 32ULL;
    const std::uint64_t sort_bytes = rows * 4ULL + max_commands * 4ULL;
    const std::uint64_t timer_bytes =
        256ULL * (sizeof(void*) == 8 ? 56ULL : 48ULL) + 256ULL * 24ULL +
        100ULL * 4ULL;
    const std::uint64_t observer_bytes = 1ULL * 2ULL * sizeof(void*);
    result.working_set_bytes =
        columns_bytes + stamp_bytes + player_bytes + command_bytes +
        sort_bytes + kArenaPerTickBytes + timer_bytes + observer_bytes + 256ULL;
    result.stream_bytes_per_unit =
        rows * (sizeof(SlotMeta) + 29ULL + 16ULL) +
        static_cast<std::uint64_t>(players) * sizeof(IngressEvent) +
        static_cast<std::uint64_t>(players) *
            static_cast<std::uint64_t>(handlers) * 8ULL +
        rows * sizeof(HotCommand) + kArenaPerTickBytes +
        (with_timers ? 32ULL * 8ULL : 0ULL);
    result.extra_metrics.emplace_back("rows", std::to_string(rows));
    result.extra_metrics.emplace_back("ticks_total",
                                      std::to_string(total_ticks));
    result.extra_metrics.emplace_back("setup_ticks", "2");
    result.extra_metrics.emplace_back("handler_calls",
                                      std::to_string(world.handler_ctx.calls));
    result.extra_metrics.emplace_back("world_sink",
                                      std::to_string(world.observer_ctx.checksum));
    result.extra_metrics.emplace_back("timer_calls",
                                      std::to_string(world.timer_ctx.calls));
    result.extra_metrics.emplace_back("timers_fired_last",
                                      std::to_string(report.timers_fired));
    result.extra_metrics.emplace_back("arena_allocations",
                                      std::to_string(report.arena_allocations));
    result.extra_metrics.emplace_back("copy_bytes_per_tick_estimate", "0");
    result.extra_metrics.emplace_back(
        "working_set_formula",
        "\"rows*29 columns + rows*16 stamps + players*4 + 2*max(R,1)*32 commands + "
        "rows*4 sort counts + max(R,1)*4 order + 64B arena + 256*(56|48) timer "
        "entries + 256*24 fired scratch + 100*4 buckets + 2 pointers observers + "
        "256B constants; harness formula, excludes borrowed rows*16 SlotMeta, "
        "not hardware\"");
    result.note =
        "WorldHot production pipeline: IngressRuntime EmitEvent with H "
        "IngressHandlerRef handlers reading Flags/Health via HotView, then "
        "HotWorld BeginTick/ApplyCommands (stable row sort, validation, writes, "
        "optional 32 rearming timers)/RunObservers (4-column aggregate + R "
        "AddDamageTaken pushes + 64B arena)/EndTick. Seeds come from commands "
        "in 2 unmeasured setup ticks. Not a reference baseline.";
    return result;
}

} // namespace

void RunTickWorldWorkloads(const BenchContext& context, std::vector<ConfigResult>& results)
{
    struct Anchor
    {
        std::uint32_t players;
        std::uint32_t entities;
        std::uint32_t handlers;
    };
    static constexpr Anchor kAnchors[] = {
        {0, 0, 1},    {8, 0, 8},     {8, 1000, 1},  {32, 1000, 8}, {32, 4000, 8},
        {32, 4000, 32}, {32, 0, 8},  {0, 4000, 8},  {4, 4000, 32}, {32, 4000, 1},
    };
    static constexpr std::uint32_t kPlayers[] = {0, 4, 8, 32};
    static constexpr std::uint32_t kEntities[] = {0, 1000, 4000};
    static constexpr std::uint32_t kHandlers[] = {1, 8, 32};

    if (!context.options.full_matrix)
    {
        for (const Anchor& anchor : kAnchors)
        {
            results.push_back(RunReferenceConfig(context, anchor.players, anchor.entities,
                                                 anchor.handlers));
            results.push_back(RunLegacyConfig(context, anchor.players, anchor.entities,
                                              anchor.handlers));
            results.push_back(RunWorldHotConfig(context, anchor.players, anchor.entities,
                                                anchor.handlers, false));
            results.push_back(RunWorldHotConfig(context, anchor.players, anchor.entities,
                                                anchor.handlers, true));
        }
        return;
    }
    for (const std::uint32_t players : kPlayers)
    {
        for (const std::uint32_t entities : kEntities)
        {
            for (const std::uint32_t handlers : kHandlers)
            {
                results.push_back(RunReferenceConfig(context, players, entities, handlers));
                results.push_back(RunLegacyConfig(context, players, entities, handlers));
                results.push_back(RunWorldHotConfig(context, players, entities, handlers, false));
                results.push_back(RunWorldHotConfig(context, players, entities, handlers, true));
            }
        }
    }
}

} // namespace p4bench
