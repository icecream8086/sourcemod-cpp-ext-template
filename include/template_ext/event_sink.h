#pragma once

#include <cstdint>
#include <string>
#include <string_view>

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

// Single output port for diagnostic events. Kernel/application modules take
// EventSink& and never include spdlog or call SourceMod logging directly.
// Publish must not throw: it can run on a worker thread or inside a native.
class EventSink
{
public:
    virtual ~EventSink() = default;
    virtual void Publish(const LogEvent &event) noexcept = 0;
};

// Composition-root default when file logging is not compiled in.
class NullEventSink final : public EventSink
{
public:
    void Publish(const LogEvent &) noexcept override {}
};

} // namespace template_ext
