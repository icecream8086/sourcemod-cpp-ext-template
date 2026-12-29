#include "test_hot_support.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <utility>
#include <vector>

#include "alloc_counter.h"
#include "fake_provider.h"
#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

using namespace hot_test;
using namespace template_ext;
using template_ext::ingress_detail::IngressRuntimeDependencies;
using template_ext::ingress_detail::MakeIngressRuntime;

namespace
{

[[nodiscard]] std::uint64_t Checksum6(const HotView& view)
{
    const std::span<const std::uint32_t> flags =
        view.Column<std::uint32_t>(HotColumn::Flags);
    const std::span<const std::int32_t> health =
        view.Column<std::int32_t>(HotColumn::Health);
    const std::span<const std::uint8_t> life =
        view.Column<std::uint8_t>(HotColumn::LifeState);
    const std::span<const std::uint64_t> taken =
        view.Column<std::uint64_t>(HotColumn::DamageTaken);
    const std::span<const std::uint64_t> dealt =
        view.Column<std::uint64_t>(HotColumn::DamageDealt);
    const std::span<const std::uint32_t> last =
        view.Column<std::uint32_t>(HotColumn::LastEventTick);
    std::uint64_t sum = 0;
    for (std::uint32_t row = 0; row < view.RowCount(); ++row)
    {
        if (!view.Live(row))
        {
            continue;
        }
        sum += static_cast<std::uint64_t>(flags[row]);
        sum += static_cast<std::uint64_t>(
            static_cast<std::int64_t>(health[row]));
        sum += static_cast<std::uint64_t>(life[row]);
        sum += taken[row];
        sum += dealt[row];
        sum += static_cast<std::uint64_t>(last[row]);
    }
    return sum;
}

struct RowValues
{
    std::uint32_t flags = 0;
    std::int32_t health = 0;
    std::uint8_t life = 0;
    std::uint64_t taken = 0;
    std::uint64_t dealt = 0;
    std::uint32_t last = 0;
};

void CheckColumns(const HotWorld& world, const std::vector<RowValues>& expected)
{
    const HotView view = world.View();
    HOT_CHECK(view.RowCount() == expected.size());
    if (view.RowCount() != expected.size())
    {
        return;
    }
    const std::span<const std::uint32_t> flags =
        view.Column<std::uint32_t>(HotColumn::Flags);
    const std::span<const std::int32_t> health =
        view.Column<std::int32_t>(HotColumn::Health);
    const std::span<const std::uint8_t> life =
        view.Column<std::uint8_t>(HotColumn::LifeState);
    const std::span<const std::uint64_t> taken =
        view.Column<std::uint64_t>(HotColumn::DamageTaken);
    const std::span<const std::uint64_t> dealt =
        view.Column<std::uint64_t>(HotColumn::DamageDealt);
    const std::span<const std::uint32_t> last =
        view.Column<std::uint32_t>(HotColumn::LastEventTick);
    for (std::uint32_t row = 0; row < view.RowCount(); ++row)
    {
        HOT_CHECK(flags[row] == expected[row].flags);
        HOT_CHECK(health[row] == expected[row].health);
        HOT_CHECK(life[row] == expected[row].life);
        HOT_CHECK(taken[row] == expected[row].taken);
        HOT_CHECK(dealt[row] == expected[row].dealt);
        HOT_CHECK(last[row] == expected[row].last);
    }
}

struct S1ObserverContext
{
    HotWorld* world = nullptr;
    std::uint64_t checksum = 0;
    std::uint32_t calls = 0;
    std::uint64_t epoch_seen = 0;
    std::uint64_t report_tick_seen = 0;
    std::uint16_t phase_seen = 0;
};

void S1Observer(void* context, const HotView& view,
                HotCommandSink& /*sink*/, HotTickArena& /*arena*/) noexcept
{
    S1ObserverContext& ctx = *static_cast<S1ObserverContext*>(context);
    ++ctx.calls;
    ctx.checksum = Checksum6(view);
    ctx.epoch_seen = view.CurrentEpoch().value();
    ctx.report_tick_seen = ctx.world->TickReport().tick;
    ctx.phase_seen = static_cast<std::uint16_t>(view.Context().phase);
}

void FlagRow6Callback(void* context, std::uint64_t /*payload*/,
                      const HotView& view, HotCommandSink& sink,
                      HotTickArena& /*arena*/) noexcept
{
    HotWorld* world = static_cast<HotWorld*>(context);
    HotCommand command{};
    command.expected_generation = view.Generation(6);
    command.expected_epoch = view.CurrentEpoch().value();
    command.a = 0x20;
    command.row = 6;
    command.opcode = HotOpcode::AddFlags;
    (void)sink.Push(command);
    (void)world;
}

void NoopCallback(void* /*context*/, std::uint64_t /*payload*/,
                  const HotView& /*view*/, HotCommandSink& /*sink*/,
                  HotTickArena& /*arena*/) noexcept
{
}

struct S1Fixture
{
    std::unique_ptr<TinyKernel> kernel;
    std::unique_ptr<HotWorld> world;
    S1ObserverContext observer;
    TimerHandle noop_handle{};
};

[[nodiscard]] bool BuildS1(S1Fixture& fixture)
{
    fixture.kernel = MakeKernel(12, true);
    if (!fixture.kernel)
    {
        return false;
    }
    const HotWorldConfig config = MakeConfig(64, 256, 16, 8, 1);
    const std::vector<std::uint32_t> players = {0, 1, 2, 3};
    Result<HotWorld> created =
        HotWorld::Create(config, *fixture.kernel, players);
    if (!created)
    {
        return false;
    }
    fixture.world = std::make_unique<HotWorld>(std::move(*created));
    fixture.observer.world = fixture.world.get();
    return fixture.world->RegisterObserver(S1Observer, &fixture.observer) ==
           HotStatus::Ok;
}

void PushSeedTick1(S1Fixture& fixture)
{
    HotWorld& world = *fixture.world;
    for (std::uint32_t row = 0; row < 4; ++row)
    {
        HOT_CHECK(Push(world, MakeCommand(row, HotOpcode::SetFlags, 0x01, 1, 0)));
        HOT_CHECK(Push(world, MakeCommand(row, HotOpcode::SetHealth, 100, 1, 0)));
        HOT_CHECK(Push(world, MakeCommand(row, HotOpcode::SetLifeState, 1, 1, 0)));
    }
    for (std::uint32_t row = 4; row < 12; ++row)
    {
        HOT_CHECK(Push(world, MakeCommand(row, HotOpcode::SetHealth, 100, 1, 0)));
        HOT_CHECK(Push(world, MakeCommand(row, HotOpcode::SetLifeState, 1, 1, 0)));
    }
}

void PushE1(HotWorld& world, std::uint32_t attacker, std::uint32_t victim,
            std::uint64_t amount, std::uint64_t event_tick)
{
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::AddDamageTaken, amount, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(attacker, HotOpcode::AddDamageDealt, amount, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::AddFlags, 0x04, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::SetLastEventTick, event_tick, 1, 0)));
}

void PushE2(HotWorld& world, std::uint32_t attacker, std::uint32_t victim,
            std::uint64_t amount, std::uint64_t event_tick)
{
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::AddDamageTaken, amount, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(attacker, HotOpcode::AddDamageDealt, amount, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(
                           victim, HotOpcode::AddHealth,
                           static_cast<std::uint64_t>(
                               -static_cast<std::int64_t>(amount)),
                           1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::SetLastEventTick, event_tick, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::AddFlags, 0x04, 1, 0)));
}

void PushE3(HotWorld& world, std::uint32_t attacker, std::uint32_t victim,
            std::uint64_t amount, std::uint64_t event_tick)
{
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::SetLifeState, 2, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::AddFlags, 0x10, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::ClearFlags, 0x01, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::AddDamageTaken, amount, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(attacker, HotOpcode::AddDamageDealt, amount, 1, 0)));
    HOT_CHECK(Push(world, MakeCommand(victim, HotOpcode::SetLastEventTick, event_tick, 1, 0)));
}

[[nodiscard]] std::vector<RowValues> Tick1Columns()
{
    std::vector<RowValues> rows(12);
    for (std::uint32_t row = 0; row < 4; ++row)
    {
        rows[row] = RowValues{0x01, 100, 1, 0, 0, 0};
    }
    for (std::uint32_t row = 4; row < 12; ++row)
    {
        rows[row] = RowValues{0, 100, 1, 0, 0, 0};
    }
    return rows;
}

[[nodiscard]] std::vector<RowValues> Tick2Columns()
{
    std::vector<RowValues> rows(12);
    rows[0] = RowValues{0x05, 90, 1, 10, 25, 2};
    rows[1] = RowValues{0x01, 100, 1, 0, 10, 0};
    rows[2] = RowValues{0x01, 100, 1, 0, 40, 0};
    rows[3] = RowValues{0x01, 100, 1, 0, 0, 0};
    rows[4] = RowValues{0x04, 100, 1, 25, 0, 2};
    rows[5] = RowValues{0x10, 100, 2, 40, 0, 2};
    for (std::uint32_t row = 6; row < 12; ++row)
    {
        rows[row] = RowValues{0, 100, 1, 0, 0, 0};
    }
    return rows;
}

void RunS1Tick(S1Fixture& fixture, std::uint64_t tick, std::uint64_t epoch,
               std::uint64_t expected_previous_tick)
{
    HOT_CHECK(fixture.world->BeginTick(MakeContext(tick, 0),
                                       Epoch::FromValue(epoch)) ==
              HotStatus::Ok);
    HOT_CHECK(fixture.world->TickReport().tick == expected_previous_tick);
    HOT_CHECK(fixture.world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(fixture.world->TickReport().tick == expected_previous_tick);
    HOT_CHECK(fixture.world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(fixture.world->EndTick() == HotStatus::Ok);
    HOT_CHECK(fixture.world->TickReport().tick == tick);
}

void CheckS1Observer(const S1Fixture& fixture, std::uint64_t checksum,
                     std::uint32_t calls, std::uint64_t epoch,
                     std::uint64_t previous_tick)
{
    HOT_CHECK(fixture.observer.checksum == checksum);
    HOT_CHECK(fixture.observer.calls == calls);
    HOT_CHECK(fixture.observer.epoch_seen == epoch);
    HOT_CHECK(fixture.observer.report_tick_seen == previous_tick);
    HOT_CHECK(fixture.observer.phase_seen ==
              static_cast<std::uint16_t>(HotPhase::Observe));
}

void PushTick4Commands(S1Fixture& fixture)
{
    HotWorld& world = *fixture.world;
    // Stale: wrong generation, wrong epoch.
    HOT_CHECK(Push(world, MakeCommand(4, HotOpcode::AddHealth, 50, 0, 0)));
    HOT_CHECK(Push(world, MakeCommand(4, HotOpcode::AddHealth, 50, 1, 1)));
    // Invalid: out-of-range row.
    HOT_CHECK(Push(world, MakeCommand(12, HotOpcode::AddHealth, 1, 1, 0)));
    // Invalid: opcode 9.
    HotCommand bad_opcode = MakeCommand(0, HotOpcode::SetFlags, 1);
    bad_opcode.opcode = static_cast<HotOpcode>(9);
    HOT_CHECK(Push(world, bad_opcode));
    // Invalid: reserved column / aux fields.
    HotCommand bad_column = MakeCommand(0, HotOpcode::SetFlags, 1);
    bad_column.column = 1;
    HOT_CHECK(Push(world, bad_column));
    HotCommand bad_aux = MakeCommand(0, HotOpcode::SetFlags, 1);
    bad_aux.aux = 1;
    HOT_CHECK(Push(world, bad_aux));
    // Invalid: operands out of range.
    HOT_CHECK(Push(world, MakeCommand(0, HotOpcode::SetFlags, 0x100000000ULL)));
    HOT_CHECK(Push(world, MakeCommand(0, HotOpcode::SetLifeState, 0x100)));
    HOT_CHECK(Push(world, MakeCommand(0, HotOpcode::SetLastEventTick, 0x100000000ULL)));
    HOT_CHECK(Push(world, MakeCommand(0, HotOpcode::AddFlags, 0x100000000ULL)));
    // One valid command.
    HOT_CHECK(Push(world, MakeCommand(0, HotOpcode::AddHealth, 5, 1, 0)));
}

} // namespace

HOT_TEST(s1_event_aggregation_exact)
{
    S1Fixture fixture;
    HOT_CHECK(BuildS1(fixture));
    if (!fixture.world)
    {
        return;
    }
    PushSeedTick1(fixture);
    const HotTimerAddResult flag_timer =
        fixture.world->AddTimer(2, FlagRow6Callback, fixture.world.get(), 0x20);
    HOT_CHECK(flag_timer.status == HotStatus::Ok);
    const HotTimerAddResult noop =
        fixture.world->AddTimer(3, NoopCallback, nullptr, 0);
    HOT_CHECK(noop.status == HotStatus::Ok);
    fixture.noop_handle = noop.handle;

    RunS1Tick(fixture, 1, 0, 0);
    HotTickReport report = fixture.world->TickReport();
    HOT_CHECK(report.tick == 1 && report.commands_applied == 28);
    HOT_CHECK(report.commands_dropped_stale == 0);
    HOT_CHECK(report.commands_dropped_invalid == 0);
    HOT_CHECK(report.commands_dropped_overflow == 0);
    HOT_CHECK(report.timers_fired == 0);
    HOT_CHECK(report.arena_allocations == 0 && report.arena_overflow == 0);
    HOT_CHECK(report.observers_run == 1 && report.rows_reset == 12);
    CheckS1Observer(fixture, 1216, 1, 0, 0);
    CheckColumns(*fixture.world, Tick1Columns());

    HOT_CHECK(fixture.world->CancelTimer(fixture.noop_handle) == HotStatus::Ok);
    HOT_CHECK(fixture.world->CancelTimer(fixture.noop_handle) ==
              HotStatus::TimerNotFound);

    PushE1(*fixture.world, 0, 4, 25, 2);
    PushE2(*fixture.world, 1, 0, 10, 2);
    PushE3(*fixture.world, 2, 5, 40, 2);
    // S1 steady tick: timer callback + observer + command apply must not
    // allocate on the hot path (setup/pushes above are outside this scope).
    p4test::AllocStats tick2_alloc{};
    {
        p4test::ScopedAllocCount counter;
        HOT_CHECK(fixture.world->BeginTick(MakeContext(2, 10'000'000),
                                           Epoch::FromValue(0)) == HotStatus::Ok);
        HOT_CHECK(fixture.world->TickReport().tick == 1);
        HOT_CHECK(fixture.world->ApplyCommands() == HotStatus::Ok);
        HOT_CHECK(fixture.world->TickReport().tick == 1);
        HOT_CHECK(fixture.world->RunObservers() == HotStatus::Ok);
        HOT_CHECK(fixture.world->EndTick() == HotStatus::Ok);
        tick2_alloc = counter.Stop();
    }
    HOT_CHECK(tick2_alloc.count == 0);
    HOT_CHECK(tick2_alloc.bytes == 0);
    report = fixture.world->TickReport();
    HOT_CHECK(report.tick == 2 && report.commands_applied == 15);
    HOT_CHECK(report.commands_dropped_stale == 0);
    HOT_CHECK(report.commands_dropped_invalid == 0);
    HOT_CHECK(report.commands_dropped_overflow == 0);
    HOT_CHECK(report.timers_fired == 1);
    HOT_CHECK(report.arena_allocations == 0 && report.arena_overflow == 0);
    HOT_CHECK(report.observers_run == 1 && report.rows_reset == 0);
    CheckS1Observer(fixture, 1387, 2, 0, 1);
    CheckColumns(*fixture.world, Tick2Columns());

    RunS1Tick(fixture, 3, 0, 2);
    report = fixture.world->TickReport();
    HOT_CHECK(report.tick == 3 && report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_stale == 0);
    HOT_CHECK(report.commands_dropped_invalid == 0);
    HOT_CHECK(report.commands_dropped_overflow == 0);
    HOT_CHECK(report.timers_fired == 0);
    HOT_CHECK(report.arena_allocations == 0);
    HOT_CHECK(report.observers_run == 1 && report.rows_reset == 0);
    CheckS1Observer(fixture, 1419, 3, 0, 2);
    std::vector<RowValues> expected = Tick2Columns();
    expected[6] = RowValues{0x20, 100, 1, 0, 0, 0};
    CheckColumns(*fixture.world, expected);
    HOT_CHECK(fixture.world->CancelTimer(fixture.noop_handle) ==
              HotStatus::TimerNotFound);

    PushTick4Commands(fixture);
    // S1 rejection path: stale/invalid commands are dropped by compact
    // counters without formatting/allocating on the hot path.
    p4test::AllocStats tick4_alloc{};
    {
        p4test::ScopedAllocCount counter;
        RunS1Tick(fixture, 4, 0, 3);
        tick4_alloc = counter.Stop();
    }
    HOT_CHECK(tick4_alloc.count == 0);
    HOT_CHECK(tick4_alloc.bytes == 0);
    report = fixture.world->TickReport();
    HOT_CHECK(report.tick == 4 && report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_stale == 2);
    HOT_CHECK(report.commands_dropped_invalid == 8);
    HOT_CHECK(report.commands_dropped_overflow == 0);
    HOT_CHECK(report.timers_fired == 0);
    HOT_CHECK(report.observers_run == 1 && report.rows_reset == 0);
    CheckS1Observer(fixture, 1424, 4, 0, 3);
    expected[0] = RowValues{0x05, 95, 1, 10, 25, 2};
    CheckColumns(*fixture.world, expected);

    // Detach + rebind row 4 (slot 5) -> generation 2.
    HOT_CHECK(fixture.kernel
                  ->detach_handle(EntitySlotId::Valid(5),
                                  EntityGeneration::Valid(1))
                  .has_value());
    HOT_CHECK(fixture.kernel->bind_handle(EntitySlotId::Valid(5)).has_value());
    HOT_CHECK(fixture.world->View().Generation(4) == 2);
    HOT_CHECK(Push(*fixture.world,
                   MakeCommand(4, HotOpcode::AddHealth, 10, 1, 0)));
    HOT_CHECK(Push(*fixture.world,
                   MakeCommand(4, HotOpcode::SetHealth, 80, 2, 0)));
    RunS1Tick(fixture, 5, 0, 4);
    report = fixture.world->TickReport();
    HOT_CHECK(report.tick == 5 && report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_stale == 1);
    HOT_CHECK(report.commands_dropped_invalid == 0);
    HOT_CHECK(report.observers_run == 1 && report.rows_reset == 1);
    CheckS1Observer(fixture, 1372, 5, 0, 4);
    expected[4] = RowValues{0, 80, 0, 0, 0, 0};
    CheckColumns(*fixture.world, expected);

    // New protocol epoch invalidates all live rows.
    HOT_CHECK(fixture.kernel->new_epoch().has_value());
    HOT_CHECK(fixture.kernel->epoch().value() == 1);
    HOT_CHECK(Push(*fixture.world,
                   MakeCommand(4, HotOpcode::AddDamageTaken, 7, 2, 0)));
    HOT_CHECK(Push(*fixture.world,
                   MakeCommand(4, HotOpcode::SetHealth, 90, 2, 1)));
    RunS1Tick(fixture, 6, 1, 5);
    report = fixture.world->TickReport();
    HOT_CHECK(report.tick == 6 && report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_stale == 1);
    HOT_CHECK(report.commands_dropped_invalid == 0);
    HOT_CHECK(report.observers_run == 1 && report.rows_reset == 12);
    HOT_CHECK(fixture.world->CurrentEpoch().value() == 1);
    CheckS1Observer(fixture, 90, 6, 1, 5);
    std::vector<RowValues> reset_expected(12);
    reset_expected[4] = RowValues{0, 90, 0, 0, 0, 0};
    CheckColumns(*fixture.world, reset_expected);
}

namespace
{

struct S1DispatchContext
{
    HotWorld* world = nullptr;
    std::uint64_t expected_epoch = 0;
    std::uint32_t calls = 0;
    std::uint32_t push_failures = 0;
};

void PushWithEpoch(HotWorld& world, const HotView& view,
                   std::uint64_t epoch, S1DispatchContext& ctx,
                   std::uint32_t row, HotOpcode opcode, std::uint64_t a)
{
    HotCommand command{};
    command.expected_generation = view.Generation(row);
    command.expected_epoch = epoch;
    command.a = a;
    command.row = row;
    command.opcode = opcode;
    if (!world.Sink().Push(command))
    {
        ++ctx.push_failures;
    }
}

IngressVerdict S1DispatchHandler(void* context,
                                 const IngressEvent& event) noexcept
{
    S1DispatchContext& ctx = *static_cast<S1DispatchContext*>(context);
    ++ctx.calls;
    HotWorld& world = *ctx.world;
    const HotView view = world.View();
    const std::uint64_t epoch = ctx.expected_epoch;
    const std::uint32_t attacker = static_cast<std::uint32_t>(event.args[0]);
    const std::uint32_t victim = static_cast<std::uint32_t>(event.args[1]);
    const std::uint64_t amount = event.args[2];
    const std::uint64_t event_tick = event.args[3];
    switch (event.kind.value())
    {
    case 101:
        PushWithEpoch(world, view, epoch, ctx, victim,
                      HotOpcode::AddDamageTaken, amount);
        PushWithEpoch(world, view, epoch, ctx, attacker,
                      HotOpcode::AddDamageDealt, amount);
        PushWithEpoch(world, view, epoch, ctx, victim, HotOpcode::AddFlags,
                      0x04);
        PushWithEpoch(world, view, epoch, ctx, victim,
                      HotOpcode::SetLastEventTick, event_tick);
        break;
    case 102:
        PushWithEpoch(world, view, epoch, ctx, victim,
                      HotOpcode::AddDamageTaken, amount);
        PushWithEpoch(world, view, epoch, ctx, attacker,
                      HotOpcode::AddDamageDealt, amount);
        PushWithEpoch(
            world, view, epoch, ctx, victim, HotOpcode::AddHealth,
            static_cast<std::uint64_t>(-static_cast<std::int64_t>(amount)));
        PushWithEpoch(world, view, epoch, ctx, victim,
                      HotOpcode::SetLastEventTick, event_tick);
        PushWithEpoch(world, view, epoch, ctx, victim, HotOpcode::AddFlags,
                      0x04);
        break;
    case 103:
        PushWithEpoch(world, view, epoch, ctx, victim, HotOpcode::SetLifeState,
                      2);
        PushWithEpoch(world, view, epoch, ctx, victim, HotOpcode::AddFlags,
                      0x10);
        PushWithEpoch(world, view, epoch, ctx, victim, HotOpcode::ClearFlags,
                      0x01);
        PushWithEpoch(world, view, epoch, ctx, victim,
                      HotOpcode::AddDamageTaken, amount);
        PushWithEpoch(world, view, epoch, ctx, attacker,
                      HotOpcode::AddDamageDealt, amount);
        PushWithEpoch(world, view, epoch, ctx, victim,
                      HotOpcode::SetLastEventTick, event_tick);
        break;
    default:
        break;
    }
    return IngressVerdict{IngressDecision::Ignore, 0};
}

} // namespace

HOT_TEST(s1_ingress_dispatch_equivalence)
{
    S1Fixture fixture;
    HOT_CHECK(BuildS1(fixture));
    if (!fixture.world)
    {
        return;
    }
    PushSeedTick1(fixture);
    HOT_CHECK(fixture.world
                  ->AddTimer(2, FlagRow6Callback, fixture.world.get(), 0x20)
                  .status == HotStatus::Ok);
    RunS1Tick(fixture, 1, 0, 0);
    CheckS1Observer(fixture, 1216, 1, 0, 0);
    CheckColumns(*fixture.world, Tick1Columns());

    S1DispatchContext dispatch_ctx;
    dispatch_ctx.world = fixture.world.get();
    dispatch_ctx.expected_epoch = fixture.kernel->epoch().value();
    {
        std::vector<IngressCapability> capabilities = {
            IngressCapability{EventKind::Valid(101), IngressMode::Observe, true},
            IngressCapability{EventKind::Valid(102), IngressMode::Observe, true},
            IngressCapability{EventKind::Valid(103), IngressMode::Observe, true},
        };
        auto state = std::make_shared<template_ext::test::FakeProviderState>();
        state->status = IngressStatus{true, true, "s1 dispatch fake provider"};
        state->capabilities = capabilities;
        auto provider =
            std::make_unique<template_ext::test::FakeIngressProvider>(state);
        IngressRuntimeDependencies dependencies;
        dependencies.config.queue_capacity = 16;
        dependencies.providers.push_back(std::move(provider));
        std::unique_ptr<IngressRuntime> runtime =
            MakeIngressRuntime(std::move(dependencies));
        IngressInstallRequest request{
            HookPointId::Valid(1), SessionGeneration::Valid(1),
            std::span<const IngressCapability>(capabilities), nullptr};
        auto installed = runtime->Install(request);
        HOT_CHECK(installed.has_value());
        std::optional<IngressInstallLease> lease;
        if (!installed)
        {
            return;
        }
        lease.emplace(std::move(*installed));
        const std::optional<HookToken> token = lease->Token();
        HOT_CHECK(token.has_value());
        if (!token)
        {
            return;
        }
        std::vector<IngressSubscription> subscriptions;
        subscriptions.reserve(capabilities.size());
        for (const IngressCapability& capability : capabilities)
        {
            auto subscription = runtime->Subscribe(
                *token, capability,
                IngressHandlerRef{&dispatch_ctx, &S1DispatchHandler});
            HOT_CHECK(subscription.has_value());
            if (subscription)
            {
                subscriptions.push_back(std::move(*subscription));
            }
        }
        const auto emit = [&](std::uint64_t kind, std::uint64_t a0,
                              std::uint64_t a1, std::uint64_t a2,
                              std::uint64_t a3) {
            IngressEvent event{*token,
                               EventKind::Valid(static_cast<std::uint32_t>(kind)),
                               IngressMode::Observe};
            event.arg_count = 4;
            event.args = {a0, a1, a2, a3};
            event.data_size = 0;
            auto verdict = runtime->EmitEvent(event);
            HOT_CHECK(verdict.has_value());
        };
        emit(101, 0, 4, 25, 2);
        emit(102, 1, 0, 10, 2);
        emit(103, 2, 5, 40, 2);
    }
    HOT_CHECK(dispatch_ctx.calls == 3);
    HOT_CHECK(dispatch_ctx.push_failures == 0);

    RunS1Tick(fixture, 2, 0, 1);
    const HotTickReport report = fixture.world->TickReport();
    HOT_CHECK(report.tick == 2 && report.commands_applied == 15);
    HOT_CHECK(report.commands_dropped_stale == 0);
    HOT_CHECK(report.commands_dropped_invalid == 0);
    HOT_CHECK(report.timers_fired == 1);
    HOT_CHECK(report.observers_run == 1 && report.rows_reset == 0);
    CheckS1Observer(fixture, 1387, 2, 0, 1);
    CheckColumns(*fixture.world, Tick2Columns());
    RunS1Tick(fixture, 3, 0, 2);
    CheckS1Observer(fixture, 1419, 3, 0, 2);
}

namespace
{

struct S2ObserverContext
{
    HotWorld* world = nullptr;
    std::array<std::uint64_t, 4> checksums = {};
    std::uint32_t calls = 0;
    bool push_failed = false;
    bool arena_failed = false;
    bool phase_failed = false;
};

void S2Observer(void* context, const HotView& view, HotCommandSink& sink,
                HotTickArena& arena) noexcept
{
    S2ObserverContext& ctx = *static_cast<S2ObserverContext*>(context);
    const std::uint32_t index = ctx.calls;
    ++ctx.calls;
    if (view.Context().phase != HotPhase::Observe)
    {
        ctx.phase_failed = true;
    }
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
            ctx.push_failed = true;
        }
    }
    if (index < 4)
    {
        ctx.checksums[index] = checksum;
    }
    if (arena.Alloc(64, 8).size() != 64)
    {
        ctx.arena_failed = true;
    }
}

struct S2TimerContext
{
    HotWorld* world = nullptr;
    std::uint32_t calls = 0;
    std::uint32_t rearm_failures = 0;
    std::uint64_t checksum = 0;
};

void S2TimerCallback(void* context, std::uint64_t payload,
                     const HotView& view, HotCommandSink& /*sink*/,
                     HotTickArena& /*arena*/) noexcept
{
    S2TimerContext& ctx = *static_cast<S2TimerContext*>(context);
    ++ctx.calls;
    const std::span<const std::uint32_t> flags =
        view.Column<std::uint32_t>(HotColumn::Flags);
    if (!flags.empty())
    {
        ctx.checksum += static_cast<std::uint64_t>(flags[0]);
    }
    const HotTimerAddResult rearm =
        ctx.world->AddTimer(1, S2TimerCallback, &ctx, payload + 1);
    if (rearm.status != HotStatus::Ok)
    {
        ++ctx.rearm_failures;
    }
}

void RunS2Case(std::uint32_t players, std::uint32_t entities, bool with_timers)
{
    const std::uint32_t rows = players + entities;
    std::vector<SlotMeta> metas = MakeLiveMetas(rows);
    std::vector<std::uint32_t> player_rows(players);
    std::iota(player_rows.begin(), player_rows.end(), 0U);
    std::mt19937_64 rng(0x50483400ULL + 5ULL);
    std::vector<std::uint32_t> seed_flags(rows);
    std::vector<std::int32_t> seed_health(rows);
    std::uint64_t base_checksum = 0;
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        seed_flags[row] = static_cast<std::uint32_t>(rng() & 0x0FU);
        seed_health[row] = static_cast<std::int32_t>(rng() % 201ULL);
        base_checksum += static_cast<std::uint64_t>(seed_flags[row]);
        base_checksum += static_cast<std::uint64_t>(
            static_cast<std::int64_t>(seed_health[row]));
    }
    const HotWorldConfig config =
        MakeConfig(std::max<std::uint32_t>(rows, 1U), 64, 256, 100, 1);
    Result<HotWorld> created = HotWorld::Create(config, metas, player_rows);
    HOT_CHECK(created.has_value());
    if (!created)
    {
        return;
    }
    std::unique_ptr<HotWorld> world =
        std::make_unique<HotWorld>(std::move(*created));
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        HOT_CHECK(Push(*world, MakeCommand(row, HotOpcode::SetFlags,
                                           seed_flags[row], 1, 0)));
    }
    HOT_CHECK(FullTick(*world, 1, 0, false));
    HOT_CHECK(world->TickReport().rows_reset == rows);
    HOT_CHECK(world->TickReport().commands_applied == rows);
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        HOT_CHECK(Push(*world, MakeCommand(
                                   row, HotOpcode::SetHealth,
                                   static_cast<std::uint64_t>(
                                       static_cast<std::int64_t>(seed_health[row])),
                                   1, 0)));
    }
    HOT_CHECK(FullTick(*world, 2, 0, false));
    HOT_CHECK(world->TickReport().rows_reset == 0);
    HOT_CHECK(world->TickReport().commands_applied == rows);

    S2ObserverContext observer;
    observer.world = world.get();
    HOT_CHECK(world->RegisterObserver(S2Observer, &observer) == HotStatus::Ok);
    S2TimerContext timer_ctx;
    timer_ctx.world = world.get();
    if (with_timers)
    {
        for (std::uint32_t index = 0; index < 32; ++index)
        {
            const HotTimerAddResult added =
                world->AddTimer(1, S2TimerCallback, &timer_ctx, index);
            HOT_CHECK(added.status == HotStatus::Ok);
        }
    }

    std::array<HotTickReport, 4> reports{};
    bool status_bad = false;
    p4test::AllocStats stats{};
    {
        p4test::ScopedAllocCount counter;
        for (std::uint64_t tick = 3; tick <= 6; ++tick)
        {
            const HotTickContext tick_ctx =
                MakeContext(tick, tick * 10'000'000ULL);
            if (world->BeginTick(tick_ctx, Epoch::FromValue(0)) != HotStatus::Ok)
            {
                status_bad = true;
            }
            if (world->ApplyCommands() != HotStatus::Ok)
            {
                status_bad = true;
            }
            if (world->RunObservers() != HotStatus::Ok)
            {
                status_bad = true;
            }
            if (world->EndTick() != HotStatus::Ok)
            {
                status_bad = true;
            }
            reports[static_cast<std::size_t>(tick - 3)] = world->TickReport();
        }
        stats = counter.Stop();
    }
    HOT_CHECK(stats.count == 0 && stats.bytes == 0);
    HOT_CHECK(!status_bad);
    HOT_CHECK(observer.calls == 4);
    HOT_CHECK(!observer.push_failed);
    HOT_CHECK(!observer.arena_failed);
    HOT_CHECK(!observer.phase_failed);
    for (std::size_t index = 0; index < 4; ++index)
    {
        const HotTickReport& report = reports[index];
        const std::uint64_t tick = 3U + index;
        const std::uint64_t expected_applied =
            (index == 0) ? 0ULL : static_cast<std::uint64_t>(rows);
        HOT_CHECK(report.tick == tick);
        HOT_CHECK(report.commands_applied == expected_applied);
        HOT_CHECK(report.commands_dropped_stale == 0);
        HOT_CHECK(report.commands_dropped_invalid == 0);
        HOT_CHECK(report.commands_dropped_overflow == 0);
        HOT_CHECK(report.timers_fired == (with_timers ? 32U : 0U));
        HOT_CHECK(report.arena_allocations == 1);
        HOT_CHECK(report.arena_overflow == 0);
        HOT_CHECK(report.observers_run == 1);
        HOT_CHECK(report.rows_reset == 0);
        const std::uint64_t expected_damage = index == 0 ? 0ULL : index;
        HOT_CHECK(observer.checksums[index] ==
                  base_checksum +
                      static_cast<std::uint64_t>(rows) * expected_damage);
    }
    if (with_timers)
    {
        HOT_CHECK(timer_ctx.calls == 32U * 4U);
        HOT_CHECK(timer_ctx.rearm_failures == 0);
        HOT_CHECK(timer_ctx.checksum ==
                  static_cast<std::uint64_t>(rows == 0 ? 0 : seed_flags[0]) *
                      128U);
    }
    const HotView view = world->View();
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
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        HOT_CHECK(flags[row] == seed_flags[row]);
        HOT_CHECK(health[row] == seed_health[row]);
        HOT_CHECK(taken[row] == 3);
        HOT_CHECK(last[row] == 0);
        HOT_CHECK(life[row] == 0);
        HOT_CHECK(dealt[row] == 0);
    }
}

} // namespace

HOT_TEST(s2_tick_world_matrix_and_timer_variant)
{
    static constexpr std::array<std::uint32_t, 4> kPlayers = {0, 4, 8, 32};
    static constexpr std::array<std::uint32_t, 3> kEntities = {0, 1000, 4000};
    static constexpr std::array<std::uint32_t, 3> kHandlers = {1, 8, 32};
    for (const std::uint32_t players : kPlayers)
    {
        for (const std::uint32_t entities : kEntities)
        {
            for (const std::uint32_t handlers : kHandlers)
            {
                (void)handlers;
                RunS2Case(players, entities, false);
            }
        }
    }
    struct Anchor
    {
        std::uint32_t players;
        std::uint32_t entities;
    };
    static constexpr std::array<Anchor, 4> kTimerAnchors = {
        Anchor{0, 0}, Anchor{8, 1000}, Anchor{32, 1000}, Anchor{32, 4000}};
    for (const Anchor& anchor : kTimerAnchors)
    {
        RunS2Case(anchor.players, anchor.entities, true);
    }
}
