// Standalone public-header compile unit: includes only the two public hot
// headers (plus the standard library through them) and checks the frozen
// layout/type surface without any private include root.

#include "template_ext/hot_view.h"
#include "template_ext/hot_world.h"

#include <cstddef>
#include <type_traits>

static_assert(sizeof(template_ext::HotCommand) == 32);
static_assert(alignof(template_ext::HotCommand) == 8);
static_assert(sizeof(template_ext::HotTickContext) == 24);
static_assert(sizeof(template_ext::HotTickReport) == 48);
static_assert(sizeof(template_ext::HotWorldConfig) == 24);
static_assert(sizeof(template_ext::TimerHandle) == 16);
static_assert(sizeof(template_ext::HotTimerAddResult) == 24);
static_assert(std::is_trivially_copyable_v<template_ext::HotView>);
static_assert(std::is_trivially_copyable_v<template_ext::HotCommandSink>);
static_assert(!std::is_copy_constructible_v<template_ext::HotWorld>);
static_assert(std::is_nothrow_move_constructible_v<template_ext::HotWorld>);
static_assert(std::is_nothrow_move_assignable_v<template_ext::HotWorld>);

bool hot_test_public_header_self_check() noexcept
{
    using namespace template_ext;
    const HotTickReport report{};
    const HotTimerAddResult add{};
    if (report.tick != 0 || report.rows_reset != 0 ||
        add.status != HotStatus::Ok || add.handle.index != 0 ||
        add.handle.generation != 0)
    {
        return false;
    }
    if (HotColumnTypeOf(HotColumn::Flags) != HotColumnType::UInt32 ||
        HotColumnTypeOf(HotColumn::Health) != HotColumnType::Int32 ||
        HotColumnTypeOf(HotColumn::LifeState) != HotColumnType::UInt8 ||
        HotColumnTypeOf(HotColumn::DamageTaken) != HotColumnType::UInt64 ||
        HotColumnTypeOf(HotColumn::DamageDealt) != HotColumnType::UInt64 ||
        HotColumnTypeOf(HotColumn::LastEventTick) != HotColumnType::UInt32 ||
        HotColumnTypeOf(HotColumn::Count) != HotColumnType::None ||
        HotColumnTypeOf(static_cast<HotColumn>(99)) != HotColumnType::None)
    {
        return false;
    }
    HotCommandSink default_sink;
    HotCommand command{};
    if (default_sink.Push(command) || default_sink.Dropped() != 0)
    {
        return false;
    }
    return static_cast<std::uint8_t>(HotOpcode::Count) == 9 &&
           static_cast<std::uint8_t>(HotColumn::Count) == 6;
}
