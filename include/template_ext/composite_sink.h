#pragma once

#include "template_ext/event_sink.h"
#include "template_ext/ignore_exception.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace template_ext
{

// Fan-out EventSink that owns several child sinks.
//
// Ownership and lifetime:
//  * Children are owned through std::unique_ptr<EventSink> and live exactly as
//    long as the composite. They are supplied at construction (or via Create),
//    which is the only phase that allocates; Publish never allocates.
//  * Null children are dropped during construction.
//  * The destructor destroys children in reverse registration order.
//
// Publish:
//  * Declared noexcept and never throws. Children are called in registration
//    order; each call is isolated so a child that violates the EventSink
//    contract (a throwing override cannot even be declared, hence the guard is
//    defensive) cannot prevent later children from receiving the event.
//  * Publish itself only reads the immutable child list, so concurrent Publish
//    calls are safe as long as every child tolerates concurrent Publish (e.g.
//    AsyncLog or the SourceMod log sink). Destroying the composite while
//    another thread is inside Publish is a caller error, like for any EventSink.
class CompositeSink final : public EventSink
{
public:
    using ChildList = std::vector<std::unique_ptr<EventSink>>;

    explicit CompositeSink(ChildList children) noexcept
        : children_(std::move(children))
    {
        children_.erase(std::remove(children_.begin(), children_.end(), nullptr),
                        children_.end());
    }

    ~CompositeSink() override
    {
        // Deterministic reverse-registration destruction order.
        while (!children_.empty())
            children_.pop_back();
    }

    CompositeSink(const CompositeSink &) = delete;
    CompositeSink &operator=(const CompositeSink &) = delete;
    CompositeSink(CompositeSink &&) = delete;
    CompositeSink &operator=(CompositeSink &&) = delete;

    // Convenience factory: CompositeSink::Create(std::make_unique<A>(...),
    // std::make_unique<B>(...)). Every argument must be a unique_ptr to a type
    // derived from EventSink (or a unique_ptr<EventSink>); allocation happens
    // here, once, before the composite is shared.
    template <typename... Sinks>
    [[nodiscard]] static std::unique_ptr<CompositeSink> Create(
        std::unique_ptr<Sinks>... sinks)
    {
        ChildList children;
        children.reserve(sizeof...(Sinks));
        (children.push_back(std::move(sinks)), ...);
        return std::make_unique<CompositeSink>(std::move(children));
    }

    using EventSink::Publish;
    void Publish(const Event &event) noexcept override
    {
        for (const std::unique_ptr<EventSink> &child : children_)
        {
            try
            {
                child->Publish(event);
            }
            catch (...)
            {
                // EventSink::Publish is contractually noexcept; contain a
                // misbehaving child so the remaining children still run.
                IgnoreCaughtException();
            }
        }
    }

    [[nodiscard]] std::size_t Size() const noexcept { return children_.size(); }
    [[nodiscard]] bool Empty() const noexcept { return children_.empty(); }

private:
    ChildList children_;
};

} // namespace template_ext
