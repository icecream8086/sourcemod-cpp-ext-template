#include "world_hot_impl.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <utility>

namespace template_ext
{
namespace
{

[[nodiscard]] bool MultiplyFits(std::uint64_t left, std::uint64_t right,
                                std::uint64_t& out) noexcept
{
    if (left != 0 && right > std::numeric_limits<std::uint64_t>::max() / left)
    {
        return false;
    }
    out = left * right;
    return true;
}

[[nodiscard]] bool AddFits(std::uint64_t left, std::uint64_t right,
                           std::uint64_t& out) noexcept
{
    if (right > std::numeric_limits<std::uint64_t>::max() - left)
    {
        return false;
    }
    out = left + right;
    return true;
}

} // namespace

Result<HotWorld>
HotWorld::Create(const HotWorldConfig& config,
                 std::span<const SlotMeta> slot_metas,
                 std::span<const std::uint32_t> player_rows)
{
    // Fixed validation order (layout contract section 4.1).
    if (config.timer_buckets == 0)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "hot: timer_buckets must be positive");
    }
    if (config.column_mask != 0)
    {
        return Fail(ErrorKind::InvalidArgument,
                    "hot: column_mask is reserved and must be zero");
    }
    if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t))
    {
        if (slot_metas.size() >
            static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "hot: row count exceeds uint32 range");
        }
    }
    const std::uint64_t rows64 = static_cast<std::uint64_t>(slot_metas.size());
    bool has_previous = false;
    std::uint32_t previous = 0;
    for (const std::uint32_t row : player_rows)
    {
        if (static_cast<std::uint64_t>(row) >= rows64 ||
            (has_previous && row <= previous))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "hot: player_rows must be strictly ascending and in range");
        }
        previous = row;
        has_previous = true;
    }

    const std::uint64_t max_commands = config.max_commands;
    const std::uint64_t arena_bytes = config.arena_bytes;
    const std::uint64_t max_timers = config.max_timers;
    const std::uint64_t timer_buckets = config.timer_buckets;
    const std::uint64_t max_observers = config.max_observers;
    const std::uint64_t player_count =
        static_cast<std::uint64_t>(player_rows.size());
    const std::uint64_t size_max =
        static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max());
    bool sizes_ok = true;
    std::uint64_t bytes = 0;
    const auto require_mul = [&](std::uint64_t count,
                                 std::uint64_t element) noexcept {
        if (!MultiplyFits(count, element, bytes) || bytes > size_max)
        {
            sizes_ok = false;
        }
    };
    const auto require_add = [&](std::uint64_t left,
                                 std::uint64_t right) noexcept {
        if (!AddFits(left, right, bytes) || bytes > size_max)
        {
            sizes_ok = false;
        }
    };
    require_mul(rows64, sizeof(std::uint32_t));  // Flags
    require_mul(rows64, sizeof(std::int32_t));   // Health
    require_mul(rows64, sizeof(std::uint8_t));   // LifeState
    require_mul(rows64, sizeof(std::uint64_t));  // DamageTaken
    require_mul(rows64, sizeof(std::uint64_t));  // DamageDealt
    require_mul(rows64, sizeof(std::uint32_t));  // LastEventTick
    require_mul(rows64, sizeof(std::uint64_t));  // stamp_gen
    require_mul(rows64, sizeof(std::uint64_t));  // stamp_epoch
    require_mul(player_count, sizeof(std::uint32_t));
    require_mul(max_commands, sizeof(HotCommand)); // each command buffer
    require_mul(max_commands, sizeof(HotCommand));
    require_mul(rows64, sizeof(std::uint32_t)); // row_counts
    require_mul(max_commands, sizeof(std::uint32_t)); // order
    require_add(arena_bytes, 63U); // arena base alignment slack
    require_mul(max_timers, sizeof(Impl::TimerEntry));
    require_mul(max_timers, sizeof(Impl::FiredTimer));
    require_mul(timer_buckets, sizeof(std::uint32_t));
    require_mul(max_observers, sizeof(Impl::ObserverEntry));
    if (!sizes_ok)
    {
        return Fail(ErrorKind::InvalidArgument, "hot: size overflow");
    }

    const std::uint32_t row_count = static_cast<std::uint32_t>(rows64);
    const std::uint32_t player_row_count =
        static_cast<std::uint32_t>(player_count);
    try
    {
        auto impl = std::make_unique<Impl>();
        impl->slots_ = slot_metas;
        impl->row_count_ = row_count;
        impl->player_row_count_ = player_row_count;
        impl->max_commands_ = config.max_commands;
        impl->arena_capacity_ = config.arena_bytes;
        impl->max_timers_ = config.max_timers;
        impl->timer_buckets_ = config.timer_buckets;
        impl->max_observers_ = config.max_observers;

        impl->flags_.resize(row_count);
        impl->health_.resize(row_count);
        impl->life_state_.resize(row_count);
        impl->damage_taken_.resize(row_count);
        impl->damage_dealt_.resize(row_count);
        impl->last_event_tick_.resize(row_count);
        impl->stamp_gen_.resize(row_count);
        impl->stamp_epoch_.resize(row_count);
        impl->player_rows_.resize(player_row_count);
        if (player_row_count > 0)
        {
            std::span<std::uint32_t> destination(impl->player_rows_);
            std::copy(player_rows.begin(), player_rows.end(),
                      destination.begin());
        }
        impl->buffer0_.cmds.resize(config.max_commands);
        impl->buffer1_.cmds.resize(config.max_commands);
        impl->row_counts_.resize(row_count);
        impl->order_.resize(config.max_commands);

        const std::size_t arena_storage_size =
            static_cast<std::size_t>(arena_bytes + 63U);
        impl->arena_storage_.resize(arena_storage_size);
        const auto raw_arena = reinterpret_cast<std::uintptr_t>(
            impl->arena_storage_.data());
        const std::uintptr_t aligned_arena =
            (raw_arena + static_cast<std::uintptr_t>(63U)) &
            ~static_cast<std::uintptr_t>(63U);
        impl->arena_base_ = reinterpret_cast<std::byte*>(aligned_arena);
        impl->arena_.base_ = impl->arena_base_;
        impl->arena_.report_ = &impl->work_;
        impl->arena_.capacity_ = config.arena_bytes;
        impl->arena_.used_ = 0;

        impl->timers_.resize(config.max_timers);
        if (config.max_timers > 0)
        {
            std::span<Impl::TimerEntry> timers(impl->timers_);
            for (std::uint32_t index = 0; index < config.max_timers; ++index)
            {
                timers[index].next =
                    (index + 1U < config.max_timers)
                        ? static_cast<std::uint32_t>(index + 1U)
                        : hot_detail::kNoIndex;
                timers[index].prev = hot_detail::kNoIndex;
            }
            impl->timer_free_head_ = 0;
        }
        else
        {
            impl->timer_free_head_ = hot_detail::kNoIndex;
        }
        impl->bucket_heads_.resize(config.timer_buckets);
        {
            std::span<std::uint32_t> heads(impl->bucket_heads_);
            std::fill(heads.begin(), heads.end(), hot_detail::kNoIndex);
        }
        impl->fired_.resize(config.max_timers);
        impl->observers_.resize(config.max_observers);
        impl->observer_count_ = 0;

        impl->columns_ =
            std::array<hot_detail::ColumnDesc, hot_detail::kHotColumnCount>{
                hot_detail::ColumnDesc{impl->flags_.data(), row_count,
                                       HotColumnType::UInt32},
                hot_detail::ColumnDesc{impl->health_.data(), row_count,
                                       HotColumnType::Int32},
                hot_detail::ColumnDesc{impl->life_state_.data(), row_count,
                                       HotColumnType::UInt8},
                hot_detail::ColumnDesc{impl->damage_taken_.data(), row_count,
                                       HotColumnType::UInt64},
                hot_detail::ColumnDesc{impl->damage_dealt_.data(), row_count,
                                       HotColumnType::UInt64},
                hot_detail::ColumnDesc{impl->last_event_tick_.data(), row_count,
                                       HotColumnType::UInt32},
            };
        return HotWorld(std::move(impl));
    }
    catch (const std::bad_alloc&)
    {
        return Fail(ErrorKind::Internal, "hot: allocation failed");
    }
    catch (const std::length_error&)
    {
        return Fail(ErrorKind::Internal, "hot: allocation failed");
    }
}

} // namespace template_ext
