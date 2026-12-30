#pragma once

// SDK-free thin-shell session gate and session-scoped data/service lifetime.
//
// A thin SourcePawn shell plugin is only a volatile plugin-level integration
// surface; the C++ side owns the real session. This header is the stable,
// dependency-free primitive that lets engine/binding code ask "is the shell
// session currently live, and is this the generation that is live?" without
// including SourceMod, engine, hook, protocol or logging headers.
//
// ## State machine (ShellGate)
//
//   Detached --Attach()--> Attached --Pause()--> Paused --Resume()--> Attached
//       ^                     |                    |                  (new generation)
//       +------Detach()-------+--------------------+
//   any state --Shutdown()--> Shutdown (terminal; idempotent)
//
// * Default state is Detached: silent. No token is valid until Attach().
// * Every transition into Attached (first Attach from Detached, or Resume from
//   Paused) consumes a new generation from a monotonically increasing counter.
//   Generations start at 1, never wrap, and are never reused. Exhaustion fails
//   closed with ErrorKind::Conflict and leaves the state unchanged.
// * Detach() invalidates the token immediately. A late callback or write that
//   captured the old token is rejected by IsCurrent() / ShellLease::Valid().
// * Pause() makes the session silent and invalidates the token as well. It
//   models SourceMod pausing the thin-shell plugin: no shell callback may act
//   while paused. The generation counter is not rewound.
// * Resume() from Paused always issues a NEW generation and requires the
//   session services to re-engage (resynchronisation). This is deliberate:
//   work, callbacks or partial writes started before the pause can never
//   become valid again after resume, even if the shell plugin itself keeps its
//   SourcePawn globals. Resume() from Attached is idempotent and returns the
//   current token.
// * Attach() from Detached issues a new generation. Attach() from Attached is
//   idempotent and returns the same token (a repeated handshake must not tear
//   down live session data). Attach() from Paused or Shutdown is rejected with
//   ErrorKind::Conflict. Resume() from Detached or Shutdown is rejected with
//   ErrorKind::Conflict.
// * Shutdown() is terminal and idempotent: it invalidates the token, releases
//   engaged observers, and makes all future Attach()/Resume() fail closed.
//
// ## Observers, subscriptions and session data (ShellSession)
//
// ShellSession composes a ShellGate with an observer registry:
//   * Subscribe(observer) returns a move-only RAII ShellSubscription. If the
//     session is Attached at subscription time the observer is engaged
//     immediately with the current token (synchronise-on-subscribe); otherwise
//     it is engaged on the next Attach()/Resume().
//   * Engage order is registration order. Disengage order is the reverse of
//     registration order (LIFO), so a service that depends on an earlier
//     service is torn down first. OnShellDisengage(token) always receives the
//     same token that OnShellEngage(token) received, and that token is already
//     stale while the callback runs (fail-closed teardown).
//   * Destroying a subscription (or Unbind()) disengages a currently engaged
//     observer exactly once and removes it from the registry. A subscription
//     may safely be destroyed after its ShellSession: it then just disarms.
//   * Session-scoped resources belong in an observer: acquire them in
//     OnShellEngage, release them in OnShellDisengage. Pause, Detach, Shutdown
//     and ~ShellSession always disengage every engaged observer, so no
//     session-scoped resource survives an unload.
//   * Observer callbacks should not let exceptions escape; the session catches
//     any exception at the dispatch boundary and reports it through
//     IgnoreCaughtException() so it can never propagate into an SDK/native
//     callback that triggered the transition.
//   * Old-generation rejection: keep the ShellToken (and/or a ShellLease from
//     Acquire()) captured by a callback, then check IsCurrent(token) or
//     lease.Valid() before touching session data. A lease from before
//     pause/resume/detach/re-attach/shutdown is permanently invalid. A lease
//     may safely outlive its ShellSession (it becomes invalid, not dangling).
//     Acquire() fails with Conflict while the session is silent.
//
// ## Threading and reentrancy
//
// * Single main (game) thread, serial contract: no locks and no atomics. Every
//   method must be called from the owning main thread. Cross-thread work must
//   marshal its completion to the main thread before checking a token.
// * All hot-path queries (Phase, Active, Silent, Token, IsCurrent,
//   LastIssuedGeneration, ObserverCount) are noexcept and perform no
//   allocation. ShellToken itself is trivially copyable.
// * Mutating entry points called from inside an observer callback (Attach,
//   Detach, Pause, Resume, Subscribe, and a subscription's Unbind) are
//   rejected with ErrorKind::Conflict and leave state unchanged. Shutdown()
//   called from inside an observer callback is ignored (it has no error
//   channel) and the outer transition completes unchanged. Subscriptions must
//   therefore be destroyed outside observer dispatch; do not let an observer
//   destroy its own subscription from a callback.

#include "template_ext/ignore_exception.h"
#include "template_ext/lifetime.hpp"
#include "template_ext/result.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace template_ext
{

// One attached lifetime of a thin shell. 0 is the invalid/absent token; real
// tokens come from ShellGate's monotonic counter and are never reused. A token
// is a plain value; validity is decided only by ShellGate/ShellSession's
// IsCurrent() (or ShellLease::Valid()), never by the token alone.
struct ShellToken
{
    std::uint64_t generation = 0;

    [[nodiscard]] constexpr bool Valid() const noexcept { return generation != 0; }
    explicit constexpr operator bool() const noexcept { return Valid(); }
    friend constexpr bool operator==(ShellToken, ShellToken) noexcept = default;
};

static_assert(std::is_trivially_copyable_v<ShellToken>,
              "ShellToken must stay trivially copyable");

enum class ShellPhase : std::uint8_t
{
    Detached = 0, // silent: initial state, detached, or paused content already torn down
    Attached = 1,
    Paused = 2,   // SourceMod paused the shell: silent, token invalid
    Shutdown = 3, // terminal
};

struct ShellGateConfig
{
    // Highest generation that may be issued. 0 makes every Attach()/Resume()
    // fail closed. The counter never wraps past this bound.
    std::uint64_t max_generation = std::numeric_limits<std::uint64_t>::max();
};

// Pure lifecycle state machine: no allocation, no callbacks, no locks.
// Single main-thread serial use only.
class ShellGate
{
public:
    explicit ShellGate(ShellGateConfig config = {}) noexcept : config_(config) {}
    ShellGate(const ShellGate&) = delete;
    ShellGate& operator=(const ShellGate&) = delete;
    ShellGate(ShellGate&&) = delete;
    ShellGate& operator=(ShellGate&&) = delete;

    // Detached -> Attached (new generation). Attached -> same token
    // (idempotent, no new generation, no observers notified by ShellSession).
    // Paused/Shutdown -> ErrorKind::Conflict. Generation exhaustion ->
    // ErrorKind::Conflict with state unchanged.
    [[nodiscard]] Result<ShellToken> Attach();

    // Attached/Paused -> Detached; token invalidated immediately. Idempotent
    // on Detached and Shutdown (Shutdown stays terminal).
    void Detach() noexcept;

    // Attached -> Paused; token invalidated immediately; generation counter is
    // retained (never rewound). No-op in every other state.
    void Pause() noexcept;

    // Paused -> Attached (new generation). Attached -> same token (idempotent).
    // Detached/Shutdown -> ErrorKind::Conflict. Generation exhaustion ->
    // ErrorKind::Conflict with state unchanged (still Paused).
    [[nodiscard]] Result<ShellToken> Resume();

    // Any state -> Shutdown (terminal), token invalidated. Idempotent.
    void Shutdown() noexcept;

    [[nodiscard]] ShellPhase Phase() const noexcept STRICT_NONALLOCATING
    {
        return phase_;
    }
    [[nodiscard]] bool Active() const noexcept STRICT_NONALLOCATING
    {
        return phase_ == ShellPhase::Attached;
    }
    [[nodiscard]] bool Silent() const noexcept STRICT_NONALLOCATING
    {
        return phase_ != ShellPhase::Attached;
    }
    // Current token while Attached; invalid (generation 0) while silent.
    [[nodiscard]] ShellToken Token() const noexcept STRICT_NONALLOCATING
    {
        if (phase_ != ShellPhase::Attached)
        {
            return ShellToken{};
        }
        return ShellToken{current_generation_};
    }
    // True iff token is non-zero, the gate is Attached, and token is the
    // current generation. Stale, paused, detached, invalid and forged tokens
    // are all rejected.
    [[nodiscard]] bool IsCurrent(ShellToken token) const noexcept STRICT_NONALLOCATING
    {
        return phase_ == ShellPhase::Attached && token.generation != 0 &&
               token.generation == current_generation_;
    }
    // Highest generation ever issued (diagnostics/tests). Monotonic; never
    // decreases and is not rewound by Pause/Detach/Shutdown.
    [[nodiscard]] std::uint64_t LastIssuedGeneration() const noexcept STRICT_NONALLOCATING
    {
        return last_issued_;
    }

private:
    [[nodiscard]] Result<ShellToken> IssueGeneration();

    ShellGateConfig config_{};
    ShellPhase phase_ = ShellPhase::Detached;
    std::uint64_t last_issued_ = 0;
    std::uint64_t current_generation_ = 0;
};

// Caller-owned observer for session-scoped services/data. Engaged when the
// session becomes live, disengaged when it becomes silent. Both callbacks run
// on the owning main thread; exceptions are caught at dispatch (see the file
// comment). The observer must outlive every subscription that names it.
class ShellObserver
{
public:
    virtual ~ShellObserver() = default;

    // Called after the session became Attached/Resumed with the new token.
    virtual void OnShellEngage(ShellToken) {}
    // Called after the token was invalidated. token is the token previously
    // passed to OnShellEngage and is already stale during this call.
    virtual void OnShellDisengage(ShellToken) {}
};

class ShellSession;

namespace shell_detail
{
// Internal lifetime anchor shared between a ShellSession and its
// subscriptions/leases. Not part of the stable API. owner is read and written
// only on the owning main thread; the control block keeps the anchor alive
// while any subscription or lease still references it.
struct Anchor
{
    ShellSession* owner = nullptr;
};
} // namespace shell_detail

// Move-only RAII subscription for one observer registered with a ShellSession.
// Destroying an armed subscription unregisters the observer (disengaging it
// first when it was engaged). Unbind() is idempotent; a reentrant call during
// observer dispatch returns ErrorKind::Conflict and keeps the subscription
// armed. Destroying a subscription after its session is safe (it disarms).
class ShellSubscription
{
public:
    ShellSubscription() noexcept = default;
    ShellSubscription(ShellSubscription&& other) noexcept;
    ShellSubscription& operator=(ShellSubscription&& other) noexcept;
    ShellSubscription(const ShellSubscription&) = delete;
    ShellSubscription& operator=(const ShellSubscription&) = delete;
    ~ShellSubscription() noexcept;

    [[nodiscard]] bool Active() const noexcept { return armed_; }
    explicit operator bool() const noexcept { return armed_; }

    [[nodiscard]] Result<void> Unbind();

private:
    friend class ShellSession;
    ShellSubscription(std::weak_ptr<shell_detail::Anchor> link,
                      std::uint64_t entry_id) noexcept;

    std::weak_ptr<shell_detail::Anchor> link_;
    std::uint64_t entry_id_ = 0;
    bool armed_ = false;
};

// Move-only capability bound to one attached generation. Acquire() succeeds
// only while the session is live; Valid() re-checks the anchor and the
// session's current generation, so a lease captured by a late callback is
// rejected after pause/resume, detach, re-attach, shutdown or session
// destruction. A lease may safely outlive its ShellSession.
class ShellLease
{
public:
    ShellLease() noexcept = default;
    ShellLease(ShellLease&& other) noexcept = default;
    ShellLease& operator=(ShellLease&& other) noexcept = default;
    ShellLease(const ShellLease&) = delete;
    ShellLease& operator=(const ShellLease&) = delete;
    ~ShellLease() = default;

    [[nodiscard]] ShellToken Token() const noexcept { return token_; }
    [[nodiscard]] bool Valid() const noexcept;
    explicit operator bool() const noexcept { return Valid(); }

private:
    friend class ShellSession;
    ShellLease(std::weak_ptr<shell_detail::Anchor> link, ShellToken token) noexcept;

    std::weak_ptr<shell_detail::Anchor> link_;
    ShellToken token_{};
};

// Composes a ShellGate with RAII observer subscriptions and generation-bound
// leases. Non-copyable and non-movable; must be destroyed on the owning main
// thread after every observer it calls is still alive. ~ShellSession()
// behaves like Shutdown(): engaged observers are disengaged exactly once.
class ShellSession
{
public:
    explicit ShellSession(ShellGateConfig config = {});
    ~ShellSession() noexcept;
    ShellSession(const ShellSession&) = delete;
    ShellSession& operator=(const ShellSession&) = delete;
    ShellSession(ShellSession&&) = delete;
    ShellSession& operator=(ShellSession&&) = delete;

    // Detached -> Attached with a new generation (observers engaged in
    // registration order). Attached -> same token, no observer callbacks.
    // Paused/Shutdown/dispatch-in-progress/observer-registry failure ->
    // ErrorKind::Conflict. Generation exhaustion -> ErrorKind::Conflict.
    [[nodiscard]] Result<ShellToken> Attach();

    // Attached/Paused -> Detached (token invalidated before observers are
    // disengaged in reverse registration order). Idempotent while silent.
    // Reentrant call from an observer callback -> ErrorKind::Conflict.
    [[nodiscard]] Result<void> Detach();

    // Attached -> Paused (silent; token invalidated before observers are
    // disengaged in reverse registration order). Idempotent otherwise.
    // Reentrant call from an observer callback -> ErrorKind::Conflict.
    [[nodiscard]] Result<void> Pause();

    // Paused -> Attached with a NEW generation (re-synchronisation; observers
    // engaged in registration order). Attached -> same token, no callbacks.
    // Detached/Shutdown/dispatch-in-progress -> ErrorKind::Conflict.
    [[nodiscard]] Result<ShellToken> Resume();

    // Terminal, idempotent, noexcept: invalidate the token and disengage
    // engaged observers in reverse registration order. Ignored when invoked
    // reentrantly from an observer callback (documented contract violation).
    void Shutdown() noexcept;

    // Registers observer and returns an armed RAII subscription. At least one
    // of the observer's callbacks is engaged immediately with the current
    // token when the session is already Attached. Errors: InvalidArgument
    // (null observer), Conflict (already subscribed, dispatch in progress, or
    // subscription id space exhausted), Internal (allocation failed).
    [[nodiscard]] Result<ShellSubscription> Subscribe(
        ShellObserver* observer STRICT_LIFETIME_CAPTURE_BY_THIS);

    // Returns a lease bound to the current attached generation. Error:
    // Conflict while the session is silent (Detached/Paused/Shutdown).
    [[nodiscard]] Result<ShellLease> Acquire();

    // ---- Hot-path queries: noexcept, no allocation, main thread only. ----
    [[nodiscard]] ShellPhase Phase() const noexcept STRICT_NONALLOCATING
    {
        return gate_.Phase();
    }
    [[nodiscard]] bool Active() const noexcept STRICT_NONALLOCATING
    {
        return gate_.Active();
    }
    // True whenever the session is not live (Detached, Paused or Shutdown).
    [[nodiscard]] bool Silent() const noexcept STRICT_NONALLOCATING
    {
        return gate_.Silent();
    }
    [[nodiscard]] ShellToken Token() const noexcept STRICT_NONALLOCATING
    {
        return gate_.Token();
    }
    // Generation/token check used by callbacks and data writes before touching
    // session-scoped state. Rejects everything that is not the live token.
    [[nodiscard]] bool IsCurrent(ShellToken token) const noexcept STRICT_NONALLOCATING
    {
        return gate_.IsCurrent(token);
    }
    [[nodiscard]] std::uint64_t LastIssuedGeneration() const noexcept STRICT_NONALLOCATING
    {
        return gate_.LastIssuedGeneration();
    }
    [[nodiscard]] std::size_t ObserverCount() const noexcept STRICT_NONALLOCATING
    {
        return observers_.size();
    }

private:
    friend class ShellSubscription;
    friend class ShellLease;
    friend struct shell_detail::Anchor;

    struct ObserverEntry
    {
        ShellObserver* observer = nullptr;
        std::uint64_t id = 0;
        bool engaged = false;
        ShellToken token{};
    };

    struct DispatchGuard
    {
        explicit DispatchGuard(bool& flag_in) noexcept : flag(flag_in) { flag = true; }
        ~DispatchGuard() noexcept { flag = false; }
        DispatchGuard(const DispatchGuard&) = delete;
        DispatchGuard& operator=(const DispatchGuard&) = delete;

        bool& flag;
    };

    [[nodiscard]] Result<void> UnsubscribeEntry(std::uint64_t entry_id);
    void EngageAll(ShellToken token) noexcept;
    void DisengageAll() noexcept;
    static void NotifyEngage(ShellObserver* observer, ShellToken token) noexcept;
    static void NotifyDisengage(ShellObserver* observer, ShellToken token) noexcept;

    ShellGate gate_;
    std::vector<ObserverEntry> observers_;
    std::shared_ptr<shell_detail::Anchor> anchor_;
    std::uint64_t next_entry_id_ = 0;
    bool dispatching_ = false;
};

// ---------------------------------------------------------------------------
// Inline implementations.
// ---------------------------------------------------------------------------

inline Result<ShellToken> ShellGate::IssueGeneration()
{
    if (last_issued_ >= config_.max_generation)
    {
        return Fail(ErrorKind::Conflict, "shell generation space exhausted");
    }
    ++last_issued_;
    current_generation_ = last_issued_;
    return ShellToken{current_generation_};
}

inline Result<ShellToken> ShellGate::Attach()
{
    switch (phase_)
    {
    case ShellPhase::Attached:
        return Token();
    case ShellPhase::Paused:
        return Fail(ErrorKind::Conflict, "shell gate is paused; Resume() is required");
    case ShellPhase::Shutdown:
        return Fail(ErrorKind::Conflict, "shell gate is shut down");
    case ShellPhase::Detached:
        break;
    }
    Result<ShellToken> token = IssueGeneration();
    if (!token)
    {
        return token;
    }
    phase_ = ShellPhase::Attached;
    return token;
}

inline void ShellGate::Detach() noexcept
{
    if (phase_ == ShellPhase::Shutdown)
    {
        return;
    }
    phase_ = ShellPhase::Detached;
    current_generation_ = 0;
}

inline void ShellGate::Pause() noexcept
{
    if (phase_ != ShellPhase::Attached)
    {
        return;
    }
    phase_ = ShellPhase::Paused;
    current_generation_ = 0;
}

inline Result<ShellToken> ShellGate::Resume()
{
    switch (phase_)
    {
    case ShellPhase::Attached:
        return Token();
    case ShellPhase::Paused:
        break;
    case ShellPhase::Detached:
        return Fail(ErrorKind::Conflict, "shell gate is not attached");
    case ShellPhase::Shutdown:
        return Fail(ErrorKind::Conflict, "shell gate is shut down");
    }
    Result<ShellToken> token = IssueGeneration();
    if (!token)
    {
        return token;
    }
    phase_ = ShellPhase::Attached;
    return token;
}

inline void ShellGate::Shutdown() noexcept
{
    phase_ = ShellPhase::Shutdown;
    current_generation_ = 0;
}

inline ShellSubscription::ShellSubscription(
    std::weak_ptr<shell_detail::Anchor> link, std::uint64_t entry_id) noexcept
    : link_(std::move(link)), entry_id_(entry_id), armed_(true)
{
}

inline ShellSubscription::ShellSubscription(ShellSubscription&& other) noexcept
    : link_(std::move(other.link_)), entry_id_(other.entry_id_), armed_(other.armed_)
{
    other.link_.reset();
    other.entry_id_ = 0;
    other.armed_ = false;
}

inline ShellSubscription& ShellSubscription::operator=(ShellSubscription&& other) noexcept
{
    if (this == &other)
    {
        return *this;
    }
    if (armed_)
    {
        // Unbind() may return Conflict during observer dispatch (contract
        // violation); the abandoned entry stays registered with the session.
        try
        {
            const auto result = Unbind();
            (void)result;
        }
        catch (...)
        {
            IgnoreCaughtException();
        }
        link_.reset();
        entry_id_ = 0;
        armed_ = false;
    }
    link_ = std::move(other.link_);
    entry_id_ = other.entry_id_;
    armed_ = other.armed_;
    other.link_.reset();
    other.entry_id_ = 0;
    other.armed_ = false;
    return *this;
}

inline ShellSubscription::~ShellSubscription() noexcept
{
    if (!armed_)
    {
        return;
    }
    try
    {
        const auto result = Unbind();
        (void)result;
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}

inline Result<void> ShellSubscription::Unbind()
{
    if (!armed_)
    {
        return {};
    }
    const std::shared_ptr<shell_detail::Anchor> anchor = link_.lock();
    if (!anchor || anchor->owner == nullptr)
    {
        // Session already gone: just forget.
        link_.reset();
        entry_id_ = 0;
        armed_ = false;
        return {};
    }
    Result<void> result = anchor->owner->UnsubscribeEntry(entry_id_);
    if (!result && result.error().kind == ErrorKind::Conflict)
    {
        // Reentrant call during dispatch: keep the subscription armed so the
        // caller can retry after dispatch returned.
        return result;
    }
    link_.reset();
    entry_id_ = 0;
    armed_ = false;
    return result;
}

inline ShellLease::ShellLease(std::weak_ptr<shell_detail::Anchor> link,
                              ShellToken token) noexcept
    : link_(std::move(link)), token_(token)
{
}

inline bool ShellLease::Valid() const noexcept
{
    if (!token_.Valid())
    {
        return false;
    }
    const std::shared_ptr<shell_detail::Anchor> anchor = link_.lock();
    return anchor && anchor->owner != nullptr && anchor->owner->IsCurrent(token_);
}

inline ShellSession::ShellSession(ShellGateConfig config)
    : gate_(config), anchor_(std::make_shared<shell_detail::Anchor>())
{
    anchor_->owner = this;
}

inline ShellSession::~ShellSession() noexcept
{
    Shutdown();
    if (anchor_)
    {
        anchor_->owner = nullptr;
    }
    observers_.clear();
}

inline void ShellSession::NotifyEngage(ShellObserver* observer, ShellToken token) noexcept
{
    try
    {
        observer->OnShellEngage(token);
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}

inline void ShellSession::NotifyDisengage(ShellObserver* observer, ShellToken token) noexcept
{
    try
    {
        observer->OnShellDisengage(token);
    }
    catch (...)
    {
        IgnoreCaughtException();
    }
}

inline void ShellSession::EngageAll(ShellToken token) noexcept
{
    for (ObserverEntry& entry : observers_)
    {
        entry.engaged = true;
        entry.token = token;
        NotifyEngage(entry.observer, token);
    }
}

inline void ShellSession::DisengageAll() noexcept
{
    for (auto it = observers_.rbegin(); it != observers_.rend(); ++it)
    {
        if (!it->engaged)
        {
            continue;
        }
        ShellObserver* const observer = it->observer;
        const ShellToken token = it->token;
        it->engaged = false;
        it->token = ShellToken{};
        NotifyDisengage(observer, token);
    }
}

inline Result<ShellToken> ShellSession::Attach()
{
    if (dispatching_)
    {
        return Fail(ErrorKind::Conflict, "shell session is dispatching observers");
    }
    const ShellPhase before = gate_.Phase();
    if (before == ShellPhase::Attached)
    {
        // Repeated handshake in the same generation: idempotent, no observer
        // callbacks and no state is torn down.
        return gate_.Token();
    }
    if (before == ShellPhase::Paused)
    {
        return Fail(ErrorKind::Conflict, "shell session is paused; Resume() is required");
    }
    Result<ShellToken> token = gate_.Attach();
    if (!token)
    {
        return token;
    }
    {
        const DispatchGuard guard(dispatching_);
        EngageAll(*token);
    }
    return token;
}

inline Result<void> ShellSession::Detach()
{
    if (dispatching_)
    {
        return Fail(ErrorKind::Conflict, "shell session is dispatching observers");
    }
    if (gate_.Phase() == ShellPhase::Detached || gate_.Phase() == ShellPhase::Shutdown)
    {
        return {};
    }
    gate_.Detach();
    {
        const DispatchGuard guard(dispatching_);
        DisengageAll();
    }
    return {};
}

inline Result<void> ShellSession::Pause()
{
    if (dispatching_)
    {
        return Fail(ErrorKind::Conflict, "shell session is dispatching observers");
    }
    if (gate_.Phase() != ShellPhase::Attached)
    {
        gate_.Pause();
        return {};
    }
    gate_.Pause();
    {
        const DispatchGuard guard(dispatching_);
        DisengageAll();
    }
    return {};
}

inline Result<ShellToken> ShellSession::Resume()
{
    if (dispatching_)
    {
        return Fail(ErrorKind::Conflict, "shell session is dispatching observers");
    }
    const ShellPhase before = gate_.Phase();
    Result<ShellToken> token = gate_.Resume();
    if (!token)
    {
        return token;
    }
    if (before == ShellPhase::Paused)
    {
        const DispatchGuard guard(dispatching_);
        EngageAll(*token);
    }
    return token;
}

inline void ShellSession::Shutdown() noexcept
{
    if (gate_.Phase() == ShellPhase::Shutdown || dispatching_)
    {
        return;
    }
    gate_.Shutdown();
    const DispatchGuard guard(dispatching_);
    DisengageAll();
}

inline Result<ShellSubscription> ShellSession::Subscribe(ShellObserver* observer)
{
    if (observer == nullptr)
    {
        return Fail(ErrorKind::InvalidArgument, "shell observer is null");
    }
    if (dispatching_)
    {
        return Fail(ErrorKind::Conflict, "shell session is dispatching observers");
    }
    const auto duplicate =
        std::find_if(observers_.begin(), observers_.end(),
                     [observer](const ObserverEntry& entry) noexcept
                     { return entry.observer == observer; });
    if (duplicate != observers_.end())
    {
        return Fail(ErrorKind::Conflict, "shell observer is already subscribed");
    }
    if (next_entry_id_ == std::numeric_limits<std::uint64_t>::max())
    {
        return Fail(ErrorKind::Conflict, "shell subscription id space exhausted");
    }
    const std::uint64_t id = ++next_entry_id_;
    try
    {
        observers_.push_back(ObserverEntry{observer, id, false, ShellToken{}});
    }
    catch (...)
    {
        IgnoreCaughtException();
        return Fail(ErrorKind::Internal, "shell observer registration failed");
    }
    if (gate_.Active())
    {
        ObserverEntry& entry = observers_.back();
        const ShellToken token = gate_.Token();
        entry.engaged = true;
        entry.token = token;
        const DispatchGuard guard(dispatching_);
        NotifyEngage(observer, token);
    }
    return ShellSubscription(anchor_, id);
}

inline Result<ShellLease> ShellSession::Acquire()
{
    const ShellToken token = gate_.Token();
    if (!token.Valid())
    {
        return Fail(ErrorKind::Conflict, "shell session is not attached");
    }
    return ShellLease(anchor_, token);
}

inline Result<void> ShellSession::UnsubscribeEntry(std::uint64_t entry_id)
{
    if (dispatching_)
    {
        return Fail(ErrorKind::Conflict, "shell session is dispatching observers");
    }
    const auto it =
        std::find_if(observers_.begin(), observers_.end(),
                     [entry_id](const ObserverEntry& entry) noexcept
                     { return entry.id == entry_id; });
    if (it == observers_.end())
    {
        // Already removed (idempotent).
        return {};
    }
    ShellObserver* const observer = it->observer;
    const ShellToken token = it->token;
    const bool was_engaged = it->engaged;
    observers_.erase(it);
    if (was_engaged)
    {
        const DispatchGuard guard(dispatching_);
        NotifyDisengage(observer, token);
    }
    return {};
}

} // namespace template_ext
