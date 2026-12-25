#include "template_ext/executor.h"
#include "template_ext/worker_pool.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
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
} // namespace

int main()
{
    using namespace template_ext;

    {
        WorkerPool pool(2, 16);
        Check(pool.ThreadCount() == 2, "pool creates requested workers");

        std::atomic<int> completed{0};
        for (int i = 1; i <= 8; ++i)
        {
            Check(pool.Submit(
                      [&completed](CancellationToken &) { ++completed; }),
                  "submit while running succeeds");
        }
        Check(WaitFor([&completed] { return completed.load() == 8; }),
              "all submitted tasks complete");
        Check(pool.QueueSize() == 0, "completed queue is empty");
    }

    {
        WorkerPool pool(1, 1);
        Check(!pool.Submit({}), "empty task is rejected");

        std::mutex mutex;
        std::condition_variable cv;
        bool started = false;
        bool release = false;
        std::atomic<bool> queued_ran{false};

        Check(pool.Submit([&](CancellationToken &) {
                  {
                      std::lock_guard lock(mutex);
                      started = true;
                  }
                  cv.notify_all();
                  std::unique_lock lock(mutex);
                  cv.wait(lock, [&release] { return release; });
              }),
              "first task accepted");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&started] { return started; }),
                  "first task starts");
        }
        Check(pool.Submit([&queued_ran](CancellationToken &) {
                  queued_ran.store(true);
              }),
              "second task fills the queue");
        Check(!pool.Submit([](CancellationToken &) {}),
              "queue capacity is enforced without blocking");
        {
            std::lock_guard lock(mutex);
            release = true;
        }
        cv.notify_all();
        Check(WaitFor([&queued_ran] { return queued_ran.load(); }),
              "queued task runs after the blocking one");
        pool.RequestStop();
        Check(pool.Token().IsCancelled(), "stop cancels the shared token");
        Check(pool.QueueSize() == 0, "stop releases queued tasks");
        Check(!pool.Submit([](CancellationToken &) {}),
              "submit after stop is rejected");
        pool.Join();
        pool.Join(); // second join is a harmless no-op
        pool.Shutdown(); // idempotent as well
    }

    {
        std::mutex mutex;
        std::condition_variable cv;
        std::vector<std::string> errors;
        std::atomic<bool> after_throw{false};
        WorkerPool pool(1, 8, [&](std::string_view message) {
            {
                std::lock_guard lock(mutex);
                errors.emplace_back(message);
            }
            cv.notify_all();
        });
        Check(pool.Submit([](CancellationToken &) {
                  throw std::runtime_error("boom");
              }),
              "throwing task is accepted");
        Check(pool.Submit([&after_throw](CancellationToken &) {
                  after_throw.store(true);
              }),
              "task after the throwing one is accepted");
        Check(WaitFor([&after_throw] { return after_throw.load(); }),
              "worker survives a task exception");
        {
            std::unique_lock lock(mutex);
            Check(cv.wait_for(lock, std::chrono::seconds(5),
                              [&errors] { return !errors.empty(); }),
                  "exception handler receives the failure");
            Check(!errors.empty() && errors.front() == "boom",
                  "exception message reaches the handler");
        }
        pool.RequestStop();
        pool.Join();
    }

    if (g_Failures != 0)
    {
        std::printf("%d failure(s)\n", g_Failures);
        return 1;
    }
    std::printf("worker pool tests passed\n");
    return 0;
}
