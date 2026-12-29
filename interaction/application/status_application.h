#pragma once

#include "interaction/viewmodel/status_view_model.h"
#include "template_ext/clock.h"
#include "template_ext/event_sink.h"
#include "template_ext/lifetime.hpp"
#include "template_ext/result.h"

#include <chrono>
#include <cstdint>

namespace template_ext::interaction
{

// Minimal, non-product Application skeleton. It orchestrates one use case
// strictly through public ports:
//   Clock&     -> monotonic time source (injectable for deterministic tests)
//   EventSink& -> diagnostics via one TraceEvent (no spdlog/SDK/thread access)
//
// Both references are borrowed for the lifetime of this object; the caller
// keeps the injected ports alive longer than the Application
// (STRICT_LIFETIME_CAPTURE_BY_THIS). This header lives in the optional upper
// interaction/ layer and is never included by the kernel, protocol, bindings
// or the extension adapter.
class StatusApplication
{
public:
    StatusApplication(Clock &clock STRICT_LIFETIME_CAPTURE_BY_THIS,
                      EventSink &sink STRICT_LIFETIME_CAPTURE_BY_THIS) noexcept
        : clock_(&clock), sink_(&sink)
    {
    }

    // Runs the use case through public ports only and returns a pure-value
    // ViewModel. It never touches the SDK, engine state or a worker thread.
    [[nodiscard]] Result<StatusViewModel> Refresh() const
    {
        const Clock::TimePoint now = clock_->Now();
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch());
        const auto ticks = static_cast<std::uint64_t>(elapsed.count());

        StatusViewModel model;
        model.ready = true;
        model.summary = "status ready";

        TraceEvent trace;
        trace.name = "interaction.status.refresh";
        trace.value = ticks;
        trace.detail = model.summary;
        sink_->Publish(Event{trace});
        return model;
    }

private:
    Clock *clock_;
    EventSink *sink_;
};

} // namespace template_ext::interaction
