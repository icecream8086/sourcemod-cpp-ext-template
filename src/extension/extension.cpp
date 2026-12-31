#include <smsdk_ext.h>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "composition_root.h"
#include "template_ext/ignore_exception.h"

#if defined(TEMPLATE_EXT_ENGINE_BINDING)
#include "sourcemod_plugin_bridge.h"
#endif

namespace
{
using template_ext::LogEvent;
using template_ext::LogLevel;
using template_ext::extension::Runtime;

extern sp_nativeinfo_t g_Natives[];
template_ext::extension::Runtime g_Runtime;

void SetLoadFailure(char *error, size_t maxlen) noexcept
{
    if (error == nullptr || maxlen == 0)
        return;
    try
    {
        constexpr std::string_view message = "template runtime initialization failed";
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-container"
#endif
        // SDK-owned buffer and capacity; the caller guarantees error is valid
        // for maxlen bytes. The copy below is bounded by both sizes.
        std::span<char> buffer(error, maxlen);
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
        const std::size_t limit = buffer.size() - 1;
        const std::size_t count = message.size() < limit ? message.size() : limit;
        for (std::size_t index = 0; index < count; ++index)
        {
            buffer[index] = message[index];
        }
        buffer[count] = '\0';
    }
    catch (...)
    {
        template_ext::IgnoreCaughtException();
    }
}

// Load-time diagnostics go to two places while loading: the SDK console log
// (the only fallback before the runtime/sink exists, and the visible channel
// when the sink is the NullEventSink) and the injected EventSink (the single
// diagnostic port; an AsyncLog-backed sink records the same line in its file).
// Nothing here creates a private log channel.
void ReportDiagnostic(Runtime &runtime, LogLevel level, std::string line) noexcept
{
    if (!runtime.host_log_active)
    {
        try
        {
            g_pSM->LogMessage(myself, "%s", line.c_str());
        }
        catch (...)
        {
            template_ext::IgnoreCaughtException();
        }
    }
    try
    {
        runtime.Events().Publish(LogEvent{level, std::move(line)});
    }
    catch (...)
    {
        template_ext::IgnoreCaughtException();
    }
}

class TemplateExtension final : public SDKExtension
{
public:
    bool SDK_OnLoad(char *error, size_t maxlen, bool late) override
    {
        (void)late;

        try
        {
            g_Runtime = template_ext::extension::MakeRuntime({});
        }
        catch (...)
        {
            // The composition root normally handles its own allocation
            // failures; keep the SDK load callback boundary non-throwing even
            // if constructing the Runtime shell itself fails.
            template_ext::IgnoreCaughtException();
            try
            {
                if (g_pSM != nullptr)
                    g_pSM->LogMessage(myself, "[template] runtime initialization failed");
            }
            catch (...)
            {
                template_ext::IgnoreCaughtException();
            }
            SetLoadFailure(error, maxlen);
            return false;
        }
        try
        {
            ReportDiagnostic(
                g_Runtime, LogLevel::Info,
                "[template] isa: sse4.2=" +
                    std::to_string(g_Runtime.features.sse42) +
                    " avx2=" + std::to_string(g_Runtime.features.avx2) +
                    " osxsave=" + std::to_string(g_Runtime.features.osxsave) +
                    " selected=" +
                    (g_Runtime.using_avx2 ? "avx2" : "scalar"));
            if (g_Runtime.log_error.has_value())
            {
                ReportDiagnostic(g_Runtime, LogLevel::Warn,
                                 "[template] async log unavailable: " +
                                     g_Runtime.log_error->message);
            }
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
            const template_ext::EngineBindingStatus binding_status =
                g_Runtime.engine != nullptr ? g_Runtime.engine->Status()
                                            : template_ext::EngineBindingStatus{};
            ReportDiagnostic(
                g_Runtime, LogLevel::Info,
                "[template] engine binding: verified=" +
                    std::to_string(binding_status.verified ? 1 : 0) +
                    " detail=" + binding_status.detail);

            template_ext::IngressStatus ingress_status{};
            std::size_t ingress_capability_count = 0;
            if (g_Runtime.ingress != nullptr)
            {
                ingress_status = g_Runtime.ingress->Status();
                ingress_capability_count = g_Runtime.ingress->Capabilities().size();
            }
            ReportDiagnostic(
                g_Runtime, LogLevel::Info,
                "[template] engine ingress: verified=" +
                    std::to_string(ingress_status.verified ? 1 : 0) +
                    " available=" +
                    std::to_string(ingress_status.available ? 1 : 0) +
                    " capabilities=" +
                    std::to_string(ingress_capability_count) +
                    " detail=" + ingress_status.detail);
            if (!ingress_status.verified || !ingress_status.available)
            {
                ReportDiagnostic(
                    g_Runtime, LogLevel::Warn,
                    "[template] engine ingress fail-closed: host callback ingress unavailable; Install requests are rejected");
            }
            ReportDiagnostic(
                g_Runtime, LogLevel::Info,
                "[template] shell: session=" +
                    std::to_string(g_Runtime.shell != nullptr ? 1 : 0) +
                    " bridge=" +
                    std::to_string(g_Runtime.shell_bridge != nullptr ? 1 : 0) +
                    " host_log=" +
                    std::to_string(g_Runtime.host_log_active ? 1 : 0));
#if defined(TEMPLATE_EXT_CONVAR_BINDING)
            if (g_Runtime.convars != nullptr)
            {
                const template_ext::ConVarStatus convar_status =
                    g_Runtime.convars->Status();
                const template_ext::ConVarCapabilities convar_caps =
                    g_Runtime.convars->Capabilities();
                ReportDiagnostic(
                    g_Runtime, LogLevel::Info,
                    "[template] convars: verified=" +
                        std::to_string(convar_status.verified ? 1 : 0) +
                        " find=" + std::to_string(convar_caps.find ? 1 : 0) +
                        " read=" + std::to_string(convar_caps.read ? 1 : 0) +
                        " write=" + std::to_string(convar_caps.write ? 1 : 0) +
                        " watch=" + std::to_string(convar_caps.watch ? 1 : 0) +
                        " detail=" + convar_status.detail);
            }
#endif
#endif
        }
        catch (...)
        {
            // Diagnostics must never fail extension loading.
            template_ext::IgnoreCaughtException();
        }

        sharesys->AddNatives(myself, g_Natives);
        return true;
    }

    void SDK_OnUnload() override
    {
        // Idempotent reverse-order teardown: ingress -> engine -> (downstream
        // pool, if any) -> event sink (AsyncLog drains and joins its worker).
        g_Runtime.Shutdown();
        try
        {
            // Leave a fresh default runtime behind for a later reload.
            g_Runtime = {};
        }
        catch (...)
        {
            template_ext::IgnoreCaughtException();
        }
    }

public:
    static cell_t Native_Distance(IPluginContext *, const cell_t *params)
    {
        // SourcePawn hands us an untyped const cell_t*; the SDK type carries no
        // argument count. This is the one raw-pointer boundary in the
        // template: read params[1..6] only after the null check. The narrow
        // pragma is recorded in docs/LLVM23-PLAYBOOK.md.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-container"
#endif
        if (params == nullptr)
            return 0;
        const std::array<float, 1> ax{sp_ctof(params[1])};
        const std::array<float, 1> ay{sp_ctof(params[2])};
        const std::array<float, 1> az{sp_ctof(params[3])};
        const std::array<float, 1> bx{sp_ctof(params[4])};
        const std::array<float, 1> by{sp_ctof(params[5])};
        const std::array<float, 1> bz{sp_ctof(params[6])};
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

        float out = 0.0f;
        const template_ext::DistanceBatchFn fn = g_Runtime.distance;
        if (fn == nullptr)
            return 0;
        if (!fn(std::span<const float>(ax), std::span<const float>(ay),
                std::span<const float>(az), std::span<const float>(bx),
                std::span<const float>(by), std::span<const float>(bz),
                std::span<float>(&out, 1), 1))
            return 0;
        return sp_ftoc(out);
    }

#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    static cell_t Native_ShellAttach(IPluginContext *, const cell_t *)
    {
        try
        {
            if (g_Runtime.shell_bridge == nullptr)
                return 0;
            const template_ext::Result<template_ext::ShellToken> attached =
                g_Runtime.shell_bridge->Attach();
            return attached.has_value() ? 1 : 0;
        }
        catch (...)
        {
            template_ext::IgnoreCaughtException();
            return 0;
        }
    }

    static cell_t Native_ShellDetach(IPluginContext *, const cell_t *)
    {
        try
        {
            if (g_Runtime.shell_bridge == nullptr)
                return 0;
            const template_ext::Result<void> detached =
                g_Runtime.shell_bridge->Detach();
            return detached.has_value() ? 1 : 0;
        }
        catch (...)
        {
            template_ext::IgnoreCaughtException();
            return 0;
        }
    }
#endif
};

sp_nativeinfo_t g_Natives[] = {
    {"Template_Distance", TemplateExtension::Native_Distance},
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    {"Template_ShellAttach", TemplateExtension::Native_ShellAttach},
    {"Template_ShellDetach", TemplateExtension::Native_ShellDetach},
#endif
    {nullptr, nullptr},
};

TemplateExtension g_TemplateExtension;
}

SMEXT_LINK(&g_TemplateExtension);
