// SafetyHook's bundled expected.hpp defines tl::expected; keep it first if a
// future binding also pulls in template_ext/result.h.
#if defined(TEMPLATE_EXT_HOOK_SDK)
#include <safetyhook.hpp>
#endif

#include "sourcemod_engine_binding.h"

#include "template_ext/ignore_exception.h"

#include <smsdk_ext.h>

#include <limits>
#include <utility>

namespace template_ext::binding
{

// SourceMod::IClientListener is the only engine callback interface used by the
// template's reference binding. The object is owned by SourceModEngineBinding
// and removed in UnwatchEvents(), which is also called from the destructor.
struct SourceModEngineBinding::ClientHooks final
    : public SourceMod::IClientListener
{
    explicit ClientHooks(SourceModEngineBinding *owner
                             STRICT_LIFETIME_CAPTURE_BY_THIS) noexcept
        : owner_(owner)
    {
    }

    void OnClientConnected(int) override
    {
        if (owner_ != nullptr)
            owner_->OnClientEvent(EngineEvent::ClientConnected);
    }

    void OnClientPutInServer(int) override
    {
        if (owner_ != nullptr)
            owner_->OnClientEvent(EngineEvent::ClientPutInServer);
    }

    void OnClientDisconnected(int) override
    {
        if (owner_ != nullptr)
            owner_->OnClientEvent(EngineEvent::ClientDisconnected);
    }

    void OnServerActivated(int) override
    {
        if (owner_ != nullptr)
            owner_->OnClientEvent(EngineEvent::ServerActivated);
    }

    SourceModEngineBinding *owner_;
};

SourceModEngineBinding::SourceModEngineBinding()
{
    if (playerhelpers != nullptr)
    {
        status_.verified = true;
        status_.detail = "SourceMod client events bound";
    }
    else
    {
        status_.verified = false;
        status_.detail = "playerhelpers interface unavailable";
    }
}

std::unique_ptr<EngineBinding> SourceModEngineBinding::Create()
{
    return std::unique_ptr<EngineBinding>(new SourceModEngineBinding());
}

SourceModEngineBinding::~SourceModEngineBinding()
{
    // Disarm leases first: any lease destroyed afterwards (including from
    // members torn down inside this destructor) must not call back into a
    // partially destroyed binding. Then drop the listener and the callback.
    DisarmLeases();
    UnwatchEvents();
}

EngineBindingStatus SourceModEngineBinding::Status() const
{
    return status_;
}

Result<EngineEventLease> SourceModEngineBinding::WatchEvents(
    EngineEventCallback callback)
{
    if (!callback)
        return Fail(ErrorKind::InvalidArgument, "engine event callback is empty");
    if (playerhelpers == nullptr)
        return Fail(ErrorKind::Permission, "playerhelpers interface unavailable");
    if (hooks_)
        return Fail(ErrorKind::Conflict, "engine event watch is already active");

    try
    {
        callback_ = std::move(callback);
        auto hooks = std::make_unique<ClientHooks>(this);
        hooks_ = std::move(hooks);
        playerhelpers->AddClientListener(hooks_.get());
        active_watch_id_ = NextWatchId();
        capabilities_.client_events = true;
        return MakeEventLease(active_watch_id_, capabilities_);
    }
    catch (...)
    {
        // Application code never sees an exception from registration; roll
        // back any partially published listener/callback state.
        IgnoreCaughtException();
        if (hooks_ && playerhelpers != nullptr)
            playerhelpers->RemoveClientListener(hooks_.get());
        hooks_.reset();
        callback_ = nullptr;
        active_watch_id_ = 0;
        capabilities_ = {};
        return Fail(ErrorKind::Internal, "engine event watch registration failed");
    }
}

void SourceModEngineBinding::UnwatchEvents() noexcept
{
    if (hooks_ && playerhelpers != nullptr)
        playerhelpers->RemoveClientListener(hooks_.get());
    hooks_.reset();
    callback_ = nullptr;
    capabilities_ = {};
    active_watch_id_ = 0;
}

void SourceModEngineBinding::UnwatchEventsIfCurrent(std::uint64_t watch_id) noexcept
{
    if (watch_id == 0 || watch_id != active_watch_id_)
        return;
    UnwatchEvents();
}

std::uint64_t SourceModEngineBinding::NextWatchId() noexcept
{
    // 0 is reserved as "no active watch"; wrap from the maximum value back to
    // 1 (skipping 0) defensively after 2^64 watches.
    if (last_watch_id_ == std::numeric_limits<std::uint64_t>::max())
        last_watch_id_ = 0;
    ++last_watch_id_;
    return last_watch_id_;
}

void SourceModEngineBinding::OnClientEvent(EngineEvent event) noexcept
{
    if (!callback_)
        return;
    try
    {
        callback_(event);
    }
    catch (...)
    {
        // Callbacks are application code; no exception may cross the SourceMod
        // listener boundary.
        IgnoreCaughtException();
    }
}

} // namespace template_ext::binding
