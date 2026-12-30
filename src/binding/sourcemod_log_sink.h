#pragma once

#include "template_ext/event_sink.h"
#include "template_ext/result.h"

#include <cstddef>
#include <memory>

namespace template_ext::binding
{

// Configuration for SourceModLogSink. Start() normalises queue_capacity == 0
// to 1 and max_drain_per_frame == 0 to 1.
struct SourceModLogSinkConfig
{
    // Events whose effective level is below min_level are dropped before they
    // are formatted or queued. ProgressEvent is Info, TraceEvent is Debug
    // (same mapping as AsyncLog).
    LogLevel min_level = LogLevel::Info;
    // g_pSM->LogMessage / LogError (SourceMod log files). Requires a non-null
    // SourceMod extension identity (`myself`), which Start() checks.
    bool sourcemod_log = true;
    // Server console via tier0 ConMsg("%s\n", line). Independent of the
    // SourceMod log channel; either channel can be disabled.
    bool console = true;
    // Bounded queue between Publish() callers (possibly worker threads) and
    // the main-thread drain. Storage is allocated once in Start().
    std::size_t queue_capacity = 1024;
    // Upper bound of records delivered per game frame (and per explicit
    // Drain() call from the frame hook). Keeps a burst from stalling a frame.
    std::size_t max_drain_per_frame = 128;
};

// EventSink adapter that renders diagnostics like AsyncLog and delivers them
// to the SourceMod log (LogMessage/LogError) and the server console (ConMsg).
//
// Threading model:
//  * Publish(const Event&) is thread-safe (may run on worker threads) and
//    never touches SourceMod or engine APIs. It applies min_level, renders
//    the event like AsyncLog, and pushes an owned record into a bounded queue
//    (discard-new + Dropped()). It never throws.
//  * Start(), Stop() and the actual delivery run on the SourceMod main thread.
//    Start() installs one process-wide ISourceMod game-frame hook (shared by
//    all started sinks) that drains each sink's queue with ConMsg and
//    g_pSM->LogMessage / g_pSM->LogError. Stop() removes the hook when the
//    last started sink stops, closes the queue, discards the backlog and drops
//    the queue payloads. The destructor calls Stop().
//  * The hook trampoline is a static function that only walks a registry of
//    shared_ptrs to an internal Core; it never captures a SourceModLogSink*.
//    After Stop(), no hook entry remains and no queued callback holds `this`,
//    so late worker Publish() calls and destruction cannot dangle.
//  * Drain() is public for integration/tests; it fails closed (returns 0)
//    when called from any thread other than the one that called Start().
//
// Format safety: every SDK/engine call uses a literal "%s" format and passes
// the message as data; the message is never a format string. The console
// rendering flattens CR/LF runs to single spaces.
//
// Level mapping: Trace/Debug/Info/Warn -> g_pSM->LogMessage;
// Error/Critical -> g_pSM->LogError. The same rendered record goes to the
// console channel. SourceMod's LogMessage/LogError truncate at 2047 bytes
// internally (its fixed 2048-byte buffer).
class SourceModLogSink final : public EventSink
{
public:
    SourceModLogSink() noexcept;
    ~SourceModLogSink() override;

    SourceModLogSink(const SourceModLogSink &) = delete;
    SourceModLogSink &operator=(const SourceModLogSink &) = delete;

    // Main thread only. Returns Conflict when already started, InvalidArgument
    // when no channel is enabled, Permission when g_pSM (or `myself` for the
    // SourceMod log channel) is unavailable, Internal when queue/hook setup
    // fails. Never throws.
    [[nodiscard]] Result<void> Start(const SourceModLogSinkConfig &config);
    // Main thread only, idempotent. Removes the frame hook when no started
    // sink remains, closes the queue, clears the backlog and keeps the final
    // Dropped() counter readable on the stopped core.
    void Stop() noexcept;

    [[nodiscard]] bool Ready() const noexcept;
    // Records refused because the bounded queue was full. Events published
    // after Stop() are ignored and do not change this counter.
    [[nodiscard]] std::size_t Dropped() const noexcept;
    [[nodiscard]] std::size_t Pending() const noexcept;

    // Main-thread delivery of at most `max_events` records; returns how many
    // were dispatched. Must be called on the thread that called Start(),
    // otherwise returns 0 without touching SDK/engine state. Normally called
    // by the installed game-frame hook; exposed for integration and tests.
    std::size_t Drain(std::size_t max_events) noexcept;

    using EventSink::Publish;
    void Publish(const Event &event) noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace template_ext::binding
