#pragma once

#include "template_ext/convar_port.h"

#include <cstdint>
#include <memory>
#include <string_view>

namespace template_ext::binding
{

// Concrete SourceMod ConVar binding. The header intentionally avoids SDK
// includes so the composition root can name it without pulling engine headers
// into src/extension. Only sourcemod_convar_binding.cpp includes <icvar.h> and
// touches the engine ConVar globals (g_pCVar / ICvar / ConVar symbols).
//
// The .cpp compiles one of two engine-ABI backends; neither is game-specific:
//   * classic Source 1 ICvar/ConVar ABI: ICvar::FindVar returning ConVar* and
//     FnChangeCallback_t.
//   * Source 2 ConVarRef ABI: ICvar::FindConVar returning ConVarRef, values
//     through ConVarRefAbstract, and FnChangeCallbackGlobal_t.
// TEMPLATE_EXT_GAME_L4D2 / TEMPLATE_EXT_GAME_CS2 are the legacy build-layer
// selectors for those two ABIs (classic Source 1 / Source 2); they are not
// game restrictions. When neither is defined the .cpp auto-detects the ABI
// from the included engine headers; an unknown ABI falls back to a
// fail-closed stub. The binding must be constructed and destroyed on the
// engine main thread.
//
// Lazy attachment: SourceMod may publish g_pCVar only after SDK_OnLoad, so the
// constructor does not treat a null g_pCVar as permanent. Both ABI backends
// share the same state machine: Status(), Capabilities(), Find(), Read(),
// Write() and Watch() retry attaching on the main thread until g_pCVar is
// available, then stay on an idempotent fast path. Failures leave the binding
// unregistered and fail-closed so the next call retries; a null result is
// never cached. Non-main-thread calls never touch the engine: operations fail
// with Permission and Status()/Capabilities() return the current fail-closed
// snapshot. A successful attachment assumes the ICvar instance is stable for
// the binding's lifetime (a null-to-live g_pCVar transition is supported; a
// replacement of a live ICvar requires recreating the binding).
class SourceModConVarBinding final : public ConVarPort
{
public:
    [[nodiscard]] static std::unique_ptr<ConVarPort> Create();
    ~SourceModConVarBinding() override;

    SourceModConVarBinding(const SourceModConVarBinding &) = delete;
    SourceModConVarBinding &operator=(const SourceModConVarBinding &) = delete;

    [[nodiscard]] ConVarStatus Status() const override;
    [[nodiscard]] ConVarCapabilities Capabilities() const override;
    [[nodiscard]] Result<bool> Find(std::string_view name) const override;
    [[nodiscard]] Result<ConVarValue> Read(std::string_view name,
                                           ConVarType type) const override;
    [[nodiscard]] Result<void> Write(std::string_view name,
                                     const ConVarValue &value) override;
    [[nodiscard]] Result<ConVarLease> Watch(
        std::string_view name, ConVarType type,
        ConVarChangeCallback callback
            STRICT_LIFETIME_CAPTURE_BY_THIS) override;
    void UnwatchAll() noexcept override;

private:
    struct Impl;

    // May allocate the lease anchor/registry entry; Create() lets
    // std::bad_alloc propagate.
    SourceModConVarBinding();
    [[nodiscard]] bool UnwatchIfCurrent(std::uint64_t watch_id) noexcept override;

    std::unique_ptr<Impl> impl_;
};

} // namespace template_ext::binding
