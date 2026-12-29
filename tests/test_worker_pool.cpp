#include "template_ext/executor.h"
#include "template_ext/worker_pool.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
int g_Failures = 0;

void Check(bool condition, const char *what)
{
    if (!condition)
    {
        std::cerr << "FAIL: " << what << '\n';
        ++g_Failures;
    }
}

template <typename Predicate> bool WaitFor(Predicate ready)
{
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ready())
    {
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// Counts its own destruction so tests can observe when a task's captured
// state is released (queue clear, task completion).
struct DestructionProbe
{
    explicit DestructionProbe(std::atomic<int> &counter) : counter_(&counter) {}
    DestructionProbe(const DestructionProbe &) = delete;
    DestructionProbe &operator=(const DestructionProbe &) = delete;
    ~DestructionProbe() { counter_->fetch_add(1); }
    std::atomic<int> *counter_;
};

// Submits a task that blocks on `cv`/`release`, then records whether its own
// token reported cancellation. The referenced state is declared before the
// pool in each test so it outlives the worker join.
template <typename Pool>
template_ext::Result<template_ext::TaskHandle> SubmitCancelObserver(
    Pool &pool, std::mutex &mutex, std::condition_variable &cv, int &started,
    bool &release, std::atomic<bool> &saw_cancel)
{
    return pool.Submit([&mutex, &cv, &started, &release, &saw_cancel](
                           template_ext::CancellationToken &token) {
        {
            std::lock_guard lock(mutex);
            ++started;
        }
        cv.notify_all();
        std::unique_lock lock(mutex);
        cv.wait(lock, [&release] { return release; });
        saw_cancel.store(token.IsCancelled());
    });
}
} // namespace

int main()
{
    using namespace template_ext;

    // 1. Submit returns an armed handle; Queued -> Running -> Succeeded;
    //    Submit returns without waiting for the running task.
    {
        std::mutex mutex;
        std::condition_variable cv;
        bool blocker_started = false;
        bool release_blocker = false;
        bool second_started = false;
        bool release_second = false;
        WorkerPool pool(1, 8);
        Check(pool.ThreadCount() == 1, "pool creates the requested worker");

        auto first = pool.Submit([&](CancellationToken &) {
            {
                std::lock_guard lock(mutex);
                blocker_started = true;
            }
            cv.notify_all();
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return release_blocker; });
        });
        Check(first.has_value() && first->Valid(),
              "Submit returns an armed handle");
        Check(first.has_value() && !first->IsDone(),
              "new handle is not done before the task completes");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return blocker_started; }),
                  "first task starts running");
        }
        const auto submit_begin = std::chrono::steady_clock::now();
        auto second = pool.Submit([&](CancellationToken &) {
            {
                std::lock_guard lock(mutex);
                second_started = true;
            }
            cv.notify_all();
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return release_second; });
        });
        const auto submit_elapsed =
            std::chrono::steady_clock::now() - submit_begin;
        Check(second.has_value() && second->Valid(),
              "second Submit returns an armed handle");
        Check(second.has_value() && second->Status() == TaskStatus::Queued,
              "queued task is TaskStatus::Queued");
        Check(second.has_value() && !second->IsDone(),
              "queued task is not done");
        Check(submit_elapsed < std::chrono::seconds(1),
              "Submit does not wait for a running task");
        {
            std::lock_guard lock(mutex);
            release_blocker = true;
        }
        cv.notify_all();
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return second_started; }),
                  "second task starts after the first");
        }
        Check(second.has_value() && second->Status() == TaskStatus::Running,
              "running task is TaskStatus::Running");
        {
            std::lock_guard lock(mutex);
            release_second = true;
        }
        cv.notify_all();
        Check(second.has_value() && WaitFor([&] { return second->IsDone(); }),
              "second task completes");
        Check(second.has_value() && second->Status() == TaskStatus::Succeeded,
              "completed task is TaskStatus::Succeeded");
        Check(first.has_value() && WaitFor([&] { return first->IsDone(); }),
              "first task completes");
        Check(first.has_value() && first->Status() == TaskStatus::Succeeded,
              "first task is TaskStatus::Succeeded");
    }

    // 2. Submit error contract: InvalidArgument / Conflict / Cancelled, with
    //    no queue mutation and no callable execution on error.
    {
        std::mutex mutex;
        std::condition_variable cv;
        bool started = false;
        bool release = false;
        WorkerPool pool(1, 1);

        auto empty = pool.Submit(TaskExecutor::Task{});
        Check(!empty.has_value() &&
                  empty.error().kind == ErrorKind::InvalidArgument &&
                  empty.error().message == "task is empty",
              "empty task is InvalidArgument with the documented message");
        Check(pool.QueueSize() == 0,
              "rejected empty task does not enter the queue");

        TaskScope scope;
        auto scoped_empty = scope.Submit(pool, TaskExecutor::Task{});
        Check(!scoped_empty.has_value() &&
                  scoped_empty.error().kind == ErrorKind::InvalidArgument &&
                  scope.Size() == 0,
              "TaskScope::Submit propagates rejection without storing a handle");

        auto running = pool.Submit([&](CancellationToken &) {
            {
                std::lock_guard lock(mutex);
                started = true;
            }
            cv.notify_all();
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return release; });
        });
        Check(running.has_value(), "blocking task accepted");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return started; }),
                  "blocking task occupies the only worker");
        }
        auto queued = pool.Submit([](CancellationToken &) {});
        Check(queued.has_value(), "second task fills the queue");
        int rejected_calls = 0;
        auto rejected = pool.Submit([&rejected_calls](CancellationToken &) {
            ++rejected_calls;
        });
        Check(!rejected.has_value() &&
                  rejected.error().kind == ErrorKind::Conflict &&
                  rejected.error().message == "worker queue is full",
              "full queue is Conflict with the documented message");
        Check(pool.QueueSize() == 1, "Conflict leaves the queue unchanged");
        {
            std::lock_guard lock(mutex);
            release = true;
        }
        cv.notify_all();
        Check(queued.has_value() && WaitFor([&] { return queued->IsDone(); }),
              "queued task still completes after a rejected Submit");
        Check(WaitFor([&] { return pool.QueueSize() == 0; }),
              "queue drains after completion");
        Check(rejected_calls == 0, "rejected task never runs");

        pool.RequestStop();
        auto after_stop = pool.Submit([](CancellationToken &) {});
        Check(!after_stop.has_value() &&
                  after_stop.error().kind == ErrorKind::Cancelled &&
                  after_stop.error().message == "worker pool is stopping",
              "Submit after stop is Cancelled with the documented message");
        pool.Join();
    }

    // 3. Per-task tokens: cancelling one task does not affect its sibling or
    //    the root; RequestStop propagates through the parent chain.
    {
        std::mutex mutex;
        std::condition_variable cv;
        int started = 0;
        bool release = false;
        std::atomic<bool> a_saw_cancel{false};
        std::atomic<bool> b_saw_cancel{false};
        WorkerPool pool(2, 8);

        auto a = SubmitCancelObserver(pool, mutex, cv, started, release,
                                      a_saw_cancel);
        auto b = SubmitCancelObserver(pool, mutex, cv, started, release,
                                      b_saw_cancel);
        Check(a.has_value() && b.has_value(),
              "both cancellation test tasks accepted");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return started == 2; }),
                  "both tasks run concurrently");
        }
        a->RequestCancel();
        Check(a->Token().IsCancelled(),
              "cancelled task token reports cancellation");
        Check(!b->Token().IsCancelled(), "sibling task token is unaffected");
        Check(!pool.Token().IsCancelled(),
              "root token is unaffected by a task cancel");
        {
            std::lock_guard lock(mutex);
            release = true;
            Check(release, "cancel observer release is published under the lock");
        }
        cv.notify_all();
        Check(a.has_value() && WaitFor([&] { return a->IsDone(); }) &&
                  b.has_value() && WaitFor([&] { return b->IsDone(); }),
              "both cancellation test tasks finish");
        Check(a_saw_cancel.load(), "cancelled task observes its own token");
        Check(!b_saw_cancel.load(),
              "sibling task does not observe the other task's cancel");
        Check(a->Status() == TaskStatus::Succeeded &&
                  b->Status() == TaskStatus::Succeeded,
              "running task that returns after observing cancel is Succeeded");

        // A copied token shares state with the handle's token.
        CancellationToken copy = b->Token();
        copy.RequestCancel();
        Check(b->Token().IsCancelled(), "token copy shares cancellation state");
        Check(a->Token().IsCancelled(),
              "cancelled task token keeps its own cancellation state");

        // Second phase: root cancellation propagates to every task token.
        {
            std::mutex stop_mutex;
            std::condition_variable stop_cv;
            int stop_started = 0;
            bool stop_release = false;
            std::atomic<bool> c_saw_cancel{false};
            std::atomic<bool> d_saw_cancel{false};
            WorkerPool stop_pool(2, 8);
            auto c = SubmitCancelObserver(stop_pool, stop_mutex, stop_cv,
                                          stop_started, stop_release,
                                          c_saw_cancel);
            auto d = SubmitCancelObserver(stop_pool, stop_mutex, stop_cv,
                                          stop_started, stop_release,
                                          d_saw_cancel);
            Check(c.has_value() && d.has_value(),
                  "root-cancel test tasks accepted");
            {
                std::unique_lock lock(stop_mutex);
                Check(stop_cv.wait_for(lock, std::chrono::seconds(5),
                                       [&] { return stop_started == 2; }),
                      "root-cancel test tasks run concurrently");
            }
            Check(!stop_pool.Token().IsCancelled(), "root token starts active");
            stop_pool.RequestStop();
            Check(stop_pool.Token().IsCancelled(),
                  "RequestStop cancels the root token");
            Check(c->Token().IsCancelled() && d->Token().IsCancelled(),
                  "root cancellation propagates to every task token");
            {
                std::lock_guard lock(stop_mutex);
                stop_release = true;
                Check(stop_release, "root-cancel observer release is published under the lock");
            }
            stop_cv.notify_all();
            Check(WaitFor([&] { return c->IsDone() && d->IsDone(); }),
                  "tasks observing root cancellation complete");
            Check(c_saw_cancel.load() && d_saw_cancel.load(),
                  "running tasks observe root cancellation through the parent chain");
            Check(c->Status() == TaskStatus::Succeeded &&
                      d->Status() == TaskStatus::Succeeded,
                  "tasks cancelled through the root still report Succeeded on return");
            stop_pool.Join();
        }
    }

    // 4. Cancel while queued -> Cancelled without running; cancel while running
    //    -> no preemption, normal return -> Succeeded.
    {
        std::mutex mutex;
        std::condition_variable cv;
        bool started = false;
        bool release = false;
        bool running_started = false;
        bool running_release = false;
        std::atomic<int> queued_ran{0};
        std::atomic<bool> running_saw_cancel{false};
        WorkerPool pool(1, 8);

        auto blocker = pool.Submit([&](CancellationToken &) {
            {
                std::lock_guard lock(mutex);
                started = true;
            }
            cv.notify_all();
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return release; });
        });
        Check(blocker.has_value(), "blocker accepted");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return started; }),
                  "blocker occupies the worker");
        }
        auto queued = pool.Submit([&queued_ran](CancellationToken &) {
            queued_ran.fetch_add(1);
        });
        Check(queued.has_value() && queued->Status() == TaskStatus::Queued,
              "second task queued behind the blocker");
        queued->RequestCancel();
        Check(queued->Status() == TaskStatus::Queued && !queued->IsDone(),
              "queued cancel does not fabricate a terminal status");
        queued->RequestCancel(); // idempotent
        {
            std::lock_guard lock(mutex);
            release = true;
        }
        cv.notify_all();
        Check(WaitFor([&] { return queued->IsDone(); }),
              "cancelled queued task reaches a terminal state");
        Check(queued->Status() == TaskStatus::Cancelled,
              "queued task cancelled before pickup ends Cancelled");
        Check(queued_ran.load() == 0, "cancelled queued callable never ran");
        Check(WaitFor([&] { return blocker->IsDone(); }) &&
                  blocker->Status() == TaskStatus::Succeeded,
              "blocker completes normally");

        {
            std::lock_guard lock(mutex);
            started = false;
        }
        auto running = pool.Submit([&](CancellationToken &token) {
            {
                std::lock_guard lock(mutex);
                running_started = true;
            }
            cv.notify_all();
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return running_release; });
            running_saw_cancel.store(token.IsCancelled());
        });
        Check(running.has_value(), "running-cancel task accepted");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return running_started; }),
                  "running-cancel task starts");
        }
        running->RequestCancel();
        Check(running->Status() == TaskStatus::Running,
              "RequestCancel does not preempt a running task");
        {
            std::lock_guard lock(mutex);
            running_release = true;
        }
        cv.notify_all();
        Check(WaitFor([&] { return running->IsDone(); }),
              "running task returns after cancellation");
        Check(running->Status() == TaskStatus::Succeeded,
              "running task that returns normally is Succeeded");
        Check(running_saw_cancel.load(),
              "running task observes its cancellation request");

        // RequestCancel after a terminal state is a no-op.
        auto completed = pool.Submit([](CancellationToken &) {});
        Check(completed.has_value(), "completed task accepted");
        Check(WaitFor([&] { return completed->IsDone(); }),
              "completed task finishes");
        completed->RequestCancel();
        Check(completed->Status() == TaskStatus::Succeeded &&
                  !completed->Token().IsCancelled(),
              "RequestCancel on a Succeeded handle is a no-op");
    }

    // 5. RequestStop clears the queue, marks queued handles Cancelled,
    //    releases their captures immediately, and Join waits for the running
    //    task without preempting it.
    {
        std::mutex mutex;
        std::condition_variable cv;
        bool started = false;
        bool release = false;
        std::atomic<int> queued_probe_destroyed{0};
        std::atomic<int> running_probe_destroyed{0};
        std::optional<TaskHandle> queued;
        WorkerPool pool(1, 8);

        auto blocker = pool.Submit(
            [&, probe = std::make_shared<DestructionProbe>(
                    running_probe_destroyed)](CancellationToken &) {
                (void)probe;
                {
                    std::lock_guard lock(mutex);
                    started = true;
                }
                cv.notify_all();
                std::unique_lock lock(mutex);
                cv.wait(lock, [&] { return release; });
            });
        Check(blocker.has_value(), "blocking capture task accepted");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return started; }),
                  "blocking capture task starts");
        }
        {
            auto probe =
                std::make_shared<DestructionProbe>(queued_probe_destroyed);
            auto submitted = pool.Submit(
                [probe = std::move(probe)](CancellationToken &) {});
            Check(submitted.has_value(), "queued probe task accepted");
            if (submitted)
                queued = std::move(*submitted);
        }
        Check(queued_probe_destroyed.load() == 0,
              "queued callable capture is alive before stop");
        Check(queued.has_value() && queued->Status() == TaskStatus::Queued,
              "probe task is queued");
        pool.RequestStop();
        Check(queued_probe_destroyed.load() == 1,
              "RequestStop destroys cleared queued captures");
        Check(queued.has_value() && queued->Status() == TaskStatus::Cancelled &&
                  queued->IsDone(),
              "cleared queued handle is Cancelled");
        Check(queued.has_value() && queued->Token().IsCancelled(),
              "cleared task token observes root cancellation");
        Check(pool.QueueSize() == 0, "RequestStop empties the queue");
        Check(blocker.has_value() && blocker->Status() == TaskStatus::Running &&
                  !blocker->IsDone(),
              "running task is not preempted by RequestStop");
        Check(running_probe_destroyed.load() == 0,
              "running task capture stays alive until the task returns");
        {
            std::lock_guard lock(mutex);
            release = true;
        }
        cv.notify_all();
        pool.Join();
        Check(blocker.has_value() && blocker->IsDone() &&
                  blocker->Status() == TaskStatus::Succeeded,
              "Join waits for the running task to finish");
        Check(running_probe_destroyed.load() == 1,
              "running task capture is released after completion");
        pool.Shutdown(); // idempotent after Join
    }

    // 6. Exception -> Failed + handler message; the worker survives; a
    //    non-std exception reports "unknown exception"; a throwing handler is
    //    swallowed.
    {
        std::mutex mutex;
        std::condition_variable cv;
        std::vector<std::string> errors;
        std::atomic<bool> after_throw{false};
        std::atomic<bool> handler_survived{false};
        WorkerPool pool(1, 8, [&](std::string_view message) {
            {
                std::lock_guard lock(mutex);
                errors.emplace_back(message);
            }
            cv.notify_all();
        });

        auto throwing = pool.Submit([](CancellationToken &) {
            throw std::runtime_error("boom");
        });
        Check(throwing.has_value(), "throwing task accepted");
        auto follow_up = pool.Submit([&after_throw](CancellationToken &) {
            after_throw.store(true);
        });
        Check(follow_up.has_value(), "task after the throwing one accepted");
        Check(WaitFor([&after_throw] { return after_throw.load(); }),
              "worker survives a task exception");
        Check(WaitFor([&] { return throwing->IsDone(); }),
              "throwing task reaches a terminal state");
        Check(throwing->Status() == TaskStatus::Failed,
              "throwing task handle is Failed");
        Check(WaitFor([&] { return follow_up->IsDone(); }) &&
                  follow_up->Status() == TaskStatus::Succeeded,
              "follow-up task Succeeded");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&errors] { return !errors.empty(); }),
                  "exception handler receives the failure");
            Check(!errors.empty() && errors.front() == "boom",
                  "exception message reaches the handler");
        }

        auto unknown = pool.Submit([](CancellationToken &) { throw 42; });
        Check(unknown.has_value(), "non-std throwing task accepted");
        Check(WaitFor([&] { return unknown->IsDone(); }),
              "non-std throwing task reaches a terminal state");
        Check(unknown->Status() == TaskStatus::Failed,
              "non-std exception is Failed");
        Check(WaitFor([&] {
                  std::lock_guard lock(mutex);
                  return errors.size() >= 2;
              }),
              "handler receives the generic message");
        {
            std::lock_guard lock(mutex);
            Check(errors.size() >= 2 && errors[1] == "unknown exception",
                  "non-std exception is reported as unknown exception");
        }

        WorkerPool fragile(1, 4, [](std::string_view) {
            throw std::runtime_error("handler failure");
        });
        auto fragile_throw = fragile.Submit([](CancellationToken &) {
            throw std::runtime_error("task failure");
        });
        auto fragile_after = fragile.Submit([&handler_survived](CancellationToken &) {
            handler_survived.store(true);
        });
        Check(fragile_throw.has_value() && fragile_after.has_value(),
              "tasks for a throwing handler accepted");
        Check(WaitFor([&handler_survived] { return handler_survived.load(); }),
              "worker survives a throwing exception handler");
        Check(WaitFor([&] { return fragile_throw->IsDone(); }) &&
                  fragile_throw->Status() == TaskStatus::Failed,
              "task with throwing handler is still Failed");
        fragile.Shutdown();
    }

    // 7. TaskScope: destructor requests cancellation without waiting; Clear
    //    does not cancel; Adopt rejects empty handles; Size tracks ownership;
    //    CancelAll cancels without closing the scope.
    {
        std::mutex mutex;
        std::condition_variable cv;
        bool started = false;
        bool task_exited = false;
        std::atomic<int> probe_destroyed{0};
        TaskHandle observed;
        WorkerPool pool(1, 8);

        std::optional<TaskScope> scope;
        scope.emplace();
        auto submitted = scope->Submit(
            pool, [&, probe = std::make_shared<DestructionProbe>(
                        probe_destroyed)](CancellationToken &token) {
                (void)probe;
                {
                    std::lock_guard lock(mutex);
                    started = true;
                }
                cv.notify_all();
                while (!token.IsCancelled())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                {
                    std::lock_guard lock(mutex);
                    task_exited = true;
                }
                cv.notify_all();
            });
        Check(submitted.has_value() && submitted->Valid(),
              "TaskScope::Submit returns an armed handle");
        if (submitted)
            observed = std::move(*submitted);
        Check(scope->Size() == 1, "TaskScope Size grows after Submit");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&] { return started; }),
                  "scope task starts");
        }
        const auto scope_begin = std::chrono::steady_clock::now();
        scope.reset(); // destructor requests cancel; does not wait
        const auto scope_elapsed =
            std::chrono::steady_clock::now() - scope_begin;
        Check(scope_elapsed < std::chrono::milliseconds(500),
              "TaskScope destructor does not wait for the task");
        Check(WaitFor([&] {
                  std::lock_guard lock(mutex);
                  return task_exited;
              }),
              "scope task observes cancellation and exits");
        Check(observed.Valid() && WaitFor([&] { return observed.IsDone(); }),
              "observed handle still tracks the task after scope destruction");
        Check(observed.Status() == TaskStatus::Succeeded,
              "task cancelled by TaskScope exits normally as Succeeded");
        Check(WaitFor([&] { return probe_destroyed.load() == 1; }),
              "capture released after the cancelled task returns");

        // Clear() drops observation without cancelling.
        {
            std::mutex clear_mutex;
            std::condition_variable clear_cv;
            bool clear_started = false;
            bool clear_release = false;
            std::atomic<bool> clear_saw_cancel{false};
            WorkerPool clear_pool(1, 8);
            TaskScope clear_scope;
            auto empty_adopt = clear_scope.Adopt(TaskHandle{});
            Check(!empty_adopt.has_value() &&
                      empty_adopt.error().kind == ErrorKind::InvalidArgument,
                  "Adopt rejects an empty handle with InvalidArgument");
            Check(clear_scope.Size() == 0, "rejected empty handle is not stored");
            auto clear_submitted = clear_scope.Submit(
                clear_pool, [&](CancellationToken &token) {
                    {
                        std::lock_guard lock(clear_mutex);
                        clear_started = true;
                    }
                    clear_cv.notify_all();
                    std::unique_lock lock(clear_mutex);
                    clear_cv.wait(lock, [&] { return clear_release; });
                    clear_saw_cancel.store(token.IsCancelled());
                });
            Check(clear_submitted.has_value() && clear_submitted->Valid(),
                  "scope Submit through a second scope works");
            Check(clear_scope.Size() == 1, "second scope tracks its handle");
            {
                std::unique_lock lock(clear_mutex);
                Check(clear_cv.wait_for(lock, std::chrono::seconds(5),
                                        [&] { return clear_started; }),
                      "clear-test task starts");
            }
            clear_scope.Clear();
            Check(clear_scope.Size() == 0, "Clear drops handles");
            {
                std::lock_guard lock(clear_mutex);
                clear_release = true;
            }
            clear_cv.notify_all();
            Check(clear_submitted.has_value() &&
                      WaitFor([&] { return clear_submitted->IsDone(); }),
                  "task still completes after Clear");
            Check(clear_submitted->Status() == TaskStatus::Succeeded &&
                      !clear_saw_cancel.load(),
                  "Clear does not cancel the task");

            // Adopt a valid handle and cancel it through the scope; the scope
            // stays usable for new submissions afterwards.
            std::atomic<bool> adopt_started{false};
            std::atomic<bool> adopted_saw_cancel{false};
            auto adopt_task = clear_pool.Submit([&](CancellationToken &token) {
                adopt_started.store(true);
                while (!token.IsCancelled())
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                adopted_saw_cancel.store(true);
            });
            Check(adopt_task.has_value(), "adoptable task accepted");
            TaskHandle adopt_handle = std::move(*adopt_task);
            auto adopted = clear_scope.Adopt(std::move(adopt_handle));
            Check(adopted.has_value() && clear_scope.Size() == 1,
                  "Adopt takes a valid handle into the scope");
            Check(WaitFor([&] { return adopt_started.load(); }),
                  "adopted task starts before CancelAll");
            clear_scope.CancelAll();
            Check(clear_scope.Size() == 1,
                  "CancelAll keeps handles in the scope");
            Check(WaitFor([&] { return adopted_saw_cancel.load(); }),
                  "CancelAll cancels the adopted task");
            auto after_cancel = clear_scope.Submit(
                clear_pool, [](CancellationToken &) {});
            Check(after_cancel.has_value() && clear_scope.Size() == 2,
                  "scope accepts new submissions after CancelAll");
            clear_scope.Clear();
            Check(clear_scope.Size() == 0, "second Clear empties the scope");
        }
    }

    // 8. Handles outlive the pool; Detach lets the task continue; moves empty
    //    the source handle.
    {
        std::optional<TaskHandle> late_running;
        std::optional<TaskHandle> late_cancelled;
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool started = false;
            bool release = false;
            WorkerPool pool(1, 8);
            auto blocker = pool.Submit([&](CancellationToken &) {
                {
                    std::lock_guard lock(mutex);
                    started = true;
                }
                cv.notify_all();
                std::unique_lock lock(mutex);
                cv.wait(lock, [&] { return release; });
            });
            Check(blocker.has_value(), "late-handle blocker accepted");
            {
                std::unique_lock lock(mutex);
                Check(cv.wait_for(lock, std::chrono::seconds(5),
                                  [&] { return started; }),
                      "late-handle blocker starts");
            }
            auto queued = pool.Submit([](CancellationToken &) {});
            Check(queued.has_value(), "late-handle queued task accepted");
            late_running = std::move(*blocker);
            late_cancelled = std::move(*queued);
            Check(late_running->Valid() && late_cancelled->Valid() &&
                      late_running->Status() == TaskStatus::Running &&
                      late_cancelled->Status() == TaskStatus::Queued,
                  "handles moved out of Result report their live states");
            pool.RequestStop();
            {
                std::lock_guard lock(mutex);
                release = true;
            }
            cv.notify_all();
            pool.Join();
            Check(WaitFor([&] { return late_running->IsDone(); }) &&
                      late_running->Status() == TaskStatus::Succeeded,
                  "running task completes before pool destruction");
        }
        Check(late_running.has_value() && late_running->Valid() &&
                  late_running->Status() == TaskStatus::Succeeded,
              "handle remains readable after its pool is destroyed");
        Check(late_running.has_value() && late_running->Token().IsCancelled(),
              "task token observes root stop after pool destruction");
        Check(late_cancelled.has_value() &&
                  late_cancelled->Status() == TaskStatus::Cancelled &&
                  late_cancelled->IsDone(),
              "cancelled queued status remains readable after pool destruction");
        Check(late_cancelled.has_value() &&
                  late_cancelled->Token().IsCancelled(),
              "cancelled token reports cancellation after pool destruction");

        // Detach: no cancel, no wait; the task keeps running and completes.
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool started = false;
            bool release = false;
            std::atomic<bool> finished{false};
            std::atomic<bool> saw_cancel{false};
            WorkerPool pool(1, 8);
            auto handle = pool.Submit([&](CancellationToken &token) {
                {
                    std::lock_guard lock(mutex);
                    started = true;
                }
                cv.notify_all();
                std::unique_lock lock(mutex);
                cv.wait(lock, [&] { return release; });
                saw_cancel.store(token.IsCancelled());
                finished.store(true);
            });
            Check(handle.has_value() && handle->Valid(), "detach task accepted");
            {
                std::unique_lock lock(mutex);
                Check(cv.wait_for(lock, std::chrono::seconds(5),
                                  [&] { return started; }),
                      "detach task starts");
            }
            handle->Detach();
            Check(!handle->Valid(), "Detach empties the handle");
            Check(handle->Valid() == false, "detached handle stays invalid");
            {
                std::lock_guard lock(mutex);
                release = true;
            }
            cv.notify_all();
            Check(WaitFor([&] { return finished.load(); }),
                  "detached task continues to completion");
            Check(!saw_cancel.load(), "Detach does not cancel the task");
        }

        // Move construction/assignment empties the source; no-ops on the
        // moved-from handle are safe.
        {
            std::mutex mutex;
            std::condition_variable cv;
            bool started = false;
            bool release = false;
            WorkerPool pool(1, 8);
            auto first = pool.Submit([&](CancellationToken &) {
                std::unique_lock lock(mutex);
                started = true;
                cv.notify_all();
                cv.wait(lock, [&] { return release; });
            });
            Check(first.has_value(), "move-test task accepted");
            // Deliberate moved-from assertions query the moved-from member of
            // a holder object; the move source is a holder member.
            struct HandleHolder
            {
                TaskHandle handle;
            };
            HandleHolder moved_holder{std::move(*first)};
            Check(!first->Valid(),
                  "move construction empties the source handle");
            Check(moved_holder.handle.Valid(), "move construction arms the target handle");
            {
                std::unique_lock lock(mutex);
                Check(cv.wait_for(lock, std::chrono::seconds(5),
                                  [&] { return started; }),
                      "move-test task starts running");
            }
            moved_holder.handle.RequestCancel();
            {
                std::lock_guard lock(mutex);
                release = true;
            }
            cv.notify_all();
            Check(WaitFor([&] { return moved_holder.handle.IsDone(); }) &&
                      moved_holder.handle.Status() == TaskStatus::Succeeded,
                  "moved handle tracks the task to Succeeded");
            TaskHandle assigned;
            assigned = std::move(moved_holder.handle);
            Check(!moved_holder.handle.Valid() && assigned.Valid(),
                  "move assignment transfers the handle");
            moved_holder.handle.RequestCancel(); // no-op on the moved-from handle
            moved_holder.handle.Detach();
            Check(!moved_holder.handle.Valid(), "moved-from handle no-ops safely");
            Check(assigned.Status() == TaskStatus::Succeeded,
                  "move-assigned handle keeps the terminal status");
        }
    }

    // 9/10. CancellationToken basics migrated from contracts plus baseline
    //       pool behaviour: requested thread count, completion, queue
    //       capacity, root token, idempotent Join/Shutdown.
    {
        CancellationToken root;
        Check(!root.IsCancelled(), "root token starts active");
        struct TokenHolder
        {
            CancellationToken token;
        };
        TokenHolder copy_holder{root};
        copy_holder.token.RequestCancel();
        Check(root.IsCancelled() && copy_holder.token.IsCancelled(),
              "root token copies share cancellation");
        CancellationToken moved(std::move(copy_holder.token));
        Check(moved.IsCancelled() && !copy_holder.token.IsCancelled(),
              "moved-from token is empty and safe to query");
        copy_holder.token.RequestCancel();
        Check(!copy_holder.token.IsCancelled() && moved.IsCancelled(),
              "moved-from token ignores RequestCancel");

        std::atomic<int> completed{0};
        WorkerPool pool(2, 16);
        Check(pool.ThreadCount() == 2, "pool creates requested workers");
        Check(!pool.Token().IsCancelled(), "pool root token starts active");
        for (int i = 0; i < 8; ++i)
        {
            auto submitted =
                pool.Submit([&completed](CancellationToken &) { ++completed; });
            Check(submitted.has_value(), "submit while running succeeds");
        }
        Check(WaitFor([&completed] { return completed.load() == 8; }),
              "all submitted tasks complete");
        Check(WaitFor([&pool] { return pool.QueueSize() == 0; }),
              "completed queue is empty");
        CancellationToken root_copy = pool.Token();
        pool.RequestStop();
        Check(root_copy.IsCancelled() && pool.Token().IsCancelled(),
              "RequestStop cancels the root token and its copies");
        auto after_stop = pool.Submit([](CancellationToken &) {});
        Check(!after_stop.has_value() &&
                  after_stop.error().kind == ErrorKind::Cancelled,
              "submit after stop is rejected as Cancelled");
        pool.Join();
        pool.Join(); // second join is a harmless no-op
        pool.Shutdown(); // idempotent as well
        Check(pool.Token().IsCancelled(),
              "root token stays cancelled after shutdown");
    }

    if (g_Failures != 0)
    {
        std::printf("%d failure(s)\n", g_Failures);
        return 1;
    }
    std::printf("worker pool tests passed\n");
    return 0;
}
