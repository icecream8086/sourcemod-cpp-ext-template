#include "world_hot_impl.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace template_ext
{

HotTimerAddResult HotWorld::Impl::AddTimer(std::uint64_t delay_ticks,
                                           HotTimerCallback callback,
                                           void* context,
                                           std::uint64_t payload) noexcept
{
    HotTimerAddResult result{};
    if (callback == nullptr || delay_ticks == 0)
    {
        result.status = HotStatus::InvalidArgument;
        return result;
    }
    if (delay_ticks > std::numeric_limits<std::uint64_t>::max() - tick_)
    {
        result.status = HotStatus::InvalidArgument;
        return result;
    }
    if (max_timers_ == 0)
    {
        result.status = HotStatus::TimerPoolFull;
        return result;
    }
    std::span<TimerEntry> timers(timers_);
    std::span<std::uint32_t> heads(bucket_heads_);
    std::uint32_t index = timer_free_head_;
    while (index != hot_detail::kNoIndex)
    {
        const std::uint32_t next_free = timers[index].next;
        if (timers[index].generation ==
            std::numeric_limits<std::uint64_t>::max())
        {
            // Permanently retire a slot whose generation counter is spent.
            timer_free_head_ = next_free;
            index = next_free;
            continue;
        }
        timer_free_head_ = next_free;
        TimerEntry& entry = timers[index];
        entry.generation += 1;
        entry.callback = callback;
        entry.context = context;
        entry.payload = payload;
        entry.due_tick = tick_ + delay_ticks;
        entry.bucket =
            static_cast<std::uint32_t>(entry.due_tick % timer_buckets_);
        entry.prev = hot_detail::kNoIndex;
        entry.active = true;
        const std::uint32_t head = heads[entry.bucket];
        entry.next = head;
        if (head != hot_detail::kNoIndex)
        {
            timers[head].prev = index;
        }
        heads[entry.bucket] = index;
        result.status = HotStatus::Ok;
        result.handle.generation = entry.generation;
        result.handle.index = index;
        return result;
    }
    result.status = HotStatus::TimerPoolFull;
    return result;
}

HotStatus HotWorld::Impl::CancelTimer(TimerHandle handle) noexcept
{
    if (handle.index >= max_timers_)
    {
        return HotStatus::InvalidArgument;
    }
    std::span<TimerEntry> timers(timers_);
    const TimerEntry& entry = timers[handle.index];
    if (!entry.active)
    {
        return HotStatus::TimerNotFound;
    }
    if (entry.generation != handle.generation)
    {
        return HotStatus::StaleHandle;
    }
    UnlinkTimer(handle.index);
    return HotStatus::Ok;
}

void HotWorld::Impl::UnlinkTimer(std::uint32_t index) noexcept
{
    std::span<TimerEntry> timers(timers_);
    std::span<std::uint32_t> heads(bucket_heads_);
    TimerEntry& entry = timers[index];
    if (entry.prev != hot_detail::kNoIndex)
    {
        timers[entry.prev].next = entry.next;
    }
    else
    {
        heads[entry.bucket] = entry.next;
    }
    if (entry.next != hot_detail::kNoIndex)
    {
        timers[entry.next].prev = entry.prev;
    }
    entry.active = false;
    entry.next = hot_detail::kNoIndex;
    entry.prev = hot_detail::kNoIndex;
    if (entry.generation != std::numeric_limits<std::uint64_t>::max())
    {
        entry.next = timer_free_head_;
        timer_free_head_ = index;
    }
}

void HotWorld::Impl::RunTimerPass() noexcept
{
    if (max_timers_ == 0)
    {
        return;
    }
    fired_count_ = 0;
    std::span<TimerEntry> timers(timers_);
    std::span<std::uint32_t> heads(bucket_heads_);
    std::span<FiredTimer> fired(fired_);
    const bool jump = tick_ > prev_tick_ && (tick_ - prev_tick_) > 1;
    if (!jump)
    {
        const std::uint32_t bucket =
            static_cast<std::uint32_t>(tick_ % timer_buckets_);
        std::uint32_t index = heads[bucket];
        while (index != hot_detail::kNoIndex)
        {
            const std::uint32_t next = timers[index].next;
            if (timers[index].active && timers[index].due_tick == tick_)
            {
                FiredTimer& slot = fired[fired_count_];
                slot.callback = timers[index].callback;
                slot.context = timers[index].context;
                slot.payload = timers[index].payload;
                ++fired_count_;
                UnlinkTimer(index);
            }
            index = next;
        }
    }
    else
    {
        for (std::uint32_t bucket = 0; bucket < timer_buckets_; ++bucket)
        {
            std::uint32_t index = heads[bucket];
            while (index != hot_detail::kNoIndex)
            {
                const std::uint32_t next = timers[index].next;
                if (timers[index].active && timers[index].due_tick <= tick_)
                {
                    FiredTimer& slot = fired[fired_count_];
                    slot.callback = timers[index].callback;
                    slot.context = timers[index].context;
                    slot.payload = timers[index].payload;
                    ++fired_count_;
                    UnlinkTimer(index);
                }
                index = next;
            }
        }
    }
    if (fired_count_ == 0)
    {
        return;
    }
    const HotView view = MakeView();
    HotCommandSink sink = MakeSink();
    in_callback_ = true;
    for (std::uint32_t k = 0; k < fired_count_; ++k)
    {
        ++work_.timers_fired;
        fired[k].callback(fired[k].context, fired[k].payload, view, sink,
                          arena_);
    }
    in_callback_ = false;
}

} // namespace template_ext
