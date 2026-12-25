#include "template_ext/clock.h"
#include "template_ext/engine_binding.h"
#include "template_ext/event_sink.h"
#include "template_ext/executor.h"
#include "template_ext/result.h"
#include "template_ext/system_clock.h"

#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>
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

class FakeClock final : public template_ext::Clock
{
public:
    explicit FakeClock(TimePoint start) : now_(start) {}

    [[nodiscard]] TimePoint Now() const noexcept override { return now_; }

    void SleepFor(std::chrono::milliseconds duration) const noexcept override
    {
        now_ += duration;
    }

private:
    mutable TimePoint now_;
};

class RecordingSink final : public template_ext::EventSink
{
public:
    void Publish(const template_ext::LogEvent &event) noexcept override
    {
        level = event.level;
        message = event.message;
        ++count;
    }

    template_ext::LogLevel level = template_ext::LogLevel::Trace;
    std::string message;
    int count = 0;
};

class FakeEngineBinding final : public template_ext::EngineBinding
{
public:
    [[nodiscard]] template_ext::EngineBindingStatus Status() const override
    {
        return {true, "fake binding"};
    }

    template_ext::EngineEventCapabilities WatchEvents(
        template_ext::EngineEventCallback callback) override
    {
        callback_ = std::move(callback);
        return {true};
    }

    void UnwatchEvents() noexcept override { callback_ = nullptr; }

    bool Fire(template_ext::EngineEvent event) const
    {
        if (!callback_)
            return false;
        callback_(event);
        return true;
    }

private:
    template_ext::EngineEventCallback callback_;
};
} // namespace

int main()
{
    using namespace template_ext;

    Result<int> value = 42;
    Check(value.has_value() && value.value() == 42, "Result carries a value");

    Result<int> invalid = Fail(ErrorKind::InvalidArgument, "bad argument");
    Check(!invalid.has_value(), "failure is not a value");
    Check(invalid.error().kind == ErrorKind::InvalidArgument,
          "ErrorKind survives Result");
    Check(invalid.error().Format() == "bad argument", "Error formats message");

    Result<void> ready;
    Check(ready.has_value(), "Result<void> success");
    Result<void> conflict = Fail(ErrorKind::Conflict, "already started");
    Check(!conflict.has_value() &&
              conflict.error().kind == ErrorKind::Conflict,
          "Result<void> keeps the error");

    Result<int> moved = std::move(value);
    Check(moved.has_value() && moved.value() == 42,
          "Result is movable like its value");

    const auto epoch = Clock::TimePoint{std::chrono::seconds(100)};
    FakeClock fake(epoch);
    const Clock &clock = fake;
    Check(clock.Now() == epoch, "injected Clock is used");
    clock.SleepFor(std::chrono::milliseconds(25));
    Check(clock.Now() == epoch + std::chrono::milliseconds(25),
          "sleep advances the fake clock");
    Check(SystemClockRef().Now() != Clock::TimePoint{},
          "SystemClock is a ready production adapter");

    RecordingSink recording;
    EventSink &sink = recording;
    sink.Publish(LogEvent{LogLevel::Warn, "event payload"});
    Check(recording.count == 1 && recording.level == LogLevel::Warn &&
              recording.message == "event payload",
          "EventSink carries structured log events");

    NullEventSink null_sink;
    EventSink &null_base = null_sink;
    null_base.Publish(LogEvent{LogLevel::Error, "ignored"});

    CancellationToken token;
    Check(!token.IsCancelled(), "token starts active");
    token.RequestCancel();
    Check(token.IsCancelled(), "token observes cancellation");

    FakeEngineBinding engine;
    Check(engine.Status().verified, "engine binding reports verified status");
    int engine_events = 0;
    const auto capabilities = engine.WatchEvents(
        [&engine_events](EngineEvent event) {
            if (event == EngineEvent::ClientConnected)
                ++engine_events;
        });
    Check(capabilities.client_events, "engine binding advertises capability");
    Check(engine.Fire(EngineEvent::ClientConnected), "armed binding fires");
    Check(engine_events == 1, "engine callback receives event");
    engine.UnwatchEvents();
    engine.UnwatchEvents();
    Check(!engine.Fire(EngineEvent::ClientConnected),
          "unwatched binding clears the callback");
    Check(engine_events == 1, "cleared callback does not fire");

    if (g_Failures != 0)
    {
        std::printf("%d failure(s)\n", g_Failures);
        return 1;
    }
    std::printf("contract tests passed\n");
    return 0;
}
