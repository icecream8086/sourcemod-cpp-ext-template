#include "template_ext/async_log.h"

#include "template_ext/ignore_exception.h"

#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

#include <spdlog/async_logger.h>
#include <spdlog/common.h>
#include <spdlog/details/thread_pool.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace template_ext
{
namespace
{
spdlog::level::level_enum ToSpdlog(LogLevel level)
{
    switch (level)
    {
    case LogLevel::Trace:
        return spdlog::level::trace;
    case LogLevel::Debug:
        return spdlog::level::debug;
    case LogLevel::Info:
        return spdlog::level::info;
    case LogLevel::Warn:
        return spdlog::level::warn;
    case LogLevel::Error:
        return spdlog::level::err;
    case LogLevel::Critical:
        return spdlog::level::critical;
    }
    return spdlog::level::info;
}

// "[progress] <operation> <completed>/<total>" with "?" for unknown total.
std::string FormatProgress(const ProgressEvent &event)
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

// "[trace] <name>=<value> [<detail>]"; the detail suffix is omitted when the
// detail string is empty.
std::string FormatTrace(const TraceEvent &event)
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
}

struct AsyncLog::Impl
{
    // Destruction order matters: logger first, then the pool. The pool's
    // destructor drains the queue and joins its worker.
    std::shared_ptr<spdlog::details::thread_pool> pool;
    std::shared_ptr<spdlog::async_logger> logger;
};

AsyncLog::AsyncLog() noexcept = default;

AsyncLog::~AsyncLog()
{
    Stop();
}

Result<void> AsyncLog::Start(const AsyncLogConfig &config)
{
    if (impl_)
        return Fail(ErrorKind::InvalidArgument, "async log already started");
    const std::string_view path = config.path.View();
    if (path.empty())
        return Fail(ErrorKind::InvalidArgument, "async log path is empty");

    try
    {
        const std::size_t queueSize = config.queue_size == 0 ? 1 : config.queue_size;

        auto pool = std::make_shared<spdlog::details::thread_pool>(queueSize, 1);
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
            std::string(path), config.truncate);
        auto logger = std::make_shared<spdlog::async_logger>(
            "template_async_log", sink, pool,
            spdlog::async_overflow_policy::discard_new);
        logger->set_level(ToSpdlog(config.level));
        logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");

        auto impl = std::make_unique<Impl>();
        impl->pool = std::move(pool);
        impl->logger = std::move(logger);
        impl_ = std::move(impl);
        return {};
    }
    catch (const std::exception &error)
    {
        return Fail(ErrorKind::Io,
                    std::string("failed to open async log: ") + error.what());
    }
    catch (...)
    {
        return Fail(ErrorKind::Io, "failed to open async log");
    }
}

void AsyncLog::Stop() noexcept
{
    if (!impl_)
        return;
    try
    {
        impl_->logger.reset();
        impl_->pool.reset();
        impl_.reset();
    }
    catch (...)
    {
        // Stop is noexcept and must stay safe on the unload path.
        IgnoreCaughtException();
    }
}

bool AsyncLog::Ready() const noexcept
{
    return impl_ && impl_->logger != nullptr;
}

std::size_t AsyncLog::Dropped() const noexcept
{
    return impl_ && impl_->pool ? impl_->pool->discard_counter() : 0;
}

void AsyncLog::Log(LogLevel level, std::string_view message) noexcept
{
    if (!impl_ || !impl_->logger)
        return;
    try
    {
        impl_->logger->log(ToSpdlog(level),
                           spdlog::string_view_t(message.data(), message.size()));
    }
    catch (...)
    {
        // Logging must never unwind through an engine callback.
        IgnoreCaughtException();
    }
}

void AsyncLog::Publish(const Event &event) noexcept
{
    try
    {
        std::visit(
            [this](const auto &payload) {
                using Payload = std::decay_t<decltype(payload)>;
                if constexpr (std::is_same_v<Payload, LogEvent>)
                {
                    Log(payload.level, payload.message);
                }
                else if constexpr (std::is_same_v<Payload, ProgressEvent>)
                {
                    const std::string line = FormatProgress(payload);
                    Log(LogLevel::Info, line);
                }
                else
                {
                    const std::string line = FormatTrace(payload);
                    Log(LogLevel::Debug, line);
                }
            },
            event);
    }
    catch (...)
    {
        // Formatting/allocation failures (bad_alloc) drop only this event and
        // must never unwind through an engine callback or worker thread.
        IgnoreCaughtException();
    }
}

void AsyncLog::Flush() noexcept
{
    if (!impl_ || !impl_->logger)
        return;
    try
    {
        impl_->logger->flush();
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}
}
