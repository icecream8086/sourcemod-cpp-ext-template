#pragma once

// Zero-hook EngineIngress provider backed by public host callbacks.
//
// This header is SDK-free: it contains no SourceMod engine/SDK type and does
// not include any SDK header. The SourceMod binding lives in
// sourcemod_host_callback.cpp and implements IHostCallbackPort. Only that
// translation unit includes SourceMod headers or touches playerhelpers/g_pSM.
//
// ## Supported capability matrix (the only capabilities ever advertised)
//
//   event kind          mode     synchronous  host source / delivery
//   ClientConnected     Observe  false        IClientListener -> sink.Post
//   ClientPutInServer   Observe  false        IClientListener -> sink.Post
//   ClientDisconnected  Observe  false        IClientListener -> sink.Post
//   ServerActivated     Observe  false        IClientListener -> sink.Post
//   GameFrame           Observe  true         AddGameFrameHook -> sink.Emit
//
// Nothing else is advertised: Intercept is unsupported, SoundEmit/Damage are
// unsupported, and Install rejects any capability outside this list or any
// capability whose mode/synchronous flag differs from the matrix above. The
// provider never claims a capability that a public SourceMod callback cannot
// deliver, and it does not link or use SafetyHook/Zydis/KHook or any Pawn
// native. Client lifecycle events are deferred (Post) and delivered at the
// next main-thread safe point; GameFrame is an inline Observe (Emit).
//
// ## Event payload contract (IngressEvent fields filled by the provider)
//
//   token      exact HookToken from the successful install request
//   kind       one of the event kinds above
//   mode       IngressMode::Observe
//   source     host_callback_sources::ClientListener (1) or
//              host_callback_sources::GameFrameHook (2)
//   arg_count  1
//   args[0]    ClientConnected / ClientPutInServer / ClientDisconnected:
//              client index (int32 sign-extended to int64, stored as uint64)
//              ServerActivated: max_clients
//              GameFrame: simulating ? 1 : 0
//   sequence   provider-local monotonically increasing counter, starting at 1
//              (incremented for every event handed to a sink, both kinds)
//   data_size  0; data bytes are all zero
//
// IngressEvent is trivially copyable and the provider builds it on the stack
// from scalar callback arguments only; no engine or host pointer is stored.
//
// ## Install / uninstall contract
//
// * One provider instance owns at most one install record at a time (either a
//   published active install or a failed install whose teardown is still
//   pending). A second Install while any record exists returns Conflict,
//   regardless of hook point. This is the explicit multi-hook-point policy:
//   a single provider instance never serves two hook points at once, so the
//   same event kind can never be delivered twice through this provider.
//   The runtime's defensive Uninstall(token) for the rejected attempt is a
//   no-op because the token does not match the active record.
// * Install accepts only a non-empty subset of the supported matrix with
//   valid HookPointId/HookToken (token.point == request.hook_point), a
//   non-null sink, and a bound HostSafePointDriver. Malformed requests return
//   InvalidArgument; unsupported/mismatched capabilities return Permission;
//   an in-flight install/teardown returns Conflict. None of these mutate
//   provider or port state.
// * The game-frame hook is registered for every successful install: it emits
//   the inline GameFrame event when that capability was requested, and it is
//   always the main-thread safe point that drains the runtime's deferred
//   Observe queue (client-only installs still need it to deliver their
//   queued events). The client listener is registered only when at least one
//   client lifecycle capability was requested.
// * Registration happens before the record is published; callbacks that
//   arrive during registration are dropped because no install is published
//   yet. If a registration returns an Error it is rolled back before Install
//   returns (Nothing is published). If a registration throws, the port may
//   have retained partial state: a non-published pending record is kept so
//   the runtime's defensive Uninstall(token) can retry idempotent cleanup.
//   If rollback itself fails, a pending record is likewise kept and the
//   error is returned; a later Uninstall(same_token) retries cleanup.
// * Uninstall only tears down the exact current token. Unknown, old, or
//   duplicate tokens return success without touching the current install.
//   For the matching token delivery stops before any port unregistration
//   call. Both registrations are attempted; if any unregistration fails the
//   record keeps only the still-held flags so a retry of Uninstall(same_token)
//   is idempotent. Runtime-side quarantine and retry semantics apply.
// * Destruction never calls the sink. It stops delivery and makes a
//   best-effort idempotent unregistration of anything still recorded.
//
// ## Threading and callback rules
//
// Status, Capabilities, Install, Uninstall and port callbacks run serially on
// the owning game main thread. There are no locks or atomics. Provider
// callbacks only build an event and call sink.Post (client events) or
// sink.Emit (GameFrame), plus the bound safe-point drain on a frame tick;
// they never call Install/Uninstall and never mutate the runtime through any
// other entry point. Sink/port errors and exceptions are swallowed at the
// callback boundary (fail closed, no throw into engine code). A direct
// Install/Uninstall attempt made reentrantly from inside a provider callback
// returns Conflict.
//
// ## Safe-point wiring (composition root, main thread)
//
//   auto provider =
//       std::make_unique<HostCallbackProvider>(MakeSourceModHostCallbackPort());
//   HostCallbackProvider* provider_ref = provider.get();
//   ingress_detail::IngressRuntimeDependencies deps;
//   deps.providers.push_back(std::move(provider));
//   auto runtime = ingress_detail::MakeIngressRuntime(std::move(deps));
//   provider_ref->BindSafePoint(*runtime); // required before Install
//   // ... runtime->Install(request) ...
//
// The runtime owns the provider; the EngineIngress* bound to the driver must
// outlive the provider. Bind/Unbind on the main thread only, never from a
// callback and never while a frame tick is running. On every game-frame tick
// the provider first runs HostSafePointDriver::Run (IngressRuntime::
// DrainSafePoint) to dispatch deferred Observe events, then emits the inline
// GameFrame event if that capability was installed. A bound runtime is
// required for Install (Permission otherwise) and for Status()/Capabilities()
// to report usable (fail-closed before wiring) even when only GameFrame is
// requested, so the frame hook always has its safe-point role.

#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace template_ext::binding
{

// source field values used by HostCallbackProvider events.
namespace host_callback_sources
{
inline constexpr std::uint32_t ClientListener = 1;
inline constexpr std::uint32_t GameFrameHook = 2;
} // namespace host_callback_sources

// The five capabilities advertised when the provider is usable (see matrix).
[[nodiscard]] std::span<const IngressCapability> HostCallbackCapabilities() noexcept;

// Sink half of the injectable host callback port. Implemented by
// HostCallbackProvider; implemented by test fakes to simulate a host.
class IHostCallbackSink
{
public:
    IHostCallbackSink() = default;
    virtual ~IHostCallbackSink() = default;
    IHostCallbackSink(const IHostCallbackSink&) = delete;
    IHostCallbackSink& operator=(const IHostCallbackSink&) = delete;
    IHostCallbackSink(IHostCallbackSink&&) = delete;
    IHostCallbackSink& operator=(IHostCallbackSink&&) = delete;

    // Main-thread client lifecycle callback. kind is one of the four client
    // kinds; client_or_max_clients is the client index (or max_clients for
    // ServerActivated). Must not throw.
    virtual void OnHostClientCallback(EventKind kind, int client_or_max_clients) noexcept = 0;

    // Main-thread game-frame hook callback (the safe-point tick). Must not
    // throw.
    virtual void OnHostGameFrame(bool simulating) noexcept = 0;
};

// Injectable host callback registration seam. The real implementation
// (sourcemod_host_callback.cpp) uses SourceMod::IClientListener via
// playerhelpers and ISourceMod::AddGameFrameHook via g_pSM; tests inject a
// fake. The core provider only sees this interface.
//
// Registration contract:
// * Status/Capabilities of the port are called on the main thread. Status
//   reports verified&&available only when every host interface the port needs
//   is actually present.
// * Register... returns success only when the sink will receive callbacks;
//   callbacks are invoked only on the main thread and never after the
//   matching Unregister... has returned success.
// * Register... with a null sink is InvalidArgument; registering a second
//   sink while one is held returns Conflict. On a returned Error the port
//   retains no registration; if Register... throws, Install assumes the
//   port may have retained one and still calls Unregister... (which must be
//   idempotent and safe when nothing is registered).
// * Unregister... with a sink that is not the currently registered one is a
//   no-op success. Unregister... never invokes the sink. It returns an Error
//   only when the host cannot remove the registration; the port must then
//   keep the registration recorded so a later retry can remove it.
// * Sink ownership: the host port only borrows IHostCallbackSink* (the
//   HostCallbackProvider is the concrete sink and is owned by the runtime);
//   Register... captures that pointer for the registration's lifetime, while
//   Unregister... uses its argument only during the call. Callbacks are never
//   delivered after Unregister... returns success or after the port is
//   destroyed.
class IHostCallbackPort
{
public:
    IHostCallbackPort() = default;
    virtual ~IHostCallbackPort() = default;
    IHostCallbackPort(const IHostCallbackPort&) = delete;
    IHostCallbackPort& operator=(const IHostCallbackPort&) = delete;
    IHostCallbackPort(IHostCallbackPort&&) = delete;
    IHostCallbackPort& operator=(IHostCallbackPort&&) = delete;

    [[nodiscard]] virtual IngressStatus Status() const = 0;

    [[nodiscard]] virtual Result<void> RegisterClientListener(
        IHostCallbackSink* sink STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;
    [[nodiscard]] virtual Result<void> UnregisterClientListener(IHostCallbackSink* sink
                                                                    STRICT_NOESCAPE) = 0;
    [[nodiscard]] virtual Result<void> RegisterGameFrameHook(
        IHostCallbackSink* sink STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;
    [[nodiscard]] virtual Result<void> UnregisterGameFrameHook(IHostCallbackSink* sink
                                                                   STRICT_NOESCAPE) = 0;
};

// Main-thread safe-point driver: owns the binding to the runtime's public
// DrainSafePoint entry point. Providers only know the runtime-owned event sink
// (Emit/Post), which deliberately cannot drain the queue, so the composition
// root binds the runtime after it has been created and before Install.
class HostSafePointDriver
{
public:
    static constexpr std::size_t kDrainAll = std::numeric_limits<std::size_t>::max();

    HostSafePointDriver() noexcept = default;
    HostSafePointDriver(const HostSafePointDriver&) = delete;
    HostSafePointDriver& operator=(const HostSafePointDriver&) = delete;
    HostSafePointDriver(HostSafePointDriver&&) = delete;
    HostSafePointDriver& operator=(HostSafePointDriver&&) = delete;

    // Pass nullptr to unbind. Must not be called from a provider callback or
    // while a frame tick/drain is in progress. The driver stores the raw port
    // pointer: the runtime (the ingress object) must outlive the provider that
    // owns this driver (the runtime owns the provider). Before Bind the driver
    // fails closed with Permission.
    void Bind(EngineIngress* ingress STRICT_LIFETIME_CAPTURE_BY_THIS,
              std::size_t max_events = kDrainAll) noexcept;
    void Unbind() noexcept
    {
        ingress_ = nullptr;
        max_events_ = kDrainAll;
    }

    [[nodiscard]] bool Bound() const noexcept { return ingress_ != nullptr; }
    [[nodiscard]] std::size_t MaxEvents() const noexcept { return max_events_; }

    // One safe-point drain. Fails with Permission when no runtime is bound
    // (fail closed); otherwise returns EngineIngress::DrainSafePoint.
    [[nodiscard]] Result<IngressDispatchReport> Run();

private:
    EngineIngress* ingress_ = nullptr;
    std::size_t max_events_ = kDrainAll;
};

// Concrete zero-hook provider implementing the private EngineIngress provider
// seam. See the file header for the full contract.
class HostCallbackProvider final : public ingress_detail::IIngressProvider, private IHostCallbackSink
{
public:
    // A null port produces a permanently unavailable provider: Status()
    // reports verified=false/available=false, Capabilities() is empty and
    // Install fails closed with Permission.
    explicit HostCallbackProvider(std::unique_ptr<IHostCallbackPort> port) noexcept;
    ~HostCallbackProvider() override;

    HostCallbackProvider(const HostCallbackProvider&) = delete;
    HostCallbackProvider& operator=(const HostCallbackProvider&) = delete;
    HostCallbackProvider(HostCallbackProvider&&) = delete;
    HostCallbackProvider& operator=(HostCallbackProvider&&) = delete;

    // verified&&available only when the port reports both and a safe-point
    // driver is bound; a null/unavailable/throwing port or an unwired driver
    // fails closed.
    [[nodiscard]] IngressStatus Status() const override;

    // The five matrix capabilities when the provider is usable (port available
    // and safe-point driver bound); empty otherwise.
    [[nodiscard]] std::vector<IngressCapability> Capabilities() const override;

    [[nodiscard]] Result<void> Install(const ingress_detail::IngressProviderInstallRequest& request) override;
    [[nodiscard]] Result<void> Uninstall(const ingress_detail::IngressProviderUninstallRequest& request) override;

    // Safe-point wiring. BindSafePoint is a convenience for
    // SafePointDriver().Bind(&ingress, max_events). Required before Install.
    [[nodiscard]] HostSafePointDriver& SafePointDriver() noexcept { return safe_point_; }
    [[nodiscard]] const HostSafePointDriver& SafePointDriver() const noexcept { return safe_point_; }
    void BindSafePoint(EngineIngress& ingress, std::size_t max_events = HostSafePointDriver::kDrainAll) noexcept
    {
        safe_point_.Bind(&ingress, max_events);
    }

    // True only while a published install is delivering events (between a
    // successful Install and the start of Uninstall for its token).
    [[nodiscard]] bool Installed() const noexcept;

private:
    struct InstallRecord
    {
        InstallRecord(HookToken token_, HookPointId point_) noexcept
            : token(token_), point(point_) {}

        HookToken token;
        HookPointId point;
        std::vector<IngressCapability> capabilities;
        ingress_detail::IIngressEventSink* sink = nullptr;
        bool client_registered = false;
        bool frame_registered = false;
        bool published = false;
        bool delivering = false;
    };

    void OnHostClientCallback(EventKind kind, int client_or_max_clients) noexcept override;
    void OnHostGameFrame(bool simulating) noexcept override;

    [[nodiscard]] bool PortUsable() const noexcept;
    [[nodiscard]] std::optional<Error> RollbackRegistrations(InstallRecord& record) noexcept;

    std::unique_ptr<IHostCallbackPort> port_;
    HostSafePointDriver safe_point_;
    std::optional<InstallRecord> record_;
    std::uint64_t next_sequence_ = 0;
    int callback_depth_ = 0;
};

// SDK-free declaration of the SourceMod public-callback port factory.
// Implemented in sourcemod_host_callback.cpp. The port object itself is
// always constructible; Status() fails closed when playerhelpers/g_pSM are
// unavailable.
[[nodiscard]] std::unique_ptr<IHostCallbackPort> MakeSourceModHostCallbackPort();

} // namespace template_ext::binding
