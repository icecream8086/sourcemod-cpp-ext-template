#include <smsdk_ext.h>

#include <array>
#include <span>

#include "composition_root.h"

namespace
{
extern sp_nativeinfo_t g_Natives[];
template_ext::extension::Runtime g_Runtime;

class TemplateExtension final : public SDKExtension
{
public:
    bool SDK_OnLoad(char *error, size_t maxlen, bool late) override
    {
        (void)error;
        (void)maxlen;
        (void)late;

        g_Runtime = template_ext::extension::MakeRuntime(false);
        g_pSM->LogMessage(myself,
                          "[template] isa: sse4.2=%d avx2=%d osxsave=%d selected=%s",
                          g_Runtime.features.sse42, g_Runtime.features.avx2,
                          g_Runtime.features.osxsave,
                          g_Runtime.using_avx2 ? "avx2" : "scalar");
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
        const template_ext::EngineBindingStatus binding_status =
            g_Runtime.engine != nullptr ? g_Runtime.engine->Status()
                                        : template_ext::EngineBindingStatus{};
        g_pSM->LogMessage(myself,
                          "[template] engine binding: verified=%d detail=%s",
                          binding_status.verified ? 1 : 0,
                          binding_status.detail.c_str());
#endif

        sharesys->AddNatives(myself, g_Natives);
        return true;
    }

    void SDK_OnUnload() override { g_Runtime = {}; }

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
};

sp_nativeinfo_t g_Natives[] = {
    {"Template_Distance", TemplateExtension::Native_Distance},
    {nullptr, nullptr},
};

TemplateExtension g_TemplateExtension;
}

SMEXT_LINK(&g_TemplateExtension);
