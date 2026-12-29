#include "template_ext/async_log.h"
#include "template_ext/path_types.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <type_traits>
#include <utility>

namespace
{
int g_Failures = 0;

void Check(bool condition, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << what << '\n';
        ++g_Failures;
    }
}

std::string ReadFile(const std::filesystem::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)),
                       std::istreambuf_iterator<char>());
}
} // namespace

int main()
{
    using namespace template_ext;

    static_assert(!std::is_default_constructible_v<AsyncLogConfig>,
                  "AsyncLogConfig requires a validated LogPath");
    static_assert(std::is_same_v<decltype(AsyncLogConfig::path), LogPath>,
                  "AsyncLogConfig::path is a LogPath");
    static_assert(
        noexcept(std::declval<EventSink &>().Publish(std::declval<const Event &>())),
        "virtual Publish(const Event&) is noexcept");
    static_assert(
        noexcept(std::declval<AsyncLog &>().Publish(std::declval<const Event &>())),
        "AsyncLog::Publish(const Event&) is noexcept");
    static_assert(noexcept(std::declval<AsyncLog &>().Publish(LogEvent{})),
                  "rvalue LogEvent compatibility overload stays noexcept");
    static_assert(
        !noexcept(std::declval<AsyncLog &>().Publish(std::declval<const LogEvent &>())),
        "lvalue LogEvent compatibility overload deep-copies and may throw");

    // Empty paths are rejected when the LogPath value is built, before any
    // AsyncLogConfig can exist.
    {
        const auto empty_path = LogPath::From("");
        Check(!empty_path.has_value() &&
                  empty_path.error().kind == ErrorKind::InvalidArgument &&
                  empty_path.error().message == "path is empty",
              "LogPath::From rejects an empty path at construction");
    }

    const std::filesystem::path base = std::filesystem::temp_directory_path();
    const std::string suffix =
        std::to_string(reinterpret_cast<std::uintptr_t>(&base));
    const std::filesystem::path main_file =
        base / ("template_async_log_main_" + suffix + ".log");
    const std::filesystem::path filter_file =
        base / ("template_async_log_filter_" + suffix + ".log");
    std::filesystem::remove(main_file);
    std::filesystem::remove(filter_file);

    // Publish on a never-started logger is a safe no-op for every event kind.
    {
        AsyncLog stopped;
        EventSink &sink = stopped;
        sink.Publish(LogEvent{LogLevel::Info, "stopped"});
        sink.Publish(Event{ProgressEvent{"stopped.op", 1, 2}});
        sink.Publish(Event{TraceEvent{"stopped.trace", 3, "detail"}});
        sink.Publish(LogEvent{LogLevel::Warn, "stopped lvalue"});
        const LogEvent lvalue{LogLevel::Error, "stopped const lvalue"};
        sink.Publish(lvalue);
        Check(!stopped.Ready() && stopped.Dropped() == 0,
              "Publish on a stopped logger is a no-op");
    }

    // Main log: Log/Progress/Trace events share one file and one queue.
    {
        const auto main_path = LogPath::From(main_file.string());
        Check(main_path.has_value(), "test log path validates");
        if (main_path.has_value())
        {
            AsyncLog log;
            Check(!log.Ready(), "logger starts stopped");
            log.Info("before-start");
            log.Flush();

            AsyncLogConfig config{*main_path};
            config.queue_size = 64;
            config.level = LogLevel::Debug;
            Check(log.Start(config).has_value(), "start succeeds");
            Check(log.Ready(), "logger is ready");

            const Result<void> restart = log.Start(config);
            Check(!restart.has_value() &&
                      restart.error().kind == ErrorKind::InvalidArgument &&
                      restart.error().message == "async log already started",
                  "Start on an already started logger is InvalidArgument");
            Check(log.Ready(), "failed restart leaves the logger running");

            log.Info("hello async");
            log.Warn("warn async");
            log.Error("error async");

            EventSink &sink = log;
            sink.Publish(LogEvent{LogLevel::Info, "event async"}); // rvalue
            LogEvent lvalue_event{LogLevel::Warn, "lvalue event async"};
            sink.Publish(lvalue_event); // const lvalue deep copy
            lvalue_event.message.assign("changed-after-publish");
            log.Publish(LogEvent{LogLevel::Info, "direct overload event"});

            {
                ProgressEvent progress{"ingress.install", 3, 10};
                sink.Publish(Event{progress});
                progress.operation.assign("mutated-progress");
                sink.Publish(Event{ProgressEvent{"ingress.install", 7, 0}});
            }
            {
                TraceEvent trace{"batch.count", 5, "detail text"};
                sink.Publish(Event{trace});
                trace.detail.assign("mutated-trace");
                const std::string long_name(80, 'n');
                sink.Publish(Event{TraceEvent{long_name, 6, ""}});
            }
            // Source temporaries are gone here; the async sink must own its
            // formatted copies. Wait for the log worker to drain the queue.

            Check(log.Dropped() == 0,
                  "normal queue usage does not drop events");
            log.Flush();
            log.Stop();
            Check(!log.Ready(), "logger stops");
            Check(log.Dropped() == 0, "stopped logger reports zero dropped");
        }
    }

    {
        const std::string contents = ReadFile(main_file);
        Check(contents.find("hello async") != std::string::npos,
              "info message written");
        Check(contents.find("warn async") != std::string::npos,
              "warn message written");
        Check(contents.find("error async") != std::string::npos,
              "error message written");
        Check(contents.find("before-start") == std::string::npos,
              "message before Start is ignored");
        Check(contents.find("event async") != std::string::npos,
              "rvalue LogEvent compatibility payload written");
        Check(contents.find("lvalue event async") != std::string::npos,
              "lvalue LogEvent compatibility payload written");
        Check(contents.find("changed-after-publish") == std::string::npos,
              "lvalue LogEvent payload was copied before returning");
        Check(contents.find("direct overload event") != std::string::npos,
              "direct AsyncLog Publish(LogEvent) overload written");

        Check(contents.find("[info] [progress] ingress.install 3/10") !=
                  std::string::npos,
              "ProgressEvent formats as Info '[progress] op completed/total'");
        Check(contents.find("[info] [progress] ingress.install 7/?") !=
                  std::string::npos,
              "ProgressEvent with total==0 formats total as '?'");
        Check(contents.find("mutated-progress") == std::string::npos,
              "ProgressEvent payload is owned by the sink");

        Check(contents.find("[debug] [trace] batch.count=5 [detail text]") !=
                  std::string::npos,
              "TraceEvent formats as Debug '[trace] name=value [detail]'");
        const std::string long_name(80, 'n');
        Check(contents.find("[debug] [trace] " + long_name + "=6\n") !=
                      std::string::npos ||
                  contents.find("[debug] [trace] " + long_name + "=6\r\n") !=
                      std::string::npos,
              "TraceEvent without detail omits the detail suffix");
        Check(contents.find(long_name + "=6 []") == std::string::npos,
              "TraceEvent with empty detail does not print an empty bracket");
        Check(contents.find("mutated-trace") == std::string::npos,
              "TraceEvent payload is owned by the sink");
    }
    std::filesystem::remove(main_file);

    // Level filtering: Trace maps to Debug, so an Info-level logger drops it
    // while Progress (Info) still gets written.
    {
        const auto filter_path = LogPath::From(filter_file.string());
        Check(filter_path.has_value(), "filter log path validates");
        if (filter_path.has_value())
        {
            AsyncLog log;
            AsyncLogConfig config{*filter_path};
            config.queue_size = 16;
            config.level = LogLevel::Info;
            Check(log.Start(config).has_value(), "filter logger starts");
            log.Log(LogLevel::Debug, "debug filtered out");
            log.Publish(Event{TraceEvent{"filtered.trace", 1, ""}});
            log.Publish(Event{ProgressEvent{"kept.progress", 1, 2}});
            log.Flush();
            log.Stop();
            Check(!log.Ready(), "filter logger stops");
        }
    }
    {
        const std::string contents = ReadFile(filter_file);
        Check(contents.find("debug filtered out") == std::string::npos,
              "Debug Log() is filtered by an Info-level logger");
        Check(contents.find("filtered.trace") == std::string::npos,
              "TraceEvent (Debug) is filtered by an Info-level logger");
        Check(contents.find("[info] [progress] kept.progress 1/2") !=
                  std::string::npos,
              "ProgressEvent (Info) passes an Info-level logger");
    }
    std::filesystem::remove(filter_file);

    // Invalid destination: Start returns Io, leaves the logger stopped, and
    // never throws.
    {
        AsyncLog log;
        const std::filesystem::path blocker =
            base / ("template_async_log_blocker_" + suffix);
        {
            std::ofstream file(blocker, std::ios::binary);
            file << "not a directory";
        }
        const auto bad_path = LogPath::From((blocker / "x.log").string());
        Check(bad_path.has_value(),
              "unopenable path still passes LogPath hygiene checks");
        if (bad_path.has_value())
        {
            AsyncLogConfig bad{*bad_path};
            const Result<void> started = log.Start(bad);
            Check(!started.has_value(), "invalid path fails without throwing");
            Check(started.error().kind == ErrorKind::Io,
                  "invalid path is classified as Io");
            Check(!log.Ready(), "failed start leaves logger stopped");
        }
        std::filesystem::remove(blocker);
    }

    if (g_Failures != 0)
    {
        std::printf("%d failure(s)\n", g_Failures);
        return 1;
    }
    std::printf("async log tests passed\n");
    return 0;
}
