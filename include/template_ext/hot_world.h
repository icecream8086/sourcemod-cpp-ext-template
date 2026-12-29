#pragma once

// Fixed-capacity WorldHot tick pipeline public facade.
//
// `HotWorld` owns six fixed SoA columns, per-row invalidation stamps, two
// fixed command buffers, a per-tick bump arena, a fixed timer pool with tick
// buckets and a fixed observer table. Identity (generation/live) and the
// protocol epoch stay owned by `template_protocol`; `HotWorld` only borrows
// the stable `SlotMeta` span and takes the protocol epoch explicitly on every
// `BeginTick` (the adapter samples `kernel.epoch()`), so no per-tick virtual
// or indirect callback exists.
//
// This header depends only on the C++20 standard library and the public
// `hot_view.h`, `protocol.h`, `result.h` and `lifetime.hpp` headers. It
// contains no implementation types, no threading, no logging, no allocation
// on the hot path. `HotWorld` is move-only; moving keeps the heap `Impl`
// address stable so borrowed views/sinks/timer handles stay bound to the
// same world. This is a lifetime contract for callers, not a zero-dangling
// guarantee.

#include "template_ext/hot_view.h"
#include "template_ext/lifetime.hpp"
#include "template_ext/protocol.h"
#include "template_ext/result.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>

namespace template_ext
{

// Callback function pointer types are `noexcept`; a callback throwing
// terminates (the core has no try/catch on the hot path).
using HotObserver = void (*)(void* context, const HotView& view,
                             HotCommandSink& sink, HotTickArena& arena) noexcept;
using HotTimerCallback = void (*)(void* context, std::uint64_t payload,
                                  const HotView& view, HotCommandSink& sink,
                                  HotTickArena& arena) noexcept;

struct HotWorldConfig
{
    std::uint32_t max_commands = 0;   // capacity of each command buffer
    std::uint32_t arena_bytes = 0;    // per-tick bump arena capacity
    std::uint32_t max_timers = 0;     // fixed timer pool (0 is legal)
    std::uint32_t timer_buckets = 0;  // tick buckets; MUST be > 0
    std::uint32_t max_observers = 0;  // fixed observer table (0 is legal)
    std::uint32_t column_mask = 0;    // reserved; MUST be 0 in this batch
};

struct alignas(8) HotTimerAddResult
{
    HotStatus status = HotStatus::Ok;
    TimerHandle handle{}; // valid only when status == Ok
};

class HotWorld
{
public:
    // Non-template core factory: borrows `slot_metas` only. The storage
    // behind the span MUST outlive the HotWorld (protocol kernel owns it).
    [[nodiscard]] static Result<HotWorld>
    Create(const HotWorldConfig& config,
           std::span<const SlotMeta> slot_metas STRICT_LIFETIMEBOUND,
           std::span<const std::uint32_t> player_rows);

    // Convenience overload for protocol kernels: forwards kernel.slot_metas()
    // only; never stores the kernel type or pointer.
    template <typename Kernel>
        requires requires(const Kernel& k) {
            { k.slot_metas() } -> std::convertible_to<std::span<const SlotMeta>>;
        }
    [[nodiscard]] static Result<HotWorld>
    Create(const HotWorldConfig& config, const Kernel& kernel STRICT_LIFETIMEBOUND,
           std::span<const std::uint32_t> player_rows)
    {
        return Create(config, kernel.slot_metas(), player_rows);
    }

    ~HotWorld();
    HotWorld(HotWorld&&) noexcept;
    HotWorld& operator=(HotWorld&&) noexcept;
    HotWorld(const HotWorld&) = delete;
    HotWorld& operator=(const HotWorld&) = delete;

    // Phase state machine: Idle --BeginTick--> Apply --ApplyCommands-->
    // Observe --EndTick--> Idle. Invalid phases leave all state unchanged.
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

    // Last complete tick published by EndTick (value copy). While a tick is
    // in progress this still returns the previous complete tick's report.
    [[nodiscard]] HotTickReport TickReport() const noexcept;
    [[nodiscard]] HotPhase Phase() const noexcept;
    [[nodiscard]] std::uint32_t RowCount() const noexcept;
    [[nodiscard]] std::uint32_t PlayerRowCount() const noexcept;
    [[nodiscard]] Epoch CurrentEpoch() const noexcept;
    [[nodiscard]] HotView View() const noexcept STRICT_LIFETIMEBOUND;
    [[nodiscard]] HotCommandSink Sink() noexcept STRICT_LIFETIMEBOUND;

private:
    struct Impl;
    explicit HotWorld(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
    friend class HotView;
    friend class HotCommandSink;
    friend class HotTickArena;
};

// ---------------------------------------------------------------------------
// Frozen layout constants (32/64-bit identical).
// ---------------------------------------------------------------------------

static_assert(sizeof(HotWorldConfig) == 24 && alignof(HotWorldConfig) == 4,
              "HotWorldConfig layout is frozen at 24 bytes / align 4");
static_assert(offsetof(HotWorldConfig, max_commands) == 0);
static_assert(offsetof(HotWorldConfig, arena_bytes) == 4);
static_assert(offsetof(HotWorldConfig, max_timers) == 8);
static_assert(offsetof(HotWorldConfig, timer_buckets) == 12);
static_assert(offsetof(HotWorldConfig, max_observers) == 16);
static_assert(offsetof(HotWorldConfig, column_mask) == 20);
static_assert(sizeof(TimerHandle) == 16 && alignof(TimerHandle) == 8,
              "TimerHandle layout is frozen at 16 bytes / align 8");
static_assert(offsetof(TimerHandle, generation) == 0);
static_assert(offsetof(TimerHandle, index) == 8);
static_assert(sizeof(HotTimerAddResult) == 24 && alignof(HotTimerAddResult) == 8,
              "HotTimerAddResult layout is frozen at 24 bytes / align 8");
static_assert(offsetof(HotTimerAddResult, status) == 0);
static_assert(offsetof(HotTimerAddResult, handle) == 8);
static_assert(std::is_trivially_copyable_v<HotWorldConfig> &&
                  std::is_trivially_copyable_v<HotTimerAddResult> &&
                  std::is_trivially_copyable_v<TimerHandle>,
              "HotWorld value configuration types must stay trivially copyable");
static_assert(sizeof(HotCommand) == 32 && alignof(HotCommand) == 8 &&
                  sizeof(HotTickContext) == 24 &&
                  sizeof(HotTickReport) == 48 &&
                  sizeof(HotView) == (sizeof(void*) == 8 ? 48 : 28) &&
                  sizeof(HotCommandSink) == sizeof(void*),
              "hot_view.h frozen layouts must hold on this target");

} // namespace template_ext
