#pragma once

// Minimal self-contained test harness for `template_hot_tests` (no gtest
// dependency, deterministic order, allocation-counter integration lives in
// the individual tests).

#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "template_ext/hot_world.h"
#include "template_ext/hot_view.h"
#include "template_ext/protocol.h"

namespace hot_test
{

using TestFn = void (*)();

struct TestCase
{
    const char* name = "";
    TestFn fn = nullptr;
};

inline std::vector<TestCase>& Registry() noexcept
{
    static std::vector<TestCase> registry;
    return registry;
}

inline int& FailureCount() noexcept
{
    static int failures = 0;
    return failures;
}

inline int& CheckCount() noexcept
{
    static int checks = 0;
    return checks;
}

struct Registrar
{
    Registrar(const char* name, TestFn fn)
    {
        Registry().push_back(TestCase{name, fn});
    }
};

inline void Fail(const char* file, int line, const char* expression)
{
    ++FailureCount();
    std::cout << "[FAIL] " << file << ':' << line << ": " << expression << '\n'
              << std::flush;
}

inline int RunAll()
{
    for (const TestCase& test : Registry())
    {
        const int failures_before = FailureCount();
        const int checks_before = CheckCount();
        test.fn();
        const bool ok = FailureCount() == failures_before;
        std::cout << '[' << (ok ? "PASS" : "FAIL") << "] " << test.name << " ("
                  << (CheckCount() - checks_before) << " checks)\n"
                  << std::flush;
    }
    const int total_failures = FailureCount();
    std::cout << "hot tests: " << Registry().size() << " tests, "
              << CheckCount() << " checks, " << total_failures << " failures\n"
              << std::flush;
    return total_failures == 0 ? 0 : 1;
}

} // namespace hot_test

#define HOT_TEST(name)                                                        \
    static void HotTest_##name();                                             \
    static const ::hot_test::Registrar HotTestReg_##name(#name,               \
                                                         &HotTest_##name);    \
    static void HotTest_##name()

#define HOT_CHECK(expression)                                                 \
    do                                                                        \
    {                                                                         \
        ++::hot_test::CheckCount();                                           \
        if (!(expression))                                                    \
        {                                                                     \
            ::hot_test::Fail(__FILE__, __LINE__, #expression);                \
        }                                                                     \
    } while (0)

namespace hot_test
{

using namespace template_ext;

inline HotWorldConfig MakeConfig(std::uint32_t max_commands = 16,
                                 std::uint32_t arena_bytes = 64,
                                 std::uint32_t max_timers = 4,
                                 std::uint32_t timer_buckets = 8,
                                 std::uint32_t max_observers = 2)
{
    HotWorldConfig config{};
    config.max_commands = max_commands;
    config.arena_bytes = arena_bytes;
    config.max_timers = max_timers;
    config.timer_buckets = timer_buckets;
    config.max_observers = max_observers;
    config.column_mask = 0;
    return config;
}

inline std::vector<SlotMeta> MakeLiveMetas(std::uint32_t rows,
                                           std::uint64_t generation = 1)
{
    std::vector<SlotMeta> metas(rows);
    for (SlotMeta& meta : metas)
    {
        meta.gen = generation;
        meta.live = 1;
    }
    return metas;
}

inline HotCommand MakeCommand(std::uint32_t row, HotOpcode opcode,
                              std::uint64_t a, std::uint64_t generation = 1,
                              std::uint64_t epoch = 0)
{
    HotCommand command{};
    command.expected_generation = generation;
    command.expected_epoch = epoch;
    command.a = a;
    command.row = row;
    command.opcode = opcode;
    command.column = 0;
    command.aux = 0;
    return command;
}

inline HotTickContext MakeContext(std::uint64_t tick,
                                  std::uint64_t game_time = 0)
{
    HotTickContext ctx{};
    ctx.tick = tick;
    ctx.game_time = game_time;
    ctx.phase = HotPhase::Idle;
    return ctx;
}

inline std::unique_ptr<HotWorld>
CreateWorld(const HotWorldConfig& config,
            std::span<const SlotMeta> metas,
            std::span<const std::uint32_t> players)
{
    Result<HotWorld> result = HotWorld::Create(config, metas, players);
    if (!result)
    {
        return nullptr;
    }
    return std::make_unique<HotWorld>(std::move(*result));
}

inline bool FullTick(HotWorld& world, std::uint64_t tick,
                     std::uint64_t epoch = 0, bool run_observers = true)
{
    const HotTickContext ctx = MakeContext(tick, tick * 10'000'000ULL);
    if (world.BeginTick(ctx, Epoch::FromValue(epoch)) != HotStatus::Ok)
    {
        return false;
    }
    if (world.ApplyCommands() != HotStatus::Ok)
    {
        return false;
    }
    if (run_observers && world.RunObservers() != HotStatus::Ok)
    {
        return false;
    }
    return world.EndTick() == HotStatus::Ok;
}

inline bool Push(HotWorld& world, const HotCommand& command)
{
    HotCommandSink sink = world.Sink();
    return sink.Push(command);
}

// ---------------------------------------------------------------------------
// Tiny protocol kernel used for SlotMeta ownership / epoch / generation tests.
// ---------------------------------------------------------------------------

struct TinyState
{
    std::uint64_t value = 0;
};

struct TinyOp
{
    std::uint64_t add = 1;
};

struct TinyCommit
{
    [[nodiscard]] TinyState operator()(const TinyOp& op,
                                       const TinyState& state) const noexcept
    {
        return TinyState{state.value + op.add};
    }
};

using TinyKernel = BasicProtocolKernel<TinyState, TinyOp, TinyCommit>;

inline ProtocolConfig MakeProtocolConfig()
{
    ProtocolConfig config{};
    config.allow_overlap = false;
    config.enable_direct_write = true;
    config.max_sess_gen = 1'000'000;
    config.max_slot_gen = 1'000'000;
    config.max_epoch = 1000;
    config.max_ticket = 1'000'000;
    return config;
}

inline ProtocolLayout MakeProtocolLayout(std::uint32_t rows)
{
    ProtocolLayout layout;
    layout.plugins.push_back(PluginId::Valid(1));
    layout.resources.push_back(ResourceSlotId::Valid(1));
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        layout.entity_slots.push_back(EntitySlotId::Valid(row + 1U));
    }
    return layout;
}

inline std::unique_ptr<TinyKernel> MakeKernel(std::uint32_t rows,
                                              bool attach_and_bind = true)
{
    auto result = TinyKernel::Create(MakeProtocolConfig(),
                                     MakeProtocolLayout(rows), TinyState{},
                                     TinyCommit{});
    if (!result)
    {
        return nullptr;
    }
    auto kernel = std::make_unique<TinyKernel>(std::move(*result));
    if (!attach_and_bind)
    {
        return kernel;
    }
    if (!kernel->attach(PluginId::Valid(1)))
    {
        return nullptr;
    }
    for (std::uint32_t row = 0; row < rows; ++row)
    {
        if (!kernel->bind_handle(EntitySlotId::Valid(row + 1U)))
        {
            return nullptr;
        }
    }
    return kernel;
}

} // namespace hot_test
