#include "template_ext/worker_pool.h"

#include <chrono>
#include <cstdio>
#include <exception>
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
    for (unsigned i = 0; i < count; ++i)
        workers_.emplace_back([this] { Run(); });
}

WorkerPool::~WorkerPool()
{
    RequestStop();
    Join();
}

bool WorkerPool::TrySubmit(Task task)
{
    if (!task)
        return false;
    std::lock_guard lock(mutex_);
    if (stop_.load(std::memory_order_relaxed) || queue_.size() >= capacity_)
        return false;
    queue_.push_back(std::move(task));
    wake_.notify_one();
    return true;
}

void WorkerPool::RequestStop()
{
    {
        std::lock_guard lock(mutex_);
        stop_.store(true, std::memory_order_relaxed);
    }
    token_.RequestCancel();
    wake_.notify_all();
}

void WorkerPool::Join()
{
    for (auto &worker : workers_)
    {
        if (worker.joinable())
            worker.join();
    }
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
    }
}

void WorkerPool::Run()
{
    while (true)
    {
        Task task;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] {
                return stop_.load(std::memory_order_relaxed) ||
                       !queue_.empty();
            });
            if (stop_.load(std::memory_order_relaxed))
                return;
            task = std::move(queue_.front());
            queue_.pop_front();
        }

        if (token_.IsCancelled())
            continue;
        try
        {
            if (task)
                task(token_);
        }
        catch (const std::exception &error)
        {
            ReportException(error.what());
        }
        catch (...)
        {
            ReportException("unknown exception");
        }
    }
}

} // namespace template_ext
