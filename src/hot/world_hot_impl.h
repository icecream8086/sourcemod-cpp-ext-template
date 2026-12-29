#pragma once

// Private HotWorld implementation shared by the hot sources and the cold
// factory. Fixed storage, raw spans and scalar bookkeeping only: no vector
// growth, no allocation, no logging, no exceptions and no virtual calls.

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <vector>

#include "template_ext/hot_world.h"

namespace template_ext
{
namespace hot_detail
{

inline constexpr std::uint32_t kNoIndex = 0xFFFFFFFFU;
inline constexpr std::size_t kHotColumnCount = 6;

[[nodiscard]] inline std::uint32_t
SaturatingAddU32(std::uint32_t value, std::uint32_t add) noexcept
{
    const std::uint32_t max = std::numeric_limits<std::uint32_t>::max();
    return value > max - add ? max : static_cast<std::uint32_t>(value + add);
}

[[nodiscard]] inline std::uint64_t
SaturatingAddU64(std::uint64_t value, std::uint64_t add) noexcept
{
    const std::uint64_t max = std::numeric_limits<std::uint64_t>::max();
    return value > max - add ? max : static_cast<std::uint64_t>(value + add);
}

[[nodiscard]] inline std::int32_t ClampHealth(std::int64_t value) noexcept
{
    if (value > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()))
    {
        return std::numeric_limits<std::int32_t>::max();
    }
    if (value < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()))
    {
        return std::numeric_limits<std::int32_t>::min();
    }
    return static_cast<std::int32_t>(value);
}

// Mathematical integer addition clamped to int32 without signed overflow.
[[nodiscard]] inline std::int32_t
AddHealthClamped(std::int32_t current, std::int64_t delta) noexcept
{
    const std::int64_t wide = static_cast<std::int64_t>(current);
    if (delta > 0)
    {
        if (wide > std::numeric_limits<std::int64_t>::max() - delta)
        {
            return std::numeric_limits<std::int32_t>::max();
        }
        return ClampHealth(wide + delta);
    }
    if (delta < 0)
    {
        if (wide < std::numeric_limits<std::int64_t>::min() - delta)
        {
            return std::numeric_limits<std::int32_t>::min();
        }
        return ClampHealth(wide + delta);
    }
    return static_cast<std::int32_t>(current);
}

} // namespace hot_detail

struct HotWorld::Impl
{
    struct CommandBuffer
    {
        std::vector<HotCommand> cmds{};
        std::uint32_t count = 0;
        std::uint32_t overflow_count = 0;
    };

    struct TimerEntry
    {
        HotTimerCallback callback = nullptr;
        void* context = nullptr;
        std::uint64_t payload = 0;
        std::uint64_t due_tick = 0;
        std::uint64_t generation = 0;
        std::uint32_t bucket = 0;
        std::uint32_t next = hot_detail::kNoIndex;
        std::uint32_t prev = hot_detail::kNoIndex;
        bool active = false;
    };

    struct FiredTimer
    {
        HotTimerCallback callback = nullptr;
        void* context = nullptr;
        std::uint64_t payload = 0;
    };

    struct ObserverEntry
    {
        HotObserver observer = nullptr;
        void* context = nullptr;
    };

    Impl() noexcept : arena_(nullptr, &work_, 0) {}
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    [[nodiscard]] CommandBuffer& Buffer(std::uint8_t index) noexcept
    {
        return index == 0 ? buffer0_ : buffer1_;
    }
    [[nodiscard]] const CommandBuffer& Buffer(std::uint8_t index) const noexcept
    {
        return index == 0 ? buffer0_ : buffer1_;
    }

    [[nodiscard]] HotView MakeView() const noexcept;
    [[nodiscard]] HotCommandSink MakeSink() noexcept;
    [[nodiscard]] bool PushCommand(const HotCommand& command) noexcept;
    [[nodiscard]] std::uint32_t Dropped() const noexcept;

    [[nodiscard]] HotStatus BeginTick(const HotTickContext& ctx,
                                      Epoch protocol_epoch) noexcept;
    [[nodiscard]] HotStatus ApplyCommands() noexcept;
    [[nodiscard]] HotStatus RunObservers() noexcept;
    [[nodiscard]] HotStatus EndTick() noexcept;
    [[nodiscard]] HotStatus RegisterObserver(HotObserver observer,
                                             void* context) noexcept;
    [[nodiscard]] HotTimerAddResult
    AddTimer(std::uint64_t delay_ticks, HotTimerCallback callback,
             void* context, std::uint64_t payload) noexcept;
    [[nodiscard]] HotStatus CancelTimer(TimerHandle handle) noexcept;

    void ReconcileRows() noexcept;
    void ApplyOne(const HotCommand& command) noexcept;
    void ApplyCommandBuffer() noexcept;
    void RunTimerPass() noexcept;
    void UnlinkTimer(std::uint32_t index) noexcept;

    std::span<const SlotMeta> slots_{};
    std::uint32_t row_count_ = 0;
    std::uint32_t player_row_count_ = 0;
    std::uint32_t max_commands_ = 0;
    std::uint32_t arena_capacity_ = 0;
    std::uint32_t max_timers_ = 0;
    std::uint32_t timer_buckets_ = 0;
    std::uint32_t max_observers_ = 0;
    std::uint32_t observer_count_ = 0;
    std::uint32_t timer_free_head_ = hot_detail::kNoIndex;
    std::uint32_t fired_count_ = 0;
    std::uint8_t cur_ = 0;
    std::uint8_t nxt_ = 1;
    std::uint64_t epoch_ = 0;
    std::uint64_t tick_ = 0;
    std::uint64_t prev_tick_ = 0;
    HotPhase phase_ = HotPhase::Idle;
    bool in_callback_ = false;
    bool observers_ran_ = false;

    std::array<hot_detail::ColumnDesc, hot_detail::kHotColumnCount> columns_{};

    std::vector<std::uint32_t> flags_;
    std::vector<std::int32_t> health_;
    std::vector<std::uint8_t> life_state_;
    std::vector<std::uint64_t> damage_taken_;
    std::vector<std::uint64_t> damage_dealt_;
    std::vector<std::uint32_t> last_event_tick_;
    std::vector<std::uint64_t> stamp_gen_;
    std::vector<std::uint64_t> stamp_epoch_;
    std::vector<std::uint32_t> player_rows_;
    CommandBuffer buffer0_{};
    CommandBuffer buffer1_{};
    std::vector<std::uint32_t> row_counts_;
    std::vector<std::uint32_t> order_;
    std::vector<std::byte> arena_storage_;
    std::byte* arena_base_ = nullptr;
    std::vector<TimerEntry> timers_;
    std::vector<std::uint32_t> bucket_heads_;
    std::vector<FiredTimer> fired_;
    std::vector<ObserverEntry> observers_;

    HotTickContext ctx_{};
    HotTickReport report_{};
    HotTickReport work_{};
    HotTickArena arena_;
};

} // namespace template_ext
