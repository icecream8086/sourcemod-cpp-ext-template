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

#include <cstdint>
#include <functional>
#include <string>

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
using EngineEventCallback = std::function<void(EngineEvent)>;

class EngineBinding
{
public:
    virtual ~EngineBinding() = default;

    [[nodiscard]] virtual EngineBindingStatus Status() const = 0;

    // The binding stores the callback until UnwatchEvents() or destruction.
    // It owns all SDK listener handles; callers never register callbacks
    // directly with SourceMod/engine globals.
    virtual EngineEventCapabilities WatchEvents(
        EngineEventCallback callback
            STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;

    // Idempotent, noexcept: remove listeners and release the callback.
    virtual void UnwatchEvents() noexcept = 0;
};

} // namespace template_ext
