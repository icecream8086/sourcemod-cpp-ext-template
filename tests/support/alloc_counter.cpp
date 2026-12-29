#include "alloc_counter.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>

#if defined(_WIN32)
#include <malloc.h>
#endif

namespace
{

bool g_counting = false;
std::uint64_t g_count = 0;
std::uint64_t g_bytes = 0;

[[nodiscard]] void* AllocatePlain(std::size_t size) noexcept
{
    void* pointer = std::malloc(size == 0 ? 1 : size);
    if (pointer != nullptr && g_counting)
    {
        ++g_count;
        g_bytes += static_cast<std::uint64_t>(size);
    }
    return pointer;
}

[[nodiscard]] void* AllocateAligned(std::size_t size, std::size_t alignment) noexcept
{
    if (alignment < sizeof(void*) || (alignment & (alignment - 1)) != 0)
    {
        return nullptr;
    }
    if (size > std::numeric_limits<std::size_t>::max() - (alignment - 1))
    {
        return nullptr;
    }
    const std::size_t rounded = (size + alignment - 1) & ~(alignment - 1);
    // aligned_alloc requires the size to be a multiple of the alignment and
    // a non-zero allocation (glibc treats zero as a minimum allocation).
    const std::size_t allocation_size = rounded == 0 ? alignment : rounded;
#if defined(_WIN32)
    void* pointer = ::_aligned_malloc(allocation_size, alignment);
#else
    void* pointer = std::aligned_alloc(alignment, allocation_size);
#endif
    if (pointer != nullptr && g_counting)
    {
        ++g_count;
        g_bytes += static_cast<std::uint64_t>(size);
    }
    return pointer;
}

void FreeAligned(void* pointer) noexcept
{
#if defined(_WIN32)
    ::_aligned_free(pointer);
#else
    std::free(pointer);
#endif
}

} // namespace

namespace p4test
{

void BeginAllocCount() noexcept
{
    g_count = 0;
    g_bytes = 0;
    g_counting = true;
}

AllocStats EndAllocCount() noexcept
{
    g_counting = false;
    return AllocStats{g_count, g_bytes};
}

void ResetAllocCount() noexcept
{
    g_count = 0;
    g_bytes = 0;
}

ScopedAllocCount::ScopedAllocCount() noexcept
{
    BeginAllocCount();
}

ScopedAllocCount::~ScopedAllocCount() noexcept
{
    if (!stopped_)
    {
        (void)EndAllocCount();
    }
}

AllocStats ScopedAllocCount::Stop() noexcept
{
    stopped_ = true;
    return EndAllocCount();
}

} // namespace p4test

// ---------------------------------------------------------------------------
// Global operator new/delete replacements. Only the executable that links this
// TU sees them; static libraries linked into that executable resolve their
// C++ allocations here as well.
// ---------------------------------------------------------------------------

void* operator new(std::size_t size)
{
    void* pointer = AllocatePlain(size);
    if (pointer == nullptr)
    {
        throw std::bad_alloc();
    }
    return pointer;
}

void* operator new[](std::size_t size)
{
    return ::operator new(size);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    return AllocatePlain(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    return AllocatePlain(size);
}

void* operator new(std::size_t size, std::align_val_t alignment)
{
    void* pointer = AllocateAligned(size, static_cast<std::size_t>(alignment));
    if (pointer == nullptr)
    {
        throw std::bad_alloc();
    }
    return pointer;
}

void* operator new[](std::size_t size, std::align_val_t alignment)
{
    return ::operator new(size, alignment);
}

void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    return AllocateAligned(size, static_cast<std::size_t>(alignment));
}

void* operator new[](std::size_t size, std::align_val_t alignment,
                     const std::nothrow_t&) noexcept
{
    return AllocateAligned(size, static_cast<std::size_t>(alignment));
}

void operator delete(void* pointer) noexcept
{
    std::free(pointer);
}

void operator delete[](void* pointer) noexcept
{
    std::free(pointer);
}

void operator delete(void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

void operator delete[](void* pointer, std::size_t) noexcept
{
    std::free(pointer);
}

void operator delete(void* pointer, std::align_val_t) noexcept
{
    FreeAligned(pointer);
}

void operator delete[](void* pointer, std::align_val_t) noexcept
{
    FreeAligned(pointer);
}

void operator delete(void* pointer, std::size_t, std::align_val_t) noexcept
{
    FreeAligned(pointer);
}

void operator delete[](void* pointer, std::size_t, std::align_val_t) noexcept
{
    FreeAligned(pointer);
}

void operator delete(void* pointer, const std::nothrow_t&) noexcept
{
    std::free(pointer);
}

void operator delete[](void* pointer, const std::nothrow_t&) noexcept
{
    std::free(pointer);
}

void operator delete(void* pointer, std::align_val_t, const std::nothrow_t&) noexcept
{
    FreeAligned(pointer);
}

void operator delete[](void* pointer, std::align_val_t, const std::nothrow_t&) noexcept
{
    FreeAligned(pointer);
}

namespace p4test
{
namespace
{

struct alignas(64) OverAlignedBlock
{
    unsigned char bytes[64];
};

[[nodiscard]] bool Check(const AllocStats& stats, std::uint64_t count,
                         std::uint64_t bytes) noexcept
{
    return stats.count == count && stats.bytes == bytes;
}

} // namespace

bool AllocCounterSelfTest(std::string& detail)
{
    // Observable sink: a volatile store of each pointer prevents the optimizer
    // from eliding the new/delete pairs under the as-if rule (allocation
    // elision is permitted even with a replaced global operator new).
    volatile std::uintptr_t observed = 0;

    // Allocation outside any counting scope must not be counted.
    int* outside = new int(11);
    *outside = 11;
    observed = observed ^ reinterpret_cast<std::uintptr_t>(outside);
    const int outside_value = *outside;
    delete outside;
    observed = observed ^ static_cast<std::uintptr_t>(outside_value);

    AllocStats zero{};
    {
        ScopedAllocCount scope;
        zero = scope.Stop();
    }

    AllocStats single{};
    int* one = nullptr;
    {
        ScopedAllocCount scope;
        one = new int(7);
        *one = 7;
        observed = observed ^ reinterpret_cast<std::uintptr_t>(one);
        single = scope.Stop();
    }
    const int one_value = *one;
    delete one;
    observed = observed ^ static_cast<std::uintptr_t>(one_value);

    AllocStats array{};
    std::uint64_t* four = nullptr;
    {
        ScopedAllocCount scope;
        four = new std::uint64_t[4];
        four[0] = 4;
        observed = observed ^ reinterpret_cast<std::uintptr_t>(four);
        array = scope.Stop();
    }
    const std::uint64_t four_value = four[0];
    delete[] four;
    observed = observed ^ static_cast<std::uintptr_t>(four_value);

    AllocStats aligned{};
    OverAlignedBlock* block = nullptr;
    bool aligned_pointer = false;
    {
        ScopedAllocCount scope;
        block = new OverAlignedBlock;
        block->bytes[0] = 64;
        observed = observed ^ reinterpret_cast<std::uintptr_t>(block);
        aligned_pointer =
            (reinterpret_cast<std::uintptr_t>(block) % alignof(OverAlignedBlock)) == 0;
        aligned = scope.Stop();
    }
    const unsigned char block_value = block->bytes[0];
    delete block;
    observed = observed ^ static_cast<std::uintptr_t>(block_value);
    (void)observed;

    const bool ok =
        Check(zero, 0, 0) &&
        Check(single, 1, sizeof(int)) &&
        Check(array, 1, 4 * sizeof(std::uint64_t)) &&
        Check(aligned, 1, sizeof(OverAlignedBlock)) &&
        aligned_pointer;
    detail = "zero=" + std::to_string(zero.count) + "/" + std::to_string(zero.bytes) +
             " single=" + std::to_string(single.count) + "/" + std::to_string(single.bytes) +
             " array=" + std::to_string(array.count) + "/" + std::to_string(array.bytes) +
             " aligned=" + std::to_string(aligned.count) + "/" + std::to_string(aligned.bytes) +
             " aligned_pointer=" + (aligned_pointer ? "yes" : "no") +
             (ok ? " PASS" : " FAIL");
    return ok;
}

} // namespace p4test
