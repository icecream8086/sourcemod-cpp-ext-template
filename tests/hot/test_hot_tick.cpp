#include "test_hot_support.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "alloc_counter.h"

using namespace hot_test;
using namespace template_ext;

namespace
{

struct WorldSnapshot
{
    HotPhase phase = HotPhase::Idle;
    HotTickReport report{};
    std::uint64_t epoch = 0;
    std::vector<std::uint32_t> flags;
    std::vector<std::int32_t> health;
    std::vector<std::uint8_t> life_state;
    std::vector<std::uint64_t> damage_taken;
    std::vector<std::uint64_t> damage_dealt;
    std::vector<std::uint32_t> last_event_tick;
    std::uint32_t dropped = 0;
    HotTickContext context{};
};

[[nodiscard]] bool SameReport(const HotTickReport& left,
                              const HotTickReport& right)
{
    return left.tick == right.tick &&
           left.commands_applied == right.commands_applied &&
           left.commands_dropped_stale == right.commands_dropped_stale &&
           left.commands_dropped_invalid == right.commands_dropped_invalid &&
           left.commands_dropped_overflow == right.commands_dropped_overflow &&
           left.timers_fired == right.timers_fired &&
           left.arena_allocations == right.arena_allocations &&
           left.arena_overflow == right.arena_overflow &&
           left.observers_run == right.observers_run &&
           left.rows_reset == right.rows_reset;
}

[[nodiscard]] WorldSnapshot Snapshot(HotWorld& world)
{
    WorldSnapshot snap;
    snap.phase = world.Phase();
    snap.report = world.TickReport();
    snap.epoch = world.CurrentEpoch().value();
    snap.dropped = world.Sink().Dropped();
    const HotView view = world.View();
    snap.context = view.Context();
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
    snap.flags.assign(flags.begin(), flags.end());
    snap.health.assign(health.begin(), health.end());
    snap.life_state.assign(life.begin(), life.end());
    snap.damage_taken.assign(taken.begin(), taken.end());
    snap.damage_dealt.assign(dealt.begin(), dealt.end());
    snap.last_event_tick.assign(last.begin(), last.end());
    return snap;
}

[[nodiscard]] bool SameSnapshot(const WorldSnapshot& left,
                                const WorldSnapshot& right)
{
    return left.phase == right.phase && SameReport(left.report, right.report) &&
           left.epoch == right.epoch && left.flags == right.flags &&
           left.health == right.health &&
           left.life_state == right.life_state &&
           left.damage_taken == right.damage_taken &&
           left.damage_dealt == right.damage_dealt &&
           left.last_event_tick == right.last_event_tick &&
           left.dropped == right.dropped &&
           left.context.tick == right.context.tick &&
           left.context.game_time == right.context.game_time &&
           left.context.phase == right.context.phase;
}

struct ChecksumContext
{
    std::uint64_t checksum = 0;
    std::uint32_t live_rows = 0;
    std::uint32_t calls = 0;
    std::uint16_t last_phase = 0;
};

void ChecksumObserver(void* context, const HotView& view,
                      HotCommandSink& /*sink*/, HotTickArena& /*arena*/) noexcept
{
    ChecksumContext& ctx = *static_cast<ChecksumContext*>(context);
    ++ctx.calls;
    ctx.last_phase = static_cast<std::uint16_t>(view.Context().phase);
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
    std::uint32_t live = 0;
    for (std::uint32_t row = 0; row < view.RowCount(); ++row)
    {
        if (!view.Live(row))
        {
            continue;
        }
        ++live;
        sum += static_cast<std::uint64_t>(flags[row]);
        sum += static_cast<std::uint64_t>(static_cast<std::int64_t>(health[row]));
        sum += static_cast<std::uint64_t>(life[row]);
        sum += taken[row];
        sum += dealt[row];
        sum += static_cast<std::uint64_t>(last[row]);
    }
    ctx.checksum = sum;
    ctx.live_rows = live;
}

constexpr std::uint64_t kNegative = 0xFFFFFFFFFFFFFFFFULL;
[[nodiscard]] constexpr std::uint64_t Neg(std::int64_t value)
{
    return static_cast<std::uint64_t>(value);
}

} // namespace

HOT_TEST(phase_machine_and_failure_invariance)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(2);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(4, 16, 2, 4, 1), metas, std::vector<std::uint32_t>{0});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    const WorldSnapshot initial = Snapshot(*world);
    HOT_CHECK(initial.phase == HotPhase::Idle);
    HOT_CHECK(world->ApplyCommands() == HotStatus::InvalidPhase);
    HOT_CHECK(world->RunObservers() == HotStatus::InvalidPhase);
    HOT_CHECK(world->EndTick() == HotStatus::InvalidPhase);
    HOT_CHECK(world->RegisterObserver(nullptr, nullptr) ==
              HotStatus::InvalidArgument);
    HOT_CHECK(SameSnapshot(initial, Snapshot(*world)));

    HOT_CHECK(world->Sink().Push(
        MakeCommand(0, HotOpcode::AddHealth, Neg(10))));
    const HotTickContext ctx5 = MakeContext(5, 1234);
    HOT_CHECK(world->BeginTick(ctx5, Epoch::FromValue(0)) == HotStatus::Ok);
    const WorldSnapshot in_apply = Snapshot(*world);
    HOT_CHECK(in_apply.phase == HotPhase::Apply);
    HOT_CHECK(in_apply.epoch == 0);
    HOT_CHECK(in_apply.context.tick == 5);
    HOT_CHECK(in_apply.context.game_time == 1234);
    HOT_CHECK(in_apply.context.phase == HotPhase::Apply);
    HOT_CHECK(world->BeginTick(MakeContext(6), Epoch::FromValue(4)) ==
              HotStatus::InvalidPhase);
    HOT_CHECK(world->RunObservers() == HotStatus::InvalidPhase);
    HOT_CHECK(world->EndTick() == HotStatus::InvalidPhase);
    HOT_CHECK(world->RegisterObserver(ChecksumObserver, nullptr) ==
              HotStatus::InvalidPhase);
    HOT_CHECK(SameSnapshot(in_apply, Snapshot(*world)));

    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    const WorldSnapshot in_observe = Snapshot(*world);
    HOT_CHECK(in_observe.phase == HotPhase::Observe);
    HOT_CHECK(in_observe.context.phase == HotPhase::Observe);
    HOT_CHECK(in_observe.report.tick == 0); // report not published yet
    HOT_CHECK(world->BeginTick(MakeContext(6), Epoch::FromValue(4)) ==
              HotStatus::InvalidPhase);
    HOT_CHECK(world->ApplyCommands() == HotStatus::InvalidPhase);
    HOT_CHECK(world->RegisterObserver(ChecksumObserver, nullptr) ==
              HotStatus::InvalidPhase);
    HOT_CHECK(SameSnapshot(in_observe, Snapshot(*world)));

    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    const WorldSnapshot after_tick = Snapshot(*world);
    HOT_CHECK(after_tick.phase == HotPhase::Idle);
    HOT_CHECK(after_tick.report.tick == 5);
    HOT_CHECK(after_tick.report.commands_applied == 1);
    HOT_CHECK(after_tick.report.rows_reset == 2);
    HOT_CHECK(after_tick.health[0] == 10);
    HOT_CHECK(after_tick.context.phase == HotPhase::Idle);
    HOT_CHECK(world->RunObservers() == HotStatus::InvalidPhase);
    HOT_CHECK(world->ApplyCommands() == HotStatus::InvalidPhase);
    HOT_CHECK(world->EndTick() == HotStatus::InvalidPhase);
    HOT_CHECK(SameSnapshot(after_tick, Snapshot(*world)));

    // Non-decreasing tick accepted; decreasing tick rejected without state
    // change (pending next-buffer command stays queued).
    HOT_CHECK(world->Sink().Push(
        MakeCommand(0, HotOpcode::AddHealth, Neg(5))));
    const WorldSnapshot before_bad = Snapshot(*world);
    HOT_CHECK(world->BeginTick(MakeContext(4), Epoch::FromValue(9)) ==
              HotStatus::InvalidArgument);
    HOT_CHECK(SameSnapshot(before_bad, Snapshot(*world)));
    HOT_CHECK(world->BeginTick(MakeContext(5), Epoch::FromValue(0)) ==
              HotStatus::Ok);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HOT_CHECK(world->TickReport().tick == 5);
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(world->TickReport().rows_reset == 0);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 15);

    // RegisterObserver order: null check first, then phase, then capacity.
    ChecksumContext observer_ctx;
    HOT_CHECK(world->RegisterObserver(nullptr, nullptr) ==
              HotStatus::InvalidArgument);
    HOT_CHECK(world->RegisterObserver(ChecksumObserver, &observer_ctx) ==
              HotStatus::Ok);
    HOT_CHECK(world->RegisterObserver(ChecksumObserver, &observer_ctx) ==
              HotStatus::ObserverTableFull);
    HOT_CHECK(world->RegisterObserver(nullptr, nullptr) ==
              HotStatus::InvalidArgument);
    HOT_CHECK(FullTick(*world, 6, 0));
    HOT_CHECK(world->TickReport().observers_run == 1);
    HOT_CHECK(world->TickReport().rows_reset == 0);
}

struct DoubleBufferContext
{
    HotWorld* world = nullptr;
    std::uint64_t seen_health = 0;
    std::uint64_t report_tick_seen = 0;
    std::uint32_t calls = 0;
};

void DoubleBufferObserver(void* context, const HotView& view,
                          HotCommandSink& sink, HotTickArena& /*arena*/) noexcept
{
    DoubleBufferContext& ctx = *static_cast<DoubleBufferContext*>(context);
    ++ctx.calls;
    ctx.seen_health = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(
            view.Column<std::int32_t>(HotColumn::Health)[0]));
    ctx.report_tick_seen = ctx.world->TickReport().tick;
    (void)sink.Push(MakeCommand(0, HotOpcode::AddHealth, Neg(5)));
}

HOT_TEST(double_buffer_visibility_and_report_timing)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(2);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(2, 64, 2, 4, 1), metas, std::vector<std::uint32_t>{0});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    DoubleBufferContext ctx;
    ctx.world = world.get();
    HOT_CHECK(world->RegisterObserver(DoubleBufferObserver, &ctx) ==
              HotStatus::Ok);
    HOT_CHECK(world->Sink().Push(
        MakeCommand(0, HotOpcode::AddHealth, Neg(10))));
    HOT_CHECK(FullTick(*world, 1));
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(ctx.calls == 1);
    HOT_CHECK(ctx.seen_health == 10);
    HOT_CHECK(ctx.report_tick_seen == 0);
    HOT_CHECK(world->TickReport().tick == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 10);

    HOT_CHECK(FullTick(*world, 2));
    HOT_CHECK(ctx.calls == 2);
    HOT_CHECK(ctx.seen_health == 15);
    HOT_CHECK(ctx.report_tick_seen == 1);
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(world->TickReport().tick == 2);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 15);

    // Tick-outside push joins the observer's T+1 command in the same buffer.
    HOT_CHECK(world->Sink().Push(
        MakeCommand(0, HotOpcode::AddHealth, Neg(7))));
    HOT_CHECK(FullTick(*world, 3));
    HOT_CHECK(ctx.seen_health == 27);
    HOT_CHECK(world->TickReport().commands_applied == 2);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 27);
    HOT_CHECK(world->TickReport().rows_reset == 0);
}

HOT_TEST(overflow_attribution_and_failed_push_semantics)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(1);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(1, 16, 0, 1, 0), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    HOT_CHECK(world->Sink().Push(MakeCommand(0, HotOpcode::AddHealth, Neg(1))));
    HOT_CHECK(!world->Sink().Push(MakeCommand(0, HotOpcode::AddHealth, Neg(1))));
    HOT_CHECK(world->Sink().Dropped() == 1);
    HOT_CHECK(world->BeginTick(MakeContext(1), Epoch::FromValue(0)) ==
              HotStatus::Ok);
    HOT_CHECK(world->Sink().Dropped() == 0);
    HOT_CHECK(world->Sink().Push(MakeCommand(0, HotOpcode::AddHealth, Neg(2))));
    HOT_CHECK(!world->Sink().Push(MakeCommand(0, HotOpcode::AddHealth, Neg(2))));
    HOT_CHECK(world->Sink().Dropped() == 1);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HotTickReport report = world->TickReport();
    HOT_CHECK(report.tick == 1);
    HOT_CHECK(report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_overflow == 1);
    HOT_CHECK(report.rows_reset == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 1);

    HOT_CHECK(world->BeginTick(MakeContext(2), Epoch::FromValue(0)) ==
              HotStatus::Ok);
    HOT_CHECK(world->Sink().Dropped() == 0);
    HOT_CHECK(world->Sink().Push(MakeCommand(0, HotOpcode::AddHealth, Neg(3))));
    HOT_CHECK(!world->Sink().Push(MakeCommand(0, HotOpcode::AddHealth, Neg(3))));
    HOT_CHECK(world->Sink().Dropped() == 1);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    report = world->TickReport();
    HOT_CHECK(report.tick == 2);
    HOT_CHECK(report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_overflow == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 3);

    HOT_CHECK(FullTick(*world, 3));
    report = world->TickReport();
    HOT_CHECK(report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_overflow == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 6);
}

namespace
{

struct RefColumns
{
    std::vector<std::uint32_t> flags;
    std::vector<std::int32_t> health;
    std::vector<std::uint8_t> life;
    std::vector<std::uint64_t> taken;
    std::vector<std::uint64_t> dealt;
    std::vector<std::uint32_t> last;
    std::uint32_t applied = 0;
    std::uint32_t invalid = 0;
    std::uint32_t stale = 0;
};

[[nodiscard]] bool StructurallyValid(const HotCommand& command)
{
    if (static_cast<std::uint8_t>(command.opcode) >=
            static_cast<std::uint8_t>(HotOpcode::Count) ||
        command.column != 0 || command.aux != 0)
    {
        return false;
    }
    switch (command.opcode)
    {
    case HotOpcode::SetFlags:
    case HotOpcode::AddFlags:
    case HotOpcode::ClearFlags:
    case HotOpcode::SetLastEventTick:
        return command.a <= std::numeric_limits<std::uint32_t>::max();
    case HotOpcode::SetLifeState:
        return command.a <= 0xFFU;
    default:
        return true;
    }
}

[[nodiscard]] RefColumns ApplyReference(const std::vector<HotCommand>& cmds,
                                        std::uint32_t rows,
                                        const std::vector<SlotMeta>& metas,
                                        std::uint64_t epoch)
{
    RefColumns cols;
    cols.flags.assign(rows, 0);
    cols.health.assign(rows, 0);
    cols.life.assign(rows, 0);
    cols.taken.assign(rows, 0);
    cols.dealt.assign(rows, 0);
    cols.last.assign(rows, 0);
    std::vector<std::uint32_t> order;
    for (std::uint32_t index = 0; index < cmds.size(); ++index)
    {
        if (cmds[index].row < rows)
        {
            order.push_back(index);
        }
    }
    std::sort(order.begin(), order.end(),
              [&](std::uint32_t left, std::uint32_t right) {
                  if (cmds[left].row != cmds[right].row)
                  {
                      return cmds[left].row < cmds[right].row;
                  }
                  return left < right;
              });
    for (const HotCommand& command : cmds)
    {
        if (command.row >= rows)
        {
            ++cols.invalid;
        }
    }
    for (const std::uint32_t index : order)
    {
        const HotCommand& command = cmds[index];
        if (!StructurallyValid(command))
        {
            ++cols.invalid;
            continue;
        }
        const SlotMeta& meta = metas[command.row];
        if (meta.live == 0 || command.expected_generation != meta.gen ||
            command.expected_epoch != epoch)
        {
            ++cols.stale;
            continue;
        }
        switch (command.opcode)
        {
        case HotOpcode::SetFlags:
            cols.flags[command.row] = static_cast<std::uint32_t>(command.a);
            break;
        case HotOpcode::AddFlags:
            cols.flags[command.row] |= static_cast<std::uint32_t>(command.a);
            break;
        case HotOpcode::ClearFlags:
            cols.flags[command.row] &= ~static_cast<std::uint32_t>(command.a);
            break;
        case HotOpcode::SetHealth:
            cols.health[command.row] = static_cast<std::int32_t>(
                std::clamp<std::int64_t>(static_cast<std::int64_t>(command.a),
                                         std::numeric_limits<std::int32_t>::min(),
                                         std::numeric_limits<std::int32_t>::max()));
            break;
        case HotOpcode::AddHealth:
            cols.health[command.row] = static_cast<std::int32_t>(
                std::clamp<std::int64_t>(
                    static_cast<std::int64_t>(cols.health[command.row]) +
                        static_cast<std::int64_t>(command.a),
                    std::numeric_limits<std::int32_t>::min(),
                    std::numeric_limits<std::int32_t>::max()));
            break;
        case HotOpcode::SetLifeState:
            cols.life[command.row] = static_cast<std::uint8_t>(command.a);
            break;
        case HotOpcode::AddDamageTaken:
            if (cols.taken[command.row] >
                std::numeric_limits<std::uint64_t>::max() - command.a)
            {
                cols.taken[command.row] = std::numeric_limits<std::uint64_t>::max();
            }
            else
            {
                cols.taken[command.row] += command.a;
            }
            break;
        case HotOpcode::AddDamageDealt:
            if (cols.dealt[command.row] >
                std::numeric_limits<std::uint64_t>::max() - command.a)
            {
                cols.dealt[command.row] = std::numeric_limits<std::uint64_t>::max();
            }
            else
            {
                cols.dealt[command.row] += command.a;
            }
            break;
        case HotOpcode::SetLastEventTick:
            cols.last[command.row] = static_cast<std::uint32_t>(command.a);
            break;
        default:
            ++cols.invalid;
            continue;
        }
        ++cols.applied;
    }
    return cols;
}

} // namespace

HOT_TEST(stable_row_sort_matches_reference_model)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(4);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(32, 64, 0, 1, 0), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    std::vector<HotCommand> cmds;
    cmds.push_back(MakeCommand(2, HotOpcode::AddHealth, Neg(100)));
    cmds.push_back(MakeCommand(0, HotOpcode::SetFlags, 0x10));
    cmds.push_back(MakeCommand(2, HotOpcode::SetHealth, Neg(5)));
    cmds.push_back(MakeCommand(1, HotOpcode::AddFlags, 0x3));
    cmds.push_back(MakeCommand(2, HotOpcode::AddHealth, Neg(1)));
    cmds.push_back(MakeCommand(0, HotOpcode::AddFlags, 0x01));
    cmds.push_back(MakeCommand(3, HotOpcode::AddDamageTaken, 7));
    cmds.push_back(MakeCommand(1, HotOpcode::AddHealth, Neg(20)));
    cmds.push_back(MakeCommand(2, HotOpcode::SetLifeState, 2));
    cmds.push_back(MakeCommand(4, HotOpcode::SetFlags, 1)); // row out of range
    cmds.push_back(MakeCommand(0, HotOpcode::SetLastEventTick, 42));
    cmds.push_back(MakeCommand(1, HotOpcode::SetHealth, Neg(7)));
    cmds.push_back(MakeCommand(3, HotOpcode::SetFlags, 0x100000000ULL)); // invalid
    HotCommand bad_opcode = MakeCommand(2, HotOpcode::SetFlags, 1);
    bad_opcode.opcode = static_cast<HotOpcode>(9);
    cmds.push_back(bad_opcode);
    HotCommand bad_column = MakeCommand(2, HotOpcode::SetFlags, 1);
    bad_column.column = 1;
    cmds.push_back(bad_column);
    HotCommand bad_aux = MakeCommand(2, HotOpcode::SetFlags, 1);
    bad_aux.aux = 1;
    cmds.push_back(bad_aux);
    cmds.push_back(MakeCommand(1, HotOpcode::SetFlags, 0x80, 0, 0)); // stale gen
    cmds.push_back(MakeCommand(3, HotOpcode::AddDamageDealt, 11));
    cmds.push_back(MakeCommand(0, HotOpcode::ClearFlags, 0x10));
    cmds.push_back(MakeCommand(3, HotOpcode::AddDamageDealt, 1));
    cmds.push_back(MakeCommand(2, HotOpcode::AddFlags, 0x20));
    cmds.push_back(MakeCommand(1, HotOpcode::SetLastEventTick, 99));
    cmds.push_back(MakeCommand(99, HotOpcode::SetFlags, 1)); // row out of range
    for (const HotCommand& command : cmds)
    {
        HOT_CHECK(world->Sink().Push(command));
    }
    const RefColumns expected = ApplyReference(cmds, 4, metas, 0);
    HOT_CHECK(FullTick(*world, 1));
    const HotTickReport report = world->TickReport();
    HOT_CHECK(report.commands_applied == expected.applied);
    HOT_CHECK(report.commands_dropped_invalid == expected.invalid);
    HOT_CHECK(report.commands_dropped_stale == expected.stale);
    const HotView view = world->View();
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
    for (std::uint32_t row = 0; row < 4; ++row)
    {
        HOT_CHECK(flags[row] == expected.flags[row]);
        HOT_CHECK(health[row] == expected.health[row]);
        HOT_CHECK(life[row] == expected.life[row]);
        HOT_CHECK(taken[row] == expected.taken[row]);
        HOT_CHECK(dealt[row] == expected.dealt[row]);
        HOT_CHECK(last[row] == expected.last[row]);
    }
    HOT_CHECK(health[2] == 6);
    HOT_CHECK(flags[0] == 0x01);
    HOT_CHECK(flags[1] == 0x03);

    // Single-command fast path and single out-of-range command.
    HOT_CHECK(Push(*world, MakeCommand(0, HotOpcode::AddHealth, Neg(2))));
    HOT_CHECK(FullTick(*world, 2));
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 2);
    HOT_CHECK(Push(*world, MakeCommand(9, HotOpcode::SetFlags, 1)));
    HOT_CHECK(FullTick(*world, 3));
    HOT_CHECK(world->TickReport().commands_applied == 0);
    HOT_CHECK(world->TickReport().commands_dropped_invalid == 1);
}

namespace
{

struct OpcodeHarness
{
    std::unique_ptr<HotWorld> world;
    std::uint64_t tick = 0;

    void Expect(const HotCommand& command, std::uint32_t applied,
                std::uint32_t invalid, std::uint32_t stale)
    {
        ++tick;
        HOT_CHECK(world->Sink().Push(command));
        HOT_CHECK(FullTick(*world, tick, 0, true));
        const HotTickReport report = world->TickReport();
        HOT_CHECK(report.tick == tick);
        HOT_CHECK(report.commands_applied == applied);
        HOT_CHECK(report.commands_dropped_invalid == invalid);
        HOT_CHECK(report.commands_dropped_stale == stale);
        HOT_CHECK(report.commands_dropped_overflow == 0);
    }
    [[nodiscard]] std::int32_t Health() const
    {
        return world->View().Column<std::int32_t>(HotColumn::Health)[0];
    }
    [[nodiscard]] std::uint32_t Flags() const
    {
        return world->View().Column<std::uint32_t>(HotColumn::Flags)[0];
    }
    [[nodiscard]] std::uint8_t Life() const
    {
        return world->View().Column<std::uint8_t>(HotColumn::LifeState)[0];
    }
    [[nodiscard]] std::uint64_t Taken() const
    {
        return world->View().Column<std::uint64_t>(HotColumn::DamageTaken)[0];
    }
    [[nodiscard]] std::uint64_t Dealt() const
    {
        return world->View().Column<std::uint64_t>(HotColumn::DamageDealt)[0];
    }
    [[nodiscard]] std::uint32_t Last() const
    {
        return world->View().Column<std::uint32_t>(HotColumn::LastEventTick)[0];
    }
};

} // namespace

HOT_TEST(opcode_semantics_and_boundaries)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(2);
    metas[1].live = 0;
    OpcodeHarness harness;
    harness.world = CreateWorld(MakeConfig(8, 64, 0, 1, 0), metas,
                                std::vector<std::uint32_t>{});
    HOT_CHECK(harness.world != nullptr);
    if (harness.world == nullptr)
    {
        return;
    }
    constexpr std::uint32_t kMax32 = std::numeric_limits<std::uint32_t>::max();
    constexpr std::uint64_t kOver32 = static_cast<std::uint64_t>(kMax32) + 1U;
    OpcodeHarness& w = harness;
    w.Expect(MakeCommand(0, HotOpcode::SetFlags, kMax32), 1, 0, 0);
    HOT_CHECK(w.Flags() == kMax32);
    w.Expect(MakeCommand(0, HotOpcode::SetFlags, 0), 1, 0, 0);
    HOT_CHECK(w.Flags() == 0);
    w.Expect(MakeCommand(0, HotOpcode::AddFlags, 0x0F), 1, 0, 0);
    HOT_CHECK(w.Flags() == 0x0F);
    w.Expect(MakeCommand(0, HotOpcode::AddFlags, 0xFFFFFFF0U), 1, 0, 0);
    HOT_CHECK(w.Flags() == kMax32);
    w.Expect(MakeCommand(0, HotOpcode::ClearFlags, 0x0F), 1, 0, 0);
    HOT_CHECK(w.Flags() == 0xFFFFFFF0U);
    w.Expect(MakeCommand(0, HotOpcode::ClearFlags, kMax32), 1, 0, 0);
    HOT_CHECK(w.Flags() == 0);
    w.Expect(MakeCommand(0, HotOpcode::SetFlags, kOver32), 0, 1, 0);
    w.Expect(MakeCommand(0, HotOpcode::AddFlags, kOver32), 0, 1, 0);
    w.Expect(MakeCommand(0, HotOpcode::ClearFlags, kOver32), 0, 1, 0);
    HOT_CHECK(w.Flags() == 0);

    w.Expect(MakeCommand(0, HotOpcode::SetHealth, 0x7FFFFFFFULL), 1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::max());
    w.Expect(MakeCommand(0, HotOpcode::SetHealth, 0x80000000ULL), 1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::max());
    w.Expect(MakeCommand(0, HotOpcode::SetHealth,
                         Neg(std::int64_t{-2147483648LL})),
             1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::min());
    w.Expect(MakeCommand(0, HotOpcode::SetHealth, 0), 1, 0, 0);
    HOT_CHECK(w.Health() == 0);
    w.Expect(MakeCommand(0, HotOpcode::SetHealth, kNegative), 1, 0, 0);
    HOT_CHECK(w.Health() == -1);
    w.Expect(MakeCommand(0, HotOpcode::SetHealth, Neg(std::int64_t{-2147483648LL})), 1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::min());
    w.Expect(MakeCommand(0, HotOpcode::SetHealth, Neg(std::int64_t{-2147483649LL})), 1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::min());
    w.Expect(MakeCommand(0, HotOpcode::AddHealth, kNegative), 1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::min());
    w.Expect(MakeCommand(0, HotOpcode::SetHealth, Neg(10)), 1, 0, 0);
    w.Expect(MakeCommand(0, HotOpcode::AddHealth, Neg(std::int64_t{-10})), 1, 0, 0);
    HOT_CHECK(w.Health() == 0);
    w.Expect(MakeCommand(0, HotOpcode::AddHealth, Neg(std::int64_t{-2147483649LL})), 1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::min());
    w.Expect(MakeCommand(0, HotOpcode::AddHealth,
                         static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())),
             1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::max());
    w.Expect(MakeCommand(0, HotOpcode::AddHealth, 1), 1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::max());
    w.Expect(MakeCommand(0, HotOpcode::AddHealth,
                         static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::min())),
             1, 0, 0);
    HOT_CHECK(w.Health() == std::numeric_limits<std::int32_t>::min());
    w.Expect(MakeCommand(0, HotOpcode::SetHealth, 0), 1, 0, 0);
    w.Expect(MakeCommand(0, HotOpcode::AddHealth, 0), 1, 0, 0);
    HOT_CHECK(w.Health() == 0);

    w.Expect(MakeCommand(0, HotOpcode::SetLifeState, 0), 1, 0, 0);
    HOT_CHECK(w.Life() == 0);
    w.Expect(MakeCommand(0, HotOpcode::SetLifeState, 0xFF), 1, 0, 0);
    HOT_CHECK(w.Life() == 0xFF);
    w.Expect(MakeCommand(0, HotOpcode::SetLifeState, 0x100), 0, 1, 0);
    w.Expect(MakeCommand(0, HotOpcode::SetLifeState, kMax32), 0, 1, 0);
    HOT_CHECK(w.Life() == 0xFF);

    constexpr std::uint64_t kMax64 = std::numeric_limits<std::uint64_t>::max();
    w.Expect(MakeCommand(0, HotOpcode::AddDamageTaken, kMax64 - 1), 1, 0, 0);
    HOT_CHECK(w.Taken() == kMax64 - 1);
    w.Expect(MakeCommand(0, HotOpcode::AddDamageTaken, 1), 1, 0, 0);
    HOT_CHECK(w.Taken() == kMax64);
    w.Expect(MakeCommand(0, HotOpcode::AddDamageTaken, 5), 1, 0, 0);
    HOT_CHECK(w.Taken() == kMax64);
    w.Expect(MakeCommand(0, HotOpcode::AddDamageDealt, 0), 1, 0, 0);
    HOT_CHECK(w.Dealt() == 0);
    w.Expect(MakeCommand(0, HotOpcode::AddDamageDealt, kMax64), 1, 0, 0);
    HOT_CHECK(w.Dealt() == kMax64);
    w.Expect(MakeCommand(0, HotOpcode::AddDamageDealt, 1), 1, 0, 0);
    HOT_CHECK(w.Dealt() == kMax64);

    w.Expect(MakeCommand(0, HotOpcode::SetLastEventTick, 0), 1, 0, 0);
    w.Expect(MakeCommand(0, HotOpcode::SetLastEventTick, kMax32), 1, 0, 0);
    HOT_CHECK(w.Last() == kMax32);
    w.Expect(MakeCommand(0, HotOpcode::SetLastEventTick, kOver32), 0, 1, 0);
    HOT_CHECK(w.Last() == kMax32);

    HotCommand invalid = MakeCommand(0, HotOpcode::SetFlags, 1);
    invalid.opcode = static_cast<HotOpcode>(9);
    w.Expect(invalid, 0, 1, 0);
    invalid.opcode = static_cast<HotOpcode>(255);
    w.Expect(invalid, 0, 1, 0);
    HotCommand bad_column = MakeCommand(0, HotOpcode::SetFlags, 1);
    bad_column.column = 1;
    w.Expect(bad_column, 0, 1, 0);
    HotCommand bad_aux = MakeCommand(0, HotOpcode::SetFlags, 1);
    bad_aux.aux = 1;
    w.Expect(bad_aux, 0, 1, 0);
    HOT_CHECK(w.Flags() == 0);

    // Out-of-range row is invalid regardless of its other fields.
    w.Expect(MakeCommand(4, HotOpcode::SetFlags, 1), 0, 1, 0);
    // Dead row: structural validation runs before staleness.
    w.Expect(MakeCommand(1, HotOpcode::SetHealth, 1), 0, 0, 1);
    HotCommand dead_invalid = MakeCommand(1, HotOpcode::SetFlags, 1);
    dead_invalid.opcode = static_cast<HotOpcode>(9);
    w.Expect(dead_invalid, 0, 1, 0);
    w.Expect(MakeCommand(1, HotOpcode::SetFlags, kOver32), 0, 1, 0);
    w.Expect(MakeCommand(1, HotOpcode::SetFlags, 1, 0, 0), 0, 0, 1);
    w.Expect(MakeCommand(0, HotOpcode::SetFlags, 1, 1, 1), 0, 0, 1);
    HOT_CHECK(w.Flags() == 0);
}

HOT_TEST(lazy_reset_rows_and_epochs)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(4);
    metas[3].live = 0;
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(16, 64, 0, 4, 1), metas, std::vector<std::uint32_t>{0});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    ChecksumContext ctx;
    HOT_CHECK(world->RegisterObserver(ChecksumObserver, &ctx) == HotStatus::Ok);
    const auto push = [&](const HotCommand& command) {
        HOT_CHECK(world->Sink().Push(command));
    };

    push(MakeCommand(0, HotOpcode::SetFlags, 0xAA));
    push(MakeCommand(0, HotOpcode::SetHealth, 100));
    push(MakeCommand(1, HotOpcode::SetHealth, 50));
    push(MakeCommand(2, HotOpcode::AddDamageTaken, 7));
    push(MakeCommand(2, HotOpcode::SetLastEventTick, 5));
    push(MakeCommand(2, HotOpcode::SetLifeState, 2));
    HOT_CHECK(FullTick(*world, 1));
    HOT_CHECK(world->TickReport().rows_reset == 3);
    HOT_CHECK(world->TickReport().commands_applied == 6);
    HOT_CHECK(ctx.checksum == 334);
    HOT_CHECK(ctx.live_rows == 3);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[3] == 0);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[0] == 0xAA);

    HOT_CHECK(FullTick(*world, 2));
    HOT_CHECK(world->TickReport().rows_reset == 0);
    HOT_CHECK(ctx.checksum == 334);

    // Detach: non-live row is not reset, keeps stale values, is invisible to
    // the observer and rejects commands as stale.
    metas[1].live = 0;
    push(MakeCommand(1, HotOpcode::AddHealth, Neg(10)));
    HOT_CHECK(FullTick(*world, 3));
    HOT_CHECK(world->TickReport().rows_reset == 0);
    HOT_CHECK(world->TickReport().commands_dropped_stale == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[1] == 50);
    HOT_CHECK(!world->View().Live(1));
    HOT_CHECK(ctx.checksum == 284);
    HOT_CHECK(ctx.live_rows == 2);

    // Rebind with a new generation resets the row before applying.
    metas[1].gen = 2;
    metas[1].live = 1;
    push(MakeCommand(1, HotOpcode::AddHealth, Neg(10), 1));
    push(MakeCommand(1, HotOpcode::SetHealth, 77, 2));
    HOT_CHECK(FullTick(*world, 4));
    HOT_CHECK(world->TickReport().rows_reset == 1);
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(world->TickReport().commands_dropped_stale == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[1] == 77);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[0] == 0xAA);
    HOT_CHECK(ctx.checksum == 361);
    HOT_CHECK(ctx.live_rows == 3);

    // Epoch change resets every live row; a detached row keeps its residual
    // values until it is re-live with a new generation in the new epoch.
    metas[2].live = 0;
    push(MakeCommand(0, HotOpcode::SetFlags, 0x01, 1, 0));
    push(MakeCommand(1, HotOpcode::AddDamageTaken, 3, 2, 5));
    HOT_CHECK(FullTick(*world, 5, 5));
    HOT_CHECK(world->TickReport().rows_reset == 2);
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(world->TickReport().commands_dropped_stale == 1);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[0] == 0);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[1] == 0);
    HOT_CHECK(world->View().Column<std::uint64_t>(HotColumn::DamageTaken)[1] == 3);
    HOT_CHECK(world->View().Column<std::uint8_t>(HotColumn::LifeState)[2] == 2);
    HOT_CHECK(world->View().Column<std::uint64_t>(HotColumn::DamageTaken)[2] == 7);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::LastEventTick)[2] == 5);
    HOT_CHECK(ctx.checksum == 3);
    HOT_CHECK(ctx.live_rows == 2);

    metas[2].gen = 2;
    metas[2].live = 1;
    push(MakeCommand(2, HotOpcode::SetHealth, 9, 2, 5));
    HOT_CHECK(FullTick(*world, 6, 5));
    HOT_CHECK(world->TickReport().rows_reset == 1);
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[2] == 9);
    HOT_CHECK(world->View().Column<std::uint8_t>(HotColumn::LifeState)[2] == 0);
    HOT_CHECK(world->View().Column<std::uint64_t>(HotColumn::DamageTaken)[2] == 0);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::LastEventTick)[2] == 0);
    HOT_CHECK(ctx.checksum == 12);
    HOT_CHECK(ctx.live_rows == 3);

    HOT_CHECK(FullTick(*world, 7, 6));
    HOT_CHECK(world->TickReport().rows_reset == 3);
    HOT_CHECK(ctx.checksum == 0);
    HOT_CHECK(ctx.live_rows == 3);
}

namespace
{

struct ZeroAllocContext
{
    HotWorld* world = nullptr;
    std::array<HotTimerAddResult, 3> handles{};
    std::uint32_t observer_calls = 0;
    std::uint32_t timer_calls = 0;
};

void ZeroAllocTimerCallback(void* context, std::uint64_t payload,
                            const HotView& /*view*/, HotCommandSink& sink,
                            HotTickArena& arena) noexcept
{
    ZeroAllocContext& ctx = *static_cast<ZeroAllocContext*>(context);
    ++ctx.timer_calls;
    HotCommand command = MakeCommand(0, HotOpcode::AddDamageTaken, payload);
    (void)sink.Push(command);
    (void)arena.Alloc(8, 8);
}

void ZeroAllocObserver(void* context, const HotView& view,
                       HotCommandSink& sink, HotTickArena& arena) noexcept
{
    ZeroAllocContext& ctx = *static_cast<ZeroAllocContext*>(context);
    ++ctx.observer_calls;
    (void)view.RowCount();
    (void)arena.Alloc(16, 8);
    (void)arena.Alloc(1, 3);  // invalid alignment -> overflow counter
    (void)arena.Alloc(64, 8); // does not fit after 16 bytes -> overflow
    for (std::uint32_t i = 0; i < 5; ++i)
    {
        HotCommand command = MakeCommand(0, HotOpcode::AddHealth, 1);
        (void)sink.Push(command); // buffer capacity 4: the fifth fails
    }
    ctx.handles[0] =
        ctx.world->AddTimer(1, ZeroAllocTimerCallback, &ctx, 1);
    ctx.handles[1] =
        ctx.world->AddTimer(1, ZeroAllocTimerCallback, &ctx, 2);
    ctx.handles[2] =
        ctx.world->AddTimer(1, ZeroAllocTimerCallback, &ctx, 3);
    (void)ctx.world->CancelTimer(ctx.handles[1].handle);
    (void)ctx.world->TickReport();
    (void)ctx.world->Phase();
}

} // namespace

HOT_TEST(zero_allocation_hot_tick_and_failure_paths)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(8);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(4, 32, 2, 4, 1), metas, std::vector<std::uint32_t>{0});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    ZeroAllocContext ctx;
    ctx.world = world.get();
    HOT_CHECK(world->RegisterObserver(ZeroAllocObserver, &ctx) == HotStatus::Ok);
    std::uint32_t status_bad = 0;
    {
        p4test::ScopedAllocCount counter;
        for (std::uint64_t tick = 1; tick <= 4; ++tick)
        {
            const HotTickContext tick_ctx = MakeContext(tick, tick * 10);
            if (world->BeginTick(tick_ctx, Epoch::FromValue(0)) != HotStatus::Ok)
            {
                ++status_bad;
            }
            if (world->BeginTick(tick_ctx, Epoch::FromValue(0)) !=
                HotStatus::InvalidPhase)
            {
                ++status_bad;
            }
            if (world->ApplyCommands() != HotStatus::Ok)
            {
                ++status_bad;
            }
            if (world->RunObservers() != HotStatus::Ok)
            {
                ++status_bad;
            }
            if (world->EndTick() != HotStatus::Ok)
            {
                ++status_bad;
            }
        }
        const p4test::AllocStats stats = counter.Stop();
        HOT_CHECK(stats.count == 0);
        HOT_CHECK(stats.bytes == 0);
    }
    HOT_CHECK(status_bad == 0);
    HOT_CHECK(ctx.observer_calls == 4);
    HOT_CHECK(ctx.timer_calls >= 1);
    const HotTickReport report = world->TickReport();
    HOT_CHECK(report.tick == 4);
    HOT_CHECK(report.observers_run == 1);
    HOT_CHECK(report.timers_fired >= 1);
    HOT_CHECK(report.commands_dropped_overflow >= 1);
    HOT_CHECK(report.arena_allocations >= 1);
    HOT_CHECK(report.arena_overflow >= 2);
}

namespace
{

void DummyObserver(void* /*context*/, const HotView& /*view*/,
                   HotCommandSink& /*sink*/, HotTickArena& /*arena*/) noexcept
{
}

void DummyTimer(void* /*context*/, std::uint64_t /*payload*/,
                const HotView& /*view*/, HotCommandSink& /*sink*/,
                HotTickArena& /*arena*/) noexcept
{
}

struct ReentryContext
{
    HotWorld* world = nullptr;
    std::uint32_t calls = 0;
    std::uint32_t bad = 0;
    std::uint64_t report_tick = 0;
    bool allowed_ok = true;
};

void ReentrantObserver(void* context, const HotView& view,
                       HotCommandSink& sink, HotTickArena& arena) noexcept
{
    ReentryContext& ctx = *static_cast<ReentryContext*>(context);
    ++ctx.calls;
    ctx.report_tick = ctx.world->TickReport().tick;
    if (ctx.world->BeginTick(MakeContext(100), Epoch::FromValue(0)) !=
            HotStatus::InvalidPhase ||
        ctx.world->ApplyCommands() != HotStatus::InvalidPhase ||
        ctx.world->RunObservers() != HotStatus::InvalidPhase ||
        ctx.world->EndTick() != HotStatus::InvalidPhase ||
        ctx.world->RegisterObserver(DummyObserver, nullptr) !=
            HotStatus::InvalidPhase ||
        ctx.world->RegisterObserver(nullptr, nullptr) !=
            HotStatus::InvalidArgument)
    {
        ++ctx.bad;
    }
    if (ctx.world->Phase() != HotPhase::Observe ||
        view.Context().phase != HotPhase::Observe)
    {
        ++ctx.bad;
    }
    HotCommand command = MakeCommand(0, HotOpcode::AddHealth, 1);
    HotTimerAddResult timer =
        ctx.world->AddTimer(1, DummyTimer, nullptr, 0);
    const std::span<std::byte> memory = arena.Alloc(8, 8);
    const bool push_ok = sink.Push(command);
    const bool cancel_ok =
        timer.status == HotStatus::Ok &&
        ctx.world->CancelTimer(timer.handle) == HotStatus::Ok;
    if (!push_ok || memory.size() != 8 || !cancel_ok)
    {
        ctx.allowed_ok = false;
    }
}

struct TimerReentryContext
{
    HotWorld* world = nullptr;
    std::uint32_t calls = 0;
    std::uint32_t bad = 0;
    std::uint64_t report_tick = 0;
    std::uint16_t phase_seen = 0;
};

void ReentrantTimer(void* context, std::uint64_t /*payload*/,
                    const HotView& view, HotCommandSink& sink,
                    HotTickArena& arena) noexcept
{
    TimerReentryContext& ctx = *static_cast<TimerReentryContext*>(context);
    ++ctx.calls;
    ctx.phase_seen = static_cast<std::uint16_t>(view.Context().phase);
    ctx.report_tick = ctx.world->TickReport().tick;
    if (ctx.world->BeginTick(MakeContext(100), Epoch::FromValue(0)) !=
            HotStatus::InvalidPhase ||
        ctx.world->ApplyCommands() != HotStatus::InvalidPhase ||
        ctx.world->RunObservers() != HotStatus::InvalidPhase ||
        ctx.world->EndTick() != HotStatus::InvalidPhase ||
        ctx.world->RegisterObserver(DummyObserver, nullptr) !=
            HotStatus::InvalidPhase)
    {
        ++ctx.bad;
    }
    if (view.Context().phase != HotPhase::Apply ||
        ctx.world->Phase() != HotPhase::Apply)
    {
        ++ctx.bad;
    }
    HotCommand command = MakeCommand(0, HotOpcode::AddHealth, 1);
    (void)sink.Push(command);
    (void)arena.Alloc(8, 8);
    (void)ctx.world->AddTimer(1, ReentrantTimer, &ctx, 0);
}

} // namespace

HOT_TEST(reentry_rejected_in_observer_and_timer_callbacks)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(2);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(8, 64, 4, 4, 2), metas, std::vector<std::uint32_t>{0});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    ReentryContext observer_ctx;
    observer_ctx.world = world.get();
    TimerReentryContext timer_ctx;
    timer_ctx.world = world.get();
    HOT_CHECK(world->RegisterObserver(ReentrantObserver, &observer_ctx) ==
              HotStatus::Ok);
    HotTimerAddResult timer = world->AddTimer(1, ReentrantTimer, &timer_ctx, 0);
    HOT_CHECK(timer.status == HotStatus::Ok);
    // RegisterObserver before the first tick (Idle) returns InvalidPhase only
    // when not Idle; during Apply it must fail too.
    HOT_CHECK(world->BeginTick(MakeContext(1), Epoch::FromValue(0)) ==
              HotStatus::Ok);
    HOT_CHECK(world->RegisterObserver(DummyObserver, nullptr) ==
              HotStatus::InvalidPhase);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HOT_CHECK(observer_ctx.calls == 1);
    HOT_CHECK(observer_ctx.bad == 0);
    HOT_CHECK(observer_ctx.allowed_ok);
    HOT_CHECK(observer_ctx.report_tick == 0);
    HOT_CHECK(timer_ctx.calls == 1);
    HOT_CHECK(timer_ctx.bad == 0);
    HOT_CHECK(timer_ctx.report_tick == 0);
    HOT_CHECK(timer_ctx.phase_seen == static_cast<std::uint16_t>(HotPhase::Apply));
    HotTickReport report = world->TickReport();
    HOT_CHECK(report.timers_fired == 1);
    HOT_CHECK(report.observers_run == 1);

    HOT_CHECK(FullTick(*world, 2));
    HOT_CHECK(observer_ctx.calls == 2);
    HOT_CHECK(timer_ctx.calls == 2);
    HOT_CHECK(timer_ctx.report_tick == 1);
    report = world->TickReport();
    HOT_CHECK(report.commands_applied == 2); // observer + timer push from tick 1
    HOT_CHECK(world->BeginTick(MakeContext(3), Epoch::FromValue(0)) ==
              HotStatus::Ok);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HOT_CHECK(world->View().Column<std::int32_t>(HotColumn::Health)[0] == 4);
}
