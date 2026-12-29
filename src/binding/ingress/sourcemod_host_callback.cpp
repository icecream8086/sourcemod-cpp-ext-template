// SourceMod public-callback implementation of IHostCallbackPort (zero hook).
//
// This translation unit is the only part of the host-callback ingress provider
// that includes SourceMod SDK headers or names SourceMod globals. It uses only
// public SourceMod interfaces:
//   * SourceMod::IClientListener registered through
//     IPlayerManager::AddClientListener/RemoveClientListener (playerhelpers)
//     for the four client lifecycle callbacks;
//   * ISourceMod::AddGameFrameHook/RemoveGameFrameHook (g_pSM) for the
//     main-thread game-frame tick and safe point.
// No hook library, detour, engine interface or Pawn native is referenced.
// Compile with -DTEMPLATE_EXT_ENGINE_BINDING=1 (smsdk_config.h then defines
// SMEXT_ENABLE_PLAYERHELPERS); SDK include directories must be -isystem.

#include "host_callback_provider.h"

#include "template_ext/ignore_exception.h"

#include <smsdk_ext.h>

#if !defined(SMEXT_ENABLE_PLAYERHELPERS)
#error "sourcemod_host_callback.cpp requires SMEXT_ENABLE_PLAYERHELPERS; compile with TEMPLATE_EXT_ENGINE_BINDING=1"
#endif

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace template_ext::binding
{
namespace
{

// SourceMod's GAME_FRAME_HOOK is a plain function pointer without userdata,
// so one static thunk fans out to the ports that registered a frame sink.
//
// Policy (documented single-thread contract):
//   * at most one AddGameFrameHook(thunk) is installed with SourceMod at a
//     time; the thunk is added on the registry's empty->nonempty transition
//     and removed on nonempty->empty, avoiding duplicate frame notifications;
//   * several SourceModHostCallbackPort instances may register frame sinks
//     (the provider itself allows one active install per provider instance);
//   * all registry access is on the game main thread (no locks/atomics);
//   * while a frame tick is dispatching, registration/unregistration is
//     rejected with Conflict so the iteration cannot invalidate itself;
//   * a sink is removed from the registry even when g_pSM is unavailable and
//     the engine hook itself therefore cannot be removed (or when the port is
//     destroyed while still registered): the borrowed sink must never remain
//     reachable from the static thunk after the owning port/provider is gone.
struct FrameHookRegistry
{
    std::vector<IHostCallbackSink*> sinks;
    bool installed = false;
    bool dispatching = false;
};

FrameHookRegistry& GetFrameHookRegistry() noexcept
{
    static FrameHookRegistry registry;
    return registry;
}

[[nodiscard]] bool ContainsSink(const std::vector<IHostCallbackSink*>& sinks,
                                IHostCallbackSink* sink) noexcept
{
    return std::find(sinks.begin(), sinks.end(), sink) != sinks.end();
}

void RemoveSink(std::vector<IHostCallbackSink*>& sinks, IHostCallbackSink* sink)
{
    const auto new_end = std::remove(sinks.begin(), sinks.end(), sink);
    sinks.erase(new_end, sinks.end());
}

class SourceModHostCallbackPort final : public IHostCallbackPort,
                                        private SourceMod::IClientListener
{
public:
    SourceModHostCallbackPort() noexcept = default;
    SourceModHostCallbackPort(const SourceModHostCallbackPort&) = delete;
    SourceModHostCallbackPort& operator=(const SourceModHostCallbackPort&) = delete;
    SourceModHostCallbackPort(SourceModHostCallbackPort&&) = delete;
    SourceModHostCallbackPort& operator=(SourceModHostCallbackPort&&) = delete;

    ~SourceModHostCallbackPort() override
    {
        // Best-effort cleanup. The provider's destructor and the runtime's
        // teardown normally unregister first; this protects against a port
        // destroyed while still registered. Never let an exception escape.
        try
        {
            if (client_sink_ != nullptr && playerhelpers != nullptr)
            {
                playerhelpers->RemoveClientListener(this);
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
        client_sink_ = nullptr;
        try
        {
            if (frame_sink_ != nullptr)
            {
                const Result<void> removed = UnregisterGameFrameHook(frame_sink_);
                (void)removed;
                // UnregisterGameFrameHook already detaches the sink even when
                // g_pSM is unavailable. If it was rejected (for example a
                // contract-violating destruction during dispatch), still drop
                // the borrow whenever the registry is not being iterated so
                // the static thunk can never reach a destroyed port.
                FrameHookRegistry& registry = GetFrameHookRegistry();
                if (!registry.dispatching)
                {
                    RemoveSink(registry.sinks, frame_sink_);
                }
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
        frame_sink_ = nullptr;
    }

    [[nodiscard]] IngressStatus Status() const override
    {
        IngressStatus status;
        if (playerhelpers == nullptr)
        {
            status.detail = "SourceMod playerhelpers interface unavailable";
            return status;
        }
        if (g_pSM == nullptr)
        {
            status.detail = "SourceMod g_pSM interface unavailable";
            return status;
        }
        status.verified = true;
        status.available = true;
        status.detail = "SourceMod playerhelpers and ISourceMod public callbacks available";
        return status;
    }

    [[nodiscard]] Result<void> RegisterClientListener(
        IHostCallbackSink* sink STRICT_LIFETIME_CAPTURE_BY_THIS) override
    {
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "SourceMod host port: client listener sink is null");
        }
        if (playerhelpers == nullptr)
        {
            return Fail(ErrorKind::Permission, "SourceMod host port: playerhelpers interface unavailable");
        }
        if (client_sink_ != nullptr)
        {
            return Fail(ErrorKind::Conflict, "SourceMod host port: a client listener sink is already registered");
        }
        // AddClientListener only appends to SourceMod's listener list and
        // does not invoke callbacks synchronously. Record the sink only after
        // the call succeeds so a throw leaves no claimed registration.
        playerhelpers->AddClientListener(this);
        client_sink_ = sink;
        return {};
    }

    [[nodiscard]] Result<void> UnregisterClientListener(IHostCallbackSink* sink
                                                            STRICT_NOESCAPE) override
    {
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "SourceMod host port: client listener sink is null");
        }
        if (client_sink_ == nullptr || client_sink_ != sink)
        {
            // Idempotent: nothing (or a different sink) is registered.
            return {};
        }
        if (playerhelpers == nullptr)
        {
            return Fail(ErrorKind::Permission,
                        "SourceMod host port: playerhelpers interface unavailable; cannot remove client listener");
        }
        playerhelpers->RemoveClientListener(this);
        client_sink_ = nullptr;
        return {};
    }

    [[nodiscard]] Result<void> RegisterGameFrameHook(
        IHostCallbackSink* sink STRICT_LIFETIME_CAPTURE_BY_THIS) override
    {
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "SourceMod host port: game-frame sink is null");
        }
        if (g_pSM == nullptr)
        {
            return Fail(ErrorKind::Permission, "SourceMod host port: g_pSM interface unavailable");
        }
        if (frame_sink_ != nullptr)
        {
            return Fail(ErrorKind::Conflict, "SourceMod host port: a game-frame sink is already registered");
        }
        FrameHookRegistry& registry = GetFrameHookRegistry();
        if (registry.dispatching)
        {
            return Fail(ErrorKind::Conflict, "SourceMod host port: cannot register during game-frame dispatch");
        }
        if (ContainsSink(registry.sinks, sink))
        {
            return Fail(ErrorKind::Conflict, "SourceMod host port: sink is already in the game-frame registry");
        }
        // push_back may throw bad_alloc; the registry is unchanged if it does.
        registry.sinks.push_back(sink);
        if (!registry.installed)
        {
            try
            {
                g_pSM->AddGameFrameHook(&SourceModHostCallbackPort::GameFrameThunk);
            }
            catch (...)
            {
                RemoveSink(registry.sinks, sink);
                throw;
            }
            registry.installed = true;
        }
        frame_sink_ = sink;
        return {};
    }

    [[nodiscard]] Result<void> UnregisterGameFrameHook(IHostCallbackSink* sink
                                                           STRICT_NOESCAPE) override
    {
        if (sink == nullptr)
        {
            return Fail(ErrorKind::InvalidArgument, "SourceMod host port: game-frame sink is null");
        }
        if (frame_sink_ == nullptr || frame_sink_ != sink)
        {
            return {};
        }
        FrameHookRegistry& registry = GetFrameHookRegistry();
        if (registry.dispatching)
        {
            return Fail(ErrorKind::Conflict, "SourceMod host port: cannot unregister during game-frame dispatch");
        }
        // Always detach the borrowed sink first. When g_pSM is unavailable the
        // engine hook cannot be removed, but leaving the sink in the static
        // registry would be a dangling pointer once this port/provider dies:
        // the thunk iterates the registry independently of g_pSM.
        const bool engine_available = g_pSM != nullptr;
        RemoveSink(registry.sinks, sink);
        frame_sink_ = nullptr;
        if (!engine_available)
        {
            return Fail(ErrorKind::Permission,
                        "SourceMod host port: g_pSM interface unavailable; cannot remove game-frame hook");
        }
        if (registry.sinks.empty() && registry.installed)
        {
            g_pSM->RemoveGameFrameHook(&SourceModHostCallbackPort::GameFrameThunk);
            registry.installed = false;
        }
        return {};
    }

private:
    // SourceMod::IClientListener callbacks. Only the four lifecycle callbacks
    // are overridden; every other listener method keeps SourceMod's default.
    void OnClientConnected(int client) override
    {
        ForwardClientEvent(event_kinds::ClientConnected, client);
    }

    void OnClientPutInServer(int client) override
    {
        ForwardClientEvent(event_kinds::ClientPutInServer, client);
    }

    void OnClientDisconnected(int client) override
    {
        ForwardClientEvent(event_kinds::ClientDisconnected, client);
    }

    void OnServerActivated(int max_clients) override
    {
        ForwardClientEvent(event_kinds::ServerActivated, max_clients);
    }

    void ForwardClientEvent(EventKind kind, int argument) noexcept
    {
        IHostCallbackSink* sink = client_sink_;
        if (sink == nullptr)
        {
            return;
        }
        sink->OnHostClientCallback(kind, argument);
    }

    static void GameFrameThunk(bool simulating)
    {
        FrameHookRegistry& registry = GetFrameHookRegistry();
        if (registry.dispatching)
        {
            // A sink must not trigger a nested frame tick. Ignore rather than
            // re-enter the registry iteration.
            return;
        }
        struct DispatchGuard
        {
            explicit DispatchGuard(bool& flag_in) noexcept : flag(flag_in) {}
            ~DispatchGuard() noexcept { flag = false; }
            DispatchGuard(const DispatchGuard&) = delete;
            DispatchGuard& operator=(const DispatchGuard&) = delete;
            bool& flag;
        } guard{registry.dispatching};
        // No registration or unregistration can succeed while dispatching is
        // true, so the vector cannot be mutated by a sink callback.
        for (IHostCallbackSink* sink : registry.sinks)
        {
            if (sink != nullptr)
            {
                sink->OnHostGameFrame(simulating);
            }
        }
    }

    IHostCallbackSink* client_sink_ = nullptr;
    IHostCallbackSink* frame_sink_ = nullptr;
};

} // namespace

std::unique_ptr<IHostCallbackPort> MakeSourceModHostCallbackPort()
{
    return std::make_unique<SourceModHostCallbackPort>();
}

} // namespace template_ext::binding
