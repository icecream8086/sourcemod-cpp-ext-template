#pragma once

#include "template_ext/lifetime.hpp"

#include <chrono>

namespace template_ext
{

// Monotonic time port. Domain/application code reads time through this
// interface; production composes SystemClock, deterministic tests inject a
// fake. There is deliberately no wall-clock/date API here: log formatting
// uses the system clock inside the logging adapter, not business time.
class Clock
{
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    virtual ~Clock() = default;

    [[nodiscard]] virtual TimePoint Now() const noexcept = 0;
    virtual void SleepFor(std::chrono::milliseconds duration) const noexcept = 0;
};

} // namespace template_ext
