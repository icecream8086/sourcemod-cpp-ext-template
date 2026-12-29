#pragma once

#include "template_ext/event_sink.h"
#include "template_ext/path_types.h"
#include "template_ext/result.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace template_ext
{

// AsyncLog configuration. `path` is a validated LogPath (never empty); build
// the path with LogPath::From(...) first. Because LogPath has no default
// constructor this aggregate has no default constructor either:
//   AsyncLogConfig config{*LogPath::From(path), 64, LogLevel::Info};
struct AsyncLogConfig
{
    // Create the file during Start(). Call Start() from SDK_OnLoad /
    // SDK_OnAllLoaded, never from an entity callback.
    LogPath path;
    std::size_t queue_size = 8192;
    LogLevel level = LogLevel::Info;
    bool truncate = false;
};

// Bounded, single-worker asynchronous file logger.
//
// The caller thread only checks the level and copies the message into spdlog's
// queue. File open/format/write happen on the worker thread. The queue uses
// `discard_new`, so the game thread never blocks when the queue is full;
// Dropped() exposes the loss instead of hiding it.
//
// Formatting of `message` is still done by the caller (it receives a
// string_view). Keep messages short and do not log per entity/per tick.
//
// AsyncLog is one concrete EventSink adapter: kernel/application code only
// sees EventSink&, while the composition root decides whether the concrete
// sink is AsyncLog or NullEventSink. Publish(Event) consumes all three event
// kinds (LogEvent as-is, ProgressEvent as Info "[progress] ...",
// TraceEvent as Debug "[trace] ...") through the same single queue and file.
class AsyncLog final : public EventSink
{
public:
    AsyncLog() noexcept;
    ~AsyncLog();

    AsyncLog(const AsyncLog &) = delete;
    AsyncLog &operator=(const AsyncLog &) = delete;

    // InvalidArgument for a logger that is already started (an empty path
    // cannot be represented by LogPath; LogPath::From("") reports it);
    // Io when the underlying sink cannot be opened. Never throws.
    [[nodiscard]] Result<void> Start(const AsyncLogConfig &config);
    void Stop() noexcept;

    bool Ready() const noexcept;
    std::size_t Dropped() const noexcept;

    void Log(LogLevel level, std::string_view message) noexcept;
    void Info(std::string_view message) noexcept { Log(LogLevel::Info, message); }
    void Warn(std::string_view message) noexcept { Log(LogLevel::Warn, message); }
    void Error(std::string_view message) noexcept { Log(LogLevel::Error, message); }
    void Flush() noexcept;

    using EventSink::Publish;
    void Publish(const Event &event) noexcept override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
