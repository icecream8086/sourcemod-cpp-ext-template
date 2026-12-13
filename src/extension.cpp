#include <smsdk_ext.h>

#include <array>
#include <span>

#include "template_ext/distance.h"

namespace
{
extern sp_nativeinfo_t g_Natives[];

class TemplateExtension final : public SDKExtension
{
public:
    bool SDK_OnLoad(char *error, size_t maxlen, bool late) override
    {
        (void)error;
        (void)maxlen;
        (void)late;

        const template_ext::CpuFeatures features = template_ext::DetectCpuFeatures();
        const template_ext::DistanceBatchFn selected =
            template_ext::DefaultDistanceBatchFn();
        g_pSM->LogMessage(myself,
                          "[template] isa: sse4.2=%d avx2=%d osxsave=%d selected=%s",
                          features.sse42, features.avx2, features.osxsave,
                          selected == &template_ext::DistanceBatchAVX2 ? "avx2"
                                                                       : "scalar");

        sharesys->AddNatives(myself, g_Natives);
        return true;
    }

    void SDK_OnUnload() override {}

public:
    static cell_t Native_Distance(IPluginContext *, const cell_t *params)
    {
        const std::array<float, 1> ax{sp_ctof(params[1])};
        const std::array<float, 1> ay{sp_ctof(params[2])};
        const std::array<float, 1> az{sp_ctof(params[3])};
        const std::array<float, 1> bx{sp_ctof(params[4])};
        const std::array<float, 1> by{sp_ctof(params[5])};
        const std::array<float, 1> bz{sp_ctof(params[6])};

        float out = 0.0f;
        const template_ext::DistanceBatchFn fn =
            template_ext::DefaultDistanceBatchFn();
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
