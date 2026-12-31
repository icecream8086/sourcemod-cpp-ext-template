#pragma once

// SDK-free contract + SDK-free lifecycle core for the thin-shell SourceMod
// plugin bridge. This header must never include or name SourceMod/HL2SDK
// types: only sourcemod_plugin_bridge.cpp includes <smsdk_ext.h> and
// <IPluginSys.h>. The host test compiles this header without any SDK include
// path and exercises the same state machine the adapter drives.
//
// ## What the SDK adapter observes
//
// SourceMod::IPluginsListener callbacks are mapped onto ShellPluginSnapshot +
// ShellPluginEvent and forwarded to ShellPluginBridgeCore:
//
//   OnPluginLoaded(plugin)            -> OnLoaded(snapshot)        -> Loaded
//   OnPluginPauseChange(plugin, bool) -> OnPauseChanged(snap,bool)  -> Paused / Resumed
//   OnPluginWillUnload(plugin)        -> OnWillUnload(snapshot)     -> WillUnload
//   OnPluginUnloaded(plugin)          -> OnUnloaded(snapshot)       -> Unloaded
//   OnPluginDestroyed(plugin)         -> OnDestroyed(snapshot)      -> Destroyed
//
// IPluginsListener_V1::OnPluginCreated is declared `final` in SourceMod's
// public IPluginSys.h and deliberately cannot be overridden by a listener
// (the SDK comment says plugins may be in an unusable state there). Creation is
// therefore observed through the first matching OnPluginLoaded; failures that
// never reach OnPluginLoaded are only visible at OnPluginDestroyed when the
// snapshot still carries a matchable filename/name/serial.
//
// ## Thin-shell identity and handshake
//
// The configured identity is matched against the SDK snapshot at OnPluginLoaded
// (filename and/or public plugin name, plus optional exact plugin serial). No
// IPlugin* is ever stored: once matched, only copied strings + the serial
// number identify the tracked instance for later callbacks. Late callbacks may
// have no public info, so tracked-instance matching uses serial + filename.
//
// OnPluginLoaded fires immediately before the shell plugin's OnPluginStart.
// The bridge does NOT attach on load: the Pawn shell calls the extension's
// Template_ShellAttach native from OnPluginStart, which calls Attach() here.
// That handshake only succeeds while the tracked shell is Loaded and not
// paused by SourceMod. Repeated Attach() while attached is idempotent (same
// token, no observer churn).
//
// Pause/Resume need NO new Pawn handshake: OnPluginPauseChange(true) pauses an
// attached ShellSession (silent, observers disengaged, old token dead);
// OnPluginPauseChange(false) resumes it automatically with a NEW generation
// (observers re-engaged, old token permanently rejected). If the shell was
// paused before any handshake, Attach() is rejected until it is resumed.
//
// Unload/Destroyed invalidate the session first (Detach) before reporting
// WillUnload/Unloaded/Destroyed; the IPlugin* is dropped after the callback.
// A failed load that reached OnPluginLoaded is cleaned up by the following
// OnPluginUnloaded/OnPluginDestroyed. A reload is a new plugin serial: the old
// instance's callbacks can never affect the new handshake.
//
// ## Threading / exceptions
//
// Everything here is single-main-thread serial, like SourceMod's plugin
// manager callbacks. Event handlers are noexcept and catch every exception at
// their boundary (IgnoreCaughtException); listener callbacks are likewise
// invoked inside try/catch. Attach()/Detach() are native-facing and never let
// an exception escape: they return Result errors instead.

#include "template_ext/ignore_exception.h"
#include "template_ext/lifetime.hpp"
#include "template_ext/result.h"
#include "template_ext/shell_session.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace template_ext::binding
{

// Stable, configured identity of the thin SourcePawn shell plugin. At least
// one of filename/name must be non-empty. `serial` is optional: 0 accepts any
// serial, non-zero requires that exact IPlugin::GetSerial() (useful to pin a
// specific instance; note SourceMod issues a new serial on every reload).
struct ShellPluginIdentity
{
    // Exact plugin filename relative to the plugins directory, e.g. "thin_shell.smx".
    std::string filename;
    // Exact plugin public name (`Plugin myinfo.name` in the .sp source).
    std::string name;
    // Optional exact IPlugin::GetSerial(); 0 = any serial.
    std::uint32_t serial = 0;

    [[nodiscard]] bool Valid() const noexcept
    {
        return !filename.empty() || !name.empty();
    }
};

enum class ShellPluginEvent : std::uint8_t
{
    Loaded,     // configured shell reached OnPluginLoaded (before its OnPluginStart)
    Paused,     // SourceMod paused the shell; an attached session was paused first
    Resumed,    // SourceMod resumed the shell; the session resumed with a new generation
    WillUnload, // API >= 8: shell is about to unload (before OnPluginEnd); session detached
    Unloaded,   // shell unloaded (after OnPluginEnd); session detached
    Destroyed,  // tracked plugin object destroyed (including failed loads); session detached
};

// SDK-free callback for observable bridge events (diagnostics/logging). The
// callback runs on the main thread; exceptions it throws are caught at the
// bridge boundary and passed to IgnoreCaughtException().
class ShellPluginListener
{
public:
    virtual ~ShellPluginListener() = default;
    virtual void OnShellPluginEvent(ShellPluginEvent) {}
};

// Snapshot of one IPlugin, built by the SDK adapter for the duration of one
// callback. Strings are borrowed and only valid during that callback; the core
// copies what it needs when it starts tracking an instance.
struct ShellPluginSnapshot
{
    std::uint32_t serial = 0;
    std::string_view filename{};
    std::string_view name{};
    // False when IPlugin::GetPublicInfo() returned null (late unload/destroy
    // callbacks or an unloaded/failed plugin). A configured name cannot match
    // such a snapshot; filename/serial still can.
    bool has_public_info = false;
};

// SDK-free core state machine driven by the SDK adapter and by host tests.
// Owns no IPlugin pointers and performs no SourceMod calls. All methods are
// main-thread serial; event handlers are noexcept, Attach()/Detach() return
// Result and let no exception escape.
class ShellPluginBridgeCore
{
public:
    // session and listener are borrowed and must outlive this core.
    ShellPluginBridgeCore(ShellPluginIdentity identity, ShellSession& session,
                          ShellPluginListener* listener = nullptr) noexcept
        : identity_(std::move(identity)), session_(session), listener_(listener)
    {
    }
    ~ShellPluginBridgeCore() = default;
    ShellPluginBridgeCore(const ShellPluginBridgeCore&) = delete;
    ShellPluginBridgeCore& operator=(const ShellPluginBridgeCore&) = delete;
    ShellPluginBridgeCore(ShellPluginBridgeCore&&) = delete;
    ShellPluginBridgeCore& operator=(ShellPluginBridgeCore&&) = delete;

    // OnPluginLoaded: match configured identity, remember serial + copied
    // filename/name, mark loaded, report Loaded. Does NOT attach; wait for the
    // shell's Attach() handshake. A different matching instance replaces an
    // older tracked instance, detaching its session first.
    void OnLoaded(const ShellPluginSnapshot& snapshot) noexcept
    {
        try
        {
            if (!MatchesConfigured(snapshot))
            {
                return;
            }
            if (tracked_ && snapshot.serial == tracked_serial_)
            {
                if (!loaded_)
                {
                    loaded_ = true;
                    sourcemod_paused_ = false;
                    Notify(ShellPluginEvent::Loaded);
                }
                return;
            }
            std::string filename(snapshot.filename);
            const std::string name =
                snapshot.has_public_info ? std::string(snapshot.name) : std::string();
            if (tracked_)
            {
                // Replacement without an intervening Destroyed (reload
                // overlap): fail closed on the old handshake before tracking
                // the new instance. Moves below are noexcept, so this state is
                // only changed after all allocations succeeded.
                DetachIfLive();
            }
            tracked_ = true;
            tracked_serial_ = snapshot.serial;
            tracked_filename_ = std::move(filename);
            tracked_name_ = std::move(name);
            loaded_ = true;
            sourcemod_paused_ = false;
            Notify(ShellPluginEvent::Loaded);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // OnPluginPauseChange: only the tracked loaded shell matters. Pausing an
    // attached session calls ShellSession::Pause(); resuming it calls
    // ShellSession::Resume() (new generation). No new Pawn handshake required.
    void OnPauseChanged(const ShellPluginSnapshot& snapshot, bool paused) noexcept
    {
        try
        {
            if (!tracked_ || !loaded_ || !MatchesTracked(snapshot))
            {
                return;
            }
            if (sourcemod_paused_ == paused)
            {
                return;
            }
            sourcemod_paused_ = paused;
            if (paused)
            {
                if (session_.Active())
                {
                    const auto result = session_.Pause();
                    (void)result;
                }
                Notify(ShellPluginEvent::Paused);
            }
            else
            {
                if (session_.Phase() == ShellPhase::Paused)
                {
                    const auto result = session_.Resume();
                    (void)result;
                }
                Notify(ShellPluginEvent::Resumed);
            }
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // OnPluginWillUnload (IPluginSys API >= 8): earliest safe detach point,
    // before the shell's OnPluginEnd. The tracked serial is kept until
    // OnDestroyed so later callbacks still match.
    void OnWillUnload(const ShellPluginSnapshot& snapshot) noexcept
    {
        try
        {
            if (!tracked_ || !loaded_ || !MatchesTracked(snapshot))
            {
                return;
            }
            DetachIfLive();
            loaded_ = false;
            sourcemod_paused_ = false;
            Notify(ShellPluginEvent::WillUnload);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // OnPluginUnloaded: fired after OnPluginEnd for every plugin that reached
    // OnPluginLoaded. Detaches if WillUnload did not already do so.
    void OnUnloaded(const ShellPluginSnapshot& snapshot) noexcept
    {
        try
        {
            if (!tracked_ || !MatchesTracked(snapshot))
            {
                return;
            }
            DetachIfLive();
            loaded_ = false;
            sourcemod_paused_ = false;
            Notify(ShellPluginEvent::Unloaded);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // OnPluginDestroyed: fired for every plugin that was created, including
    // ones that never reached OnPluginLoaded. Matches the tracked instance by
    // serial + filename; an untracked snapshot is only reported when it
    // matches the configured identity. Any live handshake is detached first.
    void OnDestroyed(const ShellPluginSnapshot& snapshot) noexcept
    {
        try
        {
            const bool is_tracked = tracked_ && MatchesTracked(snapshot);
            if (!is_tracked && (tracked_ || !MatchesConfigured(snapshot)))
            {
                return;
            }
            DetachIfLive();
            loaded_ = false;
            sourcemod_paused_ = false;
            if (is_tracked)
            {
                tracked_ = false;
                tracked_serial_ = 0;
                tracked_filename_.clear();
                tracked_name_.clear();
            }
            Notify(ShellPluginEvent::Destroyed);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    // Native-facing handshake. Preconditions (checked, fail closed):
    //   * identity configured (filename or name non-empty);
    //   * the configured shell was observed Loaded and not yet unloaded;
    //   * SourceMod has not paused the tracked shell.
    // Repeated Attach() while attached returns the current token. Errors:
    // InvalidArgument (empty identity), Conflict (not loaded / paused / session
    // shutdown / generation exhausted / session dispatch in progress).
    [[nodiscard]] Result<ShellToken> Attach()
    {
        if (!identity_.Valid())
        {
            return Fail(ErrorKind::InvalidArgument, "thin-shell identity is empty");
        }
        if (!tracked_ || !loaded_)
        {
            return Fail(ErrorKind::Conflict, "configured thin-shell plugin is not loaded");
        }
        if (sourcemod_paused_)
        {
            return Fail(ErrorKind::Conflict, "configured thin-shell plugin is paused in SourceMod");
        }
        return session_.Attach();
    }

    // Native-facing handshake detach. Always allowed on the main thread and
    // idempotent while silent. Reentrant call from an observer callback
    // returns ErrorKind::Conflict.
    [[nodiscard]] Result<void> Detach()
    {
        if (session_.Phase() == ShellPhase::Detached || session_.Phase() == ShellPhase::Shutdown)
        {
            return {};
        }
        return session_.Detach();
    }

    [[nodiscard]] bool Loaded() const noexcept { return tracked_ && loaded_; }
    [[nodiscard]] bool Tracked() const noexcept { return tracked_; }
    [[nodiscard]] std::uint32_t TrackedSerial() const noexcept { return tracked_serial_; }
    [[nodiscard]] bool SourceModPaused() const noexcept { return sourcemod_paused_; }
    // True while the bridge-driven handshake is live: session Attached or
    // Paused (paused by SourceMod, pending automatic Resume).
    [[nodiscard]] bool HandshakeActive() const noexcept
    {
        return session_.Active() || session_.Phase() == ShellPhase::Paused;
    }

private:
    [[nodiscard]] bool MatchesConfigured(const ShellPluginSnapshot& snapshot) const noexcept
    {
        if (!identity_.Valid())
        {
            return false;
        }
        if (!identity_.filename.empty() &&
            snapshot.filename != std::string_view(identity_.filename))
        {
            return false;
        }
        if (!identity_.name.empty())
        {
            if (!snapshot.has_public_info ||
                snapshot.name != std::string_view(identity_.name))
            {
                return false;
            }
        }
        if (identity_.serial != 0 && snapshot.serial != identity_.serial)
        {
            return false;
        }
        return true;
    }

    [[nodiscard]] bool MatchesTracked(const ShellPluginSnapshot& snapshot) const noexcept
    {
        if (!tracked_ || snapshot.serial != tracked_serial_)
        {
            return false;
        }
        if (!snapshot.filename.empty() && !tracked_filename_.empty() &&
            snapshot.filename != std::string_view(tracked_filename_))
        {
            return false;
        }
        return true;
    }

    void DetachIfLive() noexcept
    {
        if (session_.Phase() != ShellPhase::Attached && session_.Phase() != ShellPhase::Paused)
        {
            return;
        }
        try
        {
            const auto result = session_.Detach();
            (void)result;
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    void Notify(ShellPluginEvent event) noexcept
    {
        if (listener_ == nullptr)
        {
            return;
        }
        try
        {
            listener_->OnShellPluginEvent(event);
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }

    ShellPluginIdentity identity_;
    ShellSession& session_;
    ShellPluginListener* listener_ = nullptr;
    bool tracked_ = false;
    bool loaded_ = false;
    bool sourcemod_paused_ = false;
    std::uint32_t tracked_serial_ = 0;
    std::string tracked_filename_;
    std::string tracked_name_;
};

// SDK-backed SourceMod plugin lifecycle bridge. The .cpp is the only place
// that includes SourceMod SDK headers; it registers an IPluginsListener with
// IPluginManager (requested from sharesys at Create time, so no
// SMEXT_ENABLE_PLUGINSYS macro in smsdk_config.h is required) and unregisters
// it in the destructor.
//
// Lifetime: `session` and `listener` must outlive the bridge; the bridge must
// be destroyed before the ShellSession it drives. All methods run on the main
// thread. Create() fails without installing anything when sharesys/myself or
// the IPluginManager (API 8) interface is unavailable.
class SourceModPluginBridge final
{
public:
    [[nodiscard]] static Result<std::unique_ptr<SourceModPluginBridge>> Create(
        ShellPluginIdentity identity, ShellSession& session,
        ShellPluginListener* listener = nullptr);
    ~SourceModPluginBridge();
    SourceModPluginBridge(const SourceModPluginBridge&) = delete;
    SourceModPluginBridge& operator=(const SourceModPluginBridge&) = delete;
    SourceModPluginBridge(SourceModPluginBridge&&) = delete;
    SourceModPluginBridge& operator=(SourceModPluginBridge&&) = delete;

    // Native-facing handshake entry points (no SDK parameters). See
    // ShellPluginBridgeCore::Attach()/Detach() for the exact preconditions.
    // Neither lets an exception escape; failures come back as Result errors.
    [[nodiscard]] Result<ShellToken> Attach();
    [[nodiscard]] Result<void> Detach();

    [[nodiscard]] bool Loaded() const noexcept;
    [[nodiscard]] bool Tracked() const noexcept;
    [[nodiscard]] bool SourceModPaused() const noexcept;
    [[nodiscard]] bool HandshakeActive() const noexcept;
    // True while the IPluginsListener is installed with SourceMod.
    [[nodiscard]] bool Registered() const noexcept;

private:
    struct Impl;
    explicit SourceModPluginBridge(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace template_ext::binding
