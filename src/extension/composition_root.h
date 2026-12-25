#pragma once

#include "template_ext/distance.h"
#include "template_ext/engine_binding.h"

#include <memory>

namespace template_ext::extension
{

// Application-visible runtime produced by the composition root. It contains
// only the stable DistanceBatchFn port and plain detection data; callers never
// learn how the concrete function was selected.
struct Runtime
{
    CpuFeatures features{};
    DistanceBatchFn distance = nullptr;
    bool using_avx2 = false;
#if defined(TEMPLATE_EXT_ENGINE_BINDING)
    // Owned engine port. Its destructor unwatches listeners before the
    // runtime is released in SDK_OnUnload.
    std::unique_ptr<EngineBinding> engine;
#endif
};

// The single place allowed to call concrete platform factories
// (DetectCpuFeatures) and assemble the runtime. extension.cpp only translates
// SourceMod callbacks into operations on the returned value.
[[nodiscard]] Runtime MakeRuntime(bool force_scalar = false);

} // namespace template_ext::extension
