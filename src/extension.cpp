#include <smsdk_ext.h>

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
        g_pSM->LogMessage(myself,
                          "[template] isa: sse4.2=%d avx2=%d osxsave=%d",
                          features.sse42, features.avx2, features.osxsave);

        sharesys->AddNatives(myself, g_Natives);
        return true;
    }

    void SDK_OnUnload() override {}

public:
    static cell_t Native_Distance(IPluginContext *, const cell_t *params)
    {
        const float ax[1] = {sp_ctof(params[1])};
        const float ay[1] = {sp_ctof(params[2])};
        const float az[1] = {sp_ctof(params[3])};
        const float bx[1] = {sp_ctof(params[4])};
        const float by[1] = {sp_ctof(params[5])};
        const float bz[1] = {sp_ctof(params[6])};

        const template_ext::DistanceBatchFn fn =
            template_ext::SelectDistanceBatchFn(template_ext::DetectCpuFeatures());
        float out = 0.0f;
        if (!fn(ax, ay, az, bx, by, bz, &out, 1))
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
