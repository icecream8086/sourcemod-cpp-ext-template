#pragma once

#include "template_ext/lifetime.hpp"
#include "template_ext/result.h"

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace template_ext
{

class TaskHandle;
class TaskScope;
class WorkerPool;

// Cooperative cancellation handle. A token is a copyable handle to a
// shared state; copies observe the same cancellation request. Root tokens are
// independent; a per-task token links to its executor's root token as parent,
// so cancelling the root cancels every child while cancelling one child leaves
// its siblings and the root untouched.
//
// RequestCancel/IsCancelled never block and never allocate. A moved-from token
// has no state: RequestCancel is a no-op and IsCancelled reports false.
class CancellationToken
{
public:
    // Independent root state (allocates; may throw bad_alloc).
    CancellationToken() : state_(std::make_shared<State>()) {}

    CancellationToken(const CancellationToken &) noexcept = default;
    CancellationToken &operator=(const CancellationToken &) noexcept = default;
    // shared_ptr's move leaves the source empty; make that sentinel explicit
    // with exchange instead of relying on defaulted member move semantics.
    CancellationToken(CancellationToken &&other) noexcept
        : state_(std::exchange(other.state_, nullptr))
    {
    }
    CancellationToken &operator=(CancellationToken &&other) noexcept
    {
        if (this != &other)
            state_ = std::exchange(other.state_, nullptr);
        return *this;
    }
    ~CancellationToken() = default;

    void RequestCancel() noexcept STRICT_NONBLOCKING STRICT_NONALLOCATING
    {
        if (state_)
            state_->cancelled.store(true, std::memory_order_relaxed);
    }

    // Checks this token and its ancestors (task token depth 1, root depth 0).
    [[nodiscard]] bool IsCancelled() const noexcept STRICT_NONBLOCKING
        STRICT_NONALLOCATING
    {
        const State *state = state_.get();
        while (state != nullptr)
        {
            if (state->cancelled.load(std::memory_order_relaxed))
                return true;
            state = state->parent.get();
        }
        return false;
    }

private:
    struct State
    {
        std::atomic<bool> cancelled{false};
        std::shared_ptr<State> parent; // empty for roots; executor root for tasks
    };

    explicit CancellationToken(std::shared_ptr<State> state) noexcept
        : state_(std::move(state))
    {
    }

    // Internal: a child token whose parent is `parent`; used by WorkerPool to
    // give each task its own token. Allocates (may throw bad_alloc).
    [[nodiscard]] static CancellationToken Child(const CancellationToken &parent)
    {
        auto state = std::make_shared<State>();
        state->parent = parent.state_;
        return CancellationToken(std::move(state));
    }

    std::shared_ptr<State> state_;
    friend class TaskHandle;
    friend class TaskScope;
    friend class WorkerPool;
};

// Lifecycle of one submitted task. Only the worker (or the stop path clearing
// the queue) advances the status; observers load it.
enum class TaskStatus : std::uint8_t
{
    Queued = 0,
    Running = 1,
    Succeeded = 2, // callable returned normally, including cooperative early exit
    Failed = 3,    // callable threw; the exception handler was invoked
    Cancelled = 4, // never started: cancelled before pickup or cleared by stop
};

// Move-only observer/control handle for one submitted task. The destructor
// detaches (never cancels, never waits); shared state keeps the status and
// token observable even after the task and the pool are gone.
//
// There is deliberately no Wait/Join/Get: the game thread must never block on
// a task. Poll Status()/IsDone() or publish completion through an EventSink.
class TaskHandle
{
public:
    TaskHandle() noexcept = default;
    TaskHandle(const TaskHandle &) = delete;
    TaskHandle &operator=(const TaskHandle &) = delete;
    TaskHandle(TaskHandle &&) noexcept = default;
    TaskHandle &operator=(TaskHandle &&) noexcept = default;
    ~TaskHandle() = default; // detach only

    [[nodiscard]] bool Valid() const noexcept { return state_ != nullptr; }
    explicit operator bool() const noexcept { return Valid(); }

    // Precondition: Valid(). Empty handles assert in debug builds and report
    // the safe "no pending work" fallback in release builds.
    [[nodiscard]] TaskStatus Status() const noexcept
    {
        assert(state_ != nullptr);
        if (!state_)
            return TaskStatus::Cancelled;
        return state_->status.load(std::memory_order_acquire);
    }

    // Precondition: Valid().
    [[nodiscard]] bool IsDone() const noexcept
    {
        assert(state_ != nullptr);
        const TaskStatus status = Status();
        return status == TaskStatus::Succeeded || status == TaskStatus::Failed ||
               status == TaskStatus::Cancelled;
    }

    // Precondition: Valid(). Returns the per-task token (child of the
    // executor's root token). An empty handle returns an empty token whose
    // IsCancelled() is false and RequestCancel() is a no-op.
    [[nodiscard]] CancellationToken Token() const noexcept
    {
        assert(state_ != nullptr);
        if (!state_)
            return CancellationToken(std::shared_ptr<CancellationToken::State>{});
        return state_->cancellation;
    }

    // Requests cancellation of this task only (not siblings or the root).
    // Idempotent; a no-op for empty handles and tasks already in a terminal
    // state. A running task must poll its token; it is never preempted.
    void RequestCancel() noexcept
    {
        if (!state_)
            return;
        const TaskStatus status = state_->status.load(std::memory_order_acquire);
        if (status == TaskStatus::Succeeded || status == TaskStatus::Failed ||
            status == TaskStatus::Cancelled)
            return;
        state_->cancellation.RequestCancel();
    }

    // Gives up observation; the task keeps running. No-op on empty handles.
    void Detach() noexcept { state_.reset(); }

private:
    struct State
    {
        explicit State(CancellationToken token) noexcept
            : cancellation(std::move(token))
        {
        }

        std::atomic<TaskStatus> status{TaskStatus::Queued};
        CancellationToken cancellation;
    };

    explicit TaskHandle(std::shared_ptr<State> state) noexcept
        : state_(std::move(state))
    {
    }

    std::shared_ptr<State> state_;
    friend class WorkerPool;
    friend class TaskScope;
};

// Narrow execution port. Domain/application services depend on this, never on
// WorkerPool, std::thread or spdlog's internal thread pool.
//
// Submit never blocks the calling (game) thread and returns a Result:
//   InvalidArgument - "task is empty" (nothing is enqueued)
//   Conflict        - "worker queue is full" (backpressure; retry or drop)
//   Cancelled       - "worker pool is stopping" (permanent shutdown)
//   Internal        - "task allocation failed" (nothing is enqueued)
// On success the returned handle starts in TaskStatus::Queued. Error paths
// destroy `task` before returning and leave the queue unchanged.
//
// Lifetime rule: a task runs on a worker and may outlive the Submit call.
// Own what you capture by value (value copies / shared_ptr / dedicated state
// object) or prove the captured object outlives Join(). Never capture local
// stack references or short-lived `this`; destroy captured objects only after
// RequestStop()+Join() (or after the pool itself). Workers must not call
// SourceMod/engine/runtime APIs; publish results through an EventSink,
// atomics or a queue drained on the game thread.
class TaskExecutor
{
public:
    using Task = std::function<void(CancellationToken &)>;

    virtual ~TaskExecutor() = default;

    [[nodiscard]] virtual Result<TaskHandle> Submit(
        Task task STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;
    virtual void RequestStop() noexcept = 0;
    virtual void Join() noexcept = 0;
};

// Non-owning RAII group of TaskHandles for structured cancellation. The
// destructor only requests cancellation for every handle still held; it never
// waits and never joins. Callers observe completion via TaskHandle::Status()
// or events. CancelAll() does not close the scope: new Submit/Adopt calls are
// still accepted afterwards.
class TaskScope
{
public:
    TaskScope() noexcept = default;
    TaskScope(const TaskScope &) = delete;
    TaskScope &operator=(const TaskScope &) = delete;
    TaskScope(TaskScope &&) = delete;
    TaskScope &operator=(TaskScope &&) = delete;
    ~TaskScope() noexcept { CancelAll(); }

    // Submits through `executor` and keeps a handle in the scope; the returned
    // handle shares state so the caller can still observe completion. If
    // storing the handle fails (allocation), the task is cancelled immediately
    // and Internal is returned instead of leaking an unowned running task.
    [[nodiscard]] Result<TaskHandle> Submit(
        TaskExecutor &executor,
        TaskExecutor::Task task STRICT_LIFETIME_CAPTURE_BY_THIS)
    {
        Result<TaskHandle> submitted = executor.Submit(std::move(task));
        if (!submitted.has_value())
            return Fail(std::move(submitted.error()));
        try
        {
            handles_.reserve(handles_.size() + 1);
        }
        catch (...)
        {
            submitted->RequestCancel();
            return Fail(ErrorKind::Internal, "task scope allocation failed");
        }
        TaskHandle stored(submitted->state_); // share state; no allocation
        handles_.push_back(std::move(stored));
        return submitted;
    }

    // Takes ownership of an external handle. Empty handles are rejected with
    // InvalidArgument. On allocation failure the handle is cancelled and
    // Internal is returned.
    [[nodiscard]] Result<void> Adopt(TaskHandle handle)
    {
        if (!handle.Valid())
            return Fail(ErrorKind::InvalidArgument, "task handle is empty");
        try
        {
            handles_.reserve(handles_.size() + 1);
        }
        catch (...)
        {
            handle.RequestCancel();
            return Fail(ErrorKind::Internal, "task scope allocation failed");
        }
        handles_.push_back(std::move(handle));
        return {};
    }

    // Requests cancellation for every handle currently held. Idempotent and
    // non-blocking; handles stay in the scope so Size() does not change.
    void CancelAll() noexcept
    {
        for (TaskHandle &handle : handles_)
            handle.RequestCancel();
    }

    [[nodiscard]] std::size_t Size() const noexcept { return handles_.size(); }

    // Drops observation of all handles without cancelling or waiting.
    void Clear() noexcept { handles_.clear(); }

private:
    std::vector<TaskHandle> handles_;
};

} // namespace template_ext
