#include "world_hot_impl.h"

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>

namespace template_ext
{

// ---------------------------------------------------------------------------
// HotWorld special members and accessors
// ---------------------------------------------------------------------------

HotWorld::~HotWorld() = default;
HotWorld::HotWorld(HotWorld&&) noexcept = default;
HotWorld& HotWorld::operator=(HotWorld&&) noexcept = default;

HotWorld::HotWorld(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

HotTickReport HotWorld::TickReport() const noexcept
{
    if (!impl_)
    {
        return HotTickReport{};
    }
    return impl_->report_;
}

HotPhase HotWorld::Phase() const noexcept
{
    if (!impl_)
    {
        return HotPhase::Idle;
    }
    return impl_->phase_;
}

std::uint32_t HotWorld::RowCount() const noexcept
{
    if (!impl_)
    {
        return 0;
    }
    return impl_->row_count_;
}

std::uint32_t HotWorld::PlayerRowCount() const noexcept
{
    if (!impl_)
    {
        return 0;
    }
    return impl_->player_row_count_;
}

Epoch HotWorld::CurrentEpoch() const noexcept
{
    if (!impl_)
    {
        return Epoch::FromValue(0);
    }
    return Epoch::FromValue(impl_->epoch_);
}

HotView HotWorld::View() const noexcept
{
    if (!impl_)
    {
        return HotView(nullptr, nullptr, nullptr, nullptr, nullptr, 0, 0);
    }
    return impl_->MakeView();
}

HotCommandSink HotWorld::Sink() noexcept
{
    if (!impl_)
    {
        return HotCommandSink();
    }
    return impl_->MakeSink();
}

HotStatus HotWorld::BeginTick(const HotTickContext& ctx,
                              Epoch protocol_epoch) noexcept
{
    if (!impl_)
    {
        return HotStatus::InvalidPhase;
    }
    return impl_->BeginTick(ctx, protocol_epoch);
}

HotStatus HotWorld::ApplyCommands() noexcept
{
    if (!impl_)
    {
        return HotStatus::InvalidPhase;
    }
    return impl_->ApplyCommands();
}

HotStatus HotWorld::RunObservers() noexcept
{
    if (!impl_)
    {
        return HotStatus::InvalidPhase;
    }
    return impl_->RunObservers();
}

HotStatus HotWorld::EndTick() noexcept
{
    if (!impl_)
    {
        return HotStatus::InvalidPhase;
    }
    return impl_->EndTick();
}

HotStatus HotWorld::RegisterObserver(HotObserver observer,
                                     void* context) noexcept
{
    if (!impl_)
    {
        return observer == nullptr ? HotStatus::InvalidArgument
                                   : HotStatus::InvalidPhase;
    }
    return impl_->RegisterObserver(observer, context);
}

HotTimerAddResult HotWorld::AddTimer(std::uint64_t delay_ticks,
                                     HotTimerCallback callback, void* context,
                                     std::uint64_t payload) noexcept
{
    if (!impl_)
    {
        HotTimerAddResult result{};
        result.status = (callback == nullptr || delay_ticks == 0)
                            ? HotStatus::InvalidArgument
                            : HotStatus::TimerPoolFull;
        return result;
    }
    return impl_->AddTimer(delay_ticks, callback, context, payload);
}

HotStatus HotWorld::CancelTimer(TimerHandle handle) noexcept
{
    if (!impl_)
    {
        return HotStatus::InvalidArgument;
    }
    return impl_->CancelTimer(handle);
}

// ---------------------------------------------------------------------------
// Impl hot accessors
// ---------------------------------------------------------------------------

HotView HotWorld::Impl::MakeView() const noexcept
{
    return HotView(slots_.data(), player_rows_.data(), columns_.data(), &ctx_,
                   &epoch_, row_count_, player_row_count_);
}

HotCommandSink HotWorld::Impl::MakeSink() noexcept
{
    return HotCommandSink(static_cast<void*>(this));
}

// ---------------------------------------------------------------------------
// HotTickArena (per-tick bump allocator; no ownership here)
// ---------------------------------------------------------------------------

std::span<std::byte> HotTickArena::Alloc(std::uint32_t bytes,
                                         std::uint32_t alignment) noexcept
{
    if (bytes == 0)
    {
        return {};
    }
    if (alignment == 0 || (alignment & (alignment - 1U)) != 0U ||
        alignment > 64U)
    {
        ++report_->arena_overflow;
        return {};
    }
    const std::uint64_t align64 = static_cast<std::uint64_t>(alignment);
    const std::uint64_t aligned =
        (static_cast<std::uint64_t>(used_) + (align64 - 1U)) &
        ~(align64 - 1U);
    const std::uint64_t end = aligned + static_cast<std::uint64_t>(bytes);
    if (end > static_cast<std::uint64_t>(capacity_))
    {
        ++report_->arena_overflow;
        return {};
    }
    used_ = static_cast<std::uint32_t>(end);
    ++report_->arena_allocations;
    return std::span<std::byte>(std::views::counted(
                                    base_,
                                    static_cast<std::ptrdiff_t>(capacity_)))
        .subspan(static_cast<std::size_t>(aligned), bytes);
}

std::uint32_t HotTickArena::Used() const noexcept { return used_; }

std::uint32_t HotTickArena::Capacity() const noexcept { return capacity_; }

void HotTickArena::ResetForTick() noexcept { used_ = 0; }

} // namespace template_ext
