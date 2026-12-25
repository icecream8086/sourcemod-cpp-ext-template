#include "template_ext/async_log.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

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
}

int main()
{
    const std::filesystem::path base = std::filesystem::temp_directory_path();
    const std::filesystem::path path =
        base / ("template_async_log_" +
                std::to_string(reinterpret_cast<std::uintptr_t>(&base)) + ".log");
    std::filesystem::remove(path);

    {
        template_ext::AsyncLog log;
        Check(!log.Ready(), "logger starts stopped");
        log.Info("before-start");
        log.Flush();

        template_ext::AsyncLogConfig config;
        config.path = path.string();
        config.queue_size = 64;
        config.level = template_ext::LogLevel::Info;
        Check(log.Start(config).has_value(), "start succeeds");
        Check(log.Ready(), "logger is ready");

        log.Info("hello async");
        log.Warn("warn async");
        log.Error("error async");
        log.Publish(template_ext::LogEvent{template_ext::LogLevel::Info,
                                           "event async"});
        log.Flush();
        log.Stop();
        Check(!log.Ready(), "logger stops");
    }

    {
        std::ifstream file(path, std::ios::binary);
        Check(static_cast<bool>(file), "log file exists");
        const std::string contents((std::istreambuf_iterator<char>(file)),
                                   std::istreambuf_iterator<char>());
        Check(contents.find("hello async") != std::string::npos,
              "info message written");
        Check(contents.find("warn async") != std::string::npos,
              "warn message written");
        Check(contents.find("event async") != std::string::npos,
              "EventSink payload written");
        Check(contents.find("before-start") == std::string::npos,
              "message before Start is ignored");
    }
    std::filesystem::remove(path);

    {
        template_ext::AsyncLog log;
        const std::filesystem::path blocker =
            base / "template_async_log_blocker";
        {
            std::ofstream file(blocker, std::ios::binary);
            file << "not a directory";
        }
        template_ext::AsyncLogConfig bad;
        bad.path = (blocker / "x.log").string();
        const template_ext::Result<void> started = log.Start(bad);
        Check(!started.has_value(), "invalid path fails without throwing");
        Check(started.error().kind == template_ext::ErrorKind::Io,
              "invalid path is classified as Io");
        Check(!log.Ready(), "failed start leaves logger stopped");

        template_ext::AsyncLogConfig empty;
        const template_ext::Result<void> empty_start = log.Start(empty);
        Check(!empty_start.has_value() &&
                  empty_start.error().kind ==
                      template_ext::ErrorKind::InvalidArgument,
              "empty path is rejected as InvalidArgument");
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
