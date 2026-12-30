// Host tests for include/template_ext/composite_sink.h: ownership,
// fan-out order, EventSink compatibility overloads, deterministic destruction
// order and noexcept Publish.

#include "template_ext/composite_sink.h"

#include <cstddef>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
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

// Describes what an Event carried, so tests do not depend on variant order.
std::string Describe(const template_ext::Event &event)
{
    using namespace template_ext;
    return std::visit(
        [](const auto &payload) -> std::string {
            using Payload = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<Payload, LogEvent>)
            {
                return "log:" + std::to_string(static_cast<int>(payload.level)) +
                       ":" + payload.message;
            }
            else if constexpr (std::is_same_v<Payload, ProgressEvent>)
            {
                return "progress:" + payload.operation + ":" +
                       std::to_string(payload.completed) + "/" +
                       std::to_string(payload.total);
            }
            else
            {
                return "trace:" + payload.name + "=" +
                       std::to_string(payload.value) + ":" + payload.detail;
            }
        },
        event);
}

class RecordingSink final : public template_ext::EventSink
{
public:
    explicit RecordingSink(std::vector<std::string> *sink, std::string tag)
        : sink_(sink), tag_(std::move(tag))
    {
    }
    ~RecordingSink() override
    {
        if (destroy_log_ == nullptr)
            return;
        try
        {
            destroy_log_->push_back(tag_);
        }
        catch (...)
        {
            // A destructor must not let an exception escape.
            std::terminate();
        }
    }

    void SetDestroyLog(std::vector<std::string> *log) noexcept
    {
        destroy_log_ = log;
    }

    using EventSink::Publish;
    void Publish(const template_ext::Event &event) noexcept override
    {
        try
        {
            if (sink_ != nullptr)
                sink_->push_back(tag_ + "|" + Describe(event));
            ++calls_;
        }
        catch (...)
        {
            // EventSink::Publish is noexcept; a test recording failure is fatal.
            std::terminate();
        }
    }

    [[nodiscard]] std::size_t Calls() const noexcept { return calls_; }

private:
    std::vector<std::string> *sink_;
    std::string tag_;
    std::vector<std::string> *destroy_log_ = nullptr;
    std::size_t calls_ = 0;
};
} // namespace

int main()
{
    using namespace template_ext;

    static_assert(std::is_base_of_v<EventSink, CompositeSink>,
                  "CompositeSink implements EventSink");
    static_assert(noexcept(std::declval<CompositeSink &>().Publish(
                      std::declval<const Event &>())),
                  "CompositeSink::Publish(const Event&) is noexcept");
    static_assert(noexcept(std::declval<CompositeSink &>().Publish(LogEvent{})),
                  "rvalue LogEvent overload stays noexcept");
    static_assert(!std::is_copy_constructible_v<CompositeSink> &&
                      !std::is_move_constructible_v<CompositeSink>,
                  "CompositeSink is neither copyable nor movable");

    // Empty composite: every event kind is a safe no-op.
    {
        CompositeSink empty{CompositeSink::ChildList{}};
        Check(empty.Empty() && empty.Size() == 0, "default-built composite is empty");
        EventSink &sink = empty;
        sink.Publish(LogEvent{LogLevel::Info, "nobody"});
        sink.Publish(Event{ProgressEvent{"op", 1, 2}});
        sink.Publish(Event{TraceEvent{"t", 3, "d"}});
        Check(empty.Empty(), "publishing to an empty composite keeps it empty");
    }

    // Null children are dropped at construction.
    {
        CompositeSink::ChildList children;
        children.push_back(nullptr);
        children.push_back(std::make_unique<RecordingSink>(nullptr, "a"));
        children.push_back(nullptr);
        CompositeSink composite(std::move(children));
        Check(composite.Size() == 1, "null children are dropped during construction");
    }

    // Fan-out order, all three event kinds, and the compatibility overloads.
    {
        std::vector<std::string> seen;
        CompositeSink::ChildList children;
        children.push_back(std::make_unique<RecordingSink>(&seen, "first"));
        children.push_back(std::make_unique<RecordingSink>(&seen, "second"));
        children.push_back(nullptr);
        children.push_back(std::make_unique<RecordingSink>(&seen, "third"));
        CompositeSink composite(std::move(children));
        Check(composite.Size() == 3, "three non-null children");
        Check(!composite.Empty(), "composite with children is not empty");

        EventSink &sink = composite;
        sink.Publish(Event{LogEvent{LogLevel::Warn, "hello"}});
        sink.Publish(Event{ProgressEvent{"ingress.install", 2, 5}});
        sink.Publish(Event{TraceEvent{"n", 4, "d"}});

        const std::vector<std::string> expected = {
            "first|log:3:hello",    "second|log:3:hello",    "third|log:3:hello",
            "first|progress:ingress.install:2/5",
            "second|progress:ingress.install:2/5",
            "third|progress:ingress.install:2/5",
            "first|trace:n=4:d",    "second|trace:n=4:d",    "third|trace:n=4:d",
        };
        Check(seen == expected,
              "every child receives every event in registration order");
    }

    // EventSink compatibility overloads route through the virtual Event entry.
    {
        std::vector<std::string> seen;
        CompositeSink::ChildList children;
        children.push_back(std::make_unique<RecordingSink>(&seen, "sink"));
        CompositeSink composite(std::move(children));

        composite.Publish(LogEvent{LogLevel::Error, "rvalue"});
        const LogEvent lvalue{LogLevel::Info, "lvalue"};
        composite.Publish(lvalue);
        Check(seen.size() == 2 && seen.at(0) == "sink|log:4:rvalue" &&
                  seen.at(1) == "sink|log:2:lvalue",
              "rvalue and const-lvalue LogEvent overloads both fan out");
    }

    // Create() factory preserves order and owns the children.
    {
        std::vector<std::string> seen;
        auto composite = CompositeSink::Create(
            std::make_unique<RecordingSink>(&seen, "one"),
            std::make_unique<RecordingSink>(&seen, "two"));
        Check(composite != nullptr && composite->Size() == 2,
              "Create returns a composite holding both children");
        composite->Publish(LogEvent{LogLevel::Info, "x"});
        Check(seen == std::vector<std::string>({"one|log:2:x", "two|log:2:x"}),
              "Create keeps argument order");
    }

    // Nested composites fan out transitively.
    {
        std::vector<std::string> seen;
        CompositeSink::ChildList inner_children;
        inner_children.push_back(std::make_unique<RecordingSink>(&seen, "inner"));
        auto inner = std::make_unique<CompositeSink>(std::move(inner_children));
        CompositeSink::ChildList outer_children;
        outer_children.push_back(std::make_unique<RecordingSink>(&seen, "outer"));
        outer_children.push_back(std::move(inner));
        CompositeSink outer(std::move(outer_children));
        outer.Publish(LogEvent{LogLevel::Info, "nested"});
        Check(seen == std::vector<std::string>({"outer|log:2:nested",
                                                "inner|log:2:nested"}),
              "nested composite forwards to its own children");
    }

    // Ownership: children die with the composite, in reverse registration
    // order, and only when the composite itself is destroyed.
    {
        std::vector<std::string> destroy_log;
        {
            CompositeSink::ChildList children;
            auto first = std::make_unique<RecordingSink>(nullptr, "first");
            auto second = std::make_unique<RecordingSink>(nullptr, "second");
            auto third = std::make_unique<RecordingSink>(nullptr, "third");
            first->SetDestroyLog(&destroy_log);
            second->SetDestroyLog(&destroy_log);
            third->SetDestroyLog(&destroy_log);
            children.push_back(std::move(first));
            children.push_back(std::move(second));
            children.push_back(std::move(third));
            CompositeSink composite(std::move(children));
            Check(destroy_log.empty(),
                  "moving children into the composite destroys nothing");
            composite.Publish(LogEvent{LogLevel::Info, "owned"});
            Check(destroy_log.empty(), "publishing destroys no child");
        }
        Check(destroy_log ==
                  std::vector<std::string>({"third", "second", "first"}),
              "children are destroyed with the composite in reverse order");
    }

    // Move of the composite's child list (construction from an rvalue list)
    // leaves the source list empty; the composite owns everything.
    {
        std::vector<std::string> destroy_log;
        CompositeSink::ChildList children;
        auto child = std::make_unique<RecordingSink>(nullptr, "moved");
        child->SetDestroyLog(&destroy_log);
        children.push_back(std::move(child));
        CompositeSink composite(std::move(children));
        Check(composite.Size() == 1, "composite owns the moved child");
        Check(destroy_log.empty(), "nothing destroyed by the move");
    }

    // A NullEventSink child can sit next to recording children.
    {
        std::vector<std::string> seen;
        auto composite = CompositeSink::Create(
            std::make_unique<NullEventSink>(),
            std::make_unique<RecordingSink>(&seen, "rec"));
        Check(composite->Size() == 2, "Create accepts a NullEventSink child");
        composite->Publish(LogEvent{LogLevel::Info, "mixed"});
        Check(seen.size() == 1 && seen.at(0) == "rec|log:2:mixed",
              "NullEventSink child is a silent participant");
    }

    if (g_Failures == 0)
        std::cout << "composite_sink: all checks passed\n";
    else
        std::cerr << "composite_sink: " << g_Failures << " check(s) failed\n";
    return g_Failures == 0 ? 0 : 1;
}
