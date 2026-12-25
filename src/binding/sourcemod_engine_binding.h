#pragma once

#include "template_ext/engine_binding.h"

#include <memory>

namespace template_ext::binding
{

// Concrete SourceMod binding. Header intentionally avoids SDK includes so the
// composition root can name it without pulling engine headers into src/extension.
// Only sourcemod_engine_binding.cpp may include <smsdk_ext.h> and touch
// SourceMod engine globals.
class SourceModEngineBinding final : public EngineBinding
{
public:
    [[nodiscard]] static std::unique_ptr<EngineBinding> Create();
    ~SourceModEngineBinding() override;

    SourceModEngineBinding(const SourceModEngineBinding &) = delete;
    SourceModEngineBinding &operator=(const SourceModEngineBinding &) = delete;

    [[nodiscard]] EngineBindingStatus Status() const override;
    EngineEventCapabilities WatchEvents(
        EngineEventCallback callback
            STRICT_LIFETIME_CAPTURE_BY_THIS) override;
    void UnwatchEvents() noexcept override;

private:
    struct ClientHooks;

    SourceModEngineBinding() noexcept;
    void OnClientEvent(EngineEvent event) noexcept;

    std::unique_ptr<ClientHooks> hooks_;
    EngineEventCallback callback_;
    EngineEventCapabilities capabilities_;
    EngineBindingStatus status_;
};

} // namespace template_ext::binding
