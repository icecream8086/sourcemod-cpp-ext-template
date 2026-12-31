// Host tests for the SDK-free pieces in include/template_ext/log_sink.h:
// level filtering, AsyncLog-compatible rendering, console flattening and the
// bounded MPMC queue + drop counter.

#include "template_ext/log_sink.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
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

bool SameLog(const template_ext::LogEvent &record, template_ext::LogLevel level,
             const std::string &message)
{
    return record.level == level && record.message == message;
}
} // namespace

int main()
{
    using namespace template_ext;

    static_assert(noexcept(std::declval<EventSink &>().Publish(
                      std::declval<const Event &>())),
                  "EventSink::Publish(const Event&) is noexcept");
    static_assert(noexcept(std::declval<BoundedLogQueue &>().TryPush(
                      std::declval<LogEvent &&>())),
                  "BoundedLogQueue::TryPush is noexcept");
    static_assert(noexcept(std::declval<BoundedLogQueue &>().TryPop(
                      std::declval<LogEvent &>())),
                  "BoundedLogQueue::TryPop is noexcept");

    // ----------------------------------------------------------------- level
    {
        Check(LogLevelEnabled(LogLevel::Trace, LogLevel::Trace), "Trace >= Trace");
        Check(!LogLevelEnabled(LogLevel::Trace, LogLevel::Debug),
              "Trace < Debug is filtered");
        Check(LogLevelEnabled(LogLevel::Debug, LogLevel::Debug), "Debug >= Debug");
        Check(!LogLevelEnabled(LogLevel::Debug, LogLevel::Info),
              "Debug < Info is filtered");
        Check(LogLevelEnabled(LogLevel::Info, LogLevel::Info), "Info >= Info");
        Check(!LogLevelEnabled(LogLevel::Info, LogLevel::Warn),
              "Info < Warn is filtered");
        Check(LogLevelEnabled(LogLevel::Warn, LogLevel::Warn), "Warn >= Warn");
        Check(!LogLevelEnabled(LogLevel::Warn, LogLevel::Error),
              "Warn < Error is filtered");
        Check(LogLevelEnabled(LogLevel::Error, LogLevel::Error), "Error >= Error");
        Check(!LogLevelEnabled(LogLevel::Error, LogLevel::Critical),
              "Error < Critical is filtered");
        Check(LogLevelEnabled(LogLevel::Critical, LogLevel::Critical),
              "Critical >= Critical");

        const std::vector<LogLevel> all = {LogLevel::Trace, LogLevel::Debug,
                                           LogLevel::Info,  LogLevel::Warn,
                                           LogLevel::Error, LogLevel::Critical};
        for (const LogLevel min : all)
        {
            for (const LogLevel level : all)
            {
                Check(LogLevelEnabled(level, min) ==
                          (static_cast<int>(level) >= static_cast<int>(min)),
                      "level ordering matches LogLevel declaration order");
            }
        }
    }

    // --------------------------------------------------- progress / trace text
    {
        Check(FormatSinkProgress(ProgressEvent{"ingress.install", 3, 10}) ==
                  "[progress] ingress.install 3/10",
              "progress with known total");
        Check(FormatSinkProgress(ProgressEvent{"ingress.install", 3, 0}) ==
                  "[progress] ingress.install 3/?",
              "progress with unknown total uses ?");
        Check(FormatSinkProgress(ProgressEvent{"op", 0, 1}) == "[progress] op 0/1",
              "progress zero completed");
        Check(FormatSinkProgress(ProgressEvent{"100% %s", 1, 2}) ==
                  "[progress] 100% %s 1/2",
              "progress keeps % verbatim");
        Check(FormatSinkProgress(ProgressEvent{"", 0, 0}) == "[progress]  0/?",
              "empty operation renders like AsyncLog");

        Check(FormatSinkTrace(TraceEvent{"counter", 7, ""}) == "[trace] counter=7",
              "trace without detail has no suffix");
        Check(FormatSinkTrace(TraceEvent{"counter", 7, "detail"}) ==
                  "[trace] counter=7 [detail]",
              "trace with detail appends [detail]");
        Check(FormatSinkTrace(TraceEvent{"x%y", 0, "a%sb"}) ==
                  "[trace] x%y=0 [a%sb]",
              "trace keeps % verbatim");
    }

    // ------------------------------------------------------ RenderLogSinkEvent
    {
        const Event info_event = LogEvent{LogLevel::Info, "hello"};
        const auto rendered = RenderLogSinkEvent(info_event, LogLevel::Info);
        Check(rendered.has_value() && SameLog(*rendered, LogLevel::Info, "hello"),
              "Info LogEvent passes at Info");

        const Event debug_event = LogEvent{LogLevel::Debug, "dbg"};
        Check(!RenderLogSinkEvent(debug_event, LogLevel::Info).has_value(),
              "Debug LogEvent filtered at Info");
        const auto debug_rendered = RenderLogSinkEvent(debug_event, LogLevel::Debug);
        Check(debug_rendered.has_value() &&
                  SameLog(*debug_rendered, LogLevel::Debug, "dbg"),
              "Debug LogEvent passes at Debug");

        const Event critical = LogEvent{LogLevel::Critical, "boom"};
        Check(RenderLogSinkEvent(critical, LogLevel::Critical).has_value(),
              "Critical passes at Critical");
        Check(RenderLogSinkEvent(LogEvent{LogLevel::Warn, "w"}, LogLevel::Critical)
                  .has_value() == false,
              "Warn filtered at Critical");
        Check(RenderLogSinkEvent(LogEvent{LogLevel::Info, "i"}, LogLevel::Trace)
                  .has_value(),
              "Info passes at Trace");

        const Event progress = ProgressEvent{"op", 1, 2};
        const auto progress_rendered =
            RenderLogSinkEvent(progress, LogLevel::Info);
        Check(progress_rendered.has_value() &&
                  SameLog(*progress_rendered, LogLevel::Info,
                          "[progress] op 1/2"),
              "Progress renders as Info [progress] ...");
        Check(!RenderLogSinkEvent(progress, LogLevel::Warn).has_value(),
              "Progress filtered at Warn");

        const Event trace = TraceEvent{"n", 9, "d"};
        const auto trace_rendered = RenderLogSinkEvent(trace, LogLevel::Debug);
        Check(trace_rendered.has_value() &&
                  SameLog(*trace_rendered, LogLevel::Debug,
                          "[trace] n=9 [d]"),
              "Trace renders as Debug [trace] ...");
        Check(!RenderLogSinkEvent(trace, LogLevel::Info).has_value(),
              "TraceEvent filtered at Info (AsyncLog records it at Debug)");
    }

    // ---------------------------------------------------- FormatConsoleMessage
    {
        Check(FormatConsoleMessage("plain") == "plain", "console plain text");
        Check(FormatConsoleMessage("") == "", "console empty text");
        Check(FormatConsoleMessage("\n") == "", "console lone newline is empty");
        Check(FormatConsoleMessage("trailing\n") == "trailing",
              "console trailing newline dropped");
        Check(FormatConsoleMessage("a\nb") == "a b", "console LF becomes space");
        Check(FormatConsoleMessage("a\r\nb") == "a b",
              "console CRLF run becomes one space");
        Check(FormatConsoleMessage("a\n\n\nb") == "a b",
              "console newline run collapses to one space");
        Check(FormatConsoleMessage("\n\nlead") == "lead",
              "console leading newlines dropped");
        Check(FormatConsoleMessage("a\tb") == "a\tb",
              "console tab kept as data");
        Check(FormatConsoleMessage("100% %s %n %%") == "100% %s %n %%",
              "console keeps % verbatim (never a format string)");
    }

    // ------------------------------------------------------------- queue: basics
    {
        BoundedLogQueue zero(0);
        Check(zero.Capacity() == 1, "capacity 0 normalises to 1");
        Check(zero.Size() == 0 && zero.Dropped() == 0 && !zero.IsClosed(),
              "new queue is empty, open, no drops");

        LogEvent out{LogLevel::Critical, "untouched"};
        Check(!zero.TryPop(out), "TryPop on empty queue returns false");
        Check(out.level == LogLevel::Critical && out.message == "untouched",
              "TryPop on empty leaves out untouched");

        Check(zero.TryPush(LogEvent{LogLevel::Info, "only"}), "push into cap 1");
        Check(zero.Size() == 1, "size 1 after push");
        LogEvent refused{LogLevel::Info, "refused"};
        Check(!zero.TryPush(std::move(refused)), "overflow push refused");
        Check(zero.Dropped() == 1, "overflow counted as dropped");
        Check(zero.Size() == 1, "overflow does not change size");
        Check(zero.TryPop(out) && SameLog(out, LogLevel::Info, "only"),
              "queued record pops in FIFO order");
        Check(zero.Size() == 0 && zero.Dropped() == 1, "size/drop after pop");
    }

    // --------------------------------------------------- queue: FIFO + wrap-around
    {
        BoundedLogQueue queue(3);
        Check(queue.Capacity() == 3, "capacity 3");

        int sequence = 0;
        for (int round = 0; round < 10; ++round)
        {
            const int first = sequence;
            for (int i = 0; i < 3; ++i)
            {
                Check(queue.TryPush(LogEvent{LogLevel::Info,
                                             "m" + std::to_string(sequence++)}),
                      "push within capacity");
            }
            LogEvent overflow{LogLevel::Info, "overflow"};
            Check(!queue.TryPush(std::move(overflow)), "fourth push refused");
            for (int i = 0; i < 3; ++i)
            {
                LogEvent out;
                Check(queue.TryPop(out) &&
                          out.message == "m" + std::to_string(first + i),
                      "FIFO order across wrap-around");
            }
            LogEvent empty;
            Check(!queue.TryPop(empty), "queue empty after full drain");
        }
        Check(queue.Dropped() == 10, "one drop per full round");
    }

    // ------------------------------------------------------ queue: Close / Clear
    {
        BoundedLogQueue queue(4);
        Check(queue.TryPush(LogEvent{LogLevel::Info, "a"}), "push a");
        Check(queue.TryPush(LogEvent{LogLevel::Warn, "b"}), "push b");
        Check(queue.Size() == 2, "two queued");

        queue.Close();
        Check(queue.IsClosed(), "queue closed");
        LogEvent refused{LogLevel::Info, "after-close"};
        Check(!queue.TryPush(std::move(refused)), "closed queue refuses push");
        Check(queue.Dropped() == 0,
              "closed-queue refusal is not an overflow drop");
        Check(queue.Size() == 2, "Close keeps the backlog until popped/cleared");
        LogEvent first;
        Check(queue.TryPop(first) && first.message == "a",
              "closed queue still pops backlog");
        queue.Close();
        Check(queue.IsClosed() && queue.Dropped() == 0, "Close is idempotent");

        Check(queue.TryPush(LogEvent{LogLevel::Info, "nope"}) == false,
              "push still refused after second Close");
        Check(queue.Clear() == 1, "Clear returns removed record count");
        Check(queue.Size() == 0, "Clear empties the queue");
        Check(queue.Dropped() == 0, "Clear removals are not overflow drops");
        LogEvent empty;
        Check(!queue.TryPop(empty), "empty after Clear");
        Check(queue.Clear() == 0, "Clear on empty returns 0");

        BoundedLogQueue open(4);
        Check(open.TryPush(LogEvent{LogLevel::Info, "x"}), "push x");
        Check(open.TryPush(LogEvent{LogLevel::Info, "y"}), "push y");
        Check(open.Clear() == 2 && open.Size() == 0, "Clear works while open");
        Check(open.TryPush(LogEvent{LogLevel::Info, "z"}) && open.Size() == 1,
              "open queue accepts pushes after Clear");
    }

    // --------------------------------------------------- queue: multi-threaded
    {
        constexpr int kProducers = 4;
        constexpr int kPerProducer = 5000;
        constexpr std::size_t kTotal =
            static_cast<std::size_t>(kProducers) *
            static_cast<std::size_t>(kPerProducer);
        BoundedLogQueue queue(256);

        // A full queue drops records, so per-producer sequence numbers seen by
        // the consumer may have gaps but must be strictly increasing.
        std::vector<std::size_t> last_seen(static_cast<std::size_t>(kProducers), 0);
        std::vector<bool> seen_any(static_cast<std::size_t>(kProducers), false);
        std::size_t delivered = 0;
        bool order_ok = true;
        bool content_ok = true;

        auto consume = [&]() {
            LogEvent record;
            while (queue.TryPop(record))
            {
                ++delivered;
                if (record.message.size() < 4 || record.message[0] != 'p')
                {
                    content_ok = false;
                    continue;
                }
                const std::size_t colon = record.message.find(':');
                if (colon == std::string::npos)
                {
                    content_ok = false;
                    continue;
                }
                const int producer =
                    std::stoi(record.message.substr(1, colon - 1));
                const std::size_t seq = static_cast<std::size_t>(
                    std::stoul(record.message.substr(colon + 1)));
                if (producer < 0 || producer >= kProducers)
                {
                    content_ok = false;
                    continue;
                }
                const std::size_t index = static_cast<std::size_t>(producer);
                if (seen_any.at(index) && seq <= last_seen.at(index))
                    order_ok = false;
                seen_any.at(index) = true;
                last_seen.at(index) = seq;
            }
        };

        std::atomic<int> active{kProducers};
        std::vector<std::thread> producers;
        for (int producer = 0; producer < kProducers; ++producer)
        {
            producers.emplace_back([&queue, &active, producer] {
                for (int i = 0; i < kPerProducer; ++i)
                {
                    queue.TryPush(LogEvent{
                        LogLevel::Info,
                        "p" + std::to_string(producer) + ":" + std::to_string(i)});
                }
                active.fetch_sub(1, std::memory_order_acq_rel);
            });
        }

        // Consumer runs on the main thread while the producers are active.
        while (active.load(std::memory_order_acquire) > 0)
            consume();
        for (std::thread &producer : producers)
            producer.join();
        consume();

        Check(delivered + queue.Dropped() == kTotal,
              "every produced record is delivered or counted dropped");
        Check(delivered > 0, "concurrent consumer made progress");
        Check(content_ok, "delivered records keep their payload");
        Check(order_ok, "per-producer order is preserved");
        Check(queue.Size() == 0 &&
                  queue.Dropped() == kTotal - delivered,
              "final size and drop count agree with delivered total");

        // A single producer/consumer pair with capacity >= total drops nothing.
        BoundedLogQueue roomy(kTotal);
        bool roomy_ok = true;
        std::thread producer([&roomy] {
            for (std::size_t i = 0; i < kTotal; ++i)
                roomy.TryPush(
                    LogEvent{LogLevel::Info, "n" + std::to_string(i)});
        });
        std::size_t received = 0;
        LogEvent next;
        while (received < kTotal)
        {
            if (roomy.TryPop(next))
            {
                if (next.message != "n" + std::to_string(received))
                    roomy_ok = false;
                ++received;
            }
            else
            {
                std::this_thread::yield();
            }
        }
        producer.join();
        Check(received == kTotal && roomy_ok && roomy.Dropped() == 0,
              "roomy queue delivers all records in order without drops");
    }

    if (g_Failures == 0)
        std::cout << "log_sink_core: all checks passed\n";
    else
        std::cerr << "log_sink_core: " << g_Failures << " check(s) failed\n";
    return g_Failures == 0 ? 0 : 1;
}
