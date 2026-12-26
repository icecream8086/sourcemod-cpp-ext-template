#include "template_ext/distance.h"

#include <cstdint>

#if defined(_MSC_VER) && defined(__clang__)
#include <intrin.h>
#define TEMPLATE_X86_CPU_PROBE 1
#elif defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#define TEMPLATE_X86_CPU_PROBE 1
#endif

namespace template_ext
{
namespace
{
#if defined(TEMPLATE_X86_CPU_PROBE)
#if defined(_MSC_VER)
__attribute__((target("xsave")))
std::uint64_t ReadXcr0()
{
    return static_cast<std::uint64_t>(__builtin_ia32_xgetbv(0));
}
#else
std::uint64_t ReadXcr0()
{
    std::uint32_t low = 0;
    std::uint32_t high = 0;
    __asm__ volatile("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
    return (static_cast<std::uint64_t>(high) << 32u) |
           static_cast<std::uint64_t>(low);
}
#endif
#endif
} // namespace

CpuFeatures DetectCpuFeatures()
{
    CpuFeatures features;
#if defined(TEMPLATE_X86_CPU_PROBE)
#if defined(_MSC_VER)
    int regs[4] = {0, 0, 0, 0};
    __cpuid(regs, 0);
    if (regs[0] < 1)
        return features;
    __cpuidex(regs, 1, 0);
    const unsigned int ecx = static_cast<unsigned int>(regs[2]);
    features.sse42 = (ecx & (std::uint32_t{1} << 20u)) != 0;
    const bool osxsave = (ecx & (std::uint32_t{1} << 27u)) != 0;
    const bool avx = (ecx & (std::uint32_t{1} << 28u)) != 0;
    bool ymm_enabled = false;
    if (osxsave && avx)
    {
        const std::uint64_t xcr0 = ReadXcr0();
        ymm_enabled = (xcr0 & std::uint64_t{0x6}) == std::uint64_t{0x6};
    }
    features.osxsave = ymm_enabled;
    if (regs[0] >= 7)
    {
        int regs7[4] = {0, 0, 0, 0};
        __cpuidex(regs7, 7, 0);
        features.avx2 = ((static_cast<unsigned int>(regs7[1]) &
                          (std::uint32_t{1} << 5u)) != 0) &&
                        ymm_enabled;
    }
#else
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx))
        return features;

    features.sse42 = (ecx & (std::uint32_t{1} << 20u)) != 0;
    const bool osxsave = (ecx & (std::uint32_t{1} << 27u)) != 0;
    const bool avx = (ecx & (std::uint32_t{1} << 28u)) != 0;

    // OSXSAVE alone is not enough: the OS must also enable XMM+YMM state in
    // XCR0, otherwise AVX2 instructions fault with #UD.
    bool ymm_enabled = false;
    if (osxsave && avx)
    {
        const std::uint64_t xcr0 = ReadXcr0();
        ymm_enabled = (xcr0 & std::uint64_t{0x6}) == std::uint64_t{0x6};
    }
    features.osxsave = ymm_enabled;

    if (__get_cpuid_max(0, nullptr) >= 7)
    {
        __cpuid_count(7, 0, eax, ebx, ecx, edx);
        features.avx2 = ((ebx & (std::uint32_t{1} << 5u)) != 0) && ymm_enabled;
    }
#endif
#endif
    return features;
}

DistanceBatchFn DefaultDistanceBatchFn()
{
    static const DistanceBatchFn selected = [] {
        return SelectDistanceBatchFn(DetectCpuFeatures());
    }();
    return selected;
}

DistanceBatchFn SelectDistanceBatchFn(const CpuFeatures &features,
                                      bool forceScalar)
{
    if (forceScalar)
        return &DistanceBatchScalar;
    if (features.avx2 && features.osxsave)
        return &DistanceBatchAVX2;
    return &DistanceBatchScalar;
}
} // namespace template_ext
