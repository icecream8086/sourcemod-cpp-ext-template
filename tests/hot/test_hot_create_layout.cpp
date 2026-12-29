#include "test_hot_support.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <vector>

#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__)
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HOT_TEST_ASAN 1
#endif
#endif
#if !defined(HOT_TEST_ASAN)
#define HOT_TEST_RLIMIT 1
#include <fstream>
#include <sys/resource.h>
#include <unistd.h>
#endif
#endif

namespace template_ext::hot_detail
{
const char* HotStatusName(HotStatus status) noexcept;
Error ToHotError(HotStatus status);
} // namespace template_ext::hot_detail

using namespace hot_test;
using namespace template_ext;

HOT_TEST(layout_constants_and_view_contract)
{
    HOT_CHECK(sizeof(HotCommand) == 32 && alignof(HotCommand) == 8);
    HOT_CHECK(sizeof(HotTickContext) == 24 && alignof(HotTickContext) == 8);
    HOT_CHECK(sizeof(HotTickReport) == 48 && alignof(HotTickReport) == 8);
    HOT_CHECK(sizeof(HotWorldConfig) == 24 && alignof(HotWorldConfig) == 4);
    HOT_CHECK(sizeof(TimerHandle) == 16 && alignof(TimerHandle) == 8);
    HOT_CHECK(sizeof(HotTimerAddResult) == 24 &&
              alignof(HotTimerAddResult) == 8);
    HOT_CHECK(sizeof(HotView) == (sizeof(void*) == 8 ? 48 : 28));
    HOT_CHECK(sizeof(HotCommandSink) == sizeof(void*));
    HOT_CHECK(offsetof(HotCommand, expected_generation) == 0);
    HOT_CHECK(offsetof(HotCommand, expected_epoch) == 8);
    HOT_CHECK(offsetof(HotCommand, a) == 16);
    HOT_CHECK(offsetof(HotCommand, row) == 24);
    HOT_CHECK(offsetof(HotCommand, opcode) == 28);
    HOT_CHECK(offsetof(HotCommand, column) == 29);
    HOT_CHECK(offsetof(HotCommand, aux) == 30);
    HOT_CHECK(offsetof(HotTickContext, phase) == 16);
    HOT_CHECK(offsetof(HotTickReport, rows_reset) == 40);
    HOT_CHECK(offsetof(TimerHandle, index) == 8);

    std::vector<SlotMeta> metas = MakeLiveMetas(4);
    const std::vector<std::uint32_t> players = {0, 2};
    const std::unique_ptr<HotWorld> world = CreateWorld(
        MakeConfig(16, 64, 0, 4, 0), metas, players);
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    HOT_CHECK(world->RowCount() == 4);
    HOT_CHECK(world->PlayerRowCount() == 2);
    HOT_CHECK(world->Phase() == HotPhase::Idle);
    HOT_CHECK(world->CurrentEpoch().value() == 0);
    const HotTickReport initial_report = world->TickReport();
    HOT_CHECK(initial_report.tick == 0);
    HOT_CHECK(initial_report.commands_applied == 0);
    HOT_CHECK(initial_report.rows_reset == 0);

    const HotView view = world->View();
    HOT_CHECK(view.RowCount() == 4);
    HOT_CHECK(view.PlayerRowCount() == 2);
    const std::span<const std::uint32_t> rows = view.PlayerRows();
    HOT_CHECK(rows.size() == 2 && rows[0] == 0 && rows[1] == 2);
    HOT_CHECK(view.Live(0) && view.Live(3));
    HOT_CHECK(!view.Live(4));
    HOT_CHECK(!view.Live(0xFFFFFFFFU));
    HOT_CHECK(view.Generation(0) == 1 && view.Generation(3) == 1);
    HOT_CHECK(view.Generation(4) == 0);
    HOT_CHECK(view.Generation(0xFFFFFFFFU) == 0);
    HOT_CHECK(view.CurrentEpoch().value() == 0);
    HOT_CHECK(view.CurrentEpochValue() == 0);
    HOT_CHECK(view.Context().tick == 0);
    HOT_CHECK(view.Context().game_time == 0);
    HOT_CHECK(view.Context().phase == HotPhase::Idle);

    HOT_CHECK(view.Column<std::uint32_t>(HotColumn::Flags).size() == 4);
    HOT_CHECK(view.Column<std::int32_t>(HotColumn::Health).size() == 4);
    HOT_CHECK(view.Column<std::uint8_t>(HotColumn::LifeState).size() == 4);
    HOT_CHECK(view.Column<std::uint64_t>(HotColumn::DamageTaken).size() == 4);
    HOT_CHECK(view.Column<std::uint64_t>(HotColumn::DamageDealt).size() == 4);
    HOT_CHECK(view.Column<std::uint32_t>(HotColumn::LastEventTick).size() == 4);
    HOT_CHECK(view.Column<std::uint64_t>(HotColumn::Flags).empty());
    HOT_CHECK(view.Column<std::uint32_t>(HotColumn::DamageTaken).empty());
    HOT_CHECK(view.Column<double>(HotColumn::Flags).empty());
    HOT_CHECK(view.Column<std::uint32_t>(HotColumn::Count).empty());
    HOT_CHECK(view.Column<std::uint32_t>(static_cast<HotColumn>(255)).empty());
    for (std::uint32_t row = 0; row < 4; ++row)
    {
        HOT_CHECK(view.Column<std::uint32_t>(HotColumn::Flags)[row] == 0);
        HOT_CHECK(view.Column<std::int32_t>(HotColumn::Health)[row] == 0);
        HOT_CHECK(view.Column<std::uint8_t>(HotColumn::LifeState)[row] == 0);
        HOT_CHECK(view.Column<std::uint64_t>(HotColumn::DamageTaken)[row] == 0);
        HOT_CHECK(view.Column<std::uint64_t>(HotColumn::DamageDealt)[row] == 0);
        HOT_CHECK(view.Column<std::uint32_t>(HotColumn::LastEventTick)[row] == 0);
    }

    // The view reads SlotMeta directly (single authority) as it changes
    // outside a tick.
    metas[1].live = 0;
    metas[1].gen = 7;
    HOT_CHECK(!world->View().Live(1));
    HOT_CHECK(world->View().Generation(1) == 7);
    metas[1].live = 1;
    HOT_CHECK(world->View().Live(1));
}

HOT_TEST(create_validation_order_and_messages)
{
    std::vector<SlotMeta> metas = MakeLiveMetas(4);
    std::vector<std::uint32_t> players = {0, 2};
    {
        HotWorldConfig config = MakeConfig();
        config.timer_buckets = 0;
        config.column_mask = 1;
        const std::vector<std::uint32_t> bad_players = {99};
        Result<HotWorld> result = HotWorld::Create(config, metas, bad_players);
        HOT_CHECK(!result);
        HOT_CHECK(result.error().kind == ErrorKind::InvalidArgument);
        HOT_CHECK(result.error().message == "hot: timer_buckets must be positive");
    }
    {
        HotWorldConfig config = MakeConfig();
        config.column_mask = 1;
        const std::vector<std::uint32_t> bad_players = {99};
        Result<HotWorld> result = HotWorld::Create(config, metas, bad_players);
        HOT_CHECK(!result);
        HOT_CHECK(result.error().kind == ErrorKind::InvalidArgument);
        HOT_CHECK(result.error().message ==
                  "hot: column_mask is reserved and must be zero");
    }
    const auto expect_bad_players = [&](std::vector<std::uint32_t> rows) {
        Result<HotWorld> result =
            HotWorld::Create(MakeConfig(), metas, rows);
        HOT_CHECK(!result);
        HOT_CHECK(result.error().kind == ErrorKind::InvalidArgument);
        HOT_CHECK(result.error().message ==
                  "hot: player_rows must be strictly ascending and in range");
    };
    expect_bad_players({0, 4});
    expect_bad_players({4});
    expect_bad_players({2, 1});
    expect_bad_players({1, 1});
    expect_bad_players({0, 2, 2});
    expect_bad_players({0, 1, 4, 5});
    {
        Result<HotWorld> ok =
            HotWorld::Create(MakeConfig(), metas, std::vector<std::uint32_t>{});
        HOT_CHECK(ok.has_value());
        Result<HotWorld> ok2 = HotWorld::Create(
            MakeConfig(), metas, std::vector<std::uint32_t>{0, 2, 3});
        HOT_CHECK(ok2.has_value());
    }
    {
        std::vector<SlotMeta> empty;
        Result<HotWorld> ok = HotWorld::Create(
            MakeConfig(), empty, std::vector<std::uint32_t>{});
        HOT_CHECK(ok.has_value());
        Result<HotWorld> bad = HotWorld::Create(
            MakeConfig(), empty, std::vector<std::uint32_t>{0});
        HOT_CHECK(!bad);
        HOT_CHECK(bad.error().message ==
                  "hot: player_rows must be strictly ascending and in range");
    }
#if defined(__SIZEOF_SIZE_T__) && (__SIZEOF_SIZE_T__ > 4)
    {
        const auto* probe =
            reinterpret_cast<const SlotMeta*>(static_cast<std::uintptr_t>(0x1000));
        const std::ptrdiff_t count =
            static_cast<std::ptrdiff_t>(std::numeric_limits<std::uint32_t>::max()) +
            1;
        const std::span<const SlotMeta> huge =
            std::span<const SlotMeta>(std::views::counted(probe, count));
        Result<HotWorld> result = HotWorld::Create(
            MakeConfig(), huge, std::vector<std::uint32_t>{});
        HOT_CHECK(!result);
        HOT_CHECK(result.error().kind == ErrorKind::InvalidArgument);
        HOT_CHECK(result.error().message ==
                  "hot: row count exceeds uint32 range");
    }
#endif
#if defined(__SIZEOF_SIZE_T__) && (__SIZEOF_SIZE_T__ == 4)
    {
        HotWorldConfig config = MakeConfig();
        config.max_commands = 0x10000000U; // 2 * 32 * 256Mi > 4GiB
        Result<HotWorld> result = HotWorld::Create(
            config, metas, std::vector<std::uint32_t>{});
        HOT_CHECK(!result);
        HOT_CHECK(result.error().kind == ErrorKind::InvalidArgument);
        HOT_CHECK(result.error().message == "hot: size overflow");
    }
    {
        HotWorldConfig config = MakeConfig();
        config.arena_bytes = 0xFFFFFFFFU; // +63 exceeds 32-bit size_t
        Result<HotWorld> result = HotWorld::Create(
            config, metas, std::vector<std::uint32_t>{});
        HOT_CHECK(!result);
        HOT_CHECK(result.error().kind == ErrorKind::InvalidArgument);
        HOT_CHECK(result.error().message == "hot: size overflow");
    }
#endif
}

#if defined(HOT_TEST_RLIMIT)
HOT_TEST(create_allocation_failure_is_clean)
{
    std::ifstream statm("/proc/self/statm");
    std::uint64_t pages = 0;
    HOT_CHECK(static_cast<bool>(statm >> pages));
    const long page_size = ::sysconf(_SC_PAGESIZE);
    HOT_CHECK(page_size > 0);
    const std::uint64_t current_bytes =
        pages * static_cast<std::uint64_t>(page_size);
    struct rlimit old_limit{};
    HOT_CHECK(::getrlimit(RLIMIT_AS, &old_limit) == 0);
    struct rlimit limited{};
    limited.rlim_max = old_limit.rlim_max;
    std::uint64_t soft = current_bytes + (128ULL << 20U);
    if (limited.rlim_max != RLIM_INFINITY && soft > limited.rlim_max)
    {
        soft = limited.rlim_max;
    }
    limited.rlim_cur = static_cast<rlim_t>(soft);
    HOT_CHECK(::setrlimit(RLIMIT_AS, &limited) == 0);
    std::vector<SlotMeta> metas = MakeLiveMetas(8);
    HotWorldConfig config = MakeConfig();
    config.max_commands = 8'000'000U; // 256 MiB per command buffer
    config.arena_bytes = 64;
    config.max_timers = 0;
    config.timer_buckets = 1;
    config.max_observers = 0;
    Result<HotWorld> result =
        HotWorld::Create(config, metas, std::vector<std::uint32_t>{});
    HOT_CHECK(!result);
    HOT_CHECK(result.error().kind == ErrorKind::Internal);
    HOT_CHECK(result.error().message == "hot: allocation failed");
    HOT_CHECK(::setrlimit(RLIMIT_AS, &old_limit) == 0);
    Result<HotWorld> restored = HotWorld::Create(
        MakeConfig(4, 16, 0, 1, 0), metas, std::vector<std::uint32_t>{});
    HOT_CHECK(restored.has_value());
}
#endif

HOT_TEST(create_with_template_kernel_overload_and_epoch)
{
    const std::unique_ptr<TinyKernel> kernel = MakeKernel(3);
    HOT_CHECK(kernel != nullptr);
    if (kernel == nullptr)
    {
        return;
    }
    const HotWorldConfig config = MakeConfig(8, 32, 4, 4, 1);
    const std::vector<std::uint32_t> players = {0, 2};
    Result<HotWorld> result = HotWorld::Create(config, *kernel, players);
    HOT_CHECK(result.has_value());
    if (!result)
    {
        return;
    }
    std::unique_ptr<HotWorld> world =
        std::make_unique<HotWorld>(std::move(*result));
    const HotView view = world->View();
    HOT_CHECK(view.RowCount() == 3);
    HOT_CHECK(view.PlayerRowCount() == 2);
    HOT_CHECK(view.Generation(0) == 1 && view.Generation(2) == 1);
    HOT_CHECK(view.Live(0) && view.Live(1) && view.Live(2));
    HOT_CHECK(kernel->epoch().value() == 0);

    HOT_CHECK(world->BeginTick(MakeContext(1), kernel->epoch()) ==
              HotStatus::Ok);
    HOT_CHECK(world->CurrentEpoch().value() == 0);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HOT_CHECK(world->TickReport().rows_reset == 3);

    HOT_CHECK(kernel->new_epoch().has_value());
    HOT_CHECK(kernel->epoch().value() == 1);
    HOT_CHECK(world->Sink().Push(MakeCommand(0, HotOpcode::SetFlags, 5, 1, 1)));
    HOT_CHECK(world->Sink().Push(MakeCommand(1, HotOpcode::SetFlags, 9, 1, 0)));
    HOT_CHECK(world->BeginTick(MakeContext(2), kernel->epoch()) ==
              HotStatus::Ok);
    HOT_CHECK(world->CurrentEpoch().value() == 1);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    HotTickReport report = world->TickReport();
    HOT_CHECK(report.tick == 2);
    HOT_CHECK(report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_stale == 1);
    HOT_CHECK(report.rows_reset == 3);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[0] == 5);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[1] == 0);

    HOT_CHECK(kernel->detach_handle(EntitySlotId::Valid(2),
                                    EntityGeneration::Valid(1))
                  .has_value());
    HOT_CHECK(kernel->bind_handle(EntitySlotId::Valid(2)).has_value());
    HOT_CHECK(world->View().Generation(1) == 2);
    HOT_CHECK(world->Sink().Push(MakeCommand(1, HotOpcode::SetFlags, 7, 2, 1)));
    HOT_CHECK(world->Sink().Push(MakeCommand(1, HotOpcode::SetFlags, 8, 1, 1)));
    HOT_CHECK(world->BeginTick(MakeContext(3), kernel->epoch()) ==
              HotStatus::Ok);
    HOT_CHECK(world->ApplyCommands() == HotStatus::Ok);
    HOT_CHECK(world->RunObservers() == HotStatus::Ok);
    HOT_CHECK(world->EndTick() == HotStatus::Ok);
    report = world->TickReport();
    HOT_CHECK(report.commands_applied == 1);
    HOT_CHECK(report.commands_dropped_stale == 1);
    HOT_CHECK(report.rows_reset == 1);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[1] == 7);
    HOT_CHECK(world->View().Column<std::uint32_t>(HotColumn::Flags)[0] == 5);
}

HOT_TEST(zero_capacity_and_default_sink_edges)
{
    std::vector<SlotMeta> empty;
    HotWorldConfig config = MakeConfig(0, 0, 0, 1, 0);
    std::unique_ptr<HotWorld> world = CreateWorld(config, empty, {});
    HOT_CHECK(world != nullptr);
    if (world == nullptr)
    {
        return;
    }
    HOT_CHECK(world->RowCount() == 0);
    HOT_CHECK(world->PlayerRowCount() == 0);
    const HotView view = world->View();
    HOT_CHECK(view.RowCount() == 0);
    HOT_CHECK(!view.Live(0));
    HOT_CHECK(view.Generation(0) == 0);
    HOT_CHECK(view.Column<std::uint32_t>(HotColumn::Flags).empty());
    HOT_CHECK(view.PlayerRows().empty());
    HOT_CHECK(!world->Sink().Push(MakeCommand(0, HotOpcode::SetFlags, 1)));
    HOT_CHECK(world->Sink().Dropped() == 1);
    HOT_CHECK(!world->Sink().Push(MakeCommand(0, HotOpcode::SetFlags, 1)));
    HOT_CHECK(world->Sink().Dropped() == 2);

    HOT_CHECK(FullTick(*world, 1));
    const HotTickReport report = world->TickReport();
    HOT_CHECK(report.tick == 1);
    HOT_CHECK(report.commands_applied == 0);
    HOT_CHECK(report.commands_dropped_invalid == 0);
    HOT_CHECK(report.commands_dropped_stale == 0);
    HOT_CHECK(report.commands_dropped_overflow == 2);
    HOT_CHECK(report.observers_run == 0);
    HOT_CHECK(report.rows_reset == 0);
    HOT_CHECK(world->Sink().Dropped() == 0);

    HotTimerAddResult timer = world->AddTimer(1, nullptr, nullptr, 0);
    HOT_CHECK(timer.status == HotStatus::InvalidArgument);
    HOT_CHECK(timer.handle.generation == 0 && timer.handle.index == 0);
}

HOT_TEST(hot_status_cold_formatting)
{
    HOT_CHECK(std::string(hot_detail::HotStatusName(HotStatus::Ok)) == "Ok");
    HOT_CHECK(std::string(hot_detail::HotStatusName(
                  HotStatus::InvalidArgument)) == "InvalidArgument");
    HOT_CHECK(std::string(hot_detail::HotStatusName(
                  HotStatus::InvalidPhase)) == "InvalidPhase");
    HOT_CHECK(std::string(hot_detail::HotStatusName(
                  HotStatus::TimerPoolFull)) == "TimerPoolFull");
    HOT_CHECK(std::string(hot_detail::HotStatusName(
                  HotStatus::TimerNotFound)) == "TimerNotFound");
    HOT_CHECK(std::string(hot_detail::HotStatusName(
                  HotStatus::StaleHandle)) == "StaleHandle");
    HOT_CHECK(std::string(hot_detail::HotStatusName(
                  HotStatus::ObserverTableFull)) == "ObserverTableFull");
    HOT_CHECK(std::string(hot_detail::HotStatusName(
                  static_cast<HotStatus>(99))) == "Unknown");
    const Error invalid =
        hot_detail::ToHotError(HotStatus::InvalidArgument);
    HOT_CHECK(invalid.kind == ErrorKind::InvalidArgument);
    HOT_CHECK(!invalid.message.empty());
    const Error missing = hot_detail::ToHotError(HotStatus::TimerNotFound);
    HOT_CHECK(missing.kind == ErrorKind::NotFound);
    const Error phase = hot_detail::ToHotError(HotStatus::InvalidPhase);
    HOT_CHECK(phase.kind == ErrorKind::Conflict);
    const Error unknown = hot_detail::ToHotError(static_cast<HotStatus>(200));
    HOT_CHECK(unknown.kind == ErrorKind::Other);
}
