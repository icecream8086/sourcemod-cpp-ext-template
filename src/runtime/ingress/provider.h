#pragma once

// Private SDK-free provider seam for EngineIngress.
//
// This header is NOT part of the public port (include/template_ext/engine_ingress.h).
// It is included by the runtime implementation, by host-test fake providers and
// by concrete providers (for example the zero-hook host-callback provider or a
// typed hook provider). Concrete providers may live under src/binding/ingress/
// and may use engine headers there, but the interface below is SDK-free and no
// engine or hook-library type may appear in it.
//
// ## Provider contract
//
// * Threading: Status, Capabilities, Install and Uninstall are invoked only by
//   the owning IngressRuntime on its single owner (game main) thread. Sink
//   Emit/Post must also be called only on that thread. No provider-side worker
//   may call the sink directly; marshal to the main thread first.
//
// * Status/Capabilities: report what the provider can actually do. The runtime
//   excludes a provider whose status is not verified&&available, or whose
//   capability report is malformed (zero event kind, invalid mode, or
//   Intercept with synchronous=false), or that reports both synchronous flags
//   for one (event_kind, mode). Such failures fail closed; the runtime never
//   trusts an unverified provider's capability list.
//
// * Install(request): install all requested capabilities for request.token at
//   request.hook_point and start delivering events through request.sink.
//   - request.capabilities is borrowed for the duration of the call only.
//   - request.sink remains valid until a successful Uninstall for the token or
//     until the runtime is destroyed.
//   - If Install fails, the provider must remove anything it partially
//     installed before returning. The runtime additionally calls
//     Uninstall(token) defensively for every provider it attempted (including
//     the failing provider); Uninstall must therefore be idempotent and safe
//     for tokens that were never fully installed.
//   - Events emitted before Install returns success are rejected by the
//     runtime because the token is not published yet. Start delivery after
//     success.
//   - The provider must not throw across this boundary; the runtime catches
//     exceptions and converts them to Internal errors anyway.
//
// * Uninstall(request): remove the installation for request.token. Idempotent:
//   removing an already-removed or never-installed token returns success. A
//   provider that cannot tear down returns an Error; the runtime then keeps
//   the hook point quarantined and retries Uninstall(faulted_token) later with
//   the same request. The provider must not call the sink once Uninstall has
//   returned success, and must treat the sink as invalid after the runtime has
//   been destroyed (the runtime destroys providers after its best-effort
//   teardown calls).
//
// * Event delivery: call sink.Emit for capabilities with synchronous=true at
//   the origin (main-thread callback/hook) when a verdict is needed or inline
//   notification is desired, and sink.Post for deferred Observe capabilities.
//   Posting an Intercept event is rejected by the runtime. The provider must
//   fill IngressEvent::token with the exact token from the install request,
//   set kind/mode to an installed capability, keep args/data self-contained
//   (no pointers), and respect arg_count <= kIngressMaxArgs and
//   data_size <= kIngressInlineBytes. Emit returns:
//     Ok(verdict) - verdict for Intercept (Ignore => run original path);
//                   always Ignore for Observe.
//     Error       - fail closed: for Intercept behave as Ignore; never let an
//                   error or exception escape into engine code.
//
// * Provider ownership: unique_ptr owned by IngressRuntime. The runtime calls
//   Uninstall for all active and quarantined installs when destroyed, then
//   destroys providers. Provider destructors must not call the sink.
//
// * Sink ownership and destruction order: the sink is a value member of the
//   runtime's Impl, never owned by a provider. Impl declares sink_ before
//   providers_, so providers_ are destroyed before sink_ even without the
//   explicit best-effort teardown in ~Impl. Providers must still treat the
//   sink as invalid once runtime destruction begins; the runtime has already
//   attempted Uninstall for every active and quarantined install at that
//   point. A provider holds the sink only as a borrowed pointer for the
//   lifetime of one install and never stores request.capabilities (borrowed
//   for the Install call only).
//
// * Wiring a concrete provider (host-callback or typed hook):
//     IngressRuntimeDependencies deps;
//     deps.config.queue_capacity = 128;
//     deps.providers.push_back(std::make_unique<MyProvider>(...));
//     std::unique_ptr<IngressRuntime> runtime = MakeIngressRuntime(std::move(deps));
//     EngineIngress& ingress = *runtime; // hand the public port to consumers
//   MyProvider implements IIngressProvider. It lives wherever the concrete
//   engine bindings are allowed (for example src/binding/ingress/); consumers
//   of EngineIngress never include this header.
//
// * Unique primary provider: the runtime routes each (event_kind, mode) to the
//   single usable provider claiming it. A provider must not install or emit a
//   capability claimed by another usable provider; conflicting claims are
//   rejected deterministically (Conflict) before any provider call.

#include "template_ext/engine_ingress.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace template_ext::ingress_detail
{

// Runtime-owned sink handed to a provider for the lifetime of an install.
// The runtime re-validates token, installed capability and delivery mode on
// every call; failures never touch runtime state or handler chains.
class IIngressEventSink
{
public:
    IIngressEventSink() = default;
    virtual ~IIngressEventSink() = default;
    IIngressEventSink(const IIngressEventSink&) = delete;
    IIngressEventSink& operator=(const IIngressEventSink&) = delete;

    // Synchronous inline delivery at the origin call (main thread). Only valid
    // for installed capabilities with synchronous=true. Returns the folded
    // Intercept verdict, or Ignore for Observe.
    [[nodiscard]] virtual Result<IngressVerdict> Emit(const IngressEvent& event) = 0;

    // Deferred Observe delivery into the bounded queue. Intercept is rejected.
    [[nodiscard]] virtual Result<void> Post(const IngressEvent& event) = 0;
};

struct IngressProviderInstallRequest
{
    HookPointId hook_point;
    HookToken token;
    std::span<const IngressCapability> capabilities{}; // borrowed for this call only
    IIngressEventSink* sink = nullptr;                 // borrowed until successful Uninstall / runtime destruction
};

struct IngressProviderUninstallRequest
{
    HookPointId hook_point;
    HookToken token;
    std::span<const IngressCapability> capabilities{}; // borrowed for this call only
};

class IIngressProvider
{
public:
    IIngressProvider() = default;
    virtual ~IIngressProvider() = default;
    IIngressProvider(const IIngressProvider&) = delete;
    IIngressProvider& operator=(const IIngressProvider&) = delete;

    [[nodiscard]] virtual IngressStatus Status() const = 0;
    [[nodiscard]] virtual std::vector<IngressCapability> Capabilities() const = 0;
    // request (including its capabilities span) is borrowed for this call
    // only; only request.sink is retained by the provider until teardown.
    [[nodiscard]] virtual Result<void> Install(const IngressProviderInstallRequest& request) = 0;
    [[nodiscard]] virtual Result<void> Uninstall(const IngressProviderUninstallRequest& request) = 0;
};

struct IngressRuntimeDependencies
{
    IngressRuntimeConfig config{};
    std::vector<std::unique_ptr<IIngressProvider>> providers{};
};

// Defensive monotonic subscription entry-id allocator used by IngressRuntime.
// Entry id 0 is reserved as "no entry": the first id is 1, and the counter
// wraps from the maximum value back to 1 (skipping 0) after 2^64 allocations.
// Exposed in this private header so host tests can exercise the wrap edge
// without allocating 2^64 subscriptions.
[[nodiscard]] inline std::uint64_t NextSubscriptionEntryId(std::uint64_t& counter) noexcept
{
    if (counter == std::numeric_limits<std::uint64_t>::max())
    {
        counter = 0;
    }
    ++counter;
    return counter;
}

// Defined in src/runtime/ingress/ingress_runtime.cpp. This is the only way to
// bind providers to an IngressRuntime; the public port stays free of provider
// types.
struct IngressRuntimeAccess
{
    [[nodiscard]] static std::unique_ptr<IngressRuntime> Create(IngressRuntimeDependencies dependencies);
};

// Convenience factory for concrete providers (src/binding/ingress/...),
// host-test fakes and unit tests. Returns nullptr never; allocation failure
// propagates as std::bad_alloc.
[[nodiscard]] inline std::unique_ptr<IngressRuntime> MakeIngressRuntime(IngressRuntimeDependencies dependencies)
{
    return IngressRuntimeAccess::Create(std::move(dependencies));
}

} // namespace template_ext::ingress_detail
