#pragma once

#include "template_ext/clock.h"

#include <chrono>
#include <thread>

namespace template_ext
{

// Production adapter for the Clock port. Header-only and dependency-free so
// kernels that never read time do not have to link a platform target.
class SystemClock final : public Clock
{
public:
    [[nodiscard]] TimePoint Now() const noexcept override
    {
        return std::chrono::steady_clock::now();
    }

    void SleepFor(std::chrono::milliseconds duration) const noexcept override
    {
        std::this_thread::sleep_for(duration);
    }
};

[[nodiscard]] inline const Clock &SystemClockRef() noexcept
{
    static const SystemClock clock;
    return clock;
}

} // namespace template_ext
