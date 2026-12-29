#pragma once

#include "template_ext/engine_binding.h"

#include <cstdint>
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
    [[nodiscard]] Result<EngineEventLease> WatchEvents(
        EngineEventCallback callback
            STRICT_LIFETIME_CAPTURE_BY_THIS) override;
    void UnwatchEvents() noexcept override;

private:
    struct ClientHooks;

    // May allocate the lease anchor; Create() lets std::bad_alloc propagate.
    SourceModEngineBinding();
    void UnwatchEventsIfCurrent(std::uint64_t watch_id) noexcept override;
    [[nodiscard]] std::uint64_t NextWatchId() noexcept;
    void OnClientEvent(EngineEvent event) noexcept;

    std::unique_ptr<ClientHooks> hooks_;
    EngineEventCallback callback_;
    EngineEventCapabilities capabilities_;
    EngineBindingStatus status_;
    // Monotonic watch id (never 0) of the currently active watch, and the last
    // id handed out. Kept so an old lease cannot tear down a newer watch.
    std::uint64_t active_watch_id_ = 0;
    std::uint64_t last_watch_id_ = 0;
};

} // namespace template_ext::binding
