#pragma once

// Fixed-column hot world public value types and read-only view.
//
// The hot world is an SDK-free, fixed-capacity SoA column store addressed by
// dense row indices [0, RowCount). Row identity (generation / live) and the
// protocol epoch remain owned by `template_protocol`: `HotView` reads the
// borrowed `SlotMeta` span directly and never keeps a second authority.
//
// This header depends only on the C++20 standard library and
// `template_ext/protocol.h`. It contains no implementation types, no
// threading, no logging, no allocation and no virtual dispatch. All hot
// entry points are `noexcept`; failure is expressed with `HotStatus`, an
// empty span or a report counter instead of exceptions.
//
// Lifetime: `HotView`, `HotCommandSink` and `HotTickArena` are borrowed
// handles. They must not be stored past the call / tick that produced them;
// `HotWorld` does not claim zero dangling references.

#include "template_ext/protocol.h"

#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <type_traits>

namespace template_ext
{

// Fixed first-batch column set. No Pos/Vel/OwnerRow/
// Accumulator/TickFlags columns exist in this batch.
enum class HotColumn : std::uint8_t
{
    Flags = 0,         // std::uint32_t
    Health = 1,        // std::int32_t
    LifeState = 2,     // std::uint8_t
    DamageTaken = 3,   // std::uint64_t
    DamageDealt = 4,   // std::uint64_t
    LastEventTick = 5, // std::uint32_t
    Count = 6,
};

enum class HotColumnType : std::uint8_t
{
    None = 0,
    UInt32 = 1,
    Int32 = 2,
    UInt8 = 3,
    UInt64 = 4,
};

[[nodiscard]] constexpr HotColumnType HotColumnTypeOf(HotColumn column) noexcept
{
    switch (column)
    {
    case HotColumn::Flags:
        return HotColumnType::UInt32;
    case HotColumn::Health:
        return HotColumnType::Int32;
    case HotColumn::LifeState:
        return HotColumnType::UInt8;
    case HotColumn::DamageTaken:
        return HotColumnType::UInt64;
    case HotColumn::DamageDealt:
        return HotColumnType::UInt64;
    case HotColumn::LastEventTick:
        return HotColumnType::UInt32;
    default:
        return HotColumnType::None;
    }
}

// Exact first-batch command set.
enum class HotOpcode : std::uint8_t
{
    SetFlags = 0,
    AddFlags = 1,
    ClearFlags = 2,
    SetHealth = 3,
    AddHealth = 4,
    SetLifeState = 5,
    AddDamageTaken = 6,
    AddDamageDealt = 7,
    SetLastEventTick = 8,
    Count = 9,
};

// Seven reachable statuses only. Command drops and
// arena overflows are reported through HotTickReport counters instead.
enum class HotStatus : std::uint8_t
{
    Ok = 0,
    InvalidArgument = 1,
    InvalidPhase = 2,
    TimerPoolFull = 3,
    TimerNotFound = 4,
    StaleHandle = 5,
    ObserverTableFull = 6,
};

enum class HotPhase : std::uint8_t
{
    Idle = 0,
    Apply = 1,
    Observe = 2,
};

struct alignas(8) HotTickContext
{
    std::uint64_t tick = 0;
    std::uint64_t game_time = 0;
    HotPhase phase = HotPhase::Idle;
};

// 32 bytes on 32- and 64-bit targets: every offset is fixed by the layout contract.
struct alignas(8) HotCommand
{
    std::uint64_t expected_generation = 0;
    std::uint64_t expected_epoch = 0;
    std::uint64_t a = 0;
    std::uint32_t row = 0;
    HotOpcode opcode = HotOpcode::SetFlags;
    std::uint8_t column = 0;
    std::uint16_t aux = 0;
};

// 48 bytes on 32- and 64-bit targets.
struct alignas(8) HotTickReport
{
    std::uint64_t tick = 0;
    std::uint32_t commands_applied = 0;
    std::uint32_t commands_dropped_stale = 0;
    std::uint32_t commands_dropped_invalid = 0;
    std::uint32_t commands_dropped_overflow = 0;
    std::uint32_t timers_fired = 0;
    std::uint32_t arena_allocations = 0;
    std::uint32_t arena_overflow = 0;
    std::uint32_t observers_run = 0;
    std::uint32_t rows_reset = 0;
};

// 16 bytes on 32- and 64-bit targets. `generation` is per-slot and monotonic;
// a slot whose generation reached UINT64_MAX is never reused.
struct alignas(8) TimerHandle
{
    std::uint64_t generation = 0;
    std::uint32_t index = 0;
};

namespace hot_detail
{

// Public implementation carrier for HotView::Column (layout is not frozen).
// `data` points into the HotWorld-owned column array and `count` is RowCount.
struct ColumnDesc
{
    const void* data = nullptr;
    std::uint32_t count = 0;
    HotColumnType type = HotColumnType::None;
};

template <typename T> [[nodiscard]] constexpr HotColumnType ColumnTypeFor() noexcept
{
    if constexpr (std::is_same_v<T, std::uint32_t>)
    {
        return HotColumnType::UInt32;
    }
    else if constexpr (std::is_same_v<T, std::int32_t>)
    {
        return HotColumnType::Int32;
    }
    else if constexpr (std::is_same_v<T, std::uint8_t>)
    {
        return HotColumnType::UInt8;
    }
    else if constexpr (std::is_same_v<T, std::uint64_t>)
    {
        return HotColumnType::UInt64;
    }
    else
    {
        return HotColumnType::None;
    }
}

} // namespace hot_detail

// Read-only borrowed view. Trivially copyable; only HotWorld constructs one.
class HotView
{
public:
    HotView() = delete;

    [[nodiscard]] std::uint32_t RowCount() const noexcept { return row_count_; }

    [[nodiscard]] std::uint32_t PlayerRowCount() const noexcept
    {
        return player_row_count_;
    }

    // Reads the protocol-owned SlotMeta directly; out-of-range -> 0.
    [[nodiscard]] std::uint64_t Generation(std::uint32_t row) const noexcept
    {
        if (row >= row_count_)
        {
            return 0;
        }
        const std::span<const SlotMeta> slots =
            std::span<const SlotMeta>(std::views::counted(
                slots_, static_cast<std::ptrdiff_t>(row_count_)));
        return slots[row].gen;
    }

    // Reads the protocol-owned SlotMeta directly; out-of-range -> false.
    [[nodiscard]] bool Live(std::uint32_t row) const noexcept
    {
        if (row >= row_count_)
        {
            return false;
        }
        const std::span<const SlotMeta> slots =
            std::span<const SlotMeta>(std::views::counted(
                slots_, static_cast<std::ptrdiff_t>(row_count_)));
        return slots[row].live != 0;
    }

    [[nodiscard]] Epoch CurrentEpoch() const noexcept
    {
        return Epoch::FromValue(*epoch_);
    }

    [[nodiscard]] std::uint64_t CurrentEpochValue() const noexcept { return *epoch_; }

    // Ascending, unique creation-time copy; may be empty.
    [[nodiscard]] std::span<const std::uint32_t> PlayerRows() const noexcept
    {
        return std::span<const std::uint32_t>(std::views::counted(
            player_rows_, static_cast<std::ptrdiff_t>(player_row_count_)));
    }

    // Empty span when the column index is out of range or T does not match
    // the column type; otherwise a RowCount-sized read-only span.
    template <typename T>
    [[nodiscard]] std::span<const T> Column(HotColumn column) const noexcept
    {
        const std::uint8_t index = static_cast<std::uint8_t>(column);
        if (index >= static_cast<std::uint8_t>(HotColumn::Count))
        {
            return {};
        }
        if (hot_detail::ColumnTypeFor<T>() == HotColumnType::None)
        {
            return {};
        }
        const hot_detail::ColumnDesc& desc =
            std::span<const hot_detail::ColumnDesc>(std::views::counted(
                columns_, static_cast<std::ptrdiff_t>(HotColumn::Count)))[index];
        if (desc.type != hot_detail::ColumnTypeFor<T>())
        {
            return {};
        }
        return std::span<const T>(std::views::counted(
            static_cast<const T*>(desc.data),
            static_cast<std::ptrdiff_t>(desc.count)));
    }

    // References the world-owned context; `phase` is live.
    [[nodiscard]] const HotTickContext& Context() const noexcept { return *context_; }

private:
    friend class HotWorld;

    HotView(const SlotMeta* slots, const std::uint32_t* player_rows,
            const hot_detail::ColumnDesc* columns, const HotTickContext* context,
            const std::uint64_t* epoch, std::uint32_t row_count,
            std::uint32_t player_row_count) noexcept
        : slots_(slots), player_rows_(player_rows), columns_(columns),
          context_(context), epoch_(epoch), row_count_(row_count),
          player_row_count_(player_row_count)
    {
    }

    const SlotMeta* slots_ = nullptr;
    const std::uint32_t* player_rows_ = nullptr;
    const hot_detail::ColumnDesc* columns_ = nullptr;
    const HotTickContext* context_ = nullptr;
    const std::uint64_t* epoch_ = nullptr;
    std::uint32_t row_count_ = 0;
    std::uint32_t player_row_count_ = 0;
};

// Borrowed command sink. Push appends to the current `next` buffer (the one
// applied on the following tick). All validation happens in ApplyCommands.
class HotCommandSink
{
public:
    HotCommandSink() noexcept = default;

    // False when the target buffer is full (overflow_count saturates) or this
    // is a default-constructed sink (owner == nullptr, not counted).
    [[nodiscard]] bool Push(const HotCommand& command) noexcept;

    // Current `next` buffer overflow_count; 0 for a default sink.
    [[nodiscard]] std::uint32_t Dropped() const noexcept;

private:
    friend class HotWorld;
    explicit HotCommandSink(void* owner) noexcept : owner_(owner) {}
    void* owner_ = nullptr;
};

// Per-tick bump allocator. Owned by HotWorld; borrowed by callbacks.
class HotTickArena
{
public:
    HotTickArena() = delete;
    HotTickArena(const HotTickArena&) = delete;
    HotTickArena& operator=(const HotTickArena&) = delete;

    [[nodiscard]] std::span<std::byte> Alloc(std::uint32_t bytes,
                                             std::uint32_t alignment) noexcept;
    [[nodiscard]] std::uint32_t Used() const noexcept;
    [[nodiscard]] std::uint32_t Capacity() const noexcept;

private:
    friend class HotWorld;
    HotTickArena(std::byte* base, HotTickReport* report, std::uint32_t capacity) noexcept
        : base_(base), report_(report), capacity_(capacity)
    {
    }
    void ResetForTick() noexcept;
    std::byte* base_ = nullptr;
    HotTickReport* report_ = nullptr;
    std::uint32_t capacity_ = 0;
    std::uint32_t used_ = 0;
};

// ---------------------------------------------------------------------------
// Frozen layout constants (target-independent; 32-bit i386 alignment of
// uint64_t is 4, hence the explicit alignas(8) on the value types above).
// ---------------------------------------------------------------------------

static_assert(sizeof(HotColumn) == 1 && sizeof(HotOpcode) == 1 &&
                  sizeof(HotStatus) == 1,
              "Hot enum types must stay one byte");
static_assert(static_cast<std::uint8_t>(HotColumn::Count) == 6,
              "first-batch column count is frozen at 6");
static_assert(static_cast<std::uint8_t>(HotOpcode::Count) == 9,
              "first-batch opcode count is frozen at 9");
static_assert(sizeof(HotCommand) == 32 && alignof(HotCommand) == 8,
              "HotCommand layout is frozen at 32 bytes / align 8");
static_assert(offsetof(HotCommand, expected_generation) == 0);
static_assert(offsetof(HotCommand, expected_epoch) == 8);
static_assert(offsetof(HotCommand, a) == 16);
static_assert(offsetof(HotCommand, row) == 24);
static_assert(offsetof(HotCommand, opcode) == 28);
static_assert(offsetof(HotCommand, column) == 29);
static_assert(offsetof(HotCommand, aux) == 30);
static_assert(sizeof(HotTickContext) == 24 && alignof(HotTickContext) == 8,
              "HotTickContext layout is frozen at 24 bytes / align 8");
static_assert(offsetof(HotTickContext, tick) == 0);
static_assert(offsetof(HotTickContext, game_time) == 8);
static_assert(offsetof(HotTickContext, phase) == 16);
static_assert(sizeof(HotTickReport) == 48 && alignof(HotTickReport) == 8,
              "HotTickReport layout is frozen at 48 bytes / align 8");
static_assert(offsetof(HotTickReport, tick) == 0);
static_assert(offsetof(HotTickReport, commands_applied) == 8);
static_assert(offsetof(HotTickReport, commands_dropped_stale) == 12);
static_assert(offsetof(HotTickReport, commands_dropped_invalid) == 16);
static_assert(offsetof(HotTickReport, commands_dropped_overflow) == 20);
static_assert(offsetof(HotTickReport, timers_fired) == 24);
static_assert(offsetof(HotTickReport, arena_allocations) == 28);
static_assert(offsetof(HotTickReport, arena_overflow) == 32);
static_assert(offsetof(HotTickReport, observers_run) == 36);
static_assert(offsetof(HotTickReport, rows_reset) == 40);
static_assert(sizeof(TimerHandle) == 16 && alignof(TimerHandle) == 8,
              "TimerHandle layout is frozen at 16 bytes / align 8");
static_assert(offsetof(TimerHandle, generation) == 0);
static_assert(offsetof(TimerHandle, index) == 8);
static_assert(std::is_trivially_copyable_v<HotCommand> &&
                  std::is_standard_layout_v<HotCommand>,
              "HotCommand must stay trivially copyable and standard-layout");
static_assert(std::is_trivially_copyable_v<HotTickReport> &&
                  std::is_standard_layout_v<HotTickReport>,
              "HotTickReport must stay trivially copyable and standard-layout");
static_assert(std::is_trivially_copyable_v<HotTickContext> &&
                  std::is_trivially_copyable_v<TimerHandle>,
              "HotTickContext/TimerHandle must stay trivially copyable");
static_assert(std::is_trivially_copyable_v<HotView> &&
                  std::is_trivially_copyable_v<HotCommandSink>,
              "HotView/HotCommandSink must stay trivially copyable");
static_assert(sizeof(HotView) == (sizeof(void*) == 8 ? 48 : 28),
              "HotView is 5 pointers + 2 uint32_t");
static_assert(alignof(HotView) == alignof(void*),
              "HotView alignment follows pointer alignment");
static_assert(sizeof(HotCommandSink) == sizeof(void*),
              "HotCommandSink holds only the owner pointer");

} // namespace template_ext
