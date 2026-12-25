#include "composition_root.h"

namespace template_ext::extension
{

Runtime MakeRuntime(bool force_scalar)
{
    Runtime runtime;
    runtime.features = DetectCpuFeatures();
    runtime.distance = SelectDistanceBatchFn(runtime.features, force_scalar);
    runtime.using_avx2 = runtime.distance == &DistanceBatchAVX2;
    return runtime;
}

} // namespace template_ext::extension
