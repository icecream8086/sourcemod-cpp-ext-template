#include "template_ext/clock.h"
#include "template_ext/engine_binding.h"
#include "template_ext/engine_ingress.h"
#include "template_ext/event_sink.h"
#include "template_ext/executor.h"
#include "template_ext/ignore_exception.h"
#include "template_ext/result.h"
#include "template_ext/system_clock.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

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
    using EventSink::Publish;

    void Publish(const template_ext::Event &event) noexcept override
    {
        try
        {
            events.push_back(event);
        }
        catch (...)
        {
            // Recording is test-only; an allocation failure must still not
            // escape the noexcept sink contract.
            template_ext::IgnoreCaughtException();
        }
        ++count;
    }

    std::vector<template_ext::Event> events;
    int count = 0;
};

class FakeEngineBinding final : public template_ext::EngineBinding
{
public:
    [[nodiscard]] template_ext::EngineBindingStatus Status() const override
    {
        return {available, "fake binding"};
    }

    [[nodiscard]] template_ext::Result<template_ext::EngineEventLease> WatchEvents(
        template_ext::EngineEventCallback callback) override
    {
        using namespace template_ext;
        if (!callback)
            return Fail(ErrorKind::InvalidArgument, "empty callback");
        if (!available)
            return Fail(ErrorKind::Permission, "binding unavailable");
        if (callback_)
            return Fail(ErrorKind::Conflict, "watch already active");
        callback_ = std::move(callback);
        active_watch_id_ = NextWatchId();
        return MakeEventLease(active_watch_id_, EngineEventCapabilities{true});
    }

    void UnwatchEvents() noexcept override
    {
        callback_ = nullptr;
        active_watch_id_ = 0;
    }

    bool Fire(template_ext::EngineEvent event) const
    {
        if (!callback_)
            return false;
        callback_(event);
        return true;
    }

    bool available = true;

private:
    void UnwatchEventsIfCurrent(std::uint64_t watch_id) noexcept override
    {
        if (watch_id != 0 && watch_id == active_watch_id_)
            UnwatchEvents();
    }

    [[nodiscard]] std::uint64_t NextWatchId() noexcept
    {
        if (last_watch_id_ == std::numeric_limits<std::uint64_t>::max())
            last_watch_id_ = 0;
        ++last_watch_id_;
        return last_watch_id_;
    }

    template_ext::EngineEventCallback callback_;
    std::uint64_t active_watch_id_ = 0;
    std::uint64_t last_watch_id_ = 0;
};
} // namespace

int RunContractTests()
{
    using namespace template_ext;

    Result<int> value = 42;
    Check(value.has_value() && *value == 42, "Result carries a value");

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
    Check(moved.has_value() && *moved == 42,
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

    // ---- EventSink / unified Event family ------------------------------
    static_assert(
        std::is_same_v<Event, std::variant<LogEvent, ProgressEvent, TraceEvent>>,
        "Event is the closed Log/Progress/Trace variant");
    static_assert(std::variant_size_v<Event> == 3,
                  "Event has exactly three alternatives");
    static_assert(std::is_same_v<decltype(LogEvent::message), std::string>);
    static_assert(std::is_same_v<decltype(ProgressEvent::operation), std::string>);
    static_assert(std::is_same_v<decltype(TraceEvent::name), std::string>);
    static_assert(std::is_same_v<decltype(TraceEvent::detail), std::string>);
    static_assert(std::is_same_v<decltype(ProgressEvent::completed), std::uint64_t>);
    static_assert(std::is_same_v<decltype(ProgressEvent::total), std::uint64_t>);
    static_assert(std::is_same_v<decltype(TraceEvent::value), std::uint64_t>);
    static_assert(std::is_copy_constructible_v<Event> &&
                      std::is_move_constructible_v<Event>,
                  "Event is a copyable/movable value type");
    static_assert(std::is_nothrow_destructible_v<Event>);
    static_assert(!std::is_constructible_v<Event, IngressEvent>,
                  "IngressEvent is deliberately not part of EventSink");
    static_assert(noexcept(std::declval<EventSink &>().Publish(
                      std::declval<const Event &>())),
                  "virtual Publish(const Event&) is noexcept");
    static_assert(noexcept(std::declval<EventSink &>().Publish(LogEvent{})),
                  "rvalue LogEvent compatibility overload is noexcept");
    static_assert(
        !noexcept(std::declval<EventSink &>().Publish(
            std::declval<const LogEvent &>())),
        "lvalue LogEvent overload deep-copies and may throw bad_alloc");

    RecordingSink recording;
    EventSink &sink = recording;

    // Right-value LogEvent: compatibility overload forwards to Event.
    sink.Publish(LogEvent{LogLevel::Warn, "event payload"});
    Check(recording.count == 1 && recording.events.size() == 1 &&
              std::holds_alternative<LogEvent>(recording.events.back()),
          "rvalue LogEvent compatibility overload reaches the sink");
    if (!recording.events.empty())
    {
        const auto &stored = std::get<LogEvent>(recording.events.back());
        Check(stored.level == LogLevel::Warn && stored.message == "event payload",
              "EventSink carries structured log events");
    }

    // Left-value LogEvent: deep copy before the virtual call; mutating the
    // source afterwards must not change the recorded event.
    {
        LogEvent source{LogLevel::Error, std::string(128, 'a')};
        sink.Publish(source);
        source.message.assign("mutated-after-publish");
        source.level = LogLevel::Trace;
        Check(recording.count == 2 && recording.events.size() == 2,
              "lvalue LogEvent compatibility overload reaches the sink");
        if (recording.events.size() >= 2)
        {
            const auto &stored = std::get<LogEvent>(recording.events[1]);
            Check(stored.message == std::string(128, 'a') &&
                      stored.level == LogLevel::Error,
                  "lvalue Publish owns a deep copy of the log payload");
        }
    }

    // Right-value LogEvent built from a moved long string: the sink owns the
    // text independently of the (now empty) source variable.
    {
        std::string text(256, 'b');
        sink.Publish(LogEvent{LogLevel::Info, std::move(text)});
        text.clear();
        Check(recording.count == 3 && recording.events.size() == 3,
              "rvalue LogEvent reaches the sink");
        if (recording.events.size() >= 3)
        {
            const auto &stored = std::get<LogEvent>(recording.events[2]);
            Check(stored.message == std::string(256, 'b'),
                  "rvalue Publish owns the moved log payload");
        }
    }

    // ProgressEvent through Event; the recorded payload survives mutation of
    // the producer's copy.
    {
        ProgressEvent progress{"ingress.install", 3, 10};
        sink.Publish(Event{progress});
        progress.operation.assign("mutated");
        progress.completed = 99;
        Check(recording.count == 4 && recording.events.size() == 4 &&
                  std::holds_alternative<ProgressEvent>(recording.events.back()),
              "ProgressEvent reaches the sink through Event");
        if (recording.events.size() >= 4)
        {
            const auto &stored = std::get<ProgressEvent>(recording.events[3]);
            Check(stored.operation == "ingress.install" &&
                      stored.completed == 3 && stored.total == 10,
                  "ProgressEvent payload is owned by the recorded event");
        }
    }

    // TraceEvent copy independence, including long owned strings.
    {
        TraceEvent trace;
        trace.name = std::string(64, 'n');
        trace.value = 12345;
        trace.detail = std::string(96, 'd');
        Event original{trace};
        Event copied = original;
        trace.name.assign("changed");
        trace.detail.assign("changed");
        trace.value = 0;
        std::get<TraceEvent>(original).detail.assign("changed-original");
        Check(recording.events.size() == 4, "TraceEvent copies not yet published");
        sink.Publish(copied);
        Check(recording.count == 5 && recording.events.size() == 5 &&
                  std::holds_alternative<TraceEvent>(recording.events.back()),
              "TraceEvent reaches the sink");
        if (recording.events.size() >= 5)
        {
            const auto &stored = std::get<TraceEvent>(recording.events[4]);
            Check(stored.name == std::string(64, 'n') && stored.value == 12345 &&
                      stored.detail == std::string(96, 'd'),
                  "TraceEvent copy owns its name/detail independently");
        }
    }

    // NullEventSink ignores every event kind and keeps the compatibility
    // overloads visible on the concrete type.
    {
        NullEventSink null_sink;
        EventSink &null_base = null_sink;
        null_base.Publish(LogEvent{LogLevel::Error, "ignored"});
        null_base.Publish(Event{ProgressEvent{"ignored.op", 1, 2}});
        null_base.Publish(Event{TraceEvent{"ignored.trace", 7, "detail"}});
        null_sink.Publish(LogEvent{LogLevel::Info, "ignored direct rvalue"});
        const LogEvent lvalue{LogLevel::Debug, "ignored direct lvalue"};
        null_sink.Publish(lvalue);
        Check(true, "NullEventSink accepts all event kinds without side effects");
    }

    // ---- CancellationToken: shared handle + move safety ----------------
    static_assert(noexcept(std::declval<CancellationToken &>().RequestCancel()));
    static_assert(noexcept(std::declval<const CancellationToken &>().IsCancelled()));
    static_assert(std::is_copy_constructible_v<CancellationToken> &&
                      std::is_copy_assignable_v<CancellationToken>,
                  "CancellationToken copies share state");
    static_assert(std::is_nothrow_move_constructible_v<CancellationToken> &&
                      std::is_nothrow_move_assignable_v<CancellationToken>);

    CancellationToken token;
    Check(!token.IsCancelled(), "token starts active");
    // Deliberate moved-from assertions below query the moved-from member of a
    // holder object; the move source is a holder member, not a bare local.
    struct TokenHolder
    {
        CancellationToken token;
    };
    TokenHolder shared_holder{token};
    shared_holder.token.RequestCancel();
    Check(token.IsCancelled() && shared_holder.token.IsCancelled(),
          "copies share cancellation state");
    CancellationToken independent;
    Check(!independent.IsCancelled(), "independent root token is unaffected");

    CancellationToken moved_token(std::move(shared_holder.token));
    Check(moved_token.IsCancelled(), "move preserves the shared cancellation state");
    Check(!shared_holder.token.IsCancelled(),
          "moved-from token is empty and reports not cancelled");
    shared_holder.token.RequestCancel(); // no-op on the moved-from handle
    Check(!shared_holder.token.IsCancelled(),
          "RequestCancel on a moved-from token is a no-op");
    Check(moved_token.IsCancelled(), "moved-from token does not affect its old state");

    // ---- TaskHandle / TaskScope value contracts ------------------------
    static_assert(!std::is_copy_constructible_v<TaskHandle> &&
                      !std::is_copy_assignable_v<TaskHandle>,
                  "TaskHandle is move-only");
    static_assert(std::is_nothrow_move_constructible_v<TaskHandle> &&
                      std::is_nothrow_move_assignable_v<TaskHandle>,
                  "TaskHandle moves are noexcept");
    static_assert(std::is_nothrow_destructible_v<TaskHandle>);
    static_assert(!std::is_copy_constructible_v<TaskScope> &&
                      !std::is_move_constructible_v<TaskScope>,
                  "TaskScope is a non-copyable, non-movable RAII group");
    static_assert(
        std::is_same_v<decltype(std::declval<TaskExecutor &>().Submit(
                           std::declval<TaskExecutor::Task>())),
                       Result<TaskHandle>>,
        "TaskExecutor::Submit returns Result<TaskHandle>");

    struct HandleHolder
    {
        TaskHandle handle;
    };
    HandleHolder empty_holder;
    TaskHandle &empty_handle = empty_holder.handle;
    Check(!empty_handle.Valid() && !static_cast<bool>(empty_handle),
          "default TaskHandle is invalid");
    empty_handle.RequestCancel(); // safe no-op on empty handles
    empty_handle.Detach();
    Check(!empty_handle.Valid(), "empty TaskHandle stays invalid after no-ops");
    TaskHandle empty_moved(std::move(empty_holder.handle));
    Check(!empty_moved.Valid() && !empty_holder.handle.Valid(),
          "moving an empty TaskHandle keeps both invalid");
    empty_moved.Detach();
    empty_moved.RequestCancel();

    {
        FakeEngineBinding engine;
        Check(engine.Status().verified, "engine binding reports verified status");

        const auto empty_callback = engine.WatchEvents(EngineEventCallback{});
        Check(!empty_callback && empty_callback.error().kind == ErrorKind::InvalidArgument,
              "empty engine callback is rejected");

        FakeEngineBinding unavailable;
        unavailable.available = false;
        int unavailable_calls = 0;
        const auto denied = unavailable.WatchEvents(
            [&unavailable_calls](EngineEvent) { ++unavailable_calls; });
        Check(!denied && denied.error().kind == ErrorKind::Permission,
              "unavailable binding rejects WatchEvents");
        Check(!unavailable.Fire(EngineEvent::ClientConnected) && unavailable_calls == 0,
              "unavailable binding never fires");

        int engine_events = 0;
        auto watch = engine.WatchEvents([&engine_events](EngineEvent event) {
            if (event == EngineEvent::ClientConnected)
                ++engine_events;
        });
        Check(watch.has_value(), "WatchEvents returns an armed lease");
        Check(watch->Active() && static_cast<bool>(*watch), "lease reports armed");
        Check(watch->Capabilities().client_events,
              "engine binding advertises capability through lease");
        Check(engine.Fire(EngineEvent::ClientConnected) && engine_events == 1,
              "engine callback receives event");

        int duplicate_calls = 0;
        const auto duplicate = engine.WatchEvents(
            [&duplicate_calls](EngineEvent) { ++duplicate_calls; });
        Check(!duplicate && duplicate.error().kind == ErrorKind::Conflict,
              "duplicate WatchEvents returns Conflict");
        Check(engine.Fire(EngineEvent::ClientConnected) && engine_events == 2 &&
                  duplicate_calls == 0,
              "duplicate watch leaves the original callback active");

        EngineEventLease moved_watch(std::move(*watch));
        Check(!watch->Active() && !watch->Capabilities().client_events,
              "moved-from lease is empty");
        Check(moved_watch.Active() && moved_watch.Capabilities().client_events,
              "move construction transfers the watch");

        // Move assignment unbinds the target's old watch and empties its source.
        FakeEngineBinding other;
        int other_events = 0;
        auto other_watch = other.WatchEvents([&other_events](EngineEvent event) {
            if (event == EngineEvent::ClientConnected)
                ++other_events;
        });
        Check(other_watch.has_value(), "second binding watch armed");
        moved_watch = std::move(*other_watch);
        Check(!other_watch->Active() && !other_watch->Capabilities().client_events,
              "move assignment empties the source lease");
        Check(moved_watch.Active(), "move assignment arms the target");
        Check(!engine.Fire(EngineEvent::ClientConnected),
              "move assignment unbinds the target's old watch");
        Check(other.Fire(EngineEvent::ClientConnected) && other_events == 1,
              "move assignment transfers the source watch");
        EngineEventLease &alias = moved_watch;
        moved_watch = std::move(alias);
        Check(moved_watch.Active(), "self move-assignment keeps the watch armed");

        Check(other.Fire(EngineEvent::ClientConnected) && other_events == 2,
              "moved lease keeps the callback firing");

        moved_watch.Unbind();
        Check(!moved_watch.Active(), "Unbind disarms the lease");
        moved_watch.Unbind();
        Check(!other.Fire(EngineEvent::ClientConnected),
              "unbound lease clears the callback");
        Check(!moved_watch.Capabilities().client_events,
              "unbound lease reports no capabilities");

        auto rewound = other.WatchEvents([&other_events](EngineEvent event) {
            if (event == EngineEvent::ServerActivated)
                ++other_events;
        });
        Check(rewound.has_value(), "binding can watch again after Unbind");
        Check(other.Fire(EngineEvent::ServerActivated) && other_events == 3,
              "rewatched callback receives events");
        rewound->Unbind();
        Check(!other.Fire(EngineEvent::ServerActivated),
              "explicit Unbind removes the rewatched callback");
    }

    {
        FakeEngineBinding engine;
        int calls = 0;
        {
            auto watch = engine.WatchEvents([&calls](EngineEvent) { ++calls; });
            Check(watch.has_value() && engine.Fire(EngineEvent::ClientConnected) && calls == 1,
                  "scoped watch fires");
            Check(!engine.WatchEvents(EngineEventCallback{}).has_value(),
                  "empty callback rejected while watching");
        }
        Check(!engine.Fire(EngineEvent::ClientConnected) && calls == 1,
              "lease destructor unwatches automatically");
    }

    {
        FakeEngineBinding engine;
        int calls = 0;
        auto watch = engine.WatchEvents([&calls](EngineEvent) { ++calls; });
        Check(watch.has_value(), "Release test watch armed");
        watch->Release();
        Check(!watch->Active(), "Release disarms the lease");
        Check(engine.Fire(EngineEvent::ClientConnected) && calls == 1,
              "Release keeps the watch active");
        engine.UnwatchEvents();
        engine.UnwatchEvents();
        Check(!engine.Fire(EngineEvent::ClientConnected) && calls == 1,
              "manual UnwatchEvents after Release clears the callback");
    }

    {
        FakeEngineBinding engine;
        int old_calls = 0;
        int new_calls = 0;
        auto old_watch = engine.WatchEvents([&old_calls](EngineEvent) { ++old_calls; });
        Check(old_watch.has_value() && engine.Fire(EngineEvent::ClientConnected) && old_calls == 1,
              "first watch is armed");
        // Unconditional manual teardown while the old lease is still armed,
        // then a new watch is registered. The stale lease must not tear it down.
        engine.UnwatchEvents();
        auto new_watch = engine.WatchEvents([&new_calls](EngineEvent) { ++new_calls; });
        Check(new_watch.has_value(), "second watch after manual unwatch is armed");
        {
            EngineEventLease stale = std::move(*old_watch);
            Check(stale.Active(), "old lease is still locally armed before destruction");
        }
        Check(engine.Fire(EngineEvent::ClientConnected) && new_calls == 1 && old_calls == 1,
              "old lease does not tear down a newer watch");
        new_watch->Unbind();
        Check(!engine.Fire(EngineEvent::ClientConnected) && new_calls == 1,
              "new watch unbinds itself");
    }

    {
        EngineEventLease dangling;
        int calls = 0;
        {
            FakeEngineBinding short_lived;
            auto watch = short_lived.WatchEvents([&calls](EngineEvent) { ++calls; });
            Check(watch.has_value() && short_lived.Fire(EngineEvent::ClientConnected) && calls == 1,
                  "watch fires before its binding dies");
            dangling = std::move(*watch);
            Check(dangling.Active(), "lease survives the move out of the binding scope");
        }
        Check(dangling.Active(), "lease is still locally armed after binding destruction");
        dangling.Unbind();
        Check(!dangling.Active(), "Unbind after binding destruction is a safe no-op");
        dangling.Unbind();
        Check(!dangling.Active(), "repeated Unbind after binding destruction is idempotent");
    }

    {
        // Destructor path: an armed lease destroyed after its binding must not
        // touch freed memory (ASan/UBSan covers this in the sanitizer build).
        std::optional<EngineEventLease> dangling;
        {
            FakeEngineBinding short_lived;
            auto watch = short_lived.WatchEvents([](EngineEvent) {});
            Check(watch.has_value(), "watch for destruction-order test armed");
            dangling.emplace(std::move(*watch));
        }
        Check(dangling->Active(), "moved lease armed after binding destruction");
        dangling.reset(); // destructor calls Unbind() through the cleared anchor
        Check(!dangling.has_value(), "late lease destruction is safe");
    }

    if (g_Failures != 0)
    {
        std::printf("%d failure(s)\n", g_Failures);
        return 1;
    }
    std::printf("contract tests passed\n");
    return 0;
}

int main()
{
    try
    {
        return RunContractTests();
    }
    catch (const std::exception &error)
    {
        std::cerr << "contract tests: uncaught exception: " << error.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cerr << "contract tests: uncaught unknown exception\n";
        return 1;
    }
}
