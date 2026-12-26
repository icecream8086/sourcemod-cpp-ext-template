// SafetyHook's bundled expected.hpp defines tl::expected; keep it first if a
// future binding also pulls in template_ext/result.h.
#if defined(TEMPLATE_EXT_HOOK_SDK)
#include <safetyhook.hpp>
#endif

#include "sourcemod_engine_binding.h"

#include "template_ext/ignore_exception.h"

#include <smsdk_ext.h>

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

SourceModEngineBinding::SourceModEngineBinding() noexcept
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
    UnwatchEvents();
}

EngineBindingStatus SourceModEngineBinding::Status() const
{
    return status_;
}

EngineEventCapabilities SourceModEngineBinding::WatchEvents(
    EngineEventCallback callback)
{
    if (!callback || playerhelpers == nullptr)
        return {};
    if (hooks_)
        return capabilities_;

    callback_ = std::move(callback);
    auto hooks = std::make_unique<ClientHooks>(this);
    playerhelpers->AddClientListener(hooks.get());
    hooks_ = std::move(hooks);
    capabilities_.client_events = true;
    return capabilities_;
}

void SourceModEngineBinding::UnwatchEvents() noexcept
{
    if (hooks_ && playerhelpers != nullptr)
        playerhelpers->RemoveClientListener(hooks_.get());
    hooks_.reset();
    callback_ = nullptr;
    capabilities_ = {};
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
