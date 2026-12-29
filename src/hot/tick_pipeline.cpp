#include "world_hot_impl.h"

#include <cstdint>
#include <span>

namespace template_ext
{

HotStatus HotWorld::Impl::BeginTick(const HotTickContext& ctx,
                                    Epoch protocol_epoch) noexcept
{
    if (phase_ != HotPhase::Idle || in_callback_)
    {
        return HotStatus::InvalidPhase;
    }
    if (ctx.tick < tick_)
    {
        return HotStatus::InvalidArgument;
    }
    prev_tick_ = tick_;
    tick_ = ctx.tick;
    epoch_ = protocol_epoch.value();
    cur_ = static_cast<std::uint8_t>(cur_ ^ 1U);
    nxt_ = static_cast<std::uint8_t>(nxt_ ^ 1U);
    arena_.ResetForTick();
    work_ = HotTickReport{};
    work_.tick = ctx.tick;
    ctx_ = ctx;
    ctx_.phase = HotPhase::Apply;
    phase_ = HotPhase::Apply;
    observers_ran_ = false;
    return HotStatus::Ok;
}

HotStatus HotWorld::Impl::ApplyCommands() noexcept
{
    if (phase_ != HotPhase::Apply || in_callback_)
    {
        return HotStatus::InvalidPhase;
    }
    ApplyCommandBuffer();
    RunTimerPass();
    phase_ = HotPhase::Observe;
    ctx_.phase = HotPhase::Observe;
    return HotStatus::Ok;
}

HotStatus HotWorld::Impl::RunObservers() noexcept
{
    if (phase_ != HotPhase::Observe || observers_ran_ || in_callback_)
    {
        return HotStatus::InvalidPhase;
    }
    observers_ran_ = true;
    in_callback_ = true;
    const HotView view = MakeView();
    HotCommandSink sink = MakeSink();
    std::span<ObserverEntry> observers =
        std::span<ObserverEntry>(observers_).first(observer_count_);
    for (std::uint32_t index = 0; index < observer_count_; ++index)
    {
        ++work_.observers_run;
        observers[index].observer(observers[index].context, view, sink,
                                  arena_);
    }
    in_callback_ = false;
    return HotStatus::Ok;
}

HotStatus HotWorld::Impl::EndTick() noexcept
{
    if (phase_ != HotPhase::Observe || in_callback_)
    {
        return HotStatus::InvalidPhase;
    }
    arena_.ResetForTick();
    report_ = work_;
    phase_ = HotPhase::Idle;
    ctx_.phase = HotPhase::Idle;
    observers_ran_ = false;
    return HotStatus::Ok;
}

HotStatus HotWorld::Impl::RegisterObserver(HotObserver observer,
                                           void* context) noexcept
{
    if (observer == nullptr)
    {
        return HotStatus::InvalidArgument;
    }
    if (phase_ != HotPhase::Idle || in_callback_)
    {
        return HotStatus::InvalidPhase;
    }
    if (observer_count_ >= max_observers_)
    {
        return HotStatus::ObserverTableFull;
    }
    std::span<ObserverEntry> observers(observers_);
    observers[observer_count_].observer = observer;
    observers[observer_count_].context = context;
    ++observer_count_;
    return HotStatus::Ok;
}

} // namespace template_ext
