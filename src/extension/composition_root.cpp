#include "composition_root.h"

#if defined(TEMPLATE_EXT_ENGINE_BINDING)
#include "sourcemod_engine_binding.h"
#endif

namespace template_ext::extension
{

Runtime MakeRuntime(bool force_scalar)
{
    Runtime runtime;
    runtime.features = DetectCpuFeatures();
    runtime.distance = SelectDistanceBatchFn(runtime.features, force_scalar);
    runtime.using_avx2 = runtime.distance == &DistanceBatchAVX2;
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    runtime.engine = binding::SourceModEngineBinding::Create();
#endif
    return runtime;
}

} // namespace template_ext::extension
