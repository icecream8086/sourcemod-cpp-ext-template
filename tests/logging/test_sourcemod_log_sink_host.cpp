// Host test for the real src/binding/sourcemod_log_sink.cpp compiled against
// the minimal fake SourceMod/HL2SDK surface in tests/logging/fake_sdk/.
//
// It exercises the complete adapter without the real SDK: level mapping,
// Progress/Trace rendering identical to AsyncLog, literal-format safety,
// console newline flattening, the bounded queue + drop counter, worker-thread
// Publish, main-thread-only Drain, frame-hook install/remove and rollback,
// Stop()/destructor backlog cleanup, restart and multi-sink hook sharing.

#include "sourcemod_log_sink.h"

// The real binding TU is included textually so this host test exercises it
// against fake_sdk while the compile database attributes the TU to this test
// target only (the same source is audited under the binding scope when the
// real extension target is built).
#include "../../src/binding/sourcemod_log_sink.cpp"

#include <smsdk_ext.h>

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
int g_Failures = 0;
std::thread::id g_MainThread;

void Check(bool condition, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << what << '\n';
        ++g_Failures;
    }
}

std::string FormatVariadic(const char *format, va_list args)
{
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-container"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-libc-call"
#endif
    std::vector<char> buffer(8192);
    std::vsnprintf(buffer.data(), buffer.size(), format, args);
    return std::string(buffer.data());
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
}

class FakeSourceMod final : public SourceMod::ISourceMod
{
public:
    void LogMessage(IExtension *pExt, const char *format, ...) override
    {
        va_list args;
        va_start(args, format);
        Record(false, pExt, format, args);
        va_end(args);
    }

    void LogError(IExtension *pExt, const char *format, ...) override
    {
        va_list args;
        va_start(args, format);
        Record(true, pExt, format, args);
        va_end(args);
    }

    void AddGameFrameHook(SourceMod::GAME_FRAME_HOOK hook) override
    {
        fake_sdk::State &state = fake_sdk::GetState();
        ++state.add_hook_calls;
        CheckOnMainThread(state);
        if (state.throw_on_add_hook)
            throw std::runtime_error("fake AddGameFrameHook failure");
        state.hooks.push_back(hook);
    }

    void RemoveGameFrameHook(SourceMod::GAME_FRAME_HOOK hook) override
    {
        fake_sdk::State &state = fake_sdk::GetState();
        ++state.remove_hook_calls;
        CheckOnMainThread(state);
        for (std::vector<SourceMod::GAME_FRAME_HOOK>::iterator it = state.hooks.begin();
             it != state.hooks.end(); ++it)
        {
            if (*it == hook)
            {
                state.hooks.erase(it);
                return;
            }
        }
    }

private:
    static void CheckOnMainThread(fake_sdk::State &state)
    {
        if (std::this_thread::get_id() != g_MainThread)
            ++state.off_main_thread_calls;
    }

    static void Record(bool error_log, IExtension *pExt, const char *format,
                       va_list args)
    {
        fake_sdk::State &state = fake_sdk::GetState();
        CheckOnMainThread(state);
        if (pExt == nullptr)
            ++state.null_extension_calls;
        state.sourcemod_log.push_back(
            fake_sdk::RecordedLog{error_log, FormatVariadic(format, args)});
    }
};

FakeSourceMod g_FakeSourceMod;
SourceMod::IExtension g_FakeExtension;
} // namespace

SourceMod::IExtension *myself = &g_FakeExtension;
SourceMod::ISourceMod *g_pSM = &g_FakeSourceMod;

namespace fake_sdk
{
State &GetState()
{
    static State state;
    return state;
}

void ResetState()
{
    GetState() = State{};
}

void RecordConsole(const char *text)
{
    State &state = GetState();
    if (std::this_thread::get_id() != g_MainThread)
        ++state.off_main_thread_calls;
    state.console.push_back(std::string(text));
}
} // namespace fake_sdk

namespace
{
using template_ext::ErrorKind;
using template_ext::Event;
using template_ext::LogEvent;
using template_ext::LogLevel;
using template_ext::ProgressEvent;
using template_ext::TraceEvent;
using template_ext::binding::SourceModLogSink;
using template_ext::binding::SourceModLogSinkConfig;

bool LogEntryIs(const fake_sdk::State &state, std::size_t index,
                bool error_log, const std::string &text)
{
    if (index >= state.sourcemod_log.size())
        return false;
    const fake_sdk::RecordedLog &entry = state.sourcemod_log.at(index);
    return entry.error_log == error_log && entry.text == text;
}

bool ConsoleIs(const fake_sdk::State &state, std::size_t index,
               const std::string &text)
{
    return index < state.console.size() && state.console.at(index) == text;
}

SourceModLogSinkConfig TestConfig()
{
    SourceModLogSinkConfig config;
    config.min_level = LogLevel::Debug;
    config.queue_capacity = 16;
    config.max_drain_per_frame = 2;
    return config;
}
} // namespace

int main()
{
    g_MainThread = std::this_thread::get_id();

    // ----------------------------------------------------- not started no-op
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;
        Check(!sink.Ready(), "sink starts not ready");
        sink.Publish(LogEvent{LogLevel::Error, "before start"});
        sink.Publish(Event{ProgressEvent{"op", 1, 2}});
        sink.Publish(Event{TraceEvent{"t", 3, "d"}});
        Check(sink.Pending() == 0, "Publish before Start queues nothing");
        Check(sink.Dropped() == 0, "Publish before Start counts no drops");
        Check(sink.Drain(10) == 0, "Drain before Start does nothing");
        fake_sdk::GetState().FireFrames();
        Check(fake_sdk::GetState().sourcemod_log.empty() &&
                  fake_sdk::GetState().console.empty() &&
                  fake_sdk::GetState().add_hook_calls == 0,
              "Publish before Start never touches SDK/console");
    }

    // ------------------------------------------------------ Start validation
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;

        SourceModLogSinkConfig no_channels;
        no_channels.sourcemod_log = false;
        no_channels.console = false;
        const auto invalid = sink.Start(no_channels);
        Check(!invalid.has_value() &&
                  invalid.error().kind == ErrorKind::InvalidArgument &&
                  !sink.Ready(),
              "Start with no enabled channel is InvalidArgument");

        SourceMod::ISourceMod *saved_sm = g_pSM;
        g_pSM = nullptr;
        const auto no_sm = sink.Start(SourceModLogSinkConfig{});
        g_pSM = saved_sm;
        Check(!no_sm.has_value() && no_sm.error().kind == ErrorKind::Permission &&
                  !sink.Ready(),
              "Start without g_pSM is Permission");

        SourceMod::IExtension *saved_ext = myself;
        myself = nullptr;
        const auto no_ext = sink.Start(SourceModLogSinkConfig{});
        myself = saved_ext;
        Check(!no_ext.has_value() && no_ext.error().kind == ErrorKind::Permission &&
                  !sink.Ready(),
              "SourceMod log channel without myself is Permission");

        Check(fake_sdk::GetState().add_hook_calls == 0 &&
                  fake_sdk::GetState().hooks.empty(),
              "failed Start installs no hook");
    }

    // ------------------------------------- deliver all kinds, filter and budget
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;
        const SourceModLogSinkConfig config = TestConfig();
        const auto started = sink.Start(config);
        Check(started.has_value() && sink.Ready(), "Start succeeds with g_pSM/myself");
        const auto again = sink.Start(config);
        Check(!again.has_value() && again.error().kind == ErrorKind::Conflict &&
                  sink.Ready(),
              "second Start is Conflict and leaves the sink running");
        Check(fake_sdk::GetState().hooks.size() == 1 &&
                  fake_sdk::GetState().add_hook_calls == 1,
              "Start installs exactly one frame hook");

        sink.Publish(LogEvent{LogLevel::Trace, "filtered-trace"});
        Check(sink.Pending() == 0, "Trace below min_level Debug is filtered");
        sink.Publish(LogEvent{LogLevel::Debug, "dbg"});
        sink.Publish(LogEvent{LogLevel::Info, "info %s %% %d %n"});
        sink.Publish(LogEvent{LogLevel::Warn, "warn"});
        sink.Publish(LogEvent{LogLevel::Error, "err"});
        sink.Publish(LogEvent{LogLevel::Critical, "crit"});
        sink.Publish(Event{ProgressEvent{"ingress.install", 3, 10}});
        sink.Publish(Event{TraceEvent{"counter", 7, "detail"}});
        Check(sink.Pending() == 7, "seven accepted events are queued");
        Check(fake_sdk::GetState().sourcemod_log.empty() &&
                  fake_sdk::GetState().console.empty(),
              "Publish only enqueues; no SDK/console call before the frame hook");

        // First frame delivers at most max_drain_per_frame == 2 records.
        fake_sdk::GetState().FireFrames();
        Check(fake_sdk::GetState().sourcemod_log.size() == 2 &&
                  fake_sdk::GetState().console.size() == 2 && sink.Pending() == 5,
              "frame hook respects max_drain_per_frame");
        Check(LogEntryIs(fake_sdk::GetState(), 0, false, "dbg") &&
                  LogEntryIs(fake_sdk::GetState(), 1, false,
                             "info %s %% %d %n"),
              "Debug/Info go to LogMessage with the raw message as %s argument");
        Check(ConsoleIs(fake_sdk::GetState(), 0, "dbg\n") &&
                  ConsoleIs(fake_sdk::GetState(), 1, "info %s %% %d %n\n"),
              "console receives the same rendered text with a trailing newline");

        int frames = 1;
        while (sink.Pending() > 0 && frames < 16)
        {
            fake_sdk::GetState().FireFrames();
            ++frames;
        }
        Check(sink.Pending() == 0, "remaining events drain across frames");

        const fake_sdk::State &state = fake_sdk::GetState();
        Check(state.sourcemod_log.size() == 7 && state.console.size() == 7,
              "all seven accepted events reached both channels");
        Check(LogEntryIs(state, 2, false, "warn"),
              "Warn maps to LogMessage");
        Check(LogEntryIs(state, 3, true, "err") &&
                  LogEntryIs(state, 4, true, "crit"),
              "Error/Critical map to LogError");
        Check(LogEntryIs(state, 5, false, "[progress] ingress.install 3/10"),
              "ProgressEvent renders like AsyncLog at Info");
        Check(LogEntryIs(state, 6, false, "[trace] counter=7 [detail]"),
              "TraceEvent renders like AsyncLog at Debug");
        Check(ConsoleIs(state, 3, "err\n") && ConsoleIs(state, 4, "crit\n") &&
                  ConsoleIs(state, 5, "[progress] ingress.install 3/10\n") &&
                  ConsoleIs(state, 6, "[trace] counter=7 [detail]\n"),
              "console receives Error/Critical/Progress/Trace lines");
        Check(state.sourcemod_log.at(0).text != "dbg\n",
              "SourceMod log entries are not newline-padded by the sink");
        Check(state.off_main_thread_calls == 0 && state.null_extension_calls == 0,
              "all SDK/console calls ran on the main thread with myself non-null");

        sink.Stop();
        Check(fake_sdk::GetState().hooks.empty() &&
                  fake_sdk::GetState().remove_hook_calls == 1 && !sink.Ready(),
              "Stop removes the hook and clears Ready()");
    }

    // ------------------------------------------------------------- overflow
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;
        SourceModLogSinkConfig config;
        config.min_level = LogLevel::Info;
        config.queue_capacity = 3;
        config.max_drain_per_frame = 128;
        Check(sink.Start(config).has_value(), "overflow test starts");

        for (int i = 0; i < 10; ++i)
            sink.Publish(LogEvent{LogLevel::Info, "m" + std::to_string(i)});
        Check(sink.Pending() == 3, "bounded queue holds only queue_capacity records");
        Check(sink.Dropped() == 7, "each refused record increments Dropped()");

        fake_sdk::GetState().FireFrames();
        const fake_sdk::State &state = fake_sdk::GetState();
        Check(state.sourcemod_log.size() == 3 &&
                  LogEntryIs(state, 0, false, "m0") &&
                  LogEntryIs(state, 1, false, "m1") &&
                  LogEntryIs(state, 2, false, "m2"),
              "discard-new keeps the oldest records in FIFO order");

        sink.Publish(LogEvent{LogLevel::Info, "after"});
        fake_sdk::GetState().FireFrames();
        Check(sink.Pending() == 0 && sink.Dropped() == 7 &&
                  LogEntryIs(state, 3, false, "after"),
              "queue keeps working after overflow; Dropped stays monotonic");

        sink.Stop();
        Check(sink.Dropped() == 7, "Dropped stays readable after Stop");
        sink.Publish(LogEvent{LogLevel::Info, "after-stop"});
        Check(sink.Pending() == 0 && sink.Dropped() == 7,
              "Publish after Stop is ignored and does not change Dropped");
        fake_sdk::GetState().FireFrames();
        Check(state.sourcemod_log.size() == 4,
              "no delivery after Stop (hook removed)");
    }

    // --------------------------------------------- format-string + newlines
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;
        SourceModLogSinkConfig config = TestConfig();
        config.min_level = LogLevel::Trace;
        config.max_drain_per_frame = 16;
        Check(sink.Start(config).has_value(), "format-safety test starts");

        sink.Publish(LogEvent{LogLevel::Info, "50% %s %n {0} %% end"});
        sink.Publish(LogEvent{LogLevel::Warn, "first\nsecond\r\nthird\n"});
        sink.Publish(LogEvent{LogLevel::Info, "lead\n\n\ntrail"});
        sink.Publish(LogEvent{LogLevel::Debug, "\n\n"});
        fake_sdk::GetState().FireFrames();

        const fake_sdk::State &state = fake_sdk::GetState();
        Check(LogEntryIs(state, 0, false, "50% %s %n {0} %% end"),
              "format directives inside a message reach LogMessage verbatim");
        Check(LogEntryIs(state, 1, false, "first\nsecond\r\nthird\n"),
              "newlines inside a message are preserved in the SourceMod log");
        Check(ConsoleIs(state, 0, "50% %s %n {0} %% end\n"),
              "console receives % verbatim without format interpretation");
        Check(ConsoleIs(state, 1, "first second third\n"),
              "console flattens CR/LF runs into single spaces");
        Check(ConsoleIs(state, 2, "lead trail\n"),
              "console collapses multiple newlines");
        Check(ConsoleIs(state, 3, "\n"),
              "console renders an all-newline message as an empty line");
        Check(state.null_extension_calls == 0,
              "message is never passed as the format string");
        sink.Stop();
    }

    // ------------------------------------- worker-thread Publish + main drain
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;
        SourceModLogSinkConfig config;
        config.min_level = LogLevel::Info;
        config.queue_capacity = 8192;
        config.max_drain_per_frame = 37;
        Check(sink.Start(config).has_value(), "worker test starts");

        constexpr int kThreads = 4;
        constexpr int kPerThread = 600;
        constexpr std::size_t kTotal =
            static_cast<std::size_t>(kThreads) * static_cast<std::size_t>(kPerThread);

        std::atomic<int> active{kThreads};
        std::vector<std::thread> workers;
        for (int t = 0; t < kThreads; ++t)
        {
            workers.emplace_back([&sink, &active, t] {
                for (int i = 0; i < kPerThread; ++i)
                {
                    sink.Publish(LogEvent{
                        LogLevel::Info,
                        "w" + std::to_string(t) + ":" + std::to_string(i)});
                }
                active.fetch_sub(1, std::memory_order_acq_rel);
            });
        }
        while (active.load(std::memory_order_acquire) > 0)
            fake_sdk::GetState().FireFrames();
        for (std::thread &worker : workers)
            worker.join();
        int frames = 0;
        while (sink.Pending() > 0 && frames < 1000)
        {
            fake_sdk::GetState().FireFrames();
            ++frames;
        }

        const fake_sdk::State &state = fake_sdk::GetState();
        Check(sink.Pending() == 0, "all worker events were drained");
        Check(sink.Dropped() == 0, "roomy queue dropped nothing");
        Check(state.sourcemod_log.size() == kTotal &&
                  state.console.size() == kTotal,
              "every worker event reached both channels");
        Check(state.off_main_thread_calls == 0 &&
                  state.null_extension_calls == 0,
              "workers never called SDK/console; all delivery ran on main thread");

        // Per-producer sequence order is preserved end-to-end.
        bool order_ok = true;
        std::vector<std::size_t> next_expected(static_cast<std::size_t>(kThreads), 0);
        for (const fake_sdk::RecordedLog &entry : state.sourcemod_log)
        {
            if (entry.text.size() < 4 || entry.text[0] != 'w')
            {
                order_ok = false;
                continue;
            }
            const std::size_t colon = entry.text.find(':');
            if (colon == std::string::npos)
            {
                order_ok = false;
                continue;
            }
            const int worker = std::stoi(entry.text.substr(1, colon - 1));
            const std::size_t seq =
                static_cast<std::size_t>(std::stoul(entry.text.substr(colon + 1)));
            if (worker < 0 || worker >= kThreads ||
                seq != next_expected.at(static_cast<std::size_t>(worker)))
            {
                order_ok = false;
                continue;
            }
            next_expected.at(static_cast<std::size_t>(worker)) = seq + 1;
        }
        Check(order_ok, "per-worker FIFO order is preserved in the delivery order");

        // Drain() fails closed off the Start thread.
        const std::size_t before = state.sourcemod_log.size();
        sink.Publish(LogEvent{LogLevel::Info, "drain-off-main"});
        std::size_t worker_drain_result = 1;
        std::thread([&sink, &worker_drain_result] {
            worker_drain_result = sink.Drain(10);
        }).join();
        Check(worker_drain_result == 0 &&
                  fake_sdk::GetState().sourcemod_log.size() == before &&
                  sink.Pending() == 1,
              "Drain() from a worker returns 0 and touches no SDK/console state");
        Check(sink.Drain(10) == 1 && sink.Pending() == 0,
              "Drain() on the Start thread delivers queued records");
        Check(fake_sdk::GetState().off_main_thread_calls == 0,
              "still no off-main-thread SDK/console calls");
        sink.Stop();
    }

    // ----------------------------------------------- Stop / destructor cleanup
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;
        Check(sink.Start(TestConfig()).has_value(), "stop test starts");
        sink.Publish(LogEvent{LogLevel::Info, "backlog1"});
        sink.Publish(LogEvent{LogLevel::Info, "backlog2"});
        Check(sink.Pending() == 2, "two backlog records queued");
        sink.Stop();
        Check(!sink.Ready(), "not ready after Stop");
        Check(sink.Pending() == 0, "Stop clears the queued backlog");
        Check(fake_sdk::GetState().hooks.empty() &&
                  fake_sdk::GetState().remove_hook_calls == 1,
              "Stop removes the frame hook");
        sink.Stop();
        Check(fake_sdk::GetState().remove_hook_calls == 1 &&
                  fake_sdk::GetState().hooks.empty(),
              "repeated Stop is idempotent and does not remove twice");
        fake_sdk::GetState().FireFrames();
        Check(fake_sdk::GetState().sourcemod_log.empty() &&
                  fake_sdk::GetState().console.empty(),
              "backlog is not delivered after Stop");

        const auto restarted = sink.Start(TestConfig());
        Check(restarted.has_value() && sink.Ready(), "sink can restart after Stop");
        Check(fake_sdk::GetState().hooks.size() == 1 &&
                  fake_sdk::GetState().add_hook_calls == 2,
              "restart reinstalls the hook");
        sink.Publish(LogEvent{LogLevel::Info, "second life"});
        fake_sdk::GetState().FireFrames();
        Check(fake_sdk::GetState().sourcemod_log.size() == 1 &&
                  LogEntryIs(fake_sdk::GetState(), 0, false, "second life"),
              "restarted sink delivers again");
        sink.Stop();
    }

    // Destructor without Stop: clears backlog, removes hook, no dangling state.
    {
        fake_sdk::ResetState();
        {
            SourceModLogSink sink;
            Check(sink.Start(TestConfig()).has_value(), "destructor test starts");
            sink.Publish(LogEvent{LogLevel::Info, "never-delivered"});
            Check(fake_sdk::GetState().hooks.size() == 1, "hook installed");
        }
        Check(fake_sdk::GetState().hooks.empty() &&
                  fake_sdk::GetState().remove_hook_calls == 1,
              "destructor removes the frame hook");
        fake_sdk::GetState().FireFrames();
        Check(fake_sdk::GetState().sourcemod_log.empty() &&
                  fake_sdk::GetState().console.empty(),
              "destructor drops the queued backlog without delivery");
    }

    // ----------------------------------------- multiple sinks share one hook
    {
        fake_sdk::ResetState();
        SourceModLogSink first;
        SourceModLogSink second;
        Check(first.Start(TestConfig()).has_value() &&
                  second.Start(TestConfig()).has_value(),
              "two sinks start");
        Check(fake_sdk::GetState().hooks.size() == 1 &&
                  fake_sdk::GetState().add_hook_calls == 1,
              "the second sink reuses the single process-wide frame hook");
        first.Publish(LogEvent{LogLevel::Info, "from-first"});
        second.Publish(LogEvent{LogLevel::Info, "from-second"});
        fake_sdk::GetState().FireFrames();
        Check(LogEntryIs(fake_sdk::GetState(), 0, false, "from-first") &&
                  LogEntryIs(fake_sdk::GetState(), 1, false, "from-second"),
              "one frame hook drains every started sink in start order");

        first.Stop();
        Check(fake_sdk::GetState().hooks.size() == 1 &&
                  fake_sdk::GetState().remove_hook_calls == 0,
              "stopping one sink keeps the shared hook for the other");
        second.Publish(LogEvent{LogLevel::Info, "second-only"});
        fake_sdk::GetState().FireFrames();
        Check(LogEntryIs(fake_sdk::GetState(), 2, false, "second-only"),
              "remaining sink keeps delivering");
        second.Stop();
        Check(fake_sdk::GetState().hooks.empty() &&
                  fake_sdk::GetState().remove_hook_calls == 1,
              "stopping the last sink removes the hook");
    }

    // -------------------------------- console-only channel + hook rollback
    {
        fake_sdk::ResetState();
        SourceModLogSink sink;
        SourceModLogSinkConfig console_only;
        console_only.sourcemod_log = false;
        console_only.console = true;
        SourceMod::IExtension *saved_ext = myself;
        myself = nullptr;
        const auto started = sink.Start(console_only);
        myself = saved_ext;
        Check(started.has_value() && sink.Ready(),
              "console-only sink starts even without an extension identity");
        sink.Publish(LogEvent{LogLevel::Info, "console only"});
        fake_sdk::GetState().FireFrames();
        Check(fake_sdk::GetState().sourcemod_log.empty() &&
                  ConsoleIs(fake_sdk::GetState(), 0, "console only\n"),
              "console-only sink writes only the console channel");
        sink.Stop();

        fake_sdk::ResetState();
        fake_sdk::GetState().throw_on_add_hook = true;
        SourceModLogSink retry;
        const auto failed = retry.Start(SourceModLogSinkConfig{});
        Check(!failed.has_value() &&
                  failed.error().kind == ErrorKind::Internal && !retry.Ready(),
              "AddGameFrameHook failure makes Start return Internal");
        Check(fake_sdk::GetState().hooks.empty(),
              "failed hook installation leaves no hook registered");
        fake_sdk::GetState().throw_on_add_hook = false;
        Check(retry.Start(SourceModLogSinkConfig{}).has_value() && retry.Ready(),
              "Start succeeds after the failed attempt was rolled back");
        Check(fake_sdk::GetState().hooks.size() == 1 &&
                  fake_sdk::GetState().add_hook_calls == 2,
              "retry installs exactly one hook");
        retry.Stop();
        Check(fake_sdk::GetState().hooks.empty(), "retry Stop removes the hook");
    }

    if (g_Failures == 0)
        std::cout << "sourcemod_log_sink_host: all checks passed\n";
    else
        std::cerr << "sourcemod_log_sink_host: " << g_Failures
                  << " check(s) failed\n";
    return g_Failures == 0 ? 0 : 1;
}
