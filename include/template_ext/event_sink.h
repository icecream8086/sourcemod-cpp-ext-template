#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace template_ext
{

enum class LogLevel : std::uint8_t
{
    Trace = 0,
    Debug,
    Info,
    Warn,
    Error,
    Critical,
};

// Events own their payload: a sink may forward Publish() to another thread
// (the async logger copies into its queue), so string_view would dangle.
struct LogEvent
{
    LogLevel level = LogLevel::Info;
    std::string message;
};

// Progress of a long-running operation. Producers keep `completed` monotonic;
// `total == 0` means the total is unknown. A sink formats it but does not
// enforce `completed <= total`.
struct ProgressEvent
{
    std::string operation; // stable operation name, e.g. "ingress.install"
    std::uint64_t completed = 0;
    std::uint64_t total = 0;
};

// Counter/phase trace point; diagnostic only, never a synchronization control
// plane. The meaning of `value` is defined by `name`.
struct TraceEvent
{
    std::string name;
    std::uint64_t value = 0;
    std::string detail; // optional, self-contained note
};

// Single closed event family for diagnostics. All payload strings are owned by
// value, so copying or moving an Event is independent of its source. This
// header intentionally includes only standard data types: no threads, no
// spdlog, no iostream.
using Event = std::variant<LogEvent, ProgressEvent, TraceEvent>;

// Single output port for diagnostic events. Kernel/application modules take
// EventSink& and never include spdlog or call SourceMod logging directly.
//
// IngressEvent (engine_ingress.h) is deliberately NOT part of this event
// family: it is synchronous control flow (verdict, token/capability gates,
// bounded FIFO, trivially copyable, no allocation allowed on detour paths),
// whereas EventSink is fire-and-forget, noexcept, lossy and may be consumed on
// another thread. Application code may bridge observed ingress progress into
// ProgressEvent/TraceEvent on the main thread, never inside a detour.
//
// Publish must not throw: it can run on a worker thread or inside a native.
class EventSink
{
public:
    virtual ~EventSink() = default;

    // Unified exit; must be noexcept. The payload is owned by value and may be
    // handed to another thread by an asynchronous sink.
    virtual void Publish(const Event &event) noexcept = 0;

    // Compatibility overloads for existing callers: Publish(LogEvent{...}).
    // Right value: moves into the Event without allocating, noexcept.
    void Publish(LogEvent &&event) noexcept
    {
        Publish(Event{std::move(event)});
    }
    // Left value: deep-copies into an owned payload (may throw bad_alloc)
    // before entering the virtual function; not noexcept on purpose.
    void Publish(const LogEvent &event) { Publish(Event{event}); }
};

// Composition-root default when file logging is not compiled in or disabled.
class NullEventSink final : public EventSink
{
public:
    using EventSink::Publish; // keep the LogEvent compatibility overloads
    void Publish(const Event &) noexcept override {}
};

} // namespace template_ext
