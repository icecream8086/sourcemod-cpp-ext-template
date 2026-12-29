#include "template_ext/worker_pool.h"

#include "template_ext/ignore_exception.h"
#include "template_ext/scope_exit.h"

#include <cstdio>
#include <exception>
#include <memory>
#include <string_view>
#include <utility>

namespace template_ext
{

WorkerPool::WorkerPool(unsigned threads, std::size_t queue_capacity,
                       ExceptionHandler exception_handler)
    : capacity_(queue_capacity == 0 ? 1 : queue_capacity),
      exception_handler_(std::move(exception_handler))
{
    const unsigned count = threads == 0 ? 1 : threads;
    workers_.reserve(count);
    // If thread creation throws halfway through, the rollback stops and
    // joins the already-created workers. Without it their condition-variable
    // wait would never observe stop_ and vector destruction would hang.
    ScopeExit rollback([this]() noexcept {
        RequestStop();
        Join();
    });
    for (unsigned i = 0; i < count; ++i)
        workers_.emplace_back([this] { Run(); });
    rollback.Release();
}

WorkerPool::~WorkerPool()
{
    Shutdown();
}

Result<TaskHandle> WorkerPool::Submit(Task task)
{
    if (!task)
        return Fail(ErrorKind::InvalidArgument, "task is empty");

    // Per-task state: a child token whose parent is the pool's root token,
    // plus the task status. Both allocations happen before the queue lock;
    // any failure leaves the queue untouched and destroys `task` on return.
    std::shared_ptr<TaskHandle::State> state;
    try
    {
        state = std::make_shared<TaskHandle::State>(
            CancellationToken::Child(token_));
    }
    catch (...)
    {
        return Fail(ErrorKind::Internal, "task allocation failed");
    }

    {
        std::lock_guard lock(mutex_);
        if (stop_.load(std::memory_order_relaxed))
            return Fail(ErrorKind::Cancelled, "worker pool is stopping");
        if (queue_.size() >= capacity_)
            return Fail(ErrorKind::Conflict, "worker queue is full");
        try
        {
            // Keep our own reference so the returned handle observes the same
            // state after the entry is enqueued.
            queue_.push_back(Entry{std::move(task), state});
        }
        catch (...)
        {
            // deque::push_back leaves the queue unchanged when the allocation
            // fails; the temporary entry (and its captures) is destroyed.
            return Fail(ErrorKind::Internal, "task allocation failed");
        }
    }
    wake_.notify_one();
    return TaskHandle(std::move(state));
}

void WorkerPool::RequestStop() noexcept
{
    {
        std::lock_guard lock(mutex_);
        stop_.store(true, std::memory_order_relaxed);
        // Queued tasks are not started after stop: mark them Cancelled and
        // release their captures now instead of keeping them alive until the
        // pool is destroyed.
        for (Entry &entry : queue_)
        {
            if (!entry.state)
                continue;
            TaskStatus expected = TaskStatus::Queued;
            entry.state->status.compare_exchange_strong(
                expected, TaskStatus::Cancelled, std::memory_order_acq_rel);
        }
        queue_.clear();
    }
    // The root token is cancelled after the queue is cleared. Tasks that are
    // already Running observe it through their child token's parent chain.
    token_.RequestCancel();
    wake_.notify_all();
}

void WorkerPool::Join() noexcept
{
    try
    {
        for (auto &worker : workers_)
        {
            if (worker.joinable())
                worker.join();
        }
    }
    catch (...)
    {
        // A join failure (e.g. joining from a worker) is a caller lifetime
        // bug; never let it escape SDK_OnUnload or the destructor.
        IgnoreCaughtException();
    }
}

void WorkerPool::Shutdown() noexcept
{
    RequestStop();
    Join();
}

std::size_t WorkerPool::QueueSize() const
{
    std::lock_guard lock(mutex_);
    return queue_.size();
}

void WorkerPool::ReportException(std::string_view message) noexcept
{
    try
    {
        if (exception_handler_)
        {
            exception_handler_(message);
            return;
        }
        std::fprintf(stderr, "template_ext: worker task failed: %.*s\n",
                     static_cast<int>(message.size()), message.data());
    }
    catch (...)
    {
        // A failing diagnostics hook must not escape a worker or abort the
        // process through std::terminate.
        IgnoreCaughtException();
    }
}

void WorkerPool::Run()
{
    while (true)
    {
        Entry entry;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] {
                return stop_.load(std::memory_order_relaxed) ||
                       !queue_.empty();
            });
            if (stop_.load(std::memory_order_relaxed))
                return;
            entry = std::move(queue_.front());
            queue_.pop_front();

            // Decide Queued -> Running/Cancelled while still holding the lock
            // so RequestStop cannot interleave between the check and the
            // transition. A stop already requested cancels the root token,
            // which the child token observes through its parent chain.
            if (!entry.state || entry.state->cancellation.IsCancelled())
            {
                if (entry.state)
                {
                    entry.state->status.store(TaskStatus::Cancelled,
                                              std::memory_order_release);
                }
                entry.task = nullptr;
                continue;
            }
            entry.state->status.store(TaskStatus::Running,
                                      std::memory_order_release);
        }

        try
        {
            entry.task(entry.state->cancellation);
        }
        catch (const std::exception &error)
        {
            // Release the captured state before publishing the terminal
            // status so observers never see Failed while captures are alive.
            entry.task = nullptr;
            entry.state->status.store(TaskStatus::Failed,
                                      std::memory_order_release);
            ReportException(error.what());
            continue;
        }
        catch (...)
        {
            entry.task = nullptr;
            entry.state->status.store(TaskStatus::Failed,
                                      std::memory_order_release);
            ReportException("unknown exception");
            continue;
        }
        // Cooperative early exit (task observed cancellation and returned
        // normally) is still Succeeded: the executor cannot tell it apart
        // from a full completion, and must not guess.
        entry.task = nullptr;
        entry.state->status.store(TaskStatus::Succeeded,
                                  std::memory_order_release);
    }
}

} // namespace template_ext
