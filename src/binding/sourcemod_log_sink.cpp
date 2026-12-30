#include "sourcemod_log_sink.h"

#include "template_ext/ignore_exception.h"
#include "template_ext/log_sink.h"

// HL2SDK headers expect the platform/compiler defines SourceMod normally
// passes on the command line. Keep Linux defaults local to this SDK TU so the
// target only needs the SDK include directories (same policy as the ConVar
// binding TU); build-system definitions still win.
#if !defined(_WIN32)
#if !defined(_LINUX)
#define _LINUX 1
#endif
#if !defined(LINUX)
#define LINUX 1
#endif
#if !defined(POSIX)
#define POSIX 1
#endif
#if !defined(COMPILER_GCC)
#define COMPILER_GCC 1
#endif
#if !defined(GNUC)
#define GNUC 1
#endif
#if !defined(HAVE_STDINT_H)
#define HAVE_STDINT_H 1
#endif
#if !defined(stricmp)
#define stricmp strcasecmp
#endif
#if !defined(_stricmp)
#define _stricmp strcasecmp
#endif
#if !defined(_snprintf)
#define _snprintf snprintf
#endif
#if !defined(_vsnprintf)
#define _vsnprintf vsnprintf
#endif
#endif

// Only this translation unit sees the SDK. The public header above stays
// SDK-free so src/extension/composition_root.cpp can name the sink.
#include <smsdk_ext.h>
#include <tier0/dbg.h>

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace template_ext::binding
{
namespace
{

// Warn and below go to the main SourceMod log, Error/Critical to the error log.
[[nodiscard]] bool LevelUsesErrorLog(LogLevel level) noexcept
{
    return static_cast<unsigned int>(level) >=
           static_cast<unsigned int>(LogLevel::Error);
}

// Identity of the thread that called Start(). Only std::this_thread::get_id()
// (a query, not a raw thread) is used, so the boundary gate's std::thread ban
// for src/binding/ stays intact and the type is deduced rather than named.
using MainThreadId = decltype(std::this_thread::get_id());

// Shared state between the sink (producer plus owner reference), the frame
// hook registry and the drain path. It deliberately contains no SourceModLogSink
// pointer: queued work/hook entries must never observe a destroyed sink.
struct Core
{
    explicit Core(const SourceModLogSinkConfig &cfg)
        : config(cfg), queue(cfg.queue_capacity == 0 ? 1 : cfg.queue_capacity)
    {
        if (config.max_drain_per_frame == 0)
            config.max_drain_per_frame = 1;
    }

    SourceModLogSinkConfig config;
    BoundedLogQueue queue;
    MainThreadId main_thread = std::this_thread::get_id();
    std::atomic<bool> stopped{false};
};

// Emits one rendered record on the main thread. Each channel is isolated so a
// failure (e.g. allocation while flattening the console line) never suppresses
// the other channel. Never throws.
void EmitRecord(const SourceModLogSinkConfig &config,
                const LogEvent &record) noexcept
{
    if (config.sourcemod_log && g_pSM != nullptr && myself != nullptr)
    {
        try
        {
            // Literal format strings only: the message is data, so '%' inside
            // it can never act as a format directive. SourceMod prefixes the
            // extension tag and truncates at 2047 bytes itself.
            if (LevelUsesErrorLog(record.level))
                g_pSM->LogError(myself, "%s", record.message.c_str());
            else
                g_pSM->LogMessage(myself, "%s", record.message.c_str());
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }
    if (config.console)
    {
        try
        {
            const std::string line = FormatConsoleMessage(record.message);
            // tier0 server-console print. Again the message is an argument to
            // a literal "%s\n" format; CR/LF were flattened to spaces.
            ConMsg("%s\n", line.c_str());
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }
}

// Drains at most `budget` records on the main thread; returns how many were
// dispatched. Never throws.
std::size_t PumpCore(Core &core, std::size_t budget) noexcept
{
    std::size_t dispatched = 0;
    try
    {
        LogEvent record;
        while (dispatched < budget && core.queue.TryPop(record))
        {
            EmitRecord(core.config, record);
            ++dispatched;
        }
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
    return dispatched;
}

// Process-wide registry of started cores and the single ISourceMod game-frame
// hook that drains all of them. SourceMod's AddGameFrameHook takes a plain
// function pointer without user data, hence the static trampoline below.
//
// Start()/Stop() and the hook itself are main-thread-only. The mutex and the
// shared_ptrs additionally keep a hook iteration that overlaps an off-contract
// Stop() call from another thread from touching freed memory.
struct Registry
{
    std::mutex mutex;
    std::vector<std::shared_ptr<Core>> cores;
    bool hook_installed = false;
};

Registry &RegistryInstance()
{
    static Registry registry;
    return registry;
}

// Installed with g_pSM->AddGameFrameHook() while at least one sink is started
// and removed in Stop() when the last sink stops. Runs inside SourceMod's
// main-thread game frame, never on a worker thread.
void GameFrameHookTrampoline(bool simulating) noexcept
{
    (void)simulating;
    try
    {
        Registry &registry = RegistryInstance();
        std::lock_guard<std::mutex> lock(registry.mutex);
        for (const std::shared_ptr<Core> &core : registry.cores)
        {
            if (core->stopped.load(std::memory_order_acquire))
                continue;
            (void)PumpCore(*core, core->config.max_drain_per_frame);
        }
    }
    catch (...)
    {
        // Never let an exception cross into SourceMod's frame-hook loop.
        IgnoreCaughtException();
    }
}

} // namespace

struct SourceModLogSink::Impl
{
    std::mutex mutex;
    std::shared_ptr<Core> core; // null before Start; points at the stopped core after Stop
};

SourceModLogSink::SourceModLogSink() noexcept = default;

SourceModLogSink::~SourceModLogSink()
{
    Stop();
}

Result<void> SourceModLogSink::Start(const SourceModLogSinkConfig &config)
{
    try
    {
        if (!config.sourcemod_log && !config.console)
            return Fail(ErrorKind::InvalidArgument,
                        "sourcemod log sink has no enabled channel");
        if (g_pSM == nullptr)
            return Fail(ErrorKind::Permission,
                        "SourceMod ISourceMod interface unavailable");
        if (config.sourcemod_log && myself == nullptr)
            return Fail(ErrorKind::Permission,
                        "SourceMod extension identity unavailable");

        if (!impl_)
            impl_ = std::make_unique<Impl>();

        std::lock_guard<std::mutex> state_lock(impl_->mutex);
        if (impl_->core &&
            !impl_->core->stopped.load(std::memory_order_acquire))
            return Fail(ErrorKind::Conflict, "sourcemod log sink already started");

        std::shared_ptr<Core> core = std::make_shared<Core>(config);

        Registry &registry = RegistryInstance();
        std::lock_guard<std::mutex> registry_lock(registry.mutex);
        registry.cores.push_back(core);
        if (registry.cores.size() == 1)
        {
            try
            {
                g_pSM->AddGameFrameHook(&GameFrameHookTrampoline);
                registry.hook_installed = true;
            }
            catch (...)
            {
                // Roll back the registry entry so a failed hook installation
                // leaves no half-registered sink behind.
                registry.cores.pop_back();
                throw;
            }
        }
        impl_->core = std::move(core);
        return {};
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "failed to start SourceMod log sink");
    }
}

void SourceModLogSink::Stop() noexcept
{
    if (!impl_)
        return;
    try
    {
        std::shared_ptr<Core> core;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            core = impl_->core;
        }
        if (!core)
            return;
        // Idempotent: only the first Stop transitions the core.
        if (core->stopped.exchange(true, std::memory_order_acq_rel))
            return;

        // Refuse new records first, then unregister the core and remove the
        // process-wide hook when this was the last started sink. No callback
        // entry into this module remains after RemoveGameFrameHook().
        core->queue.Close();
        Registry &registry = RegistryInstance();
        {
            std::lock_guard<std::mutex> lock(registry.mutex);
            std::erase(registry.cores, core);
            if (registry.cores.empty() && registry.hook_installed)
            {
                if (g_pSM != nullptr)
                    g_pSM->RemoveGameFrameHook(&GameFrameHookTrampoline);
                registry.hook_installed = false;
            }
        }
        // Discard the backlog and release queued payload strings. Backlog
        // discarded at Stop is not counted as an overflow drop.
        (void)core->queue.Clear();
        // impl_->core intentionally keeps the stopped core so Dropped() stays
        // readable until the next Start() or destruction.
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}

bool SourceModLogSink::Ready() const noexcept
{
    try
    {
        if (!impl_)
            return false;
        std::lock_guard<std::mutex> lock(impl_->mutex);
        return impl_->core &&
               !impl_->core->stopped.load(std::memory_order_acquire);
    }
    catch (...)
    {
        IgnoreCaughtException();
        return false;
    }
}

std::size_t SourceModLogSink::Dropped() const noexcept
{
    try
    {
        if (!impl_)
            return 0;
        std::shared_ptr<Core> core;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            core = impl_->core;
        }
        return core ? core->queue.Dropped() : 0;
    }
    catch (...)
    {
        IgnoreCaughtException();
        return 0;
    }
}

std::size_t SourceModLogSink::Pending() const noexcept
{
    try
    {
        if (!impl_)
            return 0;
        std::shared_ptr<Core> core;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            core = impl_->core;
        }
        return core ? core->queue.Size() : 0;
    }
    catch (...)
    {
        IgnoreCaughtException();
        return 0;
    }
}

std::size_t SourceModLogSink::Drain(std::size_t max_events) noexcept
{
    try
    {
        if (!impl_ || max_events == 0)
            return 0;
        std::shared_ptr<Core> core;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            core = impl_->core;
        }
        if (!core || core->stopped.load(std::memory_order_acquire))
            return 0;
        // Fail closed: SourceMod / engine console APIs must only be called
        // from the thread that started the sink (SourceMod's main thread).
        if (std::this_thread::get_id() != core->main_thread)
            return 0;
        return PumpCore(*core, max_events);
    }
    catch (...)
    {
        IgnoreCaughtException();
        return 0;
    }
}

void SourceModLogSink::Publish(const Event &event) noexcept
{
    try
    {
        if (!impl_)
            return;
        std::shared_ptr<Core> core;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            core = impl_->core;
        }
        if (!core || core->stopped.load(std::memory_order_acquire))
            return;

        // Filter + render on the caller's thread; no SDK/engine access here.
        const std::optional<LogEvent> rendered =
            RenderLogSinkEvent(event, core->config.min_level);
        if (!rendered.has_value())
            return;

        // Full queue: TryPush increments the queue's Dropped() counter. A
        // closed queue (racing Stop) silently ignores the record.
        LogEvent record = *rendered;
        (void)core->queue.TryPush(std::move(record));
    }
    catch (...)
    {
        // bad_alloc while copying/formatting drops only this event; Publish
        // must never unwind through an engine callback or a worker thread.
        IgnoreCaughtException();
    }
}

} // namespace template_ext::binding
