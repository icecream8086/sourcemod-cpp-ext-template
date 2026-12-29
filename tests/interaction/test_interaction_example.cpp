// Minimal host-side test for the optional interaction/ MVC skeleton.
//
// It includes only interaction headers, public template_ext ports and standard
// library headers: no SDK/engine/hook headers, no private src/ headers and no
// threads. The fake ports below prove the Application/Controller only talk to
// Clock&/EventSink& and that the ViewModel is a pure value type.

#include "interaction/application/status_application.h"
#include "interaction/controller/status_controller.h"
#include "interaction/example/status_example.h"
#include "interaction/viewmodel/status_view_model.h"
#include "template_ext/clock.h"
#include "template_ext/event_sink.h"
#include "template_ext/ignore_exception.h"
#include "template_ext/result.h"

#include <chrono>
#include <cstdint>
#include <exception>
#include <iostream>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace
{

using template_ext::Clock;
using template_ext::Event;
using template_ext::EventSink;
using template_ext::IgnoreCaughtException;
using template_ext::Result;
using template_ext::TraceEvent;
using template_ext::interaction::StatusApplication;
using template_ext::interaction::StatusController;
using template_ext::interaction::StatusViewModel;

// ViewModel purity boundary: only plain value data, no pointers/callbacks.
static_assert(std::is_same_v<decltype(std::declval<StatusViewModel>().ready),
                             bool>);
static_assert(
    std::is_same_v<decltype(std::declval<StatusViewModel>().summary),
                   std::string>);
static_assert(std::is_aggregate_v<StatusViewModel>);
static_assert(std::is_copy_constructible_v<StatusViewModel>);
static_assert(std::is_same_v<decltype(std::declval<StatusApplication &>()
                                             .Refresh()),
                             Result<StatusViewModel>>);
static_assert(std::is_same_v<decltype(std::declval<const StatusController &>()
                                             .Handle()),
                             Result<StatusViewModel>>);

int g_Failures = 0;

void Check(bool condition, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << what << '\n';
        ++g_Failures;
    }
}

class FakeClock final : public Clock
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

class RecordingSink final : public EventSink
{
public:
    using EventSink::Publish;

    void Publish(const Event &event) noexcept override
    {
        try
        {
            events.push_back(event);
        }
        catch (...)
        {
            // Recording is test-only; an allocation failure must still not
            // escape the noexcept EventSink contract.
            IgnoreCaughtException();
        }
    }

    std::vector<Event> events;
};

void CheckTrace(const RecordingSink &sink, std::size_t index,
                std::uint64_t expected_ticks, const StatusViewModel &model,
                const char *what)
{
    if (index >= sink.events.size())
    {
        Check(false, what);
        return;
    }
    const auto *trace = std::get_if<TraceEvent>(&sink.events[index]);
    if (trace == nullptr)
    {
        Check(false, what);
        return;
    }
    Check(trace->name == "interaction.status.refresh", what);
    Check(trace->value == expected_ticks, what);
    Check(trace->detail == model.summary, what);
}

void RunInteractionTests()
{
    constexpr std::uint64_t kInitialTicks = 1234;
    constexpr std::uint64_t kExampleTicks = 4321;
    const Clock::TimePoint start{std::chrono::milliseconds{kInitialTicks}};
    FakeClock clock{start};
    RecordingSink sink;

    StatusApplication application{clock, sink};
    const Result<StatusViewModel> refreshed = application.Refresh();
    if (refreshed.has_value())
    {
        const StatusViewModel &model = refreshed.value();
        Check(model.ready, "application reports ready");
        Check(model.summary == "status ready",
              "application summary is the example text");
        Check(sink.events.size() == 1,
              "application publishes exactly one trace event");
        CheckTrace(sink, 0, kInitialTicks, model,
                   "application trace uses the injected clock and sink");
    }
    else
    {
        Check(false, "application refresh succeeds");
    }

    StatusController controller{application};
    const Result<StatusViewModel> handled = controller.Handle();
    if (handled.has_value())
    {
        const StatusViewModel &model = handled.value();
        Check(model.ready && model.summary == "status ready",
              "controller forwards the view model");
        Check(sink.events.size() == 2,
              "controller calls the application exactly once");
        CheckTrace(sink, 1, kInitialTicks, model,
                   "controller trace goes through the application ports");
    }
    else
    {
        Check(false, "controller handle succeeds");
    }

    // The interaction/example wiring compiles directly into this test target
    // and uses a second injected clock to show the ports are not hard-wired.
    FakeClock example_clock{Clock::TimePoint{
        std::chrono::milliseconds{kExampleTicks}}};
    RecordingSink example_sink;
    const Result<StatusViewModel> example =
        template_ext::interaction::example::RunStatusExample(example_clock,
                                                             example_sink);
    if (example.has_value())
    {
        const StatusViewModel &model = example.value();
        Check(model.ready && model.summary == "status ready",
              "example wiring returns the same pure view model");
        Check(example_sink.events.size() == 1,
              "example wiring publishes one trace event");
        CheckTrace(example_sink, 0, kExampleTicks, model,
                   "example wiring uses the injected clock and sink");
    }
    else
    {
        Check(false, "example wiring succeeds");
    }
}

} // namespace

int main()
{
    try
    {
        RunInteractionTests();
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: uncaught exception: " << error.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cerr << "FAIL: uncaught non-standard exception\n";
        return 1;
    }
    if (g_Failures != 0)
    {
        std::cerr << g_Failures << " interaction check(s) failed\n";
        return 1;
    }
    std::cout << "interaction example tests passed\n";
    return 0;
}
