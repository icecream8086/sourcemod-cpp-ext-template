// SourceMod plugin manager adapter for the SDK-free ShellPluginBridgeCore.
//
// This is the only translation unit that includes SourceMod SDK headers for
// the thin-shell bridge. It uses the public IPluginManager / IPluginsListener
// interface (IPluginSys.h, API 8):
//   * the interface is requested from `sharesys` at Create() time, so no
//     SMEXT_ENABLE_PLUGINSYS macro in smsdk_config.h is required (`sharesys`
//     and `myself` are always defined by smsdk_ext.cpp);
//   * listener callbacks only read the incoming IPlugin with getters, copy the
//     snapshot fields the core needs, and drop the pointer immediately - no
//     IPlugin* is stored;
//   * every callback catches exceptions and calls IgnoreCaughtException();
//   * the destructor detaches and removes the listener (best effort, never
//     throws).
//
// Verified against the SourceMod 1.12-dev IPluginSys.h (interface version 8)
// and compile-checked against the cs2-64 SDK headers; not yet exercised on a
// running srcds.

#include "sourcemod_plugin_bridge.h"

#include "template_ext/ignore_exception.h"

#include <smsdk_ext.h>
#include <IPluginSys.h>

#include <memory>
#include <string_view>
#include <utility>

namespace template_ext::binding
{
namespace
{

// Oldest interface exposing OnPluginWillUnload. OnPluginUnloaded still
// detaches the session defensively if an older runtime never sends WillUnload.
constexpr unsigned int kPluginSystemVersion = 8;
static_assert(SMINTERFACE_PLUGINSYSTEM_VERSION >= kPluginSystemVersion,
              "sourcemod_plugin_bridge.cpp requires IPluginSys API 8 or newer");

// Builds a borrow-only snapshot for the current callback. The string_views
// point into SourceMod-owned memory and must not be stored beyond the call.
[[nodiscard]] ShellPluginSnapshot SnapshotOf(SourceMod::IPlugin* plugin)
{
    ShellPluginSnapshot snapshot;
    if (plugin == nullptr)
    {
        return snapshot;
    }
    snapshot.serial = static_cast<std::uint32_t>(plugin->GetSerial());
    if (const char* const filename = plugin->GetFilename(); filename != nullptr)
    {
        snapshot.filename = std::string_view(filename);
    }
    if (const SourceMod::sm_plugininfo_t* const info = plugin->GetPublicInfo(); info != nullptr)
    {
        snapshot.has_public_info = true;
        if (info->name != nullptr)
        {
            snapshot.name = std::string_view(info->name);
        }
    }
    return snapshot;
}

} // namespace

struct SourceModPluginBridge::Impl final
{
    // IPluginsListener_V1::OnPluginCreated is `final` in IPluginSys.h and
    // cannot be overridden; OnPluginLoaded is the first usable lifecycle hook.
    class Listener final : public SourceMod::IPluginsListener
    {
    public:
        explicit Listener(Impl* owner STRICT_LIFETIME_CAPTURE_BY_THIS) noexcept
            : owner_(owner)
        {
        }
        Listener(const Listener&) = delete;
        Listener& operator=(const Listener&) = delete;
        Listener(Listener&&) = delete;
        Listener& operator=(Listener&&) = delete;

        void Detach() noexcept { owner_ = nullptr; }

        void OnPluginLoaded(SourceMod::IPlugin* plugin) override
        {
            try
            {
                if (owner_ != nullptr)
                {
                    owner_->core.OnLoaded(SnapshotOf(plugin));
                }
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
        }

        void OnPluginPauseChange(SourceMod::IPlugin* plugin, bool paused) override
        {
            try
            {
                if (owner_ != nullptr)
                {
                    owner_->core.OnPauseChanged(SnapshotOf(plugin), paused);
                }
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
        }

        void OnPluginWillUnload(SourceMod::IPlugin* plugin) override
        {
            try
            {
                if (owner_ != nullptr)
                {
                    owner_->core.OnWillUnload(SnapshotOf(plugin));
                }
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
        }

        void OnPluginUnloaded(SourceMod::IPlugin* plugin) override
        {
            try
            {
                if (owner_ != nullptr)
                {
                    owner_->core.OnUnloaded(SnapshotOf(plugin));
                }
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
        }

        void OnPluginDestroyed(SourceMod::IPlugin* plugin) override
        {
            try
            {
                if (owner_ != nullptr)
                {
                    owner_->core.OnDestroyed(SnapshotOf(plugin));
                }
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
        }

    private:
        Impl* owner_;
    };

    Impl(ShellPluginIdentity identity, ShellSession& session,
         ShellPluginListener* listener)
        : core(std::move(identity), session, listener), listener_self(this)
    {
    }

    ShellPluginBridgeCore core;
    SourceMod::IPluginManager* manager = nullptr;
    Listener listener_self;
    bool registered = false;
};

SourceModPluginBridge::SourceModPluginBridge(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl))
{
}

SourceModPluginBridge::~SourceModPluginBridge()
{
    if (!impl_)
    {
        return;
    }
    // Stop forwarding before the manager is touched, then unregister. The
    // manager may already be gone during a late extension unload, hence the
    // defensive catch.
    impl_->listener_self.Detach();
    if (impl_->registered && impl_->manager != nullptr)
    {
        try
        {
            impl_->manager->RemovePluginsListener(&impl_->listener_self);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }
    impl_->registered = false;
    impl_->manager = nullptr;
}

Result<std::unique_ptr<SourceModPluginBridge>> SourceModPluginBridge::Create(
    ShellPluginIdentity identity, ShellSession& session, ShellPluginListener* listener)
{
    if (!identity.Valid())
    {
        return Fail(ErrorKind::InvalidArgument,
                    "shell plugin identity requires a filename or a plugin name");
    }
    try
    {
        if (sharesys == nullptr || myself == nullptr)
        {
            return Fail(ErrorKind::Permission, "SourceMod share system interface is unavailable");
        }
        SourceMod::SMInterface* iface = nullptr;
        if (!sharesys->RequestInterface(SMINTERFACE_PLUGINSYSTEM_NAME, kPluginSystemVersion,
                                        myself, &iface) ||
            iface == nullptr)
        {
            return Fail(ErrorKind::Permission,
                        "SourceMod IPluginManager interface (API 8) is unavailable");
        }
        auto* const manager = static_cast<SourceMod::IPluginManager*>(iface);
        auto impl = std::make_unique<Impl>(std::move(identity), session, listener);
        impl->manager = manager;
        auto bridge = std::unique_ptr<SourceModPluginBridge>(
            new SourceModPluginBridge(std::move(impl)));
        Impl& impl_ref = *bridge->impl_;
        try
        {
            manager->AddPluginsListener(&impl_ref.listener_self);
        }
        catch (...)
        {
            IgnoreCaughtException();
            // Registration may be half-completed: try to remove it before
            // returning; the bridge and listener are destroyed on scope exit.
            try
            {
                manager->RemovePluginsListener(&impl_ref.listener_self);
            }
            catch (...)
            {
                IgnoreCaughtException();
            }
            return Fail(ErrorKind::Internal, "SourceMod plugin listener registration failed");
        }
        impl_ref.registered = true;
        return bridge;
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "SourceMod plugin bridge creation failed");
    }
}

Result<ShellToken> SourceModPluginBridge::Attach()
{
    if (!impl_)
    {
        return Fail(ErrorKind::Internal, "SourceMod plugin bridge is not initialized");
    }
    try
    {
        return impl_->core.Attach();
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "shell attach handshake failed");
    }
}

Result<void> SourceModPluginBridge::Detach()
{
    if (!impl_)
    {
        return Fail(ErrorKind::Internal, "SourceMod plugin bridge is not initialized");
    }
    try
    {
        return impl_->core.Detach();
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "shell detach handshake failed");
    }
}

bool SourceModPluginBridge::Loaded() const noexcept
{
    return impl_ && impl_->core.Loaded();
}

bool SourceModPluginBridge::Tracked() const noexcept
{
    return impl_ && impl_->core.Tracked();
}

bool SourceModPluginBridge::SourceModPaused() const noexcept
{
    return impl_ && impl_->core.SourceModPaused();
}

bool SourceModPluginBridge::HandshakeActive() const noexcept
{
    return impl_ && impl_->core.HandshakeActive();
}

bool SourceModPluginBridge::Registered() const noexcept
{
    return impl_ && impl_->registered;
}

} // namespace template_ext::binding
