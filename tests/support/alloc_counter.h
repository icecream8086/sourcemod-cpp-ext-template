#pragma once

// Test/bench-only global allocation counter.
//
// This translation unit overrides global operator new/delete inside the test or
// benchmark executable that links it. It is never linked into template_runtime,
// template_ext, template_binding, any release package or any default CTest
// target. Counting is disabled by default (static initialisation, fixture
// creation and warmup are not counted); a ScopedAllocCount enables and resets
// the plain uint64 counters and disables them on destruction/Stop().
//
// Boundaries (documented, not hidden):
//   - only C++ global operator new/delete are counted; direct malloc/calloc/
//     realloc and third-party shared libraries are not;
//   - the counters are plain uint64_t and are single-threaded only (the hot
//     measured paths are single-main-thread by contract);
//   - operator delete never decrements count/bytes (we report allocation
//     count and allocated bytes).
//
// No atomic operations or allocations happen on the counted path.

#include <cstdint>
#include <string>

namespace p4test
{

struct AllocStats
{
    std::uint64_t count = 0;
    std::uint64_t bytes = 0;
};

// Enable counting, reset count/bytes to zero.
void BeginAllocCount() noexcept;
// Disable counting and return the accumulated count/bytes.
AllocStats EndAllocCount() noexcept;
// Reset count/bytes without changing enabled/disabled state.
void ResetAllocCount() noexcept;

// RAII scope: constructor enables counting (and resets); Stop() disables and
// returns the accumulated stats; the destructor disables if not already
// stopped. Must not be nested.
class ScopedAllocCount
{
public:
    ScopedAllocCount() noexcept;
    ~ScopedAllocCount() noexcept;
    ScopedAllocCount(const ScopedAllocCount&) = delete;
    ScopedAllocCount& operator=(const ScopedAllocCount&) = delete;

    [[nodiscard]] AllocStats Stop() noexcept;

private:
    bool stopped_ = false;
};

// Built-in positive/negative self-test (single new, array new, aligned new,
// zero-allocation scope, allocation outside the counting scope). Returns true
// when every check matches; detail receives a short diagnostic (allocates, so
// callers must invoke it outside any counting scope).
[[nodiscard]] bool AllocCounterSelfTest(std::string& detail);

} // namespace p4test
