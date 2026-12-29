#pragma once

#include "template_ext/executor.h"
#include "template_ext/lifetime.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace template_ext
{

// Bounded worker pool implementing the TaskExecutor port. Submit() never
// blocks (it locks the queue once and returns Result<TaskHandle>) and is safe
// to call from the game thread:
//   InvalidArgument "task is empty"          - nothing enqueued
//   Conflict        "worker queue is full"   - backpressure, retry or drop
//   Cancelled       "worker pool is stopping"- permanent shutdown
//   Internal        "task allocation failed" - nothing enqueued
// Every task gets its own child CancellationToken linked to the pool's root
// token (Token()). Cancelling one task leaves siblings and the root alone;
// RequestStop() cancels the root and therefore every task token.
//
// Tasks run only on workers and must not touch SourceMod/engine APIs; results
// travel back via an EventSink, atomics or a queue drained on the game thread.
// A TaskHandle may outlive both the task and this pool.
//
// Destructor requests stop and joins (Shutdown()). Do not destroy a pool from
// one of its own worker tasks; stop it from SDK_OnUnload instead.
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

    [[nodiscard]] Result<TaskHandle> Submit(
        Task task STRICT_LIFETIME_CAPTURE_BY_THIS) override;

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
    // Root token. Cancelling it (directly or through RequestStop()) makes
    // every task's child token report IsCancelled(); tasks requested to stop
    // through their own handle do not affect it.
    [[nodiscard]] CancellationToken &Token() noexcept STRICT_LIFETIMEBOUND
    {
        return token_;
    }

private:
    struct Entry
    {
        Task task;
        std::shared_ptr<TaskHandle::State> state;
    };

    void Run();
    void ReportException(std::string_view message) noexcept;

    CancellationToken token_;
    std::atomic<bool> stop_{false};
    // One mutex + condition variable owns queue and stop state; there is no
    // separate permit counter that could drift and leave workers spinning.
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Entry> queue_;
    std::size_t capacity_;
    ExceptionHandler exception_handler_;
    std::vector<std::jthread> workers_;
};

} // namespace template_ext
