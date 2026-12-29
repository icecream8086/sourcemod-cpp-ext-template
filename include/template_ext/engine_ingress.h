#pragma once

// EngineIngress: SDK-free inbound event port and single-main-thread runtime.
//
// This header is the stable public contract of the ingress layer. It contains
// no engine SDK types, no hook-library types and no provider implementation
// types. Providers implement a private seam (see the internal
// provider header under src/runtime/ingress) and are supplied to an
// IngressRuntime through an internal factory.
//
// ## Semantics overview
//
// * Event kinds are extensible, non-zero integer identifiers. A small set of
//   well-known ids lives in event_kinds; providers may use other non-zero ids
//   for provider-specific events. EventKind cannot be default constructed and
//   zero cannot be represented; EventKind::TryFromValue(0) is nullopt.
//
// * An IngressCapability describes one (event_kind, mode, synchronous) tuple
//   a provider can serve. Intercept is only meaningful for synchronous= true:
//   a decision must be returned to the origin call. Observe may be synchronous
//   (inline notification) or asynchronous (queued until a safe point).
//   Every (event_kind, mode) pair is served by exactly one primary provider.
//   If two usable providers claim the same pair, that pair is in conflict and
//   cannot be installed (deterministic Conflict error, no duplicate delivery).
//
// * An install request is transactional. Every requested capability must be
//   available from a unique usable provider. Providers are installed as one
//   unit; if any provider install fails, already attempted providers are
//   uninstalled again and no token/subscription becomes visible. The install
//   generation is consumed before any provider is called and is never reused,
//   so a failed attempt cannot resurrect an old token.
//
// * Uninstall is synchronous. The token stops being active and all of its
//   subscriptions are removed before provider teardown begins, so handlers are
//   never invoked for a token whose uninstall has been attempted, even when
//   provider teardown fails. A failed teardown puts the hook point into the
//   Quarantined state: no active token exists, nobody is dispatched to, and a
//   new install for that hook point is rejected until a retry of
//   Uninstall(faulted_token) succeeds. Old/unknown/duplicate tokens are
//   rejected with NotFound and never touch a newer install.
//
// * Event delivery. Providers receive an opaque sink at install time. Sink
//   emission validates the token against the hook point's current active
//   install, validates that (event_kind, mode) is installed, and validates
//   the operation against the synchronous flag and mode:
//     - Emit: synchronous inline delivery at the origin call (owner thread),
//       allowed only when the installed capability has synchronous=true.
//       Observe notifies all handlers inline and yields Ignore. Intercept folds
//       handler verdicts (see IngressDecision) and returns the verdict.
//     - Post: deferred Observe delivery into the bounded FIFO queue. Posting an
//       Intercept event is rejected. DrainSafePoint dispatches queued Observe
//       events in FIFO order; every event is re-validated at dispatch time, so
//       events left over from an uninstalled or reinstalled hook point are
//       dropped without invoking handlers.
//   Rejected/malformed ingestion calls never modify install state,
//   subscriptions or queue depth, and neither rejected nor stale events ever
//   invoke a handler. DrainSafePoint removes stale queued entries (counted as
//   dropped_stale) without dispatching them.
//
// * Session liveness. The runtime only checks that the event token equals the
//   hook point's current active HookToken (point, session generation, install
//   generation). It cannot know whether the session is still attached or
//   whether entity handles/epochs are still valid. Handlers must re-validate
//   session liveness and handle validity in the protocol kernel before
//   mutating protocol state (fail-closed there as well).
//
// * Threading. IngressRuntime is NOT thread-safe and provides no locks or
//   atomics. Install, Uninstall, Subscribe, Unsubscribe, EmitEvent, PostEvent
//   and DrainSafePoint, as well as provider calls into the sink, must be
//   invoked serially on the owning (game main) thread. Worker threads must
//   not call the runtime directly; a cross-thread completion path would need
//   to marshal into the main thread before posting. DrainSafePoint is the
//   main-thread safe point; synchronous EmitEvent runs inline at the origin
//   call because the provider needs its verdict before returning. No physical
//   liveness or fairness is promised.
//
// * Reentrancy. Handlers may call read-only queries, but must not call any
//   mutating entry point (Install/Uninstall/Subscribe/Unsubscribe/EmitEvent/
//   PostEvent/DrainSafePoint) on the same runtime. Such reentrant calls are
//   rejected with Conflict and leave state unchanged; this protects handler
//   and subscription lifetime during dispatch.
//
// * Handler lifetime. Handlers are caller-owned objects stored by raw pointer.
//   A handler registered through Install or Subscribe must outlive every lease
//   that owns its registration. Install and Subscribe return move-only RAII
//   leases; destroying a lease (or calling its Unbind()) removes that
//   registration before returning, and after that the runtime does not call
//   the handler again for that registration (queued events are dropped at
//   dispatch by token check). Declare leases before the handler (or release
//   them explicitly) so the lease is destroyed first. The raw Uninstall /
//   Unsubscribe primitives remain available for explicit teardown and retry
//   flows.
//
// * Lease lifetime. Leases reference the port through a shared lifetime anchor
//   instead of a raw pointer, so a lease may be destroyed after its runtime
//   (or binding) has already been destroyed: in that case the lease just
//   forgets its registration. There is no per-lease heap allocation. Leases
//   must still be destroyed on the owning main thread outside handler dispatch
//   (destruction while a handler is running is a contract violation: the
//   reentrant unbind is rejected with Conflict and the registration remains
//   until the token is uninstalled).
//
// * Exceptions. Provider and handler exceptions are caught at their call
//   boundaries and converted to Result errors / handler-failure counts. Only
//   memory allocation failures from the runtime's own containers may escape.
//   Destroying an IngressRuntime never throws; it performs best-effort
//   teardown and ignores provider errors.

#include "template_ext/lifetime.hpp"
#include "template_ext/ignore_exception.h"
#include "template_ext/protocol_types.h"
#include "template_ext/result.h"

#include <algorithm>
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace template_ext
{

// Extensible non-zero event kind identifier. 0 is reserved as invalid.
// EventKind is defined here (not in protocol_types.h) because it belongs to
// the ingress vocabulary only.
struct EventKindTag;
using EventKind = StrongId<EventKindTag, std::uint32_t>;

// Small set of well-known event kinds. Ids 1..7 are reserved for these
// definitions; providers may invent other non-zero ids (for example starting
// at 256) for provider-specific events. The payload meaning of each event
// kind is part of the provider/handler contract; the runtime treats args and
// inline data as opaque bytes.
namespace event_kinds
{
inline constexpr EventKind ClientConnected = EventKind::Valid(1);
inline constexpr EventKind ClientPutInServer = EventKind::Valid(2);
inline constexpr EventKind ClientDisconnected = EventKind::Valid(3);
inline constexpr EventKind ServerActivated = EventKind::Valid(4);
inline constexpr EventKind GameFrame = EventKind::Valid(5);
inline constexpr EventKind SoundEmit = EventKind::Valid(6);
inline constexpr EventKind Damage = EventKind::Valid(7);
} // namespace event_kinds

enum class IngressMode : std::uint8_t
{
    Observe = 0,
    Intercept = 1,
};

// Intercept verdict returned from a synchronous Emit at the origin call:
//   Ignore    - do not alter the engine's original behaviour.
//   Override  - substitute the intercepted operation's scalar return value
//               with IngressVerdict::result; the original path may still run.
//   Supercede - skip the original engine operation entirely and use
//               IngressVerdict::result as its synthetic return value.
// Applying a verdict to real engine behaviour is the typed provider thunk's
// responsibility; the runtime only computes the deterministic folded verdict.
// For Observe events verdicts are ignored and Emit yields Ignore/0.
//
// Fold policy over subscribers in registration order:
//   Supercede > Override > Ignore.
//   - The first Supercede wins and stops calling later handlers.
//   - Otherwise the last Override wins (with its result).
//   - If no handler overrides, the verdict is Ignore with result 0.
enum class IngressDecision : std::uint8_t
{
    Ignore = 0,
    Override = 1,
    Supercede = 2,
};

struct IngressVerdict
{
    IngressDecision decision = IngressDecision::Ignore;
    std::uint64_t result = 0;

    friend constexpr bool operator==(const IngressVerdict&, const IngressVerdict&) noexcept = default;
};

// A capability is exactly (event_kind, mode, synchronous). Intercept with
// synchronous=false is malformed and is never reported as available.
// Comparable (==, <=>), sortable and hashable (IngressCapabilityHash and
// std::hash<IngressCapability>).
struct IngressCapability
{
    EventKind event_kind;
    IngressMode mode = IngressMode::Observe;
    bool synchronous = false;

    friend constexpr bool operator==(const IngressCapability&, const IngressCapability&) noexcept = default;
    friend constexpr auto operator<=>(const IngressCapability& lhs, const IngressCapability& rhs) noexcept
    {
        return std::tuple(lhs.event_kind.value(), static_cast<std::uint8_t>(lhs.mode), lhs.synchronous) <=>
               std::tuple(rhs.event_kind.value(), static_cast<std::uint8_t>(rhs.mode), rhs.synchronous);
    }
};

struct IngressCapabilityHash
{
    [[nodiscard]] std::size_t operator()(const IngressCapability& capability) const noexcept
    {
        std::size_t h = std::hash<std::uint32_t>{}(capability.event_kind.value());
        h = h * 131u + static_cast<std::size_t>(capability.mode);
        h = h * 131u + (capability.synchronous ? 1u : 0u);
        return h;
    }
};

// Aggregate runtime status, computed from all registered providers on each
// call. Fail-closed defaults: verified=false, available=false.
//   verified  - at least one provider is registered; every provider's
//               Status()/Capabilities() call succeeded and reported
//               verified=true, available=true and well-formed capabilities;
//               and no two usable providers claim the same (event_kind, mode).
//   available - at least one validated, non-conflicted capability is currently
//               available (that is, Capabilities() is non-empty).
// Callers that need a specific capability must query Supports() or install it;
// capability resolution is always per (event_kind, mode) against usable
// providers, so an unhealthy unrelated provider makes verified=false without
// silently substituting a different provider.
struct IngressStatus
{
    bool verified = false;
    bool available = false;
    std::string detail;
};

// Identity of one installed hook point. All three components are strong
// non-zero identifiers, so a HookToken cannot be default constructed and an
// all-zero token cannot be represented: it is only ever built from a valid
// install request/lease. Comparison includes the hook point, session
// generation and install generation. InstallGeneration is global and
// monotonically increasing. valid() is retained as a compatibility predicate
// and is always true; absent tokens are expressed as std::optional<HookToken>.
struct HookToken
{
    HookPointId point;
    SessionGeneration session;
    InstallGeneration install;

    HookToken() = delete;
    constexpr HookToken(HookPointId point_, SessionGeneration session_,
                        InstallGeneration install_) noexcept
        : point(point_), session(session_), install(install_) {}

    [[nodiscard]] constexpr bool valid() const noexcept { return true; }
    friend constexpr bool operator==(HookToken, HookToken) noexcept = default;
    friend constexpr auto operator<=>(HookToken, HookToken) noexcept = default;
};

// Fixed inline capacity of an IngressEvent. Bump these constants (and the ABI
// of every provider/handler compiled against this header) only deliberately.
inline constexpr std::size_t kIngressMaxArgs = 4;
inline constexpr std::size_t kIngressInlineBytes = 64;

// Self-contained, trivially copyable event envelope. No pointer, reference or
// span into engine memory may be stored: queued events are copied by value and
// may be dispatched after the originating call has returned. args and data are
// opaque to the runtime; their per-kind meaning belongs to the provider and
// handler contract. arg_count must be <= kIngressMaxArgs and data_size must be
// <= kIngressInlineBytes; bytes beyond those counts are ignored. source and
// sequence are optional provider diagnostics (for example, origin id and
// per-origin counter) and do not affect runtime validation.
struct IngressEvent
{
    // Both are strong non-zero types, so an event cannot be default
    // constructed: build it as IngressEvent{token, kind, mode} and then fill
    // the optional diagnostics/source/args fields.
    HookToken token;
    EventKind kind;
    IngressMode mode = IngressMode::Observe;
    std::uint32_t source = 0;
    std::uint32_t arg_count = 0;
    std::uint64_t sequence = 0;
    std::array<std::uint64_t, kIngressMaxArgs> args{};
    std::uint32_t data_size = 0;
    std::array<std::byte, kIngressInlineBytes> data{};

    friend constexpr bool operator==(const IngressEvent&, const IngressEvent&) noexcept = default;
};

static_assert(std::is_trivially_copyable_v<IngressEvent>, "IngressEvent must stay trivially copyable");
static_assert(std::is_trivially_copyable_v<HookToken>, "HookToken must stay trivially copyable");
static_assert(std::is_trivially_copyable_v<IngressCapability>, "IngressCapability must stay trivially copyable");

// Caller-owned event handler. OnEvent is invoked only on the owning main
// thread: inline from EmitEvent for synchronous capabilities, or from
// DrainSafePoint for queued Observe events. A handler must not allow
// exceptions to escape (the runtime catches them and reports an error /
// handler failure) and must not re-enter mutating runtime methods.
class IngressHandler
{
public:
    virtual ~IngressHandler() = default;

    [[nodiscard]] virtual IngressVerdict OnEvent(const IngressEvent& event) = 0;
};

// Additive non-virtual handler form for the hot dispatch path.
// A reference is passed by value and stored as an (context, callback) pair;
// the runtime calls callback(context, event) directly instead of going through
// a virtual OnEvent. Both fields are caller-owned and must outlive every lease
// that owns the registration, exactly like an IngressHandler* (the runtime
// stores raw values and never takes ownership). callback must be non-null;
// context may be null. Exceptions and invalid decisions are caught/mapped by
// the runtime with the same semantics as IngressHandler::OnEvent. The hot
// dispatch path performs no per-event allocation.
struct IngressHandlerRef
{
    void* context = nullptr;
    IngressVerdict (*callback)(void*, const IngressEvent&) = nullptr;
};

// Public install request. capabilities is borrowed only for the duration of
// Install() and is never stored. handler (optional, caller-owned) is stored
// and subscribed to every requested capability for the lifetime of the
// returned install lease: destroying/unbinding that lease (or calling
// Uninstall, Unsubscribe, or destroying the runtime) removes these implicit
// subscriptions before provider teardown. The handler must outlive the lease.
struct IngressInstallRequest
{
    HookPointId hook_point;
    SessionGeneration session;
    std::span<const IngressCapability> capabilities{};
    IngressHandler* handler = nullptr;
};

enum class HookPointState : std::uint8_t
{
    Idle = 0,
    Installed = 1,
    Quarantined = 2, // teardown failed; no active token/subscribers; reinstall blocked
};

// Result of one DrainSafePoint call. processed = events popped from the queue
// (<= max_events). dispatched = validated Observe events handed to the
// subscriber chain (which may be empty). dropped_stale = token no longer
// active (uninstalled, reinstalled, quarantined). dropped_invalid = malformed
// event or non-Observe/absent capability. handler_failures = number of
// throwing handler invocations (dispatch continues).
struct IngressDispatchReport
{
    std::size_t processed = 0;
    std::size_t dispatched = 0;
    std::size_t dropped_stale = 0;
    std::size_t dropped_invalid = 0;
    std::size_t handler_failures = 0;

    friend constexpr bool operator==(const IngressDispatchReport&, const IngressDispatchReport&) noexcept = default;
};

struct IngressRuntimeConfig
{
    // Bounded FIFO for deferred Observe events. 0 disables deferred delivery
    // (PostEvent fails with Conflict). Capacity is fixed at construction.
    std::size_t queue_capacity = 64;

    // Global install generation upper bound. 0 makes every install fail
    // closed. The default is the full uint64 range; the last representable
    // generation is used at most once and exhaustion returns Conflict without
    // wrapping. Exposed for tests and for bounded deployments.
    std::uint64_t max_install_generation = std::numeric_limits<std::uint64_t>::max();
};

class EngineIngress;

namespace ingress_detail
{
// Internal lifetime anchor shared between an EngineIngress port and its
// leases. Not part of the stable port. owner is read and written only on the
// owning main thread (the runtime's serial contract); the shared_ptr control
// block keeps the anchor alive while any lease still references it.
struct LeaseLink
{
    EngineIngress* owner = nullptr;
};
} // namespace ingress_detail

// Move-only RAII handle for one Subscribe() registration (one subscription
// entry, identified by entry_id). Destroying an armed lease removes exactly
// that entry via UnsubscribeEntry(); sibling entries (including other
// subscriptions of the same handler) are untouched. A lease may safely be
// destroyed after its runtime: the anchor owner is null and the lease just
// disarms. Leases are created by EngineIngress implementations only.
class IngressSubscription
{
public:
    IngressSubscription() noexcept = default;
    IngressSubscription(IngressSubscription&& other) noexcept;
    IngressSubscription& operator=(IngressSubscription&& other) noexcept;
    IngressSubscription(const IngressSubscription&) = delete;
    IngressSubscription& operator=(const IngressSubscription&) = delete;
    ~IngressSubscription() noexcept;

    // Local armed state; never queries the runtime.
    [[nodiscard]] bool Active() const noexcept;
    explicit operator bool() const noexcept { return Active(); }
    // Token of the subscription while armed; nullopt when empty/moved-from,
    // released or unbound.
    [[nodiscard]] std::optional<HookToken> Token() const noexcept;
    // Explicit unbind; idempotent. Returns ok for an empty/disarmed lease or
    // when the runtime is already gone (or the entry is already removed:
    // NotFound is normalized to ok). Reentrant calls during handler dispatch
    // return Conflict and keep the lease armed. Any other error (or ok)
    // disarms the lease.
    [[nodiscard]] Result<void> Unbind();
    // Drop RAII ownership without removing the entry (raw Unsubscribe /
    // Uninstall semantics apply afterwards).
    void Release() noexcept;

private:
    friend class IngressRuntime;
    IngressSubscription(std::weak_ptr<ingress_detail::LeaseLink> link, HookToken token,
                        std::uint64_t entry_id) noexcept;

    std::weak_ptr<ingress_detail::LeaseLink> link_;
    std::optional<HookToken> token_;
    std::uint64_t entry_id_ = 0;
    bool armed_ = false;
};

// Move-only RAII handle for one Install() registration. Destroying an armed
// lease synchronously calls Uninstall(token); a failed teardown is discarded
// by the destructor but leaves the hook point Quarantined (retry through
// FaultedToken(point) + Uninstall(faulted)). A lease may safely be destroyed
// after its runtime: the anchor owner is null and the lease just disarms.
// Leases are created by EngineIngress implementations only.
class IngressInstallLease
{
public:
    IngressInstallLease() noexcept = default;
    IngressInstallLease(IngressInstallLease&& other) noexcept;
    IngressInstallLease& operator=(IngressInstallLease&& other) noexcept;
    IngressInstallLease(const IngressInstallLease&) = delete;
    IngressInstallLease& operator=(const IngressInstallLease&) = delete;
    ~IngressInstallLease() noexcept;

    [[nodiscard]] bool Active() const noexcept;
    explicit operator bool() const noexcept { return Active(); }
    [[nodiscard]] std::optional<HookToken> Token() const noexcept;
    // Explicit uninstall; idempotent. Returns ok when the runtime is gone or
    // the token is already inactive (NotFound normalized to ok). A provider
    // teardown failure disarms the lease and returns the error (the hook point
    // stays Quarantined; retry via FaultedToken + Uninstall). A reentrant call
    // during handler dispatch returns Conflict and keeps the lease armed.
    [[nodiscard]] Result<void> Unbind();
    // Hand the raw token back without uninstalling. The caller becomes
    // responsible for Uninstall(token) / Unsubscribe(...) cleanup.
    [[nodiscard]] std::optional<HookToken> Release() noexcept;

private:
    friend class IngressRuntime;
    IngressInstallLease(std::weak_ptr<ingress_detail::LeaseLink> link, HookToken token) noexcept;

    std::weak_ptr<ingress_detail::LeaseLink> link_;
    std::optional<HookToken> token_;
    bool armed_ = false;
};

// Stable public ingress port. Object is non-copyable and non-movable.
class EngineIngress
{
public:
    EngineIngress(const EngineIngress&) = delete;
    EngineIngress& operator=(const EngineIngress&) = delete;
    EngineIngress(EngineIngress&&) = delete;
    EngineIngress& operator=(EngineIngress&&) = delete;

    [[nodiscard]] virtual IngressStatus Status() const = 0;

    // Sorted (event_kind, mode, synchronous) list of validated capabilities
    // currently available from unique usable providers.
    [[nodiscard]] virtual std::vector<IngressCapability> Capabilities() const = 0;

    [[nodiscard]] bool Supports(const IngressCapability& capability) const
    {
        const std::vector<IngressCapability> available = Capabilities();
        return std::find(available.begin(), available.end(), capability) != available.end();
    }

    // Transactional install of one hook point. Returns an armed
    // IngressInstallLease on success; *lease.Token() is the new token. The
    // lease owns the registration: destroying it (or lease.Unbind()) performs
    // Uninstall(token). request (including its capabilities span) is borrowed
    // only for the duration of this call and is never stored; only
    // request.handler is retained (caller-owned, must outlive the lease) until
    // the lease is unbound/uninstalled. Passing a temporary request is
    // therefore safe. Validation failures before provider installation leave
    // hooks, subscriptions and install generation unchanged. Once provider
    // installation starts, the attempt consumes one install generation even
    // when provider Install fails and rollback succeeds; the failed attempt
    // publishes no token, leaves no active hook record and returns no lease.
    // Errors (a failed rollback additionally quarantines the hook point):
    //   InvalidArgument - invalid point/session/capability list or malformed
    //                     capability (including Intercept with synchronous=false)
    //   Conflict        - hook point already installed/quarantined, conflicting
    //                     capability ownership, or install generation exhausted
    //   Permission      - a requested capability is not available, or only with
    //                     a different synchronous flag
    //   <provider kind> - provider Install failed and rollback succeeded
    //   Internal        - provider threw, or rollback failed (quarantined)
    [[nodiscard]] virtual Result<IngressInstallLease> Install(const IngressInstallRequest& request) = 0;

    // Withdraw the current token and synchronously tear down its providers.
    // Stale/duplicate/unknown tokens return NotFound and never affect a newer
    // install. Provider teardown failure returns that error and leaves the
    // hook point Quarantined (token retrievable via FaultedToken); repeated
    // Uninstall(faulted_token) retries idempotent provider teardown.
    [[nodiscard]] virtual Result<void> Uninstall(const HookToken& token) = 0;

    // Add one subscriber entry for an installed capability of the current
    // token and return its RAII lease. Destroying the lease removes only this
    // entry (exact entry id); the same handler may hold several independent
    // subscriptions. Error: Conflict (reentrant), InvalidArgument (null
    // handler or malformed capability), NotFound (token not current or
    // capability not installed). The handler must outlive the returned lease.
    [[nodiscard]] virtual Result<IngressSubscription> Subscribe(
        const HookToken& token, const IngressCapability& capability,
        IngressHandler* handler STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;

    // Remove every subscription of handler under the current token.
    // Error: Conflict (reentrant), InvalidArgument (null handler), NotFound
    // (token not current or handler not subscribed).
    [[nodiscard]] virtual Result<void> Unsubscribe(const HookToken& token,
                                                   const IngressHandler* handler) = 0;

    // Read-only queries. All are safe during handler dispatch.
    [[nodiscard]] virtual std::optional<HookToken> ActiveToken(HookPointId point) const = 0;
    [[nodiscard]] virtual bool IsActive(const HookToken& token) const = 0;
    [[nodiscard]] virtual HookPointState HookStateOf(HookPointId point) const = 0;
    // Token of a Quarantined hook point (failed uninstall, or failed install
    // whose rollback also failed); nullopt when Idle or Installed. Pass it to
    // Uninstall() to retry idempotent provider teardown.
    [[nodiscard]] virtual std::optional<HookToken> FaultedToken(HookPointId point) const = 0;
    // Number of subscription entries (handler, capability) for the active
    // install of point; 0 for Idle or Quarantined points.
    [[nodiscard]] virtual std::size_t SubscriberCount(HookPointId point) const = 0;
    [[nodiscard]] virtual std::size_t QueueCapacity() const = 0;
    // Pending deferred events. Uninstall does not scan the queue: entries whose
    // token became stale still occupy a slot until DrainSafePoint drops them
    // (bounded, fail-closed; the queue never overflows by evicting entries).
    [[nodiscard]] virtual std::size_t QueueDepth() const = 0;

    // Synchronous inline delivery at the origin call (owner thread). Requires
    // an installed capability with synchronous=true. Errors:
    //   Conflict       - reentrant call
    //   InvalidArgument- malformed event envelope/token fields
    //   NotFound       - token is stale, forged or from another hook point
    //   Permission     - (kind, mode) not installed, or capability is asynchronous
    //   Internal       - a handler threw or returned an invalid decision
    // On any error no runtime state changes; for Intercept the provider must
    // fail closed (treat the error as Ignore).
    [[nodiscard]] virtual Result<IngressVerdict> EmitEvent(const IngressEvent& event) = 0;

    // Queue an Observe event for the next DrainSafePoint. Requires an installed
    // capability for (kind, mode). Errors: Conflict (reentrant or queue full),
    // InvalidArgument (malformed event), NotFound (stale/unknown token),
    // Permission ((kind, mode) not installed, or mode is Intercept).
    [[nodiscard]] virtual Result<void> PostEvent(const IngressEvent& event) = 0;

    // Main-thread safe point: pop and dispatch at most max_events queued
    // events in FIFO order. Stale/invalid events are dropped without invoking
    // handlers. Handler exceptions are counted in the report and do not abort
    // the drain. Only Conflict (reentrant) is returned as an error.
    [[nodiscard]] virtual Result<IngressDispatchReport> DrainSafePoint(
        std::size_t max_events = std::numeric_limits<std::size_t>::max()) = 0;

protected:
    // Creates the shared lease anchor (one allocation per port object).
    EngineIngress();
    // Fallback disarm of the anchor; concrete runtimes call DisarmLeases()
    // first in their own destructor so leases destroyed inside the destructor
    // body never call a partially destroyed runtime.
    virtual ~EngineIngress();
    // Idempotent; clears the anchor owner so leases become no-ops. Must run on
    // the owning main thread.
    void DisarmLeases() noexcept;

private:
    friend class IngressSubscription;
    friend class IngressRuntime;
    // std::unique_ptr<EngineIngress> (Runtime/ingress ownership) must be able
    // to call the protected virtual destructor.
    friend struct std::default_delete<EngineIngress>;
    // Entry-level exact removal primitive; called only by
    // IngressSubscription::Unbind().
    [[nodiscard]] virtual Result<void> UnsubscribeEntry(const HookToken& token,
                                                        std::uint64_t entry_id) = 0;
    std::shared_ptr<ingress_detail::LeaseLink> lease_link_;

public:
    // Additive overload: subscribe a context+callback handler
    // reference. Semantics, leases, entry ids and error kinds/order match the
    // IngressHandler* overload; callback == nullptr is rejected with
    // InvalidArgument. Implementations that do not support handler references
    // inherit this default (ErrorKind::Other) implementation. Declared after
    // all pre-existing virtual functions so their vtable slots are unchanged.
    // Raw Unsubscribe(token, handler) only removes IngressHandler*
    // registrations; handler-reference registrations are removed by their
    // lease / UnsubscribeEntry / Uninstall.
    [[nodiscard]] virtual Result<IngressSubscription> Subscribe(
        const HookToken& token, const IngressCapability& capability, IngressHandlerRef handler);
};

namespace ingress_detail
{
struct IngressRuntimeAccess;
} // namespace ingress_detail

// SDK-free concrete runtime. Not copyable or movable; must be created through
// the internal factory (src/runtime/ingress/provider.h) that binds providers.
class IngressRuntime final : public EngineIngress
{
public:
    ~IngressRuntime() override;

    IngressRuntime(const IngressRuntime&) = delete;
    IngressRuntime& operator=(const IngressRuntime&) = delete;
    IngressRuntime(IngressRuntime&&) = delete;
    IngressRuntime& operator=(IngressRuntime&&) = delete;

    [[nodiscard]] IngressStatus Status() const override;
    [[nodiscard]] std::vector<IngressCapability> Capabilities() const override;
    [[nodiscard]] Result<IngressInstallLease> Install(const IngressInstallRequest& request) override;
    [[nodiscard]] Result<void> Uninstall(const HookToken& token) override;
    [[nodiscard]] Result<IngressSubscription> Subscribe(
        const HookToken& token, const IngressCapability& capability,
        IngressHandler* handler STRICT_LIFETIME_CAPTURE_BY_THIS) override;
    [[nodiscard]] Result<IngressSubscription> Subscribe(
        const HookToken& token, const IngressCapability& capability,
        IngressHandlerRef handler) override;
    [[nodiscard]] Result<void> Unsubscribe(const HookToken& token,
                                           const IngressHandler* handler) override;
    [[nodiscard]] std::optional<HookToken> ActiveToken(HookPointId point) const override;
    [[nodiscard]] bool IsActive(const HookToken& token) const override;
    [[nodiscard]] HookPointState HookStateOf(HookPointId point) const override;
    [[nodiscard]] std::optional<HookToken> FaultedToken(HookPointId point) const override;
    [[nodiscard]] std::size_t SubscriberCount(HookPointId point) const override;
    [[nodiscard]] std::size_t QueueCapacity() const override;
    [[nodiscard]] std::size_t QueueDepth() const override;
    [[nodiscard]] Result<IngressVerdict> EmitEvent(const IngressEvent& event) override;
    [[nodiscard]] Result<void> PostEvent(const IngressEvent& event) override;
    [[nodiscard]] Result<IngressDispatchReport> DrainSafePoint(
        std::size_t max_events = std::numeric_limits<std::size_t>::max()) override;

private:
    struct Impl;
    explicit IngressRuntime(std::unique_ptr<Impl> impl) noexcept;
    [[nodiscard]] Result<void> UnsubscribeEntry(const HookToken& token,
                                                std::uint64_t entry_id) override;
    std::unique_ptr<Impl> impl_;
    friend struct ingress_detail::IngressRuntimeAccess;
};

// ---------------------------------------------------------------------------
// EngineIngress anchor + lease inline implementations.
// ---------------------------------------------------------------------------

inline EngineIngress::EngineIngress()
    : lease_link_(std::make_shared<ingress_detail::LeaseLink>())
{
    lease_link_->owner = this;
}

inline EngineIngress::~EngineIngress()
{
    DisarmLeases();
}

inline Result<IngressSubscription> EngineIngress::Subscribe(const HookToken&, const IngressCapability&,
                                                             IngressHandlerRef)
{
    return Fail(ErrorKind::Other,
                "handler-reference subscriptions are not supported by this ingress port");
}

inline void EngineIngress::DisarmLeases() noexcept
{
    if (lease_link_)
    {
        lease_link_->owner = nullptr;
    }
}

inline IngressSubscription::IngressSubscription(std::weak_ptr<ingress_detail::LeaseLink> link,
                                                HookToken token, std::uint64_t entry_id) noexcept
    : link_(std::move(link)), token_(token), entry_id_(entry_id), armed_(true)
{
}

inline IngressSubscription::IngressSubscription(IngressSubscription&& other) noexcept
    : link_(std::move(other.link_)), token_(other.token_), entry_id_(other.entry_id_),
      armed_(other.armed_)
{
    other.link_.reset();
    other.token_.reset();
    other.entry_id_ = 0;
    other.armed_ = false;
}

inline IngressSubscription& IngressSubscription::operator=(IngressSubscription&& other) noexcept
{
    if (this == &other)
    {
        return *this;
    }
    if (armed_)
    {
        // Unbind the old value first (noexcept in practice). A Conflict here
        // is a contract violation (move-assignment during dispatch); the old
        // entry is abandoned and left for Uninstall(token).
        try
        {
            (void)Unbind();
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
        token_.reset();
        link_.reset();
        entry_id_ = 0;
        armed_ = false;
    }
    link_ = std::move(other.link_);
    token_ = other.token_;
    entry_id_ = other.entry_id_;
    armed_ = other.armed_;
    other.link_.reset();
    other.token_.reset();
    other.entry_id_ = 0;
    other.armed_ = false;
    return *this;
}

inline IngressSubscription::~IngressSubscription() noexcept
{
    if (!armed_)
    {
        return;
    }
    try
    {
        (void)Unbind();
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}

inline bool IngressSubscription::Active() const noexcept { return armed_; }

inline std::optional<HookToken> IngressSubscription::Token() const noexcept
{
    if (!armed_)
    {
        return std::nullopt;
    }
    return token_;
}

inline Result<void> IngressSubscription::Unbind()
{
    if (!armed_)
    {
        return {};
    }
    const std::shared_ptr<ingress_detail::LeaseLink> link = link_.lock();
    if (!link || link->owner == nullptr)
    {
        // Runtime already destroyed (or anchor disarmed): just forget.
        link_.reset();
        token_.reset();
        entry_id_ = 0;
        armed_ = false;
        return {};
    }
    EngineIngress* const owner = link->owner;
    Result<void> result = owner->UnsubscribeEntry(*token_, entry_id_);
    if (!result && result.error().kind == ErrorKind::Conflict)
    {
        // Reentrant call: keep the lease armed so the caller can retry after
        // dispatch returned.
        return result;
    }
    link_.reset();
    token_.reset();
    entry_id_ = 0;
    armed_ = false;
    if (!result && result.error().kind == ErrorKind::NotFound)
    {
        return {};
    }
    return result;
}

inline void IngressSubscription::Release() noexcept
{
    link_.reset();
    token_.reset();
    entry_id_ = 0;
    armed_ = false;
}

inline IngressInstallLease::IngressInstallLease(std::weak_ptr<ingress_detail::LeaseLink> link,
                                                HookToken token) noexcept
    : link_(std::move(link)), token_(token), armed_(true)
{
}

inline IngressInstallLease::IngressInstallLease(IngressInstallLease&& other) noexcept
    : link_(std::move(other.link_)), token_(other.token_), armed_(other.armed_)
{
    other.link_.reset();
    other.token_.reset();
    other.armed_ = false;
}

inline IngressInstallLease& IngressInstallLease::operator=(IngressInstallLease&& other) noexcept
{
    if (this == &other)
    {
        return *this;
    }
    if (armed_)
    {
        // Unbind the old value first. Even if it returns Conflict (contract
        // violation: move-assignment during dispatch), the old registration is
        // abandoned and left for Uninstall(token).
        try
        {
            (void)Unbind();
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
        link_.reset();
        token_.reset();
        armed_ = false;
    }
    link_ = std::move(other.link_);
    token_ = other.token_;
    armed_ = other.armed_;
    other.link_.reset();
    other.token_.reset();
    other.armed_ = false;
    return *this;
}

inline IngressInstallLease::~IngressInstallLease() noexcept
{
    if (armed_)
    {
        try
        {
            (void)Unbind();
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
    }
}

inline bool IngressInstallLease::Active() const noexcept { return armed_; }

inline std::optional<HookToken> IngressInstallLease::Token() const noexcept
{
    if (!armed_)
    {
        return std::nullopt;
    }
    return token_;
}

inline Result<void> IngressInstallLease::Unbind()
{
    if (!armed_)
    {
        return {};
    }
    const std::shared_ptr<ingress_detail::LeaseLink> link = link_.lock();
    if (!link || link->owner == nullptr)
    {
        link_.reset();
        token_.reset();
        armed_ = false;
        return {};
    }
    EngineIngress* const owner = link->owner;
    Result<void> result = owner->Uninstall(*token_);
    if (!result && result.error().kind == ErrorKind::Conflict)
    {
        // Reentrant call: keep the lease armed for a retry after dispatch.
        return result;
    }
    link_.reset();
    token_.reset();
    armed_ = false;
    if (!result && result.error().kind == ErrorKind::NotFound)
    {
        return {};
    }
    return result;
}

inline std::optional<HookToken> IngressInstallLease::Release() noexcept
{
    if (!armed_)
    {
        return std::nullopt;
    }
    const std::optional<HookToken> token = token_;
    link_.reset();
    token_.reset();
    armed_ = false;
    return token;
}

} // namespace template_ext

namespace std
{
template <>
struct hash<template_ext::IngressCapability>
{
    [[nodiscard]] std::size_t operator()(const template_ext::IngressCapability& capability) const noexcept
    {
        return template_ext::IngressCapabilityHash{}(capability);
    }
};
} // namespace std
