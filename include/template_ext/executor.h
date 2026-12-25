#pragma once

#include "template_ext/lifetime.hpp"

#include <atomic>
#include <functional>

namespace template_ext
{

// Cooperative cancellation shared by all tasks in one executor. RequestCancel
// is callable from the game thread and never blocks; workers poll it between
// units of work.
class CancellationToken
{
public:
    void RequestCancel() noexcept STRICT_NONBLOCKING STRICT_NONALLOCATING
    {
        cancelled_.store(true, std::memory_order_relaxed);
    }

    [[nodiscard]] bool IsCancelled() const noexcept STRICT_NONBLOCKING
        STRICT_NONALLOCATING
    {
        return cancelled_.load(std::memory_order_relaxed);
    }

private:
    std::atomic<bool> cancelled_{false};
};

// Narrow execution port. Domain/application services depend on this, never on
// WorkerPool, std::thread or spdlog's internal thread pool. Submit must not
// block the calling (game) thread; RequestStop/Join form the two-phase
// shutdown used at extension unload.
class TaskExecutor
{
public:
    using Task = std::function<void(CancellationToken &)>;

    virtual ~TaskExecutor() = default;

    // Task may outlive this call on a worker; callers must not pass references
    // to temporaries. The lifetime attribute makes that escape visible to
    // Clang's lifetime analysis.
    [[nodiscard]] virtual bool Submit(
        Task task STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;
    virtual void RequestStop() noexcept = 0;
    virtual void Join() noexcept = 0;
};

} // namespace template_ext
