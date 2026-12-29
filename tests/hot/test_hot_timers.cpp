#include "test_hot_support.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace hot_test;
using namespace template_ext;

namespace
{

struct TimerLog
{
    HotWorld* world = nullptr;
    std::uint32_t calls = 0;
    std::array<std::uint64_t, 32> payloads = {};
    std::array<std::uint64_t, 32> report_ticks = {};
    std::array<std::uint16_t, 32> phases = {};
    std::array<TimerHandle, 8> handles = {};
    std::uint32_t handle_count = 0;
    std::array<HotStatus, 8> cancel_results = {};
    std::uint32_t cancel_result_count = 0;
    std::uint32_t rearm_failures = 0;
};

void LogTimer(void* context, std::uint64_t payload, const HotView& view,
              HotCommandSink& /*sink*/, HotTickArena& /*arena*/) noexcept
{
    TimerLog& log = *static_cast<TimerLog*>(context);
    if (log.calls < 32)
    {
        log.payloads[log.calls] = payload;
        log.report_ticks[log.calls] = log.world->TickReport().tick;
        log.phases[log.calls] =
            static_cast<std::uint16_t>(view.Context().phase);
    }
    ++log.calls;
}

void RearmTimer(void* context, std::uint64_t payload, const HotView& view,
                HotCommandSink& /*sink*/, HotTickArena& /*arena*/) noexcept
{
    TimerLog& log = *static_cast<TimerLog*>(context);
    if (log.calls < 32)
    {
        log.payloads[log.calls] = payload;
        log.report_ticks[log.calls] = log.world->TickReport().tick;
        log.phases[log.calls] =
            static_cast<std::uint16_t>(view.Context().phase);
    }
    ++log.calls;
    const HotTimerAddResult result =
        log.world->AddTimer(1, RearmTimer, context, payload + 1);
    if (result.status != HotStatus::Ok)
    {
        ++log.rearm_failures;
    }
    else if (log.handle_count < 8)
    {
        log.handles[log.handle_count++] = result.handle;
    }
}

struct CancelContext
{
    TimerLog* log = nullptr;
    TimerHandle other{};
    TimerHandle future{};
    TimerHandle self{};
};

void CancelOtherTimer(void* context, std::uint64_t payload,
                      const HotView& view, HotCommandSink& sink,
                      HotTickArena& arena) noexcept
{
    CancelContext& ctx = *static_cast<CancelContext*>(context);
    LogTimer(ctx.log, payload, view, sink, arena);
    if (ctx.log->cancel_result_count < 8)
    {
        ctx.log->cancel_results[ctx.log->cancel_result_count++] =
            ctx.log->world->CancelTimer(ctx.other);
        ctx.log->cancel_results[ctx.log->cancel_result_count++] =
            ctx.log->world->CancelTimer(ctx.future);
        ctx.log->cancel_results[ctx.log->cancel_result_count++] =
            ctx.log->world->CancelTimer(ctx.self);
    }
}

struct PushTimerContext
{
    HotWorld* world = nullptr;
    std::uint32_t calls = 0;
    std::uint64_t damage_seen_in_callback = 0;
    std::uint16_t phase_seen = 0;
    bool push_ok = false;
};

void PushDamageTimer(void* context, std::uint64_t /*payload*/,
                     const HotView& view, HotCommandSink& sink,
                     HotTickArena& /*arena*/) noexcept
{
    PushTimerContext& ctx = *static_cast<PushTimerContext*>(context);
    ++ctx.calls;
    ctx.phase_seen = static_cast<std::uint16_t>(view.Context().phase);
    ctx.damage_seen_in_callback =
        view.Column<std::uint64_t>(HotColumn::DamageTaken)[0];
    ctx.push_ok = sink.Push(
        MakeCommand(0, HotOpcode::AddDamageTaken, 7, 1, 0));
}

struct ArenaProbeContext
{
    std::uint32_t calls = 0;
    bool ok = true;
    std::array<std::uint32_t, 4> used_after = {};
};

void ArenaProbeObserver(void* context, const HotView& /*view*/,
                        HotCommandSink& /*sink*/, HotTickArena& arena) noexcept
{
    ArenaProbeContext& ctx = *static_cast<ArenaProbeContext*>(context);
    const std::uint32_t index = ctx.calls;
    ++ctx.calls;
    if (index == 0)
    {
        if (arena.Capacity() != 64 || arena.Used() != 0)
        {
            ctx.ok = false;
            return;
        }
        if (!arena.Alloc(0, 3).empty() || !arena.Alloc(0, 0).empty() ||
            arena.Used() != 0)
        {
            ctx.ok = false;
        }
        const std::span<std::byte> a = arena.Alloc(8, 8);
        if (a.size() != 8 || arena.Used() != 8 ||
            (reinterpret_cast<std::uintptr_t>(a.data()) % 8U) != 0U)
        {
            ctx.ok = false;
        }
        const std::span<std::byte> b = arena.Alloc(1, 1);
        if (b.size() != 1 || arena.Used() != 9)
        {
            ctx.ok = false;
        }
        const std::span<std::byte> c = arena.Alloc(4, 8);
        if (c.size() != 4 || arena.Used() != 20 ||
            (reinterpret_cast<std::uintptr_t>(c.data()) % 8U) != 0U)
        {
            ctx.ok = false;
        }
        if (!arena.Alloc(8, 64).empty() || arena.Used() != 20)
        {
            ctx.ok = false;
        }
        if (!arena.Alloc(1, 3).empty() || !arena.Alloc(1, 0).empty() ||
            !arena.Alloc(1, 128).empty() || !arena.Alloc(1, 65).empty() ||
            arena.Used() != 20)
        {
            ctx.ok = false;
        }
        const std::span<std::byte> d = arena.Alloc(44, 4);
        if (d.size() != 44 || arena.Used() != 64 ||
            (reinterpret_cast<std::uintptr_t>(d.data()) % 4U) != 0U)
        {
            ctx.ok = false;
        }
        if (!arena.Alloc(1, 1).empty() || arena.Used() != 64)
        {
            ctx.ok = false;
        }
        ctx.used_after[0] = arena.Used();
    }
    else if (index == 1)
    {
        if (arena.Capacity() != 64 || arena.Used() != 0)
        {
            ctx.ok = false;
            return;
        }
        const std::span<std::byte> a = arena.Alloc(64, 64);
        if (a.size() != 64 || arena.Used() != 64 ||
            (reinterpret_cast<std::uintptr_t>(a.data()) % 64U) != 0U)
        {
            ctx.ok = false;
        }
        if (!arena.Alloc(1, 1).empty() || !arena.Alloc(0, 7).empty() ||
            arena.Used() != 64)
        {
            ctx.ok = false;
        }
        ctx.used_after[1] = arena.Used();
    }
    else
    {
        if (arena.Capacity() != 64 || arena.Used() != 0)
        {
            ctx.ok = false;
            return;
        }
        const std::span<std::byte> a = arena.Alloc(64, 64);
        if (a.size() != 64 || arena.Used() != 64 ||
            (reinterpret_cast<std::uintptr_t>(a.data()) % 64U) != 0U)
        {
            ctx.ok = false;
        }
        if (!arena.Alloc(1, 1).empty() || !arena.Alloc(0, 7).empty() ||
            arena.Used() != 64)
        {
            ctx.ok = false;
        }
        ctx.used_after[index < 4 ? index : 3] = arena.Used();
    }
}

struct OrderLog
{
    std::uint32_t count = 0;
    std::array<std::uint32_t, 16> ids = {};
    std::array<std::uint16_t, 16> phases = {};
};

struct OrderContext
{
    OrderLog* log = nullptr;
    std::uint32_t id = 0;
};

void OrderObserver(void* context, const HotView& view,
                   HotCommandSink& /*sink*/, HotTickArena& /*arena*/) noexcept
{
    OrderContext& ctx = *static_cast<OrderContext*>(context);
    if (ctx.log->count < 16)
    {
        ctx.log->ids[ctx.log->count] = ctx.id;
        ctx.log->phases[ctx.log->count] =
            static_cast<std::uint16_t>(view.Context().phase);
    }
    ++ctx.log->count;
}

} // namespace

HOT_TEST(timer_add_validation_cancel_and_pool_full)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(2);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(8, 32, 2, 4, 0), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    TimerLog log;
    log.world = world.get();
    HotTimerAddResult result = world->AddTimer(0, LogTimer, &log, 1);
    HOT_CHECK(result.status == HotStatus::InvalidArgument);
    HOT_CHECK(result.handle.generation == 0 && result.handle.index == 0);
    result = world->AddTimer(1, nullptr, &log, 1);
    HOT_CHECK(result.status == HotStatus::InvalidArgument);
    HOT_CHECK(result.handle.generation == 0 && result.handle.index == 0);
    HOT_CHECK(world->CancelTimer(TimerHandle{1, 0}) == HotStatus::TimerNotFound);
    HOT_CHECK(world->CancelTimer(TimerHandle{1, 2}) == HotStatus::InvalidArgument);
    HOT_CHECK(world->CancelTimer(TimerHandle{1, 99}) == HotStatus::InvalidArgument);

    const HotTimerAddResult first = world->AddTimer(5, LogTimer, &log, 0x11);
    HOT_CHECK(first.status == HotStatus::Ok);
    HOT_CHECK(first.handle.generation == 1 && first.handle.index == 0);
    const HotTimerAddResult second = world->AddTimer(6, LogTimer, &log, 0x22);
    HOT_CHECK(second.status == HotStatus::Ok);
    HOT_CHECK(second.handle.generation == 1 && second.handle.index == 1);
    result = world->AddTimer(1, LogTimer, &log, 0x33);
    HOT_CHECK(result.status == HotStatus::TimerPoolFull);
    HOT_CHECK(result.handle.generation == 0 && result.handle.index == 0);
    HOT_CHECK(world->CancelTimer(TimerHandle{0, 0}) == HotStatus::StaleHandle);
    HOT_CHECK(world->CancelTimer(TimerHandle{7, 0}) == HotStatus::StaleHandle);
    HOT_CHECK(world->CancelTimer(first.handle) == HotStatus::Ok);
    HOT_CHECK(world->CancelTimer(first.handle) == HotStatus::TimerNotFound);
    const HotTimerAddResult reused = world->AddTimer(7, LogTimer, &log, 0x44);
    HOT_CHECK(reused.status == HotStatus::Ok);
    HOT_CHECK(reused.handle.generation == 2 && reused.handle.index == 0);
    HOT_CHECK(world->CancelTimer(first.handle) == HotStatus::StaleHandle);
    HOT_CHECK(world->CancelTimer(second.handle) == HotStatus::Ok);
    HOT_CHECK(world->CancelTimer(reused.handle) == HotStatus::Ok);
    HOT_CHECK(world->CancelTimer(reused.handle) == HotStatus::TimerNotFound);

    // Zero-sized timer pool: every valid AddTimer fails closed.
    std::unique_ptr<HotWorld> no_timers = CreateWorld(
        MakeConfig(1, 8, 0, 1, 0), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(no_timers != nullptr);
    if (no_timers != nullptr)
    {
        result = no_timers->AddTimer(1, LogTimer, &log, 1);
        HOT_CHECK(result.status == HotStatus::TimerPoolFull);
        HOT_CHECK(result.handle.generation == 0 && result.handle.index == 0);
        HOT_CHECK(FullTick(*no_timers, 1));
        HOT_CHECK(no_timers->TickReport().timers_fired == 0);
    }
}

HOT_TEST(timer_due_tick_long_delay_repeat_and_jump)
{
    std::vector<SlotMeta> empty;
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(0, 0, 8, 4, 0), empty, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    TimerLog log;
    log.world = world.get();
    HOT_CHECK(world->AddTimer(1, LogTimer, &log, 0x01).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(5, LogTimer, &log, 0x05).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(2, LogTimer, &log, 0x02).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(3, LogTimer, &log, 0x03).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(4, LogTimer, &log, 0x04).status == HotStatus::Ok);
    for (std::uint64_t tick = 1; tick <= 5; ++tick)
    {
        HOT_CHECK(FullTick(*world, tick));
        HOT_CHECK(world->TickReport().timers_fired == 1);
        HOT_CHECK(log.calls == tick);
        const std::array<std::uint64_t, 5> expected = {0x01, 0x02, 0x03, 0x04,
                                                       0x05};
        const std::size_t index = static_cast<std::size_t>(tick - 1);
        HOT_CHECK(log.payloads[index] == expected[index]);
        HOT_CHECK(log.phases[index] ==
                  static_cast<std::uint16_t>(HotPhase::Apply));
        HOT_CHECK(log.report_ticks[index] == tick - 1);
    }
    HOT_CHECK(world->AddTimer(1, LogTimer, &log, 0x06).status == HotStatus::Ok);
    HOT_CHECK(FullTick(*world, 6));
    HOT_CHECK(world->TickReport().timers_fired == 1);
    HOT_CHECK(log.calls == 6 && log.payloads[5] == 0x06);
    // Repeated tick (non-decreasing, equal): already fired timer is not
    // re-fired.
    HOT_CHECK(FullTick(*world, 6));
    HOT_CHECK(world->TickReport().timers_fired == 0);
    HOT_CHECK(log.calls == 6);

    // Jump tick scans all buckets and fires due timers in bucket order,
    // retaining timers whose due_tick is still in the future.
    HOT_CHECK(world->AddTimer(7, LogTimer, &log, 0x07).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(2, LogTimer, &log, 0x08).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(1, LogTimer, &log, 0x09).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(20, LogTimer, &log, 0x0A).status == HotStatus::Ok);
    HOT_CHECK(FullTick(*world, 20)); // previous tick 6 -> jump
    HOT_CHECK(world->TickReport().timers_fired == 3);
    HOT_CHECK(log.calls == 9);
    HOT_CHECK(log.payloads[6] == 0x08 && log.payloads[7] == 0x07 &&
              log.payloads[8] == 0x09);
    HOT_CHECK(FullTick(*world, 21));
    HOT_CHECK(world->TickReport().timers_fired == 0);
    HOT_CHECK(FullTick(*world, 27)); // previous tick 21 -> jump
    HOT_CHECK(world->TickReport().timers_fired == 1);
    HOT_CHECK(log.calls == 10 && log.payloads[9] == 0x0A);
}

HOT_TEST(timer_overflow_boundary)
{
    std::vector<SlotMeta> empty;
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(0, 0, 2, 2, 0), empty, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    TimerLog log;
    log.world = world.get();
    const std::uint64_t max_tick = std::numeric_limits<std::uint64_t>::max();
    HOT_CHECK(FullTick(*world, max_tick - 1));
    HotTimerAddResult result = world->AddTimer(2, LogTimer, &log, 1);
    HOT_CHECK(result.status == HotStatus::InvalidArgument);
    HOT_CHECK(result.handle.generation == 0 && result.handle.index == 0);
    result = world->AddTimer(1, LogTimer, &log, 0x55);
    HOT_CHECK(result.status == HotStatus::Ok);
    HOT_CHECK(FullTick(*world, max_tick));
    HOT_CHECK(world->TickReport().timers_fired == 1);
    HOT_CHECK(log.calls == 1 && log.payloads[0] == 0x55);
    result = world->AddTimer(1, LogTimer, &log, 1);
    HOT_CHECK(result.status == HotStatus::InvalidArgument);
    HOT_CHECK(result.handle.generation == 0 && result.handle.index == 0);
}

HOT_TEST(timer_order_cancel_collected_and_rearm)
{
    std::vector<SlotMeta> empty;
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(0, 0, 4, 4, 0), empty, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    TimerLog log;
    log.world = world.get();
    // Same bucket (1): head insertion order is the reverse of AddTimer order.
    HOT_CHECK(world->AddTimer(1, LogTimer, &log, 1).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(1, LogTimer, &log, 2).status == HotStatus::Ok);
    HOT_CHECK(world->AddTimer(1, LogTimer, &log, 3).status == HotStatus::Ok);
    HOT_CHECK(FullTick(*world, 1));
    HOT_CHECK(world->TickReport().timers_fired == 3);
    HOT_CHECK(log.calls == 3);
    HOT_CHECK(log.payloads[0] == 3 && log.payloads[1] == 2 &&
              log.payloads[2] == 1);

    // Callback cancellation: collected sibling and collected self are
    // inactive (TimerNotFound) yet still fire; a future timer is removed.
    std::unique_ptr<HotWorld> world2 = CreateWorld(
        MakeConfig(0, 0, 4, 4, 0), empty, std::vector<std::uint32_t>{});
    HOT_CHECK(world2 != nullptr);
    if (world2 == nullptr)
    {
        return;
    }
    TimerLog log2;
    log2.world = world2.get();
    CancelContext cancel_ctx;
    cancel_ctx.log = &log2;
    const HotTimerAddResult ambush =
        world2->AddTimer(2, CancelOtherTimer, &cancel_ctx, 0xA);
    HOT_CHECK(ambush.status == HotStatus::Ok);
    cancel_ctx.self = ambush.handle;
    const HotTimerAddResult other =
        world2->AddTimer(2, LogTimer, &log2, 0xB);
    HOT_CHECK(other.status == HotStatus::Ok);
    cancel_ctx.other = other.handle;
    const HotTimerAddResult future =
        world2->AddTimer(5, LogTimer, &log2, 0xC);
    HOT_CHECK(future.status == HotStatus::Ok);
    cancel_ctx.future = future.handle;
    HOT_CHECK(FullTick(*world2, 2));
    HOT_CHECK(world2->TickReport().timers_fired == 2);
    HOT_CHECK(log2.calls == 2);
    HOT_CHECK(log2.cancel_result_count == 3);
    HOT_CHECK(log2.cancel_results[0] == HotStatus::TimerNotFound); // sibling
    HOT_CHECK(log2.cancel_results[1] == HotStatus::Ok);            // future
    HOT_CHECK(log2.cancel_results[2] == HotStatus::TimerNotFound); // self
    HOT_CHECK(FullTick(*world2, 5));
    HOT_CHECK(world2->TickReport().timers_fired == 0); // future was cancelled

    // Callback self-rearm with a one-slot pool; stale handle after reuse.
    std::unique_ptr<HotWorld> world3 = CreateWorld(
        MakeConfig(0, 0, 1, 4, 0), empty, std::vector<std::uint32_t>{});
    HOT_CHECK(world3 != nullptr);
    if (world3 == nullptr)
    {
        return;
    }
    TimerLog rearm_log;
    rearm_log.world = world3.get();
    const HotTimerAddResult initial =
        world3->AddTimer(1, RearmTimer, &rearm_log, 10);
    HOT_CHECK(initial.status == HotStatus::Ok);
    HOT_CHECK(FullTick(*world3, 1));
    HOT_CHECK(world3->TickReport().timers_fired == 1);
    HOT_CHECK(rearm_log.calls == 1 && rearm_log.payloads[0] == 10);
    HOT_CHECK(rearm_log.rearm_failures == 0);
    HOT_CHECK(rearm_log.handle_count == 1);
    HOT_CHECK(rearm_log.handles[0].generation == 2);
    HOT_CHECK(world3->CancelTimer(initial.handle) == HotStatus::StaleHandle);
    HOT_CHECK(FullTick(*world3, 2));
    HOT_CHECK(FullTick(*world3, 3));
    HOT_CHECK(rearm_log.calls == 3);
    HOT_CHECK(rearm_log.payloads[1] == 11 && rearm_log.payloads[2] == 12);
    HOT_CHECK(rearm_log.report_ticks[0] == 0 && rearm_log.report_ticks[1] == 1 &&
              rearm_log.report_ticks[2] == 2);
    HOT_CHECK(rearm_log.phases[0] == static_cast<std::uint16_t>(HotPhase::Apply));
    HOT_CHECK(rearm_log.rearm_failures == 0);
    HOT_CHECK(world3->CancelTimer(rearm_log.handles[rearm_log.handle_count - 1]) ==
              HotStatus::Ok);
    HOT_CHECK(FullTick(*world3, 4));
    HOT_CHECK(world3->TickReport().timers_fired == 0);
    HOT_CHECK(rearm_log.calls == 3);
}

HOT_TEST(timer_callback_push_visible_next_tick)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(1);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(4, 32, 2, 4, 0), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    PushTimerContext ctx;
    ctx.world = world.get();
    HOT_CHECK(world->AddTimer(1, PushDamageTimer, &ctx, 0).status == HotStatus::Ok);
    HOT_CHECK(FullTick(*world, 1));
    HOT_CHECK(world->TickReport().timers_fired == 1);
    HOT_CHECK(ctx.calls == 1);
    HOT_CHECK(ctx.phase_seen == static_cast<std::uint16_t>(HotPhase::Apply));
    HOT_CHECK(ctx.push_ok);
    HOT_CHECK(ctx.damage_seen_in_callback == 0);
    HOT_CHECK(world->View().Column<std::uint64_t>(HotColumn::DamageTaken)[0] == 0);
    HOT_CHECK(FullTick(*world, 2));
    HOT_CHECK(world->TickReport().timers_fired == 0);
    HOT_CHECK(world->TickReport().commands_applied == 1);
    HOT_CHECK(world->View().Column<std::uint64_t>(HotColumn::DamageTaken)[0] == 7);
}

HOT_TEST(arena_alignment_overflow_and_reset)
{
    std::vector<SlotMeta> empty;
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(0, 64, 0, 1, 1), empty, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    ArenaProbeContext ctx;
    HOT_CHECK(world->RegisterObserver(ArenaProbeObserver, &ctx) == HotStatus::Ok);
    HOT_CHECK(FullTick(*world, 1));
    HOT_CHECK(ctx.ok);
    HOT_CHECK(ctx.calls == 1);
    HOT_CHECK(ctx.used_after[0] == 64);
    HotTickReport report = world->TickReport();
    HOT_CHECK(report.arena_allocations == 4);
    HOT_CHECK(report.arena_overflow == 6);
    HOT_CHECK(report.observers_run == 1);

    HOT_CHECK(FullTick(*world, 2));
    HOT_CHECK(ctx.ok);
    HOT_CHECK(ctx.calls == 2);
    HOT_CHECK(ctx.used_after[1] == 64);
    report = world->TickReport();
    HOT_CHECK(report.arena_allocations == 1);
    HOT_CHECK(report.arena_overflow == 1);

    // Skipping RunObservers means no allocations in the report; arena is
    // reset at EndTick and again at the next BeginTick.
    HOT_CHECK(FullTick(*world, 3, 0, false));
    report = world->TickReport();
    HOT_CHECK(report.observers_run == 0);
    HOT_CHECK(report.arena_allocations == 0);
    HOT_CHECK(report.arena_overflow == 0);
    HOT_CHECK(FullTick(*world, 4));
    HOT_CHECK(ctx.calls == 3);
    HOT_CHECK(ctx.used_after[2] == 64); // observer sees used=0 at entry
}

HOT_TEST(observer_registration_order_full_and_skip)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(2);
    std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(4, 16, 0, 1, 2), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    HOT_CHECK(world->RegisterObserver(nullptr, nullptr) ==
              HotStatus::InvalidArgument);
    OrderLog log;
    OrderContext ctx_a{&log, 1};
    OrderContext ctx_b{&log, 2};
    OrderContext ctx_c{&log, 3};
    HOT_CHECK(world->RegisterObserver(OrderObserver, &ctx_a) == HotStatus::Ok);
    HOT_CHECK(world->RegisterObserver(OrderObserver, &ctx_b) == HotStatus::Ok);
    HOT_CHECK(world->RegisterObserver(OrderObserver, &ctx_c) ==
              HotStatus::ObserverTableFull);
    HOT_CHECK(FullTick(*world, 1));
    HOT_CHECK(world->TickReport().observers_run == 2);
    HOT_CHECK(log.count == 2);
    HOT_CHECK(log.ids[0] == 1 && log.ids[1] == 2);
    HOT_CHECK(log.phases[0] == static_cast<std::uint16_t>(HotPhase::Observe));

    // Skip RunObservers: report observers_run=0; a later RunObservers after
    // EndTick is invalid.
    HOT_CHECK(world->BeginTick(MakeContext(2), Epoch::FromValue(0)) ==
              HotStatus::Ok);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HOT_CHECK(world->TickReport().observers_run == 0);
    HOT_CHECK(world->RunObservers() == HotStatus::InvalidPhase);

    // RunObservers at most once per tick.
    HOT_CHECK(world->BeginTick(MakeContext(3), Epoch::FromValue(0)) ==
              HotStatus::Ok);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::InvalidPhase);
    HOT_CHECK(world->TickReport().tick == 2); // not published yet
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HOT_CHECK(world->TickReport().observers_run == 2);
    HOT_CHECK(log.count == 4);

    // Empty table is legal: RunObservers returns Ok with zero calls.
    std::unique_ptr<HotWorld> empty_world = CreateWorld(
        MakeConfig(1, 8, 0, 1, 0), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(empty_world != nullptr);
    if (empty_world != nullptr)
    {
        HOT_CHECK(empty_world->RegisterObserver(OrderObserver, &ctx_a) ==
                  HotStatus::ObserverTableFull);
        HOT_CHECK(FullTick(*empty_world, 1));
        HOT_CHECK(empty_world->TickReport().observers_run == 0);
        HOT_CHECK(empty_world->TickReport().rows_reset == 2);
    }
}
