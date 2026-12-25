#pragma once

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
    void RequestCancel() noexcept
    {
        cancelled_.store(true, std::memory_order_relaxed);
    }

    [[nodiscard]] bool IsCancelled() const noexcept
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

    [[nodiscard]] virtual bool Submit(Task task) = 0;
    virtual void RequestStop() = 0;
    virtual void Join() = 0;
};

} // namespace template_ext
