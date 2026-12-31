#pragma once

#include "template_ext/distance.h"
#include "template_ext/convar_port.h"
#include "template_ext/engine_binding.h"
#include "template_ext/engine_ingress.h"
#include "template_ext/event_sink.h"
#include "template_ext/path_types.h"
#include "template_ext/result.h"
#include "template_ext/shell_session.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace template_ext::binding
{
class SourceModPluginBridge;
}

namespace template_ext::extension
{

// Options for building the runtime. `log_path` enables the asynchronous file
// sink only when the extension is compiled with TEMPLATE_EXT_ASYNC_LOG=ON
// (TEMPLATE_EXT_HAS_ASYNC_LOG defined); otherwise MakeRuntime records
// Runtime::log_error and keeps the NullEventSink.
struct RuntimeOptions
{
    bool force_scalar = false;
    std::optional<LogPath> log_path;
    // Host log sink (only when the reference binding is compiled in).
    // Level filtering applies to every sink; sourcemod_log maps to
    // SourceMod LogMessage/LogError, console_log prints to the server console.
    bool sourcemod_log = true;
    bool console_log = true;
    LogLevel log_level = LogLevel::Info;
    // Thin-shell plugin filename. nullopt selects the compiled default
    // (TEMPLATE_EXT_DEFAULT_SHELL_PLUGIN); an empty string disables shell
    // lifecycle tracking.
    std::optional<std::string> shell_plugin;
};

// Application-visible runtime produced by the composition root. Besides the
// stable DistanceBatchFn port and plain detection data it owns the single
// EventSink every downstream service receives via Events(). The sink is never
// null: NullEventSink by default, AsyncLog when configured and compiled in.
//
// Destruction order (Runtime::Shutdown(), idempotent and noexcept):
//   ingress -> engine -> (downstream WorkerPool, if any) -> event_sink
// The sink is torn down last so other components can still report until they
// are gone. `Events()` is valid only until the next Shutdown()/move.
struct Runtime
{
    CpuFeatures features{};
    DistanceBatchFn distance = nullptr;
    bool using_avx2 = false;
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    // Owned engine port. Its destructor unwatches listeners before the
    // runtime is released in SDK_OnUnload.
    std::unique_ptr<EngineBinding> engine;
    // Owned inbound event runtime (zero-hook HostCallbackProvider in the
    // default wiring). The public EngineIngress contract is SDK-free; the
    // concrete provider and SourceMod callback adapter stay behind
    // composition_root.cpp. Destroyed before `engine` on SDK_OnUnload, which
    // tears down installs/providers and unregisters host callbacks.
    std::unique_ptr<EngineIngress> ingress;
    // SDK-free thin-shell session gate and SourceMod plugin lifecycle bridge.
    // `shell` is created before `shell_bridge` and destroyed after it;
    // Shutdown() invalidates the session before unregistering the listener.
    std::unique_ptr<ShellSession> shell;
    std::unique_ptr<template_ext::binding::SourceModPluginBridge> shell_bridge;
    // Capability-gated ConVar port (null when unavailable/uncompiled).
    std::unique_ptr<ConVarPort> convars;
#endif
    // Always non-null in a live Runtime (moved-from/after Shutdown: null).
    std::unique_ptr<EventSink> event_sink;
    // Set when a requested log sink could not be created (not compiled in or
    // AsyncLog::Start failed); the runtime then keeps the NullEventSink.
    std::optional<Error> log_error;
    // True when the SourceMod log/console sink was started. extension.cpp
    // skips its direct g_pSM->LogMessage fallback in that case to avoid
    // duplicating every load diagnostic.
    bool host_log_active = false;

    Runtime();
    ~Runtime();
    Runtime(Runtime &&) noexcept;
    Runtime &operator=(Runtime &&) noexcept;
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

    [[nodiscard]] EventSink &Events() noexcept { return *event_sink; }

    // Requests ingress teardown, then engine teardown, then releases the
    // sink. Idempotent; a moved-from Runtime is safe to shut down.
    void Shutdown() noexcept;
};

// The single place allowed to call concrete platform factories
// (DetectCpuFeatures/SelectDistanceBatchFn) and assemble the runtime (plus the
// concrete AsyncLog when enabled). Never lets an AsyncLog failure escape:
// log_error records it and the NullEventSink stays active.
[[nodiscard]] Runtime MakeRuntime(RuntimeOptions options = {});

} // namespace template_ext::extension
