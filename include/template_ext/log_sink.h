#pragma once

#include "template_ext/event_sink.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace template_ext
{

// ---------------------------------------------------------------------------
// SDK-free building blocks shared by the SourceMod log/console sink
// (src/binding/sourcemod_log_sink.cpp) and host tests (tests/logging).
//
// Nothing here touches SourceMod, the engine or any threads; the queue below
// is synchronised with atomics only so this public header stays free of
// <mutex>/<thread> (architecture rule R2).
// ---------------------------------------------------------------------------

// Level order is LogLevel's declaration order: Trace < Debug < Info < Warn <
// Error < Critical. A sink configured with `min_level` forwards an event when
// its effective level is at least `min_level`.
[[nodiscard]] constexpr bool LogLevelEnabled(LogLevel level,
                                             LogLevel min_level) noexcept
{
    return static_cast<unsigned int>(level) >=
           static_cast<unsigned int>(min_level);
}

// Canonical rendering of ProgressEvent; mirrors AsyncLog's FormatProgress in
// src/platform/async_log.cpp:
//   "[progress] <operation> <completed>/<total>"  ("?" when total == 0)
[[nodiscard]] inline std::string FormatSinkProgress(const ProgressEvent &event)
{
    std::string line;
    line.reserve(event.operation.size() + 48);
    line += "[progress] ";
    line += event.operation;
    line += ' ';
    line += std::to_string(event.completed);
    line += '/';
    if (event.total == 0)
        line += '?';
    else
        line += std::to_string(event.total);
    return line;
}

// Canonical rendering of TraceEvent; mirrors AsyncLog's FormatTrace:
//   "[trace] <name>=<value>" plus " [<detail>]" when detail is non-empty.
[[nodiscard]] inline std::string FormatSinkTrace(const TraceEvent &event)
{
    std::string line;
    line.reserve(event.name.size() + event.detail.size() + 40);
    line += "[trace] ";
    line += event.name;
    line += '=';
    line += std::to_string(event.value);
    if (!event.detail.empty())
    {
        line += " [";
        line += event.detail;
        line += ']';
    }
    return line;
}

// Renders an event the same way AsyncLog::Publish does and applies the level
// filter:
//   LogEvent      -> (level, message), kept only when level >= min_level
//   ProgressEvent -> LogLevel::Info,     "[progress] ..."
//   TraceEvent    -> LogLevel::Debug,    "[trace] ..."
// Returns std::nullopt when the event is filtered out. May allocate (and throw
// std::bad_alloc) for LogEvent copies and formatted lines; callers at noexcept
// boundaries catch and drop the event, exactly like AsyncLog::Publish.
[[nodiscard]] inline std::optional<LogEvent> RenderLogSinkEvent(
    const Event &event, LogLevel min_level)
{
    if (const auto *log = std::get_if<LogEvent>(&event))
    {
        if (!LogLevelEnabled(log->level, min_level))
            return std::nullopt;
        return *log;
    }
    if (const auto *progress = std::get_if<ProgressEvent>(&event))
    {
        if (!LogLevelEnabled(LogLevel::Info, min_level))
            return std::nullopt;
        return LogEvent{LogLevel::Info, FormatSinkProgress(*progress)};
    }
    if (const auto *trace = std::get_if<TraceEvent>(&event))
    {
        if (!LogLevelEnabled(LogLevel::Debug, min_level))
            return std::nullopt;
        return LogEvent{LogLevel::Debug, FormatSinkTrace(*trace)};
    }
    // A valueless Event cannot be inspected without throwing; drop it.
    return std::nullopt;
}

// Flattens a message into a single console line: every run of CR/LF becomes
// one space and leading/trailing line breaks are dropped. Console output must
// stay one line per record (messages are untrusted data and may contain "\n").
// The result is plain text, never a format string; callers print it with a
// literal format such as "%s\n". May throw std::bad_alloc.
[[nodiscard]] inline std::string FormatConsoleMessage(std::string_view message)
{
    std::string line;
    line.reserve(message.size());
    bool pending_space = false;
    bool has_text = false;
    for (const char ch : message)
    {
        if (ch == '\r' || ch == '\n')
        {
            pending_space = has_text;
            continue;
        }
        if (pending_space)
        {
            line.push_back(' ');
            pending_space = false;
        }
        line.push_back(ch);
        has_text = true;
    }
    return line;
}

// Fixed-capacity FIFO of rendered log records between producer threads
// (EventSink::Publish on workers) and the single main-thread consumer.
//
//  * Storage is allocated once by the constructor. TryPush/TryPop only move
//    LogEvent values into/out of pre-constructed slots, so they never allocate
//    and never throw (both are noexcept). capacity == 0 is normalised to 1.
//  * The critical sections only move one LogEvent and update counters, guarded
//    by a spin lock; formatting/allocation happens before TryPush.
//  * Discard-new: when `capacity` records are already queued, TryPush refuses
//    the new record, leaves it owned by the caller, and increments Dropped().
//    The drop counter never hides loss.
//  * Close() makes TryPush refuse every record from then on without touching
//    the drop counter (events arriving after Stop are not "overflow").
//  * Clear() removes and destroys the backlog and returns how many records were
//    removed; removals are not counted as overflow drops. Stop()/the
//    destructor use Close() + Clear() to release queued payloads.
class BoundedLogQueue
{
public:
    // Allocates `capacity` slots (0 is normalised to 1); may throw
    // std::bad_alloc. Nothing after construction allocates.
    explicit BoundedLogQueue(std::size_t capacity)
        : slots_(capacity == 0 ? 1 : capacity)
    {
    }

    ~BoundedLogQueue() = default;
    BoundedLogQueue(const BoundedLogQueue &) = delete;
    BoundedLogQueue &operator=(const BoundedLogQueue &) = delete;
    BoundedLogQueue(BoundedLogQueue &&) = delete;
    BoundedLogQueue &operator=(BoundedLogQueue &&) = delete;

    [[nodiscard]] std::size_t Capacity() const noexcept
    {
        return slots_.size();
    }

    // Thread-safe producer entry. Returns true when `record` was queued;
    // returns false when the queue is full (Dropped() incremented) or closed
    // (no counter change). A refused record is left in a valid moved-from or
    // unchanged state owned by the caller.
    bool TryPush(LogEvent &&record) noexcept
    {
        Lock();
        bool queued = false;
        if (!closed_)
        {
            if (size_ < slots_.size())
            {
                *Slot(tail_) = std::move(record);
                tail_ = Increment(tail_);
                ++size_;
                queued = true;
            }
            else
            {
                ++dropped_;
            }
        }
        Unlock();
        return queued;
    }

    // Thread-safe consumer entry. Moves the oldest record into `out` and
    // returns true; returns false (leaving `out` untouched) when empty.
    bool TryPop(LogEvent &out) noexcept
    {
        Lock();
        bool popped = false;
        if (size_ != 0)
        {
            out = std::move(*Slot(head_));
            *Slot(head_) = LogEvent{};
            head_ = Increment(head_);
            --size_;
            popped = true;
        }
        Unlock();
        return popped;
    }

    [[nodiscard]] std::size_t Size() const noexcept
    {
        Lock();
        const std::size_t size = size_;
        Unlock();
        return size;
    }

    // Number of records refused because the queue was full.
    [[nodiscard]] std::size_t Dropped() const noexcept
    {
        Lock();
        const std::size_t dropped = dropped_;
        Unlock();
        return dropped;
    }

    [[nodiscard]] bool IsClosed() const noexcept
    {
        Lock();
        const bool closed = closed_;
        Unlock();
        return closed;
    }

    // Permanently reject new records; queued records stay until popped or
    // cleared. Idempotent. Not counted in Dropped().
    void Close() noexcept
    {
        Lock();
        closed_ = true;
        Unlock();
    }

    // Discards every queued record and returns how many were removed. Not
    // counted in Dropped().
    std::size_t Clear() noexcept
    {
        Lock();
        std::size_t removed = 0;
        while (size_ != 0)
        {
            *Slot(head_) = LogEvent{};
            head_ = Increment(head_);
            --size_;
            ++removed;
        }
        head_ = 0;
        tail_ = 0;
        Unlock();
        return removed;
    }

private:
    void Lock() const noexcept
    {
        while (lock_.test_and_set(std::memory_order_acquire))
        {
        }
    }
    void Unlock() const noexcept { lock_.clear(std::memory_order_release); }

    [[nodiscard]] std::size_t Increment(std::size_t index) const noexcept
    {
        ++index;
        return index == slots_.size() ? 0 : index;
    }

    // Iterator-based slot access: it cannot throw, which keeps TryPush/TryPop/
    // Clear honestly noexcept (std::vector::at would be a throwing call).
    // Callers guarantee head_/tail_ < slots_.size() by the ring invariants.
    [[nodiscard]] std::vector<LogEvent>::iterator Slot(std::size_t index) noexcept
    {
        return slots_.begin() + static_cast<std::ptrdiff_t>(index);
    }

    mutable std::atomic_flag lock_{};
    std::vector<LogEvent> slots_;
    std::size_t head_ = 0;
    std::size_t tail_ = 0;
    std::size_t size_ = 0;
    std::size_t dropped_ = 0;
    bool closed_ = false;
};

} // namespace template_ext
