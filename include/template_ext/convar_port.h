#pragma once

// Stable, SDK-free ConVar port.
//
// Kernel and application modules talk to console variables only through this
// interface. They never include SourceMod/HL2SDK/engine headers and never
// touch globals such as g_pCVar, ICvar or ConVar. The concrete implementation
// in src/binding/ is the only translation unit allowed to do that.
//
// The port models console variables as untyped storage with four typed views
// (bool/int/float/string), mirroring how the Source engine stores a value as
// text plus a numeric cache. A "read" or "watch" always names the view the
// caller wants; the engine converts between its stored form and the requested
// view. Reading a string view of a convar that the engine marks as never
// exposed as a string fails with InvalidArgument instead of returning the
// engine's placeholder text.
//
// The concrete binding reports what it actually attached through Status() and
// ConVarCapabilities. Missing interfaces, unsupported engine ABIs or a failed
// registration are reported as unavailable (fail-closed), never guessed.
// Write() and Watch() are main-thread-only; the binding rejects calls from any
// other thread with Permission. Find()/Read() are only safe on the engine main
// thread as well; callers must not call them from worker threads.

#include "template_ext/lifetime.hpp"
#include "template_ext/result.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace template_ext
{

enum class ConVarType : std::uint8_t
{
    Bool,
    Int,
    Float,
    String,
};

// The alternative order must stay in sync with ConVarType. Values use 32-bit
// signed integers and 32-bit floats, matching the engine's numeric cache.
using ConVarValue = std::variant<bool, std::int32_t, float, std::string>;

static_assert(std::variant_size_v<ConVarValue> == 4);
static_assert(std::is_same_v<std::variant_alternative_t<0, ConVarValue>, bool>);
static_assert(std::is_same_v<std::variant_alternative_t<1, ConVarValue>,
                             std::int32_t>);
static_assert(std::is_same_v<std::variant_alternative_t<2, ConVarValue>, float>);
static_assert(
    std::is_same_v<std::variant_alternative_t<3, ConVarValue>, std::string>);

// Explicit factories avoid the std::variant<bool, std::string> pitfall where
// a string literal would silently construct the bool alternative.
[[nodiscard]] inline ConVarValue ConVarBool(bool value)
{
    return ConVarValue(std::in_place_type<bool>, value);
}

[[nodiscard]] inline ConVarValue ConVarInt(std::int32_t value)
{
    return ConVarValue(std::in_place_type<std::int32_t>, value);
}

[[nodiscard]] inline ConVarValue ConVarFloat(float value)
{
    return ConVarValue(std::in_place_type<float>, value);
}

// Accepts any string-like input (const char*, std::string, std::string_view)
// and always owns a std::string copy.
[[nodiscard]] inline ConVarValue ConVarString(std::string_view value)
{
    return ConVarValue(std::in_place_type<std::string>, std::string(value));
}

// Type tag of a value. Precondition: !value.valueless_by_exception().
[[nodiscard]] inline ConVarType ConVarTypeOf(const ConVarValue &value) noexcept
{
    return static_cast<ConVarType>(value.index());
}

[[nodiscard]] constexpr bool ValidConVarType(ConVarType type) noexcept
{
    switch (type)
    {
    case ConVarType::Bool:
    case ConVarType::Int:
    case ConVarType::Float:
    case ConVarType::String:
        return true;
    }
    return false;
}

[[nodiscard]] inline Result<void> ValidateConVarType(ConVarType type)
{
    if (!ValidConVarType(type))
    {
        return Fail(ErrorKind::InvalidArgument, "unknown convar type");
    }
    return {};
}

// Input limits. Names are restricted to the characters Source engine console
// variables actually use; string values reject control characters so a value
// can never inject terminal/console formatting or split a console command.
inline constexpr std::size_t kConVarNameMaxLength = 128;
inline constexpr std::size_t kConVarStringValueMaxLength = 4096;

[[nodiscard]] constexpr bool ValidConVarName(std::string_view name) noexcept
{
    if (name.empty() || name.size() > kConVarNameMaxLength)
        return false;
    for (const char c : name)
    {
        const bool alpha = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        if (!alpha && !digit && c != '_' && c != '.' && c != '-')
            return false;
    }
    return true;
}

[[nodiscard]] constexpr bool
ValidConVarStringValue(std::string_view value) noexcept
{
    if (value.size() > kConVarStringValueMaxLength)
        return false;
    for (const char c : value)
    {
        const unsigned char byte = static_cast<unsigned char>(c);
        // C0 controls (including NUL, CR and LF) and DEL are rejected.
        // Printable ASCII and non-ASCII bytes (for example UTF-8 text) pass.
        if (byte < 0x20U || byte == 0x7FU)
            return false;
    }
    return true;
}

// NaN and infinities are rejected on write; the engine numeric cache cannot
// represent them meaningfully and later integer conversions would be UB.
[[nodiscard]] inline bool ValidConVarFloat(float value) noexcept
{
    return std::isfinite(value);
}

[[nodiscard]] inline Result<void> ValidateConVarName(std::string_view name)
{
    if (!ValidConVarName(name))
    {
        return Fail(
            ErrorKind::InvalidArgument,
            "convar name is empty, too long, or contains unsupported characters");
    }
    return {};
}

[[nodiscard]] inline Result<void> ValidateConVarValue(const ConVarValue &value)
{
    if (value.valueless_by_exception())
    {
        return Fail(ErrorKind::InvalidArgument,
                    "convar value is valueless");
    }
    if (const auto *text = std::get_if<std::string>(&value))
    {
        if (!ValidConVarStringValue(*text))
        {
            return Fail(
                ErrorKind::InvalidArgument,
                "convar string value is too long or contains control characters");
        }
        return {};
    }
    if (const auto *number = std::get_if<float>(&value))
    {
        if (!ValidConVarFloat(*number))
        {
            return Fail(ErrorKind::InvalidArgument,
                        "convar float value must be finite");
        }
    }
    return {};
}

struct ConVarStatus
{
    bool verified = false;
    std::string detail;
};

// Each field reports whether the concrete binding can currently serve that
// operation. A false field means the matching call must fail with Permission;
// callers must not try a different route to the engine.
struct ConVarCapabilities
{
    bool find = false;
    bool read = false;
    bool write = false;
    bool watch = false;
    // Reserved for an extension-owned ConVar factory. The current binding has
    // no cross-ABI-safe creation path (classic Source 1 and Source 2 ConVar
    // construction differ fundamentally), so this stays false and no factory
    // is exposed yet.
    bool create = false;
};

// Snapshot delivered to a change callback. `name` and `old_string` are owned
// copies of engine data that is only valid during the engine callback.
// `new_value` always holds the alternative selected by ConVarType:
// Bool -> bool, Int -> int32_t, Float -> float, String -> std::string.
// Watches are keyed by convar name. On the Source 2 binding a per-slot (split
// screen) change delivers the changed slot's value but the slot index itself
// is not part of this snapshot; server convars use the default slot.
struct ConVarChange
{
    std::string name;
    ConVarType type = ConVarType::Bool;
    ConVarValue new_value = false;
    // Previous value as text. The engine may have no textual form for the
    // previous value (for example FCVAR_NEVER_AS_STRING); then this is empty
    // and has_old_string is false.
    std::string old_string;
    bool has_old_string = false;
};

// Change callback contract:
//  - Runs synchronously on the engine main thread, inside the engine's change
//    notification, on the thread that changed the convar.
//  - Must not throw. The binding catches every exception and calls
//    IgnoreCaughtException(); an exception never escapes into the engine.
//  - Must return quickly and must not block, allocate heavily, or call back
//    into the port. It must not keep the ConVarChange reference.
//  - Reentrancy: do not call Write(), Watch(), UnwatchAll(), ConVarLease::
//    Unbind(), or destroy the port/lease/binding from inside the callback. A
//    Write/Watch attempt is rejected with Conflict, and UnwatchAll()/Unbind()
//    requests are refused while a callback is running (an armed lease stays
//    armed so the caller can retry after the callback returns). Release() only
//    drops lease ownership and does not tear down the watch, so it is safe
//    there. Unregister on the owning thread after the callback returns.
//  - The callback may read the port (Find()/Read()) if it needs more context.
using ConVarChangeCallback = std::function<void(const ConVarChange &)>;

class ConVarPort;

namespace convar_detail
{
// Internal lifetime anchor shared between a ConVarPort and its watch leases.
// Not part of the stable port. owner is read and written only on the owning
// thread (the port is single-threaded); the shared_ptr control block keeps the
// anchor alive while any lease still references it.
struct WatchLeaseLink
{
    ConVarPort *owner = nullptr;
};
} // namespace convar_detail

// Move-only RAII handle for one active watch. Destroying an armed lease
// removes the watch only if its watch_id is still registered on the port (an
// old lease can never tear down a newer watch registered after Release()/
// Unbind() + Watch()). A lease may safely be destroyed after its port: the
// anchor owner is null and the lease just disarms.
//
// The callback itself is owned by value inside the port; the lease owns only
// the watch relationship. Objects captured by the callback must still outlive
// the watch (the caller owns that boundary; see STRICT_LIFETIME_CAPTURE_BY_THIS
// on ConVarPort::Watch).
class ConVarLease
{
public:
    ConVarLease() noexcept = default;
    ConVarLease(ConVarLease &&other) noexcept;
    ConVarLease &operator=(ConVarLease &&other) noexcept;
    ConVarLease(const ConVarLease &) = delete;
    ConVarLease &operator=(const ConVarLease &) = delete;
    ~ConVarLease() noexcept;

    [[nodiscard]] bool Active() const noexcept;
    explicit operator bool() const noexcept { return Active(); }
    // Capabilities reported when the watch was created; default while empty.
    [[nodiscard]] ConVarCapabilities Capabilities() const noexcept;
    // Name and requested view of the watched convar; empty/Bool while empty.
    // The returned view is owned by this lease and valid until the lease is
    // destroyed, moved from, or disarmed.
    [[nodiscard]] std::string_view Name() const noexcept STRICT_LIFETIMEBOUND;
    [[nodiscard]] ConVarType Type() const noexcept;
    // Idempotent noexcept unbind: removes only this watch, then disarms the
    // lease. Do not call from inside the watched ConVarChangeCallback (see the
    // reentrancy contract above); while a callback is running the request is
    // refused and the lease stays armed so it can be retried afterwards.
    void Unbind() noexcept;
    // Drop RAII ownership and keep the watch active; the caller becomes
    // responsible for UnwatchAll() (raw semantics).
    void Release() noexcept;

private:
    friend class ConVarPort;
    ConVarLease(std::weak_ptr<convar_detail::WatchLeaseLink> link,
                std::uint64_t watch_id, std::string name, ConVarType type,
                ConVarCapabilities capabilities);

    std::weak_ptr<convar_detail::WatchLeaseLink> link_;
    std::uint64_t watch_id_ = 0;
    std::string name_;
    ConVarType type_ = ConVarType::Bool;
    ConVarCapabilities capabilities_{};
    bool armed_ = false;
};

class ConVarPort
{
public:
    // Creates the shared lease anchor (one allocation per port object).
    ConVarPort();
    // Fallback disarm of the anchor; concrete bindings call DisarmLeases()
    // first in their own destructor before releasing callbacks/listeners.
    virtual ~ConVarPort();
    ConVarPort(const ConVarPort &) = delete;
    ConVarPort &operator=(const ConVarPort &) = delete;
    ConVarPort(ConVarPort &&) = delete;
    ConVarPort &operator=(ConVarPort &&) = delete;

    [[nodiscard]] virtual ConVarStatus Status() const = 0;
    [[nodiscard]] virtual ConVarCapabilities Capabilities() const = 0;

    // Returns true when a convar with `name` exists.
    // Errors: InvalidArgument (bad name), Permission (find unavailable or
    // wrong thread), Internal (engine lookup unavailable).
    [[nodiscard]] virtual Result<bool> Find(std::string_view name) const = 0;

    // Reads the convar as `type` through the engine's typed view.
    // Errors: InvalidArgument (bad name, or a string view the engine does not
    // expose), NotFound, Permission, Internal.
    [[nodiscard]] virtual Result<ConVarValue> Read(std::string_view name,
                                                   ConVarType type) const = 0;

    // Writes `value` through the engine's typed setter value type (bool ->
    // int 0/1, int -> int, float -> float, string -> text). The value is
    // validated first (finite float, printable string, non-empty value). The
    // engine may clamp or normalise the stored value; read it back to observe
    // the result. Main-thread only.
    // Errors: InvalidArgument (bad name/value, or a string write the engine
    // does not accept), NotFound, Permission (capability, wrong thread),
    // Conflict (called from inside a change callback), Internal.
    [[nodiscard]] virtual Result<void> Write(std::string_view name,
                                             const ConVarValue &value) = 0;

    // Registers a change watch for one convar and returns an armed lease. The
    // callback is owned by value until the watch is removed. Multiple watches
    // may be active; each lease removes only its own watch. The convar must
    // exist when Watch() is called (NotFound otherwise), and the requested
    // view must be readable (InvalidArgument otherwise). Main-thread only.
    // Errors: InvalidArgument (bad name, empty callback, unreadable view),
    // NotFound, Permission (watch unavailable, wrong thread), Conflict (called
    // from inside a change callback), Internal (registration failed and was
    // rolled back).
    [[nodiscard]] virtual Result<ConVarLease> Watch(
        std::string_view name, ConVarType type,
        ConVarChangeCallback callback STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;

    // Idempotent, noexcept: unconditionally remove every watch and its
    // callback. Existing leases become no-ops. Must run on the owning thread.
    // While a change callback is running the request is refused and watches
    // stay registered (the callbacks are currently on the stack).
    virtual void UnwatchAll() noexcept = 0;

protected:
    // Idempotent; clears the anchor owner so existing leases become no-ops.
    // Must run on the owning thread.
    void DisarmLeases() noexcept;
    // Factory for concrete bindings: builds an armed lease referencing this
    // port's anchor and watch id. May throw std::bad_alloc while copying the
    // name; concrete Watch() implementations roll back on failure.
    [[nodiscard]] ConVarLease MakeWatchLease(std::uint64_t watch_id,
                                             std::string name, ConVarType type,
                                             ConVarCapabilities capabilities);

private:
    friend class ConVarLease;
    friend struct std::default_delete<ConVarPort>;
    // Removes the watch only when watch_id still identifies a registered
    // watch. Returns true when the watch is not registered afterwards (removed
    // now, or it was already stale/absent); returns false when removal is
    // refused because a change callback is currently running on this thread.
    // Implementations guarantee noexcept.
    [[nodiscard]] virtual bool UnwatchIfCurrent(std::uint64_t watch_id) noexcept = 0;
    std::shared_ptr<convar_detail::WatchLeaseLink> lease_link_;
};

// ---------------------------------------------------------------------------
// Inline implementations.
// ---------------------------------------------------------------------------

inline ConVarPort::ConVarPort()
    : lease_link_(std::make_shared<convar_detail::WatchLeaseLink>())
{
    lease_link_->owner = this;
}

inline ConVarPort::~ConVarPort()
{
    DisarmLeases();
}

inline void ConVarPort::DisarmLeases() noexcept
{
    if (lease_link_)
    {
        lease_link_->owner = nullptr;
    }
}

inline ConVarLease ConVarPort::MakeWatchLease(std::uint64_t watch_id,
                                              std::string name,
                                              ConVarType type,
                                              ConVarCapabilities capabilities)
{
    return ConVarLease(lease_link_, watch_id, std::move(name), type,
                       capabilities);
}

inline ConVarLease::ConVarLease(
    std::weak_ptr<convar_detail::WatchLeaseLink> link, std::uint64_t watch_id,
    std::string name, ConVarType type, ConVarCapabilities capabilities)
    : link_(std::move(link)), watch_id_(watch_id), name_(std::move(name)),
      type_(type), capabilities_(capabilities), armed_(true)
{
}

inline ConVarLease::ConVarLease(ConVarLease &&other) noexcept
    : link_(std::move(other.link_)), watch_id_(other.watch_id_),
      name_(std::move(other.name_)), type_(other.type_),
      capabilities_(other.capabilities_), armed_(other.armed_)
{
    other.link_.reset();
    other.watch_id_ = 0;
    other.name_.clear();
    other.type_ = ConVarType::Bool;
    other.capabilities_ = {};
    other.armed_ = false;
}

inline ConVarLease &ConVarLease::operator=(ConVarLease &&other) noexcept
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
    name_ = std::move(other.name_);
    type_ = other.type_;
    capabilities_ = other.capabilities_;
    armed_ = other.armed_;
    other.link_.reset();
    other.watch_id_ = 0;
    other.name_.clear();
    other.type_ = ConVarType::Bool;
    other.capabilities_ = {};
    other.armed_ = false;
    return *this;
}

inline ConVarLease::~ConVarLease() noexcept
{
    if (armed_)
    {
        Unbind();
    }
}

inline bool ConVarLease::Active() const noexcept { return armed_; }

inline ConVarCapabilities ConVarLease::Capabilities() const noexcept
{
    if (!armed_)
    {
        return {};
    }
    return capabilities_;
}

inline std::string_view ConVarLease::Name() const noexcept
{
    return armed_ ? std::string_view(name_) : std::string_view();
}

inline ConVarType ConVarLease::Type() const noexcept
{
    return armed_ ? type_ : ConVarType::Bool;
}

inline void ConVarLease::Unbind() noexcept
{
    if (!armed_)
    {
        return;
    }
    const std::shared_ptr<convar_detail::WatchLeaseLink> link = link_.lock();
    if (link && link->owner != nullptr && !link->owner->UnwatchIfCurrent(watch_id_))
    {
        // Refused while a change callback is running; stay armed so the caller
        // can retry Unbind() after the callback returns.
        return;
    }
    link_.reset();
    watch_id_ = 0;
    name_.clear();
    type_ = ConVarType::Bool;
    capabilities_ = {};
    armed_ = false;
}

inline void ConVarLease::Release() noexcept
{
    link_.reset();
    watch_id_ = 0;
    name_.clear();
    type_ = ConVarType::Bool;
    capabilities_ = {};
    armed_ = false;
}

} // namespace template_ext
