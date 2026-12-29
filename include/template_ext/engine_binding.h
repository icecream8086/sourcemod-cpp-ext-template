#pragma once

// Stable engine-interaction port.
//
// All engine/SDK/ABI access lives behind this interface. Kernel and
// application modules never include SourceMod/HL2SDK/engine headers and never
// touch globals such as playerhelpers or g_pCVar; the concrete binding in
// src/binding/ is the only translation unit allowed to do that.
//
// The concrete binding reports what it actually attached through Status() and
// EngineEventCapabilities. Missing interfaces or failed verification must be
// reported as unavailable (fail-closed), never guessed.

#include "template_ext/lifetime.hpp"
#include "template_ext/result.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace template_ext
{

enum class EngineEvent : std::uint8_t
{
    ClientConnected,
    ClientPutInServer,
    ClientDisconnected,
    ServerActivated,
};

struct EngineBindingStatus
{
    bool verified = false;
    std::string detail;
};

struct EngineEventCapabilities
{
    bool client_events = false;
};

// The callback runs on the thread that delivers the engine event and must not
// throw. Its return value is ignored: this port only observes lifecycle edges;
// action decisions belong to a domain service with explicit capability gates.
// Reentrancy contract: do not call UnwatchEvents(), EngineEventLease::Unbind(),
// or destroy the binding/lease from inside the callback. Those operations
// detach the listener and destroy the callback target currently on the stack;
// unregister from the owning thread after the callback returns. Release() only
// drops lease ownership and does not tear down the watch, so it is safe there.
using EngineEventCallback = std::function<void(EngineEvent)>;

class EngineBinding;

namespace binding_detail
{
// Internal lifetime anchor shared between an EngineBinding and its event
// leases. Not part of the stable port. owner is read and written only on the
// owning thread (the binding is single-threaded); the shared_ptr control block
// keeps the anchor alive while any lease still references it.
struct EventLeaseLink
{
    EngineBinding* owner = nullptr;
};
} // namespace binding_detail

// Move-only RAII handle for one active event watch. Destroying an armed lease
// removes the watch only if its watch_id is still the binding's current watch
// (an old lease can never tear down a newer watch registered after Release()
// + UnwatchEvents() + WatchEvents()). A lease may safely be destroyed after
// its binding: the anchor owner is null and the lease just disarms.
//
// The callback itself is owned by value inside the binding; the lease owns
// only the watch relationship. Objects captured by the callback must still
// outlive the watch (the caller owns that boundary; see
// STRICT_LIFETIME_CAPTURE_BY_THIS on EngineBinding::WatchEvents).
class EngineEventLease
{
public:
    EngineEventLease() noexcept = default;
    EngineEventLease(EngineEventLease&& other) noexcept;
    EngineEventLease& operator=(EngineEventLease&& other) noexcept;
    EngineEventLease(const EngineEventLease&) = delete;
    EngineEventLease& operator=(const EngineEventLease&) = delete;
    ~EngineEventLease() noexcept;

    [[nodiscard]] bool Active() const noexcept;
    explicit operator bool() const noexcept { return Active(); }
    // Capabilities reported when the watch was created; default while empty.
    [[nodiscard]] EngineEventCapabilities Capabilities() const noexcept;
    // Idempotent noexcept unbind: removes the watch only when watch_id is
    // still the binding's active watch, then disarms this lease. Do not call
    // from inside the watched EngineEventCallback (see the reentrancy contract
    // above); defer unbind until the callback has returned.
    void Unbind() noexcept;
    // Drop RAII ownership and keep the watch active; the caller becomes
    // responsible for UnwatchEvents() (raw semantics).
    void Release() noexcept;

private:
    friend class EngineBinding;
    EngineEventLease(std::weak_ptr<binding_detail::EventLeaseLink> link, std::uint64_t watch_id,
                     EngineEventCapabilities capabilities) noexcept;

    std::weak_ptr<binding_detail::EventLeaseLink> link_;
    std::uint64_t watch_id_ = 0;
    EngineEventCapabilities capabilities_{};
    bool armed_ = false;
};

class EngineBinding
{
public:
    // Creates the shared lease anchor (one allocation per binding object).
    EngineBinding();
    // Fallback disarm of the anchor; concrete bindings call DisarmLeases()
    // first in their own destructor before releasing listeners/callbacks.
    virtual ~EngineBinding();
    EngineBinding(const EngineBinding&) = delete;
    EngineBinding& operator=(const EngineBinding&) = delete;
    EngineBinding(EngineBinding&&) = delete;
    EngineBinding& operator=(EngineBinding&&) = delete;

    [[nodiscard]] virtual EngineBindingStatus Status() const = 0;

    // Registers the callback and returns an armed EngineEventLease on success.
    // The binding owns the callback by value until the watch is torn down.
    // Errors: InvalidArgument (empty callback), Permission (the binding is
    // unavailable, for example playerhelpers is missing), Conflict (a watch is
    // already active; the existing callback is not replaced), Internal
    // (registration failed and was rolled back).
    // It owns all SDK listener handles; callers never register callbacks
    // directly with SourceMod/engine globals.
    [[nodiscard]] virtual Result<EngineEventLease> WatchEvents(
        EngineEventCallback callback
            STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;

    // Idempotent, noexcept: unconditionally remove the current watch (listener
    // and callback) and invalidate any lease still referencing it.
    virtual void UnwatchEvents() noexcept = 0;

protected:
    // Idempotent; clears the anchor owner so existing leases become no-ops.
    // Must run on the owning thread.
    void DisarmLeases() noexcept;
    // Factory for concrete bindings: builds an armed lease referencing this
    // binding's anchor and watch id. Only EngineBinding (and its derived
    // implementations) can create leases.
    [[nodiscard]] EngineEventLease MakeEventLease(std::uint64_t watch_id,
                                                  EngineEventCapabilities capabilities) noexcept;

private:
    friend class EngineEventLease;
    // std::unique_ptr<EngineBinding> (Runtime/engine ownership) must be able
    // to call the protected virtual destructor.
    friend struct std::default_delete<EngineBinding>;
    // Removes the current watch only when watch_id still identifies it;
    // implementations guarantee noexcept.
    virtual void UnwatchEventsIfCurrent(std::uint64_t watch_id) noexcept = 0;
    std::shared_ptr<binding_detail::EventLeaseLink> lease_link_;
};

// ---------------------------------------------------------------------------
// Inline implementations.
// ---------------------------------------------------------------------------

inline EngineBinding::EngineBinding()
    : lease_link_(std::make_shared<binding_detail::EventLeaseLink>())
{
    lease_link_->owner = this;
}

inline EngineBinding::~EngineBinding()
{
    DisarmLeases();
}

inline void EngineBinding::DisarmLeases() noexcept
{
    if (lease_link_)
    {
        lease_link_->owner = nullptr;
    }
}

inline EngineEventLease EngineBinding::MakeEventLease(std::uint64_t watch_id,
                                                      EngineEventCapabilities capabilities) noexcept
{
    return EngineEventLease(lease_link_, watch_id, capabilities);
}

inline EngineEventLease::EngineEventLease(std::weak_ptr<binding_detail::EventLeaseLink> link,
                                          std::uint64_t watch_id,
                                          EngineEventCapabilities capabilities) noexcept
    : link_(std::move(link)), watch_id_(watch_id), capabilities_(capabilities), armed_(true)
{
}

inline EngineEventLease::EngineEventLease(EngineEventLease&& other) noexcept
    : link_(std::move(other.link_)), watch_id_(other.watch_id_),
      capabilities_(other.capabilities_), armed_(other.armed_)
{
    other.link_.reset();
    other.watch_id_ = 0;
    other.capabilities_ = {};
    other.armed_ = false;
}

inline EngineEventLease& EngineEventLease::operator=(EngineEventLease&& other) noexcept
{
    if (this == &other)
    {
        return *this;
    }
    if (armed_)
    {
        Unbind();
    }
    link_ = std::move(other.link_);
    watch_id_ = other.watch_id_;
    capabilities_ = other.capabilities_;
    armed_ = other.armed_;
    other.link_.reset();
    other.watch_id_ = 0;
    other.capabilities_ = {};
    other.armed_ = false;
    return *this;
}

inline EngineEventLease::~EngineEventLease() noexcept
{
    if (armed_)
    {
        Unbind();
    }
}

inline bool EngineEventLease::Active() const noexcept { return armed_; }

inline EngineEventCapabilities EngineEventLease::Capabilities() const noexcept
{
    if (!armed_)
    {
        return {};
    }
    return capabilities_;
}

inline void EngineEventLease::Unbind() noexcept
{
    if (!armed_)
    {
        return;
    }
    const std::shared_ptr<binding_detail::EventLeaseLink> link = link_.lock();
    if (link && link->owner != nullptr)
    {
        link->owner->UnwatchEventsIfCurrent(watch_id_);
    }
    link_.reset();
    watch_id_ = 0;
    capabilities_ = {};
    armed_ = false;
}

inline void EngineEventLease::Release() noexcept
{
    link_.reset();
    watch_id_ = 0;
    capabilities_ = {};
    armed_ = false;
}

} // namespace template_ext
