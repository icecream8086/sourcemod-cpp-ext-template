#pragma once

#include "interaction/viewmodel/status_view_model.h"
#include "template_ext/clock.h"
#include "template_ext/event_sink.h"
#include "template_ext/result.h"

namespace template_ext::interaction::example
{

// Test-only composition of the minimal interaction skeleton: wires the
// borrowed Clock/EventSink ports into StatusApplication and StatusController
// and returns the resulting pure-value ViewModel. Compiled only by the opt-in
// tests/interaction target; it is not a production library or an extension
// surface and is never linked into template_runtime/template_ext.
[[nodiscard]] Result<StatusViewModel> RunStatusExample(Clock &clock,
                                                       EventSink &sink);

} // namespace template_ext::interaction::example
