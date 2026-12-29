#include "world_hot_impl.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace template_ext
{

// ---------------------------------------------------------------------------
// Borrowed command sink (append-only, capacity check only)
// ---------------------------------------------------------------------------

bool HotCommandSink::Push(const HotCommand& command) noexcept
{
    if (owner_ == nullptr)
    {
        return false;
    }
    return static_cast<HotWorld::Impl*>(owner_)->PushCommand(command);
}

std::uint32_t HotCommandSink::Dropped() const noexcept
{
    if (owner_ == nullptr)
    {
        return 0;
    }
    return static_cast<const HotWorld::Impl*>(owner_)->Dropped();
}

bool HotWorld::Impl::PushCommand(const HotCommand& command) noexcept
{
    CommandBuffer& buffer = Buffer(nxt_);
    if (buffer.count >= max_commands_)
    {
        if (buffer.overflow_count <
            std::numeric_limits<std::uint32_t>::max())
        {
            ++buffer.overflow_count;
        }
        return false;
    }
    std::span<HotCommand> storage(buffer.cmds);
    storage[buffer.count] = command;
    ++buffer.count;
    return true;
}

std::uint32_t HotWorld::Impl::Dropped() const noexcept
{
    return Buffer(nxt_).overflow_count;
}

// ---------------------------------------------------------------------------
// Apply = lazy row reconciliation + stable counting sort + per-command
// validation/application + current-buffer cleanup. No allocation.
// ---------------------------------------------------------------------------

void HotWorld::Impl::ReconcileRows() noexcept
{
    if (row_count_ == 0)
    {
        return;
    }
    const std::span<const SlotMeta> slots = slots_;
    std::span<std::uint32_t> flags(flags_);
    std::span<std::int32_t> health(health_);
    std::span<std::uint8_t> life_state(life_state_);
    std::span<std::uint64_t> damage_taken(damage_taken_);
    std::span<std::uint64_t> damage_dealt(damage_dealt_);
    std::span<std::uint32_t> last_event_tick(last_event_tick_);
    std::span<std::uint64_t> stamp_gen(stamp_gen_);
    std::span<std::uint64_t> stamp_epoch(stamp_epoch_);
    for (std::uint32_t row = 0; row < row_count_; ++row)
    {
        const SlotMeta meta = slots[row];
        if (meta.live != 0 &&
            (stamp_gen[row] != meta.gen || stamp_epoch[row] != epoch_))
        {
            flags[row] = 0;
            health[row] = 0;
            life_state[row] = 0;
            damage_taken[row] = 0;
            damage_dealt[row] = 0;
            last_event_tick[row] = 0;
            stamp_gen[row] = meta.gen;
            stamp_epoch[row] = epoch_;
            ++work_.rows_reset;
        }
    }
}

void HotWorld::Impl::ApplyOne(const HotCommand& command) noexcept
{
    if (command.row >= row_count_)
    {
        ++work_.commands_dropped_invalid;
        return;
    }
    const std::uint8_t raw_opcode = static_cast<std::uint8_t>(command.opcode);
    bool structure_ok = raw_opcode < static_cast<std::uint8_t>(HotOpcode::Count) &&
                        command.column == 0 && command.aux == 0;
    if (structure_ok)
    {
        switch (raw_opcode)
        {
        case static_cast<std::uint8_t>(HotOpcode::SetFlags):
        case static_cast<std::uint8_t>(HotOpcode::AddFlags):
        case static_cast<std::uint8_t>(HotOpcode::ClearFlags):
            structure_ok =
                command.a <= std::numeric_limits<std::uint32_t>::max();
            break;
        case static_cast<std::uint8_t>(HotOpcode::SetLifeState):
            structure_ok = command.a <= 0xFFU;
            break;
        case static_cast<std::uint8_t>(HotOpcode::SetLastEventTick):
            structure_ok =
                command.a <= std::numeric_limits<std::uint32_t>::max();
            break;
        case static_cast<std::uint8_t>(HotOpcode::SetHealth):
        case static_cast<std::uint8_t>(HotOpcode::AddHealth):
        case static_cast<std::uint8_t>(HotOpcode::AddDamageTaken):
        case static_cast<std::uint8_t>(HotOpcode::AddDamageDealt):
            break;
        default:
            structure_ok = false;
            break;
        }
    }
    if (!structure_ok)
    {
        ++work_.commands_dropped_invalid;
        return;
    }
    const std::span<const SlotMeta> slots = slots_;
    const SlotMeta& meta = slots[command.row];
    if (meta.live == 0 || command.expected_generation != meta.gen ||
        command.expected_epoch != epoch_)
    {
        ++work_.commands_dropped_stale;
        return;
    }
    std::span<std::uint32_t> flags(flags_);
    std::span<std::int32_t> health(health_);
    std::span<std::uint8_t> life_state(life_state_);
    std::span<std::uint64_t> damage_taken(damage_taken_);
    std::span<std::uint64_t> damage_dealt(damage_dealt_);
    std::span<std::uint32_t> last_event_tick(last_event_tick_);
    switch (raw_opcode)
    {
    case static_cast<std::uint8_t>(HotOpcode::SetFlags):
        flags[command.row] = static_cast<std::uint32_t>(command.a);
        break;
    case static_cast<std::uint8_t>(HotOpcode::AddFlags):
        flags[command.row] |= static_cast<std::uint32_t>(command.a);
        break;
    case static_cast<std::uint8_t>(HotOpcode::ClearFlags):
        flags[command.row] &= ~static_cast<std::uint32_t>(command.a);
        break;
    case static_cast<std::uint8_t>(HotOpcode::SetHealth):
        health[command.row] =
            hot_detail::ClampHealth(static_cast<std::int64_t>(command.a));
        break;
    case static_cast<std::uint8_t>(HotOpcode::AddHealth):
        health[command.row] = hot_detail::AddHealthClamped(
            health[command.row], static_cast<std::int64_t>(command.a));
        break;
    case static_cast<std::uint8_t>(HotOpcode::SetLifeState):
        life_state[command.row] = static_cast<std::uint8_t>(command.a);
        break;
    case static_cast<std::uint8_t>(HotOpcode::AddDamageTaken):
        damage_taken[command.row] = hot_detail::SaturatingAddU64(
            damage_taken[command.row], command.a);
        break;
    case static_cast<std::uint8_t>(HotOpcode::AddDamageDealt):
        damage_dealt[command.row] = hot_detail::SaturatingAddU64(
            damage_dealt[command.row], command.a);
        break;
    case static_cast<std::uint8_t>(HotOpcode::SetLastEventTick):
        last_event_tick[command.row] = static_cast<std::uint32_t>(command.a);
        break;
    default:
        return;
    }
    ++work_.commands_applied;
}

void HotWorld::Impl::ApplyCommandBuffer() noexcept
{
    ReconcileRows();
    CommandBuffer& buffer = Buffer(cur_);
    const std::uint32_t count = buffer.count;
    if (count == 1)
    {
        ApplyOne(std::span<const HotCommand>(buffer.cmds).first(1)[0]);
    }
    else if (count > 1)
    {
        if (row_count_ == 0)
        {
            work_.commands_dropped_invalid = hot_detail::SaturatingAddU32(
                work_.commands_dropped_invalid, count);
        }
        else
        {
            std::span<std::uint32_t> counts(row_counts_);
            std::fill(counts.begin(), counts.end(), 0U);
            const std::span<const HotCommand> cmds =
                std::span<const HotCommand>(buffer.cmds).first(count);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const std::uint32_t row = cmds[i].row;
                if (row < row_count_)
                {
                    ++counts[row];
                }
            }
            std::uint32_t sum = 0;
            for (std::uint32_t row = 0; row < row_count_; ++row)
            {
                const std::uint32_t bucket = counts[row];
                counts[row] = sum;
                sum += bucket;
            }
            const std::span<std::uint32_t> order =
                std::span<std::uint32_t>(order_).first(count);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const std::uint32_t row = cmds[i].row;
                if (row < row_count_)
                {
                    const std::uint32_t position = counts[row];
                    order[position] = i;
                    counts[row] = position + 1;
                }
            }
            const std::uint32_t out_of_range = count - sum;
            if (out_of_range > 0)
            {
                work_.commands_dropped_invalid = hot_detail::SaturatingAddU32(
                    work_.commands_dropped_invalid, out_of_range);
            }
            for (std::uint32_t k = 0; k < sum; ++k)
            {
                ApplyOne(cmds[order[k]]);
            }
        }
    }
    work_.commands_dropped_overflow = hot_detail::SaturatingAddU32(
        work_.commands_dropped_overflow, buffer.overflow_count);
    buffer.count = 0;
    buffer.overflow_count = 0;
}

} // namespace template_ext
