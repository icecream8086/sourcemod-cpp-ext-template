#pragma once

#include "template_ext/executor.h"
#include "template_ext/lifetime.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace template_ext
{

// Bounded worker pool implementing the TaskExecutor port. Submit() never
// blocks (returns false when the queue is full or the pool is stopping) and
// is safe to call from the game thread. Tasks run only on workers and must
// not touch SourceMod/engine APIs; results travel back via an EventSink,
// atomics or a queue drained on the game thread.
//
// Destructor requests stop and joins. Do not destroy a pool from one of its
// own worker tasks; stop it from SDK_OnUnload instead.
class WorkerPool final : public TaskExecutor
{
public:
    using ExceptionHandler = std::function<void(std::string_view)>;

    WorkerPool(unsigned threads, std::size_t queue_capacity,
               ExceptionHandler exception_handler
                   STRICT_LIFETIME_CAPTURE_BY_THIS = {});
    ~WorkerPool() override;

    WorkerPool(const WorkerPool &) = delete;
    WorkerPool &operator=(const WorkerPool &) = delete;

    [[nodiscard]] bool TrySubmit(
        Task task STRICT_LIFETIME_CAPTURE_BY_THIS);
    [[nodiscard]] bool Submit(
        Task task STRICT_LIFETIME_CAPTURE_BY_THIS) override
    {
        return TrySubmit(std::move(task));
    }

    void RequestStop() noexcept override;
    void Join() noexcept override;

    // RAII-style explicit teardown: RequestStop() + Join(), idempotent and
    // noexcept. The destructor calls Shutdown(); SDK_OnUnload may call it
    // before releasing resources the tasks or exception handler reference.
    void Shutdown() noexcept;

    [[nodiscard]] std::size_t QueueSize() const;
    [[nodiscard]] std::size_t ThreadCount() const noexcept
        STRICT_NONBLOCKING STRICT_NONALLOCATING
    {
        return workers_.size();
    }
    [[nodiscard]] CancellationToken &Token() noexcept STRICT_LIFETIMEBOUND
    {
        return token_;
    }

private:
    void Run();
    void ReportException(std::string_view message) noexcept;

    CancellationToken token_;
    std::atomic<bool> stop_{false};
    // One mutex + condition variable owns queue and stop state; there is no
    // separate permit counter that could drift and leave workers spinning.
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Task> queue_;
    std::size_t capacity_;
    ExceptionHandler exception_handler_;
    std::vector<std::jthread> workers_;
};

} // namespace template_ext
