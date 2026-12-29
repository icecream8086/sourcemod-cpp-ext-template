// Host-side tests for the SDK-free EngineIngress port and IngressRuntime.
//
// Build (from the repository root, WSL/Linux g++):
//   g++ -std=c++20 -Wall -Wextra -Werror -pedantic
//       -Iinclude -Ithird_party/tl_expected/include -Isrc/runtime
//       tests/ingress/test_ingress_runtime.cpp
//       src/runtime/ingress/ingress_runtime.cpp
//       -o /tmp/template_ingress_test
//   /tmp/template_ingress_test
//
// No engine SDK, hook library, gtest, thread or shared library is required.

#include "fake_provider.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <list>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <malloc.h>
#endif

// ---------------------------------------------------------------------------
// Test-local allocation probe (single-threaded; C++ global new/delete only).
//
// Semantics mirror tests/support/alloc_counter.{h,cpp}: counting is
// enabled only inside an explicit Begin/End scope, placement/new inside any
// other code is never counted, and delete never decrements the counters. It is
// embedded here (rather than linking the allocation-counter support TU) because this test
// target is registered without that TU.
// The probe exists only in this test executable; production libraries link no
// counting code.
// ---------------------------------------------------------------------------
namespace ingress_alloc_probe
{

bool g_counting = false;
std::uint64_t g_count = 0;
std::uint64_t g_bytes = 0;

void Begin() noexcept
{
    g_count = 0;
    g_bytes = 0;
    g_counting = true;
}

void End(std::uint64_t& count, std::uint64_t& bytes) noexcept
{
    g_counting = false;
    count = g_count;
    bytes = g_bytes;
}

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

} // namespace ingress_alloc_probe

void* operator new(std::size_t size)
{
    void* pointer = ingress_alloc_probe::AllocatePlain(size);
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
    return ingress_alloc_probe::AllocatePlain(size);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    return ingress_alloc_probe::AllocatePlain(size);
}

void* operator new(std::size_t size, std::align_val_t alignment)
{
    void* pointer = ingress_alloc_probe::AllocateAligned(size, static_cast<std::size_t>(alignment));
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
    return ingress_alloc_probe::AllocateAligned(size, static_cast<std::size_t>(alignment));
}

void* operator new[](std::size_t size, std::align_val_t alignment,
                     const std::nothrow_t&) noexcept
{
    return ingress_alloc_probe::AllocateAligned(size, static_cast<std::size_t>(alignment));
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
    ingress_alloc_probe::FreeAligned(pointer);
}

void operator delete[](void* pointer, std::align_val_t) noexcept
{
    ingress_alloc_probe::FreeAligned(pointer);
}

void operator delete(void* pointer, std::size_t, std::align_val_t) noexcept
{
    ingress_alloc_probe::FreeAligned(pointer);
}

void operator delete[](void* pointer, std::size_t, std::align_val_t) noexcept
{
    ingress_alloc_probe::FreeAligned(pointer);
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
    ingress_alloc_probe::FreeAligned(pointer);
}

void operator delete[](void* pointer, std::align_val_t, const std::nothrow_t&) noexcept
{
    ingress_alloc_probe::FreeAligned(pointer);
}

namespace
{

using namespace template_ext;
using namespace template_ext::test;
namespace detail = template_ext::ingress_detail;

// Public event envelope and handler-reference sizes are part of the
// contract: IngressEvent must keep its exact public layout (152B/8B on
// 64-bit, 144B/4B on 32-bit); a handler reference is exactly two pointers.
static_assert(sizeof(IngressHandlerRef) == 2 * sizeof(void*));
static_assert(sizeof(IngressHandlerRef) == 16 || sizeof(IngressHandlerRef) == 8);
static_assert(sizeof(IngressEvent) == (sizeof(void*) == 8 ? 152U : 144U),
              "IngressEvent layout changed");

constexpr IngressMode Observe = IngressMode::Observe;
constexpr IngressMode Intercept = IngressMode::Intercept;

int g_checks = 0;
int g_failures = 0;

void ReportFailure(const char* file, int line, const std::string& message)
{
    ++g_failures;
    std::cerr << "FAIL " << file << ':' << line << ": " << message << '\n';
}

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, #expr);                                                                  \
        }                                                                                                              \
    } while (false)

#define CHECK_EQ(actual, expected)                                                                                     \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        const auto& actual_value_ = (actual);                                                                          \
        const auto& expected_value_ = (expected);                                                                      \
        if (!(actual_value_ == expected_value_))                                                                       \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#actual) + " == " + #expected);                              \
        }                                                                                                              \
    } while (false)

#define CHECK_OK(expr)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        auto result_ = (expr);                                                                                         \
        if (!result_)                                                                                                  \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " failed: " + result_.error().message);             \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR(expr, expected_kind)                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        auto result_ = (expr);                                                                                         \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " unexpectedly succeeded");                         \
        }                                                                                                              \
        else if (result_.error().kind != (expected_kind))                                                              \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " wrong error kind: " + result_.error().message);   \
        }                                                                                                              \
    } while (false)

[[nodiscard]] constexpr HookPointId Point(std::uint32_t id) noexcept { return HookPointId::Valid(id); }
[[nodiscard]] constexpr SessionGeneration Session(std::uint64_t id) noexcept { return SessionGeneration::Valid(id); }

[[nodiscard]] IngressCapability Cap(EventKind kind, IngressMode mode, bool synchronous)
{
    return IngressCapability{kind, mode, synchronous};
}

[[nodiscard]] IngressInstallRequest MakeInstall(HookPointId point, SessionGeneration session,
                                                std::span<const IngressCapability> capabilities,
                                                IngressHandler* handler = nullptr)
{
    return IngressInstallRequest{point, session, capabilities, handler};
}

[[nodiscard]] IngressEvent MakeEvent(const HookToken& token, EventKind kind, IngressMode mode)
{
    return IngressEvent{token, kind, mode};
}

// Test-only forge: construct a strongly typed id whose raw value is 0.
// Normal construction cannot produce it (Valid asserts, TryFromValue(0) is
// nullopt, no default constructor); this simulates forged memory or a raw
// decoder so the runtime's defensive zero checks stay exercised.
template <typename Id>
[[nodiscard]] Id ForgedZero() noexcept
{
    using Rep = typename Id::rep_type;
    return std::bit_cast<Id>(Rep{0});
}

[[nodiscard]] HookToken ForgedZeroToken() noexcept
{
    return HookToken{ForgedZero<HookPointId>(), ForgedZero<SessionGeneration>(),
                     ForgedZero<InstallGeneration>()};
}

[[nodiscard]] std::unique_ptr<IngressRuntime> MakeRuntime(
    IngressRuntimeConfig config, std::vector<std::unique_ptr<FakeIngressProvider>> providers)
{
    std::vector<std::unique_ptr<detail::IIngressProvider>> base;
    base.reserve(providers.size());
    for (auto& provider : providers)
    {
        base.push_back(std::move(provider));
    }
    detail::IngressRuntimeDependencies dependencies;
    dependencies.config = config;
    dependencies.providers = std::move(base);
    return detail::MakeIngressRuntime(std::move(dependencies));
}

// Raw-semantics migration helper: Install() now returns a move-only RAII
// lease. Legacy regression sections that explicitly call Uninstall() keep
// their original behavior by releasing the returned lease immediately. The
// lease-specific behavior (automatic uninstall, move, Release, late
// destruction) is covered by the dedicated lease test section.
[[nodiscard]] Result<HookToken> InstallRaw(EngineIngress& ingress, const IngressInstallRequest& request)
{
    Result<IngressInstallLease> lease = ingress.Install(request);
    if (!lease)
    {
        return Fail(lease.error());
    }
    const std::optional<HookToken> token = lease->Release();
    if (!token)
    {
        return Fail(ErrorKind::Internal, "install lease released without a token");
    }
    return *token;
}

// Raw-semantics migration helper: Subscribe() now returns a move-only RAII
// subscription lease. Legacy sections that aggregate-unsubscribe with
// Unsubscribe(token, handler) release the lease immediately.
[[nodiscard]] Result<void> SubscribeRaw(EngineIngress& ingress, const HookToken& token,
                                        const IngressCapability& capability, IngressHandler* handler)
{
    Result<IngressSubscription> subscription = ingress.Subscribe(token, capability, handler);
    if (!subscription)
    {
        return Fail(subscription.error());
    }
    subscription->Release();
    return {};
}

struct FakeRig
{
    std::unique_ptr<IngressRuntime> runtime;
    std::shared_ptr<FakeProviderState> state;
    FakeIngressProvider* provider = nullptr;
};

[[nodiscard]] FakeRig MakeSingleRig(std::vector<IngressCapability> capabilities, IngressRuntimeConfig config = {})
{
    FakeRig rig;
    rig.state = std::make_shared<FakeProviderState>();
    rig.state->capabilities = std::move(capabilities);
    auto provider = std::make_unique<FakeIngressProvider>(rig.state);
    rig.provider = provider.get();
    std::vector<std::unique_ptr<FakeIngressProvider>> providers;
    providers.push_back(std::move(provider));
    rig.runtime = MakeRuntime(config, std::move(providers));
    return rig;
}

struct RecordingHandler final : IngressHandler
{
    IngressVerdict verdict{};
    std::vector<IngressEvent> events{};
    std::vector<IngressDecision> decisions{};
    std::vector<std::uint64_t> results{};
    int calls = 0;
    int throw_on_call = 0;
    bool throw_always = false;

    IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++calls;
        events.push_back(event);
        if (throw_always || (throw_on_call != 0 && calls == throw_on_call))
        {
            throw std::runtime_error("recording handler threw");
        }
        if (!decisions.empty())
        {
            const std::size_t index = static_cast<std::size_t>(calls - 1);
            const std::size_t slot = std::min(index, decisions.size() - 1);
            const IngressDecision decision = decisions[slot];
            const std::uint64_t result = results.empty() ? 0 : results[std::min(index, results.size() - 1)];
            return IngressVerdict{decision, result};
        }
        return verdict;
    }
};

struct ReentrantHandler final : IngressHandler
{
    EngineIngress* ingress = nullptr;
    std::optional<HookToken> token;
    int calls = 0;
    bool uninstall_rejected = false;
    bool post_rejected = false;
    bool emit_rejected = false;
    bool drain_rejected = false;
    bool read_only_ok = false;

    IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++calls;
        if (!token.has_value())
        {
            return IngressVerdict{};
        }
        const Result<void> uninstall = ingress->Uninstall(*token);
        uninstall_rejected = !uninstall && uninstall.error().kind == ErrorKind::Conflict;
        const Result<void> post = ingress->PostEvent(event);
        post_rejected = !post && post.error().kind == ErrorKind::Conflict;
        const Result<IngressVerdict> emit = ingress->EmitEvent(event);
        emit_rejected = !emit && emit.error().kind == ErrorKind::Conflict;
        const Result<IngressDispatchReport> drain = ingress->DrainSafePoint();
        drain_rejected = !drain && drain.error().kind == ErrorKind::Conflict;
        read_only_ok = ingress->ActiveToken(event.token.point).has_value() && ingress->IsActive(*token);
        return IngressVerdict{};
    }
};

// ---------------------------------------------------------------------------
// Public types, comparability, ordering, hashing
// ---------------------------------------------------------------------------

void TestTypesAndCapabilities()
{
    static_assert(std::is_abstract_v<EngineIngress>);
    static_assert(std::is_base_of_v<EngineIngress, IngressRuntime>);
    static_assert(!std::is_copy_constructible_v<EngineIngress>);
    static_assert(!std::is_copy_constructible_v<IngressRuntime>);
    static_assert(!std::is_copy_assignable_v<IngressRuntime>);
    static_assert(!std::is_move_constructible_v<IngressRuntime>);
    static_assert(!std::is_move_assignable_v<IngressRuntime>);
    static_assert(std::is_trivially_copyable_v<IngressEvent>);
    static_assert(std::is_trivially_copyable_v<HookToken>);
    static_assert(std::is_trivially_copyable_v<IngressCapability>);
    static_assert(std::is_trivially_copyable_v<IngressVerdict>);

    static_assert(!std::is_default_constructible_v<HookToken>);
    static_assert(!std::is_default_constructible_v<EventKind>);
    static_assert(!std::is_default_constructible_v<IngressCapability>);
    static_assert(!std::is_default_constructible_v<IngressEvent>);
    static_assert(!std::is_default_constructible_v<IngressInstallRequest>);
    static_assert(std::is_standard_layout_v<HookToken>);
    static_assert(std::is_standard_layout_v<IngressCapability>);
    static_assert(sizeof(HookToken) == (sizeof(void*) == 8 ? 24u : 20u));
    static_assert(offsetof(HookToken, point) == 0u);
    static_assert(offsetof(HookToken, session) == (sizeof(void*) == 8 ? 8u : 4u));
    static_assert(offsetof(HookToken, install) == (sizeof(void*) == 8 ? 16u : 12u));
    static_assert(sizeof(EntityHandle) == (sizeof(void*) == 8 ? 24u : 20u));
    static_assert(offsetof(EntityHandle, slot) == 0u);
    static_assert(offsetof(EntityHandle, generation) == (sizeof(void*) == 8 ? 8u : 4u));
    static_assert(offsetof(EntityHandle, epoch) == (sizeof(void*) == 8 ? 16u : 12u));
    static_assert(std::is_standard_layout_v<EntityHandle>);
    const HookToken a{Point(1), Session(2), InstallGeneration::Valid(3)};
    const HookToken b{Point(1), Session(2), InstallGeneration::Valid(3)};
    const HookToken c{Point(1), Session(2), InstallGeneration::Valid(4)};
    const HookToken d{Point(1), Session(5), InstallGeneration::Valid(3)};
    CHECK(a.valid());
    CHECK(a == b);
    CHECK(!(a == c));
    CHECK(a < c);
    CHECK(a < d);
    CHECK(c < d);
    CHECK((HookToken{Point(2), Session(2), InstallGeneration::Valid(3)}) > a);

    const IngressCapability c1{event_kinds::GameFrame, Observe, false};
    const IngressCapability c2{event_kinds::GameFrame, Observe, false};
    const IngressCapability c3{event_kinds::GameFrame, Observe, true};
    const IngressCapability c4{event_kinds::GameFrame, Intercept, true};
    const IngressCapability c5{event_kinds::Damage, Intercept, true};
    CHECK(c1 == c2);
    CHECK(!(c1 == c3));
    CHECK(c1 < c3);
    CHECK(c3 < c4);
    CHECK(c4 < c5);
    CHECK(c5 > c1);

    const std::set<IngressCapability> ordered{c5, c1, c4, c2, c3};
    CHECK_EQ(ordered.size(), std::size_t{4});
    const std::unordered_set<IngressCapability, IngressCapabilityHash> hashed{c5, c1, c4, c2, c3};
    CHECK_EQ(hashed.size(), std::size_t{4});
    const std::unordered_set<IngressCapability> std_hashed{c5, c1, c4, c3};
    CHECK_EQ(std_hashed.size(), std::size_t{4});

    const std::array<EventKind, 7> known{
        event_kinds::ClientConnected, event_kinds::ClientPutInServer, event_kinds::ClientDisconnected,
        event_kinds::ServerActivated, event_kinds::GameFrame,       event_kinds::SoundEmit,
        event_kinds::Damage,
    };
    std::set<std::uint32_t> ids;
    for (const EventKind kind : known)
    {
        CHECK(kind.valid());
        ids.insert(kind.value());
    }
    CHECK_EQ(ids.size(), std::size_t{7});
    // Zero identifiers are not representable: the raw boundary funnel rejects
    // them before any typed constant can be built.
    CHECK(!EventKind::TryFromValue(0).has_value());
    CHECK(!HookPointId::TryFromValue(0).has_value());
    CHECK(!SessionGeneration::TryFromValue(0).has_value());
    CHECK(!InstallGeneration::TryFromValue(0).has_value());
    CHECK(!EntitySlotId::TryFromValue(0).has_value());
    CHECK(!JobTicket::TryFromValue(0).has_value());
    CHECK(EventKind::TryFromValue(7).has_value());

    // Forged all-zero values (only reachable through raw memory) are still
    // rejected by the runtime's defensive checks with the historical errors.
    const HookToken forced_zero = ForgedZeroToken();
    auto runtime = MakeRuntime({}, {});
    CHECK_ERR(runtime->Uninstall(forced_zero), ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(forced_zero, event_kinds::GameFrame, Observe)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->PostEvent(MakeEvent(forced_zero, event_kinds::GameFrame, Observe)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(a, ForgedZero<EventKind>(), Observe)),
              ErrorKind::InvalidArgument);
}

// ---------------------------------------------------------------------------
// Capabilities / status fail-closed and unique primary provider
// ---------------------------------------------------------------------------

void TestNoProviderFailClosed()
{
    auto runtime = MakeRuntime({}, {});
    const IngressStatus status = runtime->Status();
    CHECK(!status.verified);
    CHECK(!status.available);
    CHECK(!status.detail.empty());
    CHECK(runtime->Capabilities().empty());

    const IngressCapability cap = Cap(event_kinds::GameFrame, Observe, false);
    CHECK(!runtime->Supports(cap));
    const std::array<IngressCapability, 1> caps{cap};
    CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps)), ErrorKind::Permission);
    CHECK_EQ(runtime->HookStateOf(Point(1)), HookPointState::Idle);
    CHECK(!runtime->ActiveToken(Point(1)).has_value());
    CHECK(!runtime->FaultedToken(Point(1)).has_value());
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{0});
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(runtime->QueueCapacity(), std::size_t{64});

    const IngressEvent forged = MakeEvent(HookToken{Point(1), Session(1), InstallGeneration::Valid(1)},
                                          event_kinds::GameFrame, Observe);
    CHECK_ERR(runtime->EmitEvent(forged), ErrorKind::NotFound);
    CHECK_ERR(runtime->PostEvent(forged), ErrorKind::NotFound);
    CHECK_ERR(runtime->Uninstall(forged.token), ErrorKind::NotFound);
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});

    const Result<IngressDispatchReport> report = runtime->DrainSafePoint();
    CHECK_OK(report);
    if (report)
    {
        CHECK(*report == IngressDispatchReport{});
    }
}

void TestProviderStatusFailClosed()
{
    // verified=false provider with tempting capabilities: excluded entirely.
    {
        FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)});
        rig.state->status = IngressStatus{false, true, "probe failed"};
        const IngressStatus status = rig.runtime->Status();
        CHECK(!status.verified);
        CHECK(!status.available);
        CHECK(status.detail.find("probe failed") != std::string::npos);
        CHECK(rig.runtime->Capabilities().empty());
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        CHECK_ERR(InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), caps)), ErrorKind::Permission);
        CHECK_EQ(rig.state->install_calls, 0);
    }

    // verified=true but available=false: not usable, caps excluded.
    {
        FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)});
        rig.state->status = IngressStatus{true, false, "host interface missing"};
        const IngressStatus status = rig.runtime->Status();
        CHECK(!status.verified);
        CHECK(!status.available);
        CHECK(status.detail.find("host interface missing") != std::string::npos);
        CHECK(rig.runtime->Capabilities().empty());
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        CHECK_ERR(InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), caps)), ErrorKind::Permission);
        CHECK_EQ(rig.state->install_calls, 0);
    }

    // Malformed capability reports invalidate the whole provider (fail-closed).
    for (int variant = 0; variant < 3; ++variant)
    {
        FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)});
        if (variant == 0)
        {
            rig.state->capabilities.push_back(Cap(event_kinds::Damage, Intercept, false));
        }
        else if (variant == 1)
        {
            rig.state->capabilities.push_back(Cap(ForgedZero<EventKind>(), Observe, true));
        }
        else
        {
            rig.state->capabilities.push_back(Cap(event_kinds::GameFrame, Observe, true));
        }
        const IngressStatus status = rig.runtime->Status();
        CHECK(!status.verified);
        CHECK(!status.available);
        CHECK(rig.runtime->Capabilities().empty());
        CHECK(!rig.runtime->Supports(Cap(event_kinds::GameFrame, Observe, false)));
        const std::array<IngressCapability, 1> good{Cap(event_kinds::GameFrame, Observe, false)};
        CHECK_ERR(InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), good)), ErrorKind::Permission);
        CHECK_EQ(rig.state->install_calls, 0);
    }

    // A provider throwing from Status/Capabilities is excluded, never fatal.
    {
        FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)});
        rig.state->throw_on_status = true;
        const IngressStatus status = rig.runtime->Status();
        CHECK(!status.verified);
        CHECK(!status.available);
        CHECK(status.detail.find("threw") != std::string::npos);
        CHECK(rig.runtime->Capabilities().empty());
        rig.state->throw_on_status = false;
        rig.state->throw_on_capabilities = true;
        CHECK(rig.runtime->Capabilities().empty());
        rig.state->throw_on_capabilities = false;
        const IngressStatus recovered = rig.runtime->Status();
        CHECK(recovered.verified);
        CHECK(recovered.available);
        CHECK_EQ(rig.runtime->Capabilities().size(), std::size_t{1});
    }

    // A usable provider that advertises no capabilities: status verified,
    // nothing available; every install fails closed before any provider call.
    {
        FakeRig rig = MakeSingleRig({});
        const IngressStatus status = rig.runtime->Status();
        CHECK(status.verified);
        CHECK(!status.available);
        CHECK(rig.runtime->Capabilities().empty());
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        CHECK_ERR(InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), caps)), ErrorKind::Permission);
        CHECK_EQ(rig.state->install_calls, 0);
    }

    // One unhealthy provider makes the aggregate status unverified, but a
    // capability uniquely resolved to a healthy provider still installs.
    {
        auto good_state = std::make_shared<FakeProviderState>();
        good_state->capabilities = {Cap(event_kinds::GameFrame, Observe, false)};
        auto bad_state = std::make_shared<FakeProviderState>();
        bad_state->status = IngressStatus{false, true, "offline"};
        bad_state->capabilities = {Cap(event_kinds::Damage, Intercept, true)};
        std::vector<std::unique_ptr<FakeIngressProvider>> providers;
        providers.push_back(std::make_unique<FakeIngressProvider>(good_state));
        providers.push_back(std::make_unique<FakeIngressProvider>(bad_state));
        auto runtime = MakeRuntime({}, std::move(providers));

        const IngressStatus status = runtime->Status();
        CHECK(!status.verified);
        CHECK(status.available);
        CHECK_EQ(runtime->Capabilities().size(), std::size_t{1});
        CHECK(runtime->Supports(Cap(event_kinds::GameFrame, Observe, false)));
        CHECK(!runtime->Supports(Cap(event_kinds::Damage, Intercept, true)));

        const std::array<IngressCapability, 1> bad_caps{Cap(event_kinds::Damage, Intercept, true)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(2), Session(1), bad_caps)), ErrorKind::Permission);
        CHECK_EQ(bad_state->install_calls, 0);

        const std::array<IngressCapability, 1> good_caps{Cap(event_kinds::GameFrame, Observe, false)};
        const Result<HookToken> token = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), good_caps));
        CHECK_OK(token);
        if (token)
        {
            CHECK_EQ(good_state->install_calls, 1);
            CHECK_EQ(bad_state->install_calls, 0);
            CHECK_EQ(good_state->live.at(Point(1)), *token);
        }
    }
}

void TestCapabilitiesConflictsAndRouting()
{
    auto s1 = std::make_shared<FakeProviderState>();
    s1->capabilities = {
        Cap(event_kinds::SoundEmit, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::GameFrame, Observe, false), // exact duplicate -> deduped
    };
    auto s2 = std::make_shared<FakeProviderState>();
    s2->capabilities = {
        Cap(event_kinds::SoundEmit, Observe, false), // same (kind, mode) as s1 -> conflict
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::ServerActivated, Observe, true),
    };
    auto p1 = std::make_unique<FakeIngressProvider>(s1);
    auto p2 = std::make_unique<FakeIngressProvider>(s2);
    FakeIngressProvider* raw1 = p1.get();
    FakeIngressProvider* raw2 = p2.get();
    std::vector<std::unique_ptr<FakeIngressProvider>> providers;
    providers.push_back(std::move(p1));
    providers.push_back(std::move(p2));
    auto runtime = MakeRuntime({}, std::move(providers));

    const IngressStatus status = runtime->Status();
    CHECK(!status.verified);
    CHECK(status.available);
    CHECK(status.detail.find("conflict") != std::string::npos);

    const std::vector<IngressCapability> expected{
        Cap(event_kinds::ServerActivated, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::Damage, Intercept, true),
    };
    CHECK(runtime->Capabilities() == expected);
    CHECK(!runtime->Supports(Cap(event_kinds::SoundEmit, Observe, true)));
    CHECK(!runtime->Supports(Cap(event_kinds::SoundEmit, Observe, false)));
    CHECK(runtime->Supports(Cap(event_kinds::GameFrame, Observe, false)));
    CHECK(!runtime->Supports(Cap(event_kinds::GameFrame, Observe, true)));
    CHECK(!runtime->Supports(Cap(event_kinds::GameFrame, Intercept, true)));

    // Conflicting capability -> deterministic Conflict, no provider calls.
    {
        const std::array<IngressCapability, 1> sync_true{Cap(event_kinds::SoundEmit, Observe, true)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), sync_true)), ErrorKind::Conflict);
        const std::array<IngressCapability, 1> sync_false{Cap(event_kinds::SoundEmit, Observe, false)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), sync_false)), ErrorKind::Conflict);
        CHECK_EQ(s1->install_calls, 0);
        CHECK_EQ(s2->install_calls, 0);
    }

    // Unique (kind, mode) but wrong synchronous flag -> Permission, no calls.
    {
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, true)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps)), ErrorKind::Permission);
        const std::array<IngressCapability, 1> wrong_mode{Cap(event_kinds::GameFrame, Intercept, true)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), wrong_mode)), ErrorKind::Permission);
        const std::array<IngressCapability, 1> unknown{Cap(event_kinds::ClientConnected, Observe, true)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), unknown)), ErrorKind::Permission);
        CHECK_EQ(s1->install_calls, 0);
        CHECK_EQ(s2->install_calls, 0);
    }

    // Install GameFrame Observe/async from provider 1 only; duplicates deduped.
    RecordingHandler game_handler;
    const std::array<IngressCapability, 2> game_caps{
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::GameFrame, Observe, false),
    };
    const Result<HookToken> game_token = InstallRaw(*runtime, MakeInstall(Point(10), Session(3), game_caps, &game_handler));
    CHECK_OK(game_token);
    CHECK_EQ(s1->install_calls, 1);
    CHECK_EQ(s2->install_calls, 0);
    if (!game_token)
    {
        return;
    }
    CHECK_EQ(s1->live.at(Point(10)), *game_token);
    CHECK_EQ(s1->calls.back().capabilities.size(), std::size_t{1});
    CHECK_EQ(runtime->SubscriberCount(Point(10)), std::size_t{1});

    IngressEvent game_event = MakeEvent(*game_token, event_kinds::GameFrame, Observe);
    game_event.arg_count = 1;
    game_event.args[0] = 41;
    CHECK_OK(raw1->Post(game_event));
    CHECK_EQ(runtime->QueueDepth(), std::size_t{1});
    const Result<IngressDispatchReport> game_report = runtime->DrainSafePoint();
    CHECK_OK(game_report);
    if (game_report)
    {
        CHECK_EQ(game_report->processed, std::size_t{1});
        CHECK_EQ(game_report->dispatched, std::size_t{1});
        CHECK_EQ(game_report->dropped_stale, std::size_t{0});
        CHECK_EQ(game_report->dropped_invalid, std::size_t{0});
        CHECK_EQ(game_report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(game_handler.calls, 1);
    if (!game_handler.events.empty())
    {
        CHECK_EQ(game_handler.events[0].args[0], std::uint64_t{41});
        CHECK_EQ(game_handler.events[0].arg_count, std::uint32_t{1});
    }

    // Install at one hook point with capabilities from both providers. Groups
    // are dispatched to each provider separately and torn down in reverse.
    RecordingHandler mixed_handler;
    mixed_handler.verdict = IngressVerdict{IngressDecision::Override, 11};
    const std::array<IngressCapability, 3> mixed_caps{
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::ServerActivated, Observe, true),
    };
    const Result<HookToken> mixed = InstallRaw(*runtime, MakeInstall(Point(20), Session(4), mixed_caps, &mixed_handler));
    CHECK_OK(mixed);
    CHECK_EQ(s1->install_calls, 2);
    CHECK_EQ(s2->install_calls, 1);
    if (!mixed)
    {
        return;
    }
    // Provider 1 group: GameFrame only. Provider 2 group: Damage + ServerActivated.
    CHECK_EQ(s1->calls.back().capabilities.size(), std::size_t{1});
    CHECK_EQ(s2->calls.back().capabilities.size(), std::size_t{2});
    CHECK_EQ(s2->live.at(Point(20)), *mixed);
    CHECK_EQ(s1->live.at(Point(20)), *mixed);
    CHECK_EQ(runtime->SubscriberCount(Point(20)), std::size_t{3});

    const Result<IngressVerdict> damage_verdict =
        raw2->Emit(MakeEvent(*mixed, event_kinds::Damage, Intercept));
    CHECK_OK(damage_verdict);
    if (damage_verdict)
    {
        CHECK(*damage_verdict == (IngressVerdict{IngressDecision::Override, 11}));
    }
    CHECK_EQ(mixed_handler.calls, 1);

    CHECK_OK(raw1->Post(MakeEvent(*mixed, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> mixed_report = runtime->DrainSafePoint();
    CHECK_OK(mixed_report);
    if (mixed_report)
    {
        CHECK_EQ(mixed_report->dispatched, std::size_t{1});
    }
    CHECK_EQ(mixed_handler.calls, 2);

    // Inline synchronous Observe from the second provider's capability.
    const Result<IngressVerdict> activated =
        raw2->Emit(MakeEvent(*mixed, event_kinds::ServerActivated, Observe));
    CHECK_OK(activated);
    if (activated)
    {
        CHECK(*activated == (IngressVerdict{IngressDecision::Ignore, 0}));
    }
    CHECK_EQ(mixed_handler.calls, 3);

    CHECK_OK(runtime->Uninstall(*mixed));
    CHECK_EQ(s1->live.count(Point(20)), std::size_t{0});
    CHECK_EQ(s2->live.count(Point(20)), std::size_t{0});
    CHECK_EQ(s1->uninstall_calls, 1);
    CHECK_EQ(s2->uninstall_calls, 1);
    CHECK_EQ(runtime->HookStateOf(Point(20)), HookPointState::Idle);
    // Provider 2 (installed second) must be torn down before provider 1.
    CHECK_EQ(s2->calls.back().op, FakeProviderCall::Op::Uninstall);
    CHECK_EQ(s1->calls.back().op, FakeProviderCall::Op::Uninstall);
    CHECK(s2->calls.back().sequence < s1->calls.back().sequence);

    CHECK_OK(runtime->Uninstall(*game_token));
    CHECK_EQ(runtime->HookStateOf(Point(10)), HookPointState::Idle);
    RecordingHandler new_game_handler;
    const std::array<IngressCapability, 1> game_one{Cap(event_kinds::GameFrame, Observe, false)};
    const Result<HookToken> reinstalled =
        InstallRaw(*runtime, MakeInstall(Point(10), Session(4), game_one, &new_game_handler));
    CHECK_OK(reinstalled);
    if (reinstalled)
    {
        CHECK(reinstalled->install.value() > game_token->install.value());
        CHECK(reinstalled->install.value() > mixed->install.value());
        CHECK_ERR(raw1->Post(MakeEvent(*game_token, event_kinds::GameFrame, Observe)), ErrorKind::NotFound);
        CHECK_EQ(game_handler.calls, 1);
        CHECK_EQ(runtime->SubscriberCount(Point(10)), std::size_t{1});
    }
}

// ---------------------------------------------------------------------------
// Install transaction / rollback / generation
// ---------------------------------------------------------------------------

void TestInstallRollbackAndTransactions()
{
    // Cross-provider transaction: P1 installs, P2 fails (leaving a partial
    // install); runtime rolls back both. The failed attempt burns generation 1.
    {
        auto s1 = std::make_shared<FakeProviderState>();
        s1->capabilities = {Cap(event_kinds::GameFrame, Observe, false)};
        auto s2 = std::make_shared<FakeProviderState>();
        s2->capabilities = {Cap(event_kinds::Damage, Intercept, true)};
        s2->install_fail_at_call = 1;
        s2->partial_install_on_failure = true;

        auto provider1 = std::make_unique<FakeIngressProvider>(s1);
        auto provider2 = std::make_unique<FakeIngressProvider>(s2);
        FakeIngressProvider* raw1 = provider1.get();
        FakeIngressProvider* raw2 = provider2.get();
        std::vector<std::unique_ptr<FakeIngressProvider>> providers;
        providers.push_back(std::move(provider1));
        providers.push_back(std::move(provider2));
        auto runtime = MakeRuntime({}, std::move(providers));

        RecordingHandler handler;
        const std::array<IngressCapability, 2> caps{
            Cap(event_kinds::GameFrame, Observe, false),
            Cap(event_kinds::Damage, Intercept, true),
        };
        const Result<HookToken> failed = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps, &handler));
        CHECK_ERR(failed, ErrorKind::Io);
        if (!failed)
        {
            CHECK(failed.error().message.find("fake provider Install failed") != std::string::npos);
        }
        CHECK_EQ(s1->install_calls, 1);
        CHECK_EQ(s1->uninstall_calls, 1);
        CHECK_EQ(s2->install_calls, 1);
        CHECK_EQ(s2->uninstall_calls, 1);
        CHECK(s1->live.empty());
        CHECK(s2->live.empty());
        CHECK(s1->sink == nullptr);
        CHECK(s2->sink == nullptr);
        CHECK_EQ(s1->calls.size(), std::size_t{2});
        CHECK_EQ(s1->calls[0].op, FakeProviderCall::Op::Install);
        CHECK_EQ(s1->calls[1].op, FakeProviderCall::Op::Uninstall);
        CHECK_EQ(s1->calls[1].token, s1->calls[0].token);
        CHECK_EQ(s2->calls.size(), std::size_t{2});
        CHECK_EQ(s2->calls[0].op, FakeProviderCall::Op::Install);
        CHECK_EQ(s2->calls[1].op, FakeProviderCall::Op::Uninstall);
        CHECK_EQ(s1->calls[0].token, s2->calls[0].token);
        CHECK_EQ(raw1->state()->install_calls, 1);
        CHECK_EQ(raw2->state()->install_calls, 1);

        CHECK_EQ(runtime->HookStateOf(Point(1)), HookPointState::Idle);
        CHECK(!runtime->ActiveToken(Point(1)).has_value());
        CHECK(!runtime->FaultedToken(Point(1)).has_value());
        CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{0});
        CHECK_EQ(runtime->QueueDepth(), std::size_t{0});

        // Failed install reserve-burned generation 1; successful retry gets 2.
        s2->install_fail_at_call = 0;
        const Result<HookToken> token = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps, &handler));
        CHECK_OK(token);
        if (!token)
        {
            return;
        }
        CHECK_EQ(token->install.value(), std::uint64_t{2});
        CHECK_EQ(s1->install_calls, 2);
        CHECK_EQ(s2->install_calls, 2);
        CHECK_EQ(s1->uninstall_calls, 1);
        CHECK_EQ(s2->uninstall_calls, 1);
        CHECK_EQ(s1->live.at(Point(1)), *token);
        CHECK_EQ(s2->live.at(Point(1)), *token);
        CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{2});

        handler.verdict = IngressVerdict{IngressDecision::Override, 77};
        const Result<IngressVerdict> verdict =
            raw2->Emit(MakeEvent(*token, event_kinds::Damage, Intercept));
        CHECK_OK(verdict);
        if (verdict)
        {
            CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 77}));
        }
        CHECK_EQ(handler.calls, 1);

        CHECK_OK(runtime->Uninstall(*token));
        CHECK(s1->live.empty());
        CHECK(s2->live.empty());
        CHECK_EQ(s1->uninstall_calls, 2);
        CHECK_EQ(s2->uninstall_calls, 2);
    }

    // Single-provider partial failure at the second capability step: provider
    // self-cleanup is imperfect; the runtime's defensive Uninstall cleans it.
    {
        FakeRig rig = MakeSingleRig({
            Cap(event_kinds::GameFrame, Observe, false),
            Cap(event_kinds::SoundEmit, Observe, true),
        });
        rig.state->fail_install_if_capability = Cap(event_kinds::SoundEmit, Observe, true);
        rig.state->partial_install_on_failure = true;
        const std::array<IngressCapability, 2> caps{
            Cap(event_kinds::GameFrame, Observe, false),
            Cap(event_kinds::SoundEmit, Observe, true),
        };
        const Result<HookToken> failed = InstallRaw(*rig.runtime, MakeInstall(Point(2), Session(1), caps));
        CHECK_ERR(failed, ErrorKind::Io);
        CHECK_EQ(rig.state->install_calls, 1);
        CHECK_EQ(rig.state->uninstall_calls, 1);
        CHECK(rig.state->live.empty());
        CHECK(rig.state->sink == nullptr);
        CHECK_EQ(rig.runtime->HookStateOf(Point(2)), HookPointState::Idle);
        CHECK_EQ(rig.runtime->SubscriberCount(Point(2)), std::size_t{0});

        rig.state->fail_install_if_capability.reset();
        const Result<HookToken> token = InstallRaw(*rig.runtime, MakeInstall(Point(2), Session(1), caps));
        CHECK_OK(token);
        if (token)
        {
            CHECK_EQ(token->install.value(), std::uint64_t{2});
            CHECK_EQ(rig.state->install_calls, 2);
            CHECK_EQ(rig.state->uninstall_calls, 1);
        }
    }

    // Provider Install throwing is converted to Internal and still rolled back.
    {
        FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)});
        rig.state->throw_on_install = true;
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        CHECK_ERR(InstallRaw(*rig.runtime, MakeInstall(Point(3), Session(1), caps)), ErrorKind::Internal);
        CHECK_EQ(rig.state->install_calls, 1);
        CHECK_EQ(rig.state->uninstall_calls, 1);
        CHECK(rig.state->live.empty());
        CHECK_EQ(rig.runtime->HookStateOf(Point(3)), HookPointState::Idle);

        rig.state->throw_on_install = false;
        const Result<HookToken> token = InstallRaw(*rig.runtime, MakeInstall(Point(3), Session(1), caps));
        CHECK_OK(token);
        if (token)
        {
            CHECK_EQ(token->install.value(), std::uint64_t{2});
        }
    }
}

void TestInstallPrechecksAndGeneration()
{
    FakeRig rig = MakeSingleRig({
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::Damage, Intercept, true),
    });
    auto& runtime = rig.runtime;
    auto& state = rig.state;

    const std::array<IngressCapability, 1> good{Cap(event_kinds::GameFrame, Observe, false)};

    // Malformed requests: InvalidArgument, no provider call, no generation burn.
    CHECK_ERR(InstallRaw(*runtime, MakeInstall(ForgedZero<HookPointId>(), Session(1), good)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), ForgedZero<SessionGeneration>(), good)),
              ErrorKind::InvalidArgument);
    {
        const std::array<IngressCapability, 0> empty{};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), empty)), ErrorKind::InvalidArgument);
    }
    {
        const std::array<IngressCapability, 1> zero_kind{Cap(ForgedZero<EventKind>(), Observe, true)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), zero_kind)), ErrorKind::InvalidArgument);
    }
    {
        const std::array<IngressCapability, 1> async_intercept{Cap(event_kinds::Damage, Intercept, false)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), async_intercept)), ErrorKind::InvalidArgument);
    }
    {
        const std::array<IngressCapability, 1> invalid_mode{
            Cap(event_kinds::GameFrame, static_cast<IngressMode>(2), true)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), invalid_mode)), ErrorKind::InvalidArgument);
    }
    CHECK_EQ(state->install_calls, 0);
    CHECK_EQ(runtime->HookStateOf(Point(1)), HookPointState::Idle);

    // First valid install: generation 1 (pre-check failures did not burn it).
    RecordingHandler handler;
    const Result<HookToken> first = InstallRaw(*runtime, MakeInstall(Point(1), Session(7), good, &handler));
    CHECK_OK(first);
    if (!first)
    {
        return;
    }
    CHECK_EQ(first->install.value(), std::uint64_t{1});
    CHECK_EQ(first->session.value(), std::uint64_t{7});
    CHECK_EQ(first->point.value(), std::uint32_t{1});
    CHECK(runtime->IsActive(*first));
    CHECK_EQ(state->install_calls, 1);

    // Already installed: Conflict before any provider call, old token intact.
    CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(8), good, &handler)), ErrorKind::Conflict);
    CHECK_EQ(state->install_calls, 1);
    CHECK_EQ(state->uninstall_calls, 0);
    CHECK_EQ(runtime->ActiveToken(Point(1)), *first);
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{1});

    CHECK_OK(runtime->PostEvent(MakeEvent(*first, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> report = runtime->DrainSafePoint();
    CHECK_OK(report);
    if (report)
    {
        CHECK_EQ(report->dispatched, std::size_t{1});
    }
    CHECK_EQ(handler.calls, 1);

    // Global monotonic generation across hook points (pre-check rejections do
    // not advance it: the rejected reinstall above would otherwise burn one).
    const Result<HookToken> second = InstallRaw(*runtime, MakeInstall(Point(2), Session(7), good));
    CHECK_OK(second);
    if (second)
    {
        CHECK_EQ(second->install.value(), std::uint64_t{2});
    }
    CHECK_EQ(state->install_calls, 2);

    // Configured upper bound: fail closed without provider call; uninstalling
    // does not release or wrap the global counter.
    {
        IngressRuntimeConfig config;
        config.max_install_generation = 2;
        FakeRig limited = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)}, config);
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        const Result<HookToken> t1 = InstallRaw(*limited.runtime, MakeInstall(Point(1), Session(1), caps));
        const Result<HookToken> t2 = InstallRaw(*limited.runtime, MakeInstall(Point(2), Session(1), caps));
        CHECK_OK(t1);
        CHECK_OK(t2);
        if (!t1 || !t2)
        {
            return;
        }
        CHECK_EQ(t1->install.value(), std::uint64_t{1});
        CHECK_EQ(t2->install.value(), std::uint64_t{2});
        CHECK_EQ(limited.state->install_calls, 2);

        CHECK_ERR(InstallRaw(*limited.runtime, MakeInstall(Point(3), Session(1), caps)), ErrorKind::Conflict);
        CHECK_EQ(limited.state->install_calls, 2);
        CHECK_EQ(limited.runtime->HookStateOf(Point(3)), HookPointState::Idle);
        CHECK_EQ(limited.runtime->QueueDepth(), std::size_t{0});

        CHECK_OK(limited.runtime->Uninstall(*t1));
        CHECK_ERR(InstallRaw(*limited.runtime, MakeInstall(Point(1), Session(1), caps)), ErrorKind::Conflict);
        CHECK_EQ(limited.state->install_calls, 2);
        CHECK_EQ(limited.runtime->ActiveToken(Point(2)), *t2);
        CHECK_EQ(limited.runtime->SubscriberCount(Point(2)), std::size_t{0});
    }

    // max_install_generation == 0: every install fails closed.
    {
        IngressRuntimeConfig config;
        config.max_install_generation = 0;
        FakeRig limited = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)}, config);
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        CHECK_ERR(InstallRaw(*limited.runtime, MakeInstall(Point(1), Session(1), caps)), ErrorKind::Conflict);
        CHECK_EQ(limited.state->install_calls, 0);
        CHECK_EQ(limited.runtime->HookStateOf(Point(1)), HookPointState::Idle);
        CHECK(limited.runtime->Capabilities().size() == 1);
        CHECK(limited.runtime->Status().verified);
        CHECK(limited.runtime->Status().available);
    }
}

// ---------------------------------------------------------------------------
// Uninstall, stale tokens, subscriptions, quarantine
// ---------------------------------------------------------------------------

void TestUninstallSemantics()
{
    auto state = std::make_shared<FakeProviderState>();
    state->capabilities = {
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::SoundEmit, Observe, true),
    };
    std::vector<std::unique_ptr<FakeIngressProvider>> providers;
    providers.push_back(std::make_unique<FakeIngressProvider>(state));
    auto runtime = MakeRuntime({}, std::move(providers));

    RecordingHandler h1;
    RecordingHandler h2;
    const std::array<IngressCapability, 1> game{Cap(event_kinds::GameFrame, Observe, false)};
    const std::array<IngressCapability, 1> sound{Cap(event_kinds::SoundEmit, Observe, true)};
    const Result<HookToken> t1 = InstallRaw(*runtime, MakeInstall(Point(1), Session(10), game, &h1));
    const Result<HookToken> t2 = InstallRaw(*runtime, MakeInstall(Point(2), Session(11), sound, &h2));
    CHECK_OK(t1);
    CHECK_OK(t2);
    if (!t1 || !t2)
    {
        return;
    }
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_EQ(runtime->SubscriberCount(Point(2)), std::size_t{1});

    // Wrong point/session/generation and zero token: rejected, no provider call.
    CHECK_ERR(runtime->Uninstall(HookToken{t2->point, t1->session, t1->install}), ErrorKind::NotFound);
    CHECK_ERR(runtime->Uninstall(HookToken{t1->point, Session(999), t1->install}), ErrorKind::NotFound);
    CHECK_ERR(runtime->Uninstall(HookToken{t1->point, t1->session, InstallGeneration::Valid(999)}), ErrorKind::NotFound);
    CHECK_ERR(runtime->Uninstall(ForgedZeroToken()), ErrorKind::InvalidArgument);
    CHECK_EQ(state->uninstall_calls, 0);
    CHECK_EQ(runtime->ActiveToken(Point(1)), *t1);
    CHECK_EQ(runtime->ActiveToken(Point(2)), *t2);

    // Queue an event for point 1 before uninstalling it.
    CHECK_OK(runtime->PostEvent(MakeEvent(*t1, event_kinds::GameFrame, Observe)));
    CHECK_EQ(runtime->QueueDepth(), std::size_t{1});

    // Uninstall current token 1: synchronous provider teardown, logical
    // withdrawal first, subscription removed immediately.
    CHECK_OK(runtime->Uninstall(*t1));
    CHECK_EQ(state->uninstall_calls, 1);
    CHECK_EQ(state->live.count(Point(1)), std::size_t{0});
    CHECK_EQ(runtime->HookStateOf(Point(1)), HookPointState::Idle);
    CHECK(!runtime->ActiveToken(Point(1)).has_value());
    CHECK(!runtime->FaultedToken(Point(1)).has_value());
    CHECK(!runtime->IsActive(*t1));
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{0});
    CHECK_EQ(runtime->QueueDepth(), std::size_t{1}); // stale entry stays queued until safe point

    // Duplicate/stale token: NotFound, no provider call, newer install untouched.
    CHECK_ERR(runtime->Uninstall(*t1), ErrorKind::NotFound);
    CHECK_EQ(state->uninstall_calls, 1);
    CHECK_EQ(runtime->ActiveToken(Point(2)), *t2);
    CHECK_EQ(runtime->SubscriberCount(Point(2)), std::size_t{1});

    // Stale queued event is dropped at the safe point without invoking h1.
    const Result<IngressDispatchReport> stale_report = runtime->DrainSafePoint();
    CHECK_OK(stale_report);
    if (stale_report)
    {
        CHECK_EQ(stale_report->processed, std::size_t{1});
        CHECK_EQ(stale_report->dispatched, std::size_t{0});
        CHECK_EQ(stale_report->dropped_stale, std::size_t{1});
        CHECK_EQ(stale_report->dropped_invalid, std::size_t{0});
        CHECK_EQ(stale_report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(h1.calls, 0);
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});

    // Reinstall gets a fresh generation; old token stays dead everywhere.
    RecordingHandler h_new;
    const Result<HookToken> t_new = InstallRaw(*runtime, MakeInstall(Point(1), Session(12), game, &h_new));
    CHECK_OK(t_new);
    if (!t_new || !t2)
    {
        return;
    }
    CHECK(t_new->install.value() > t1->install.value());
    CHECK(t_new->install.value() > t2->install.value());
    CHECK_ERR(runtime->Uninstall(*t1), ErrorKind::NotFound);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(*t1, event_kinds::GameFrame, Observe)), ErrorKind::NotFound);
    CHECK_ERR(runtime->PostEvent(MakeEvent(*t1, event_kinds::GameFrame, Observe)), ErrorKind::NotFound);
    CHECK_EQ(state->uninstall_calls, 1);
    CHECK_EQ(runtime->ActiveToken(Point(1)), *t_new);
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_EQ(h1.calls, 0);
    CHECK_EQ(h_new.calls, 0);

    IngressEvent new_event = MakeEvent(*t_new, event_kinds::GameFrame, Observe);
    new_event.sequence = 5;
    CHECK_OK(runtime->PostEvent(new_event));
    const Result<IngressDispatchReport> new_report = runtime->DrainSafePoint();
    CHECK_OK(new_report);
    if (new_report)
    {
        CHECK_EQ(new_report->processed, std::size_t{1});
        CHECK_EQ(new_report->dispatched, std::size_t{1});
        CHECK_EQ(new_report->dropped_stale, std::size_t{0});
    }
    CHECK_EQ(h1.calls, 0);
    CHECK_EQ(h_new.calls, 1);

    // The untouched second install still works.
    CHECK_OK(runtime->EmitEvent(MakeEvent(*t2, event_kinds::SoundEmit, Observe)));
    CHECK_EQ(h2.calls, 1);

    // Subscribe / Unsubscribe rules and counts.
    RecordingHandler extra;
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_OK(SubscribeRaw(*runtime, *t_new, game[0], &extra));
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{2});
    CHECK_ERR(SubscribeRaw(*runtime, *t_new, game[0], nullptr), ErrorKind::InvalidArgument);
    CHECK_ERR(SubscribeRaw(*runtime, *t_new, sound[0], &extra), ErrorKind::NotFound); // not installed on this token
    CHECK_ERR(SubscribeRaw(*runtime, *t1, game[0], &extra), ErrorKind::NotFound);     // stale token
    CHECK_ERR(SubscribeRaw(*runtime, *t_new, Cap(event_kinds::GameFrame, Observe, true), &extra),
              ErrorKind::NotFound); // synchronous flag mismatch
    CHECK_ERR(SubscribeRaw(*runtime, *t_new, Cap(ForgedZero<EventKind>(), Observe, true), &extra),
              ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->Unsubscribe(*t_new, nullptr), ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->Unsubscribe(*t1, &extra), ErrorKind::NotFound);
    CHECK_ERR(runtime->Unsubscribe(*t_new, &h2), ErrorKind::NotFound); // not subscribed under this token
    CHECK_EQ(state->install_calls, 3);
    CHECK_EQ(state->uninstall_calls, 1);

    CHECK_OK(runtime->Unsubscribe(*t_new, &extra));
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_ERR(runtime->Unsubscribe(*t_new, &extra), ErrorKind::NotFound);
    CHECK_OK(runtime->Unsubscribe(*t_new, &h_new));
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{0});
    CHECK_ERR(runtime->Unsubscribe(*t_new, &h_new), ErrorKind::NotFound);

    // With zero subscribers events still validate and count as dispatched,
    // but no handler runs.
    CHECK_OK(runtime->PostEvent(MakeEvent(*t_new, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> empty_chain = runtime->DrainSafePoint();
    CHECK_OK(empty_chain);
    if (empty_chain)
    {
        CHECK_EQ(empty_chain->processed, std::size_t{1});
        CHECK_EQ(empty_chain->dispatched, std::size_t{1});
        CHECK_EQ(empty_chain->handler_failures, std::size_t{0});
    }
    CHECK_EQ(h_new.calls, 1);
    CHECK_EQ(extra.calls, 0);

    CHECK_OK(runtime->Uninstall(*t_new));
    CHECK_OK(runtime->Uninstall(*t2));
    CHECK_EQ(state->install_calls, 3);
    CHECK_EQ(state->uninstall_calls, 3);
    CHECK(state->live.empty());
    CHECK_EQ(runtime->HookStateOf(Point(1)), HookPointState::Idle);
    CHECK_EQ(runtime->HookStateOf(Point(2)), HookPointState::Idle);
}

void TestQuarantineAndRollbackFailure()
{
    // (a) Provider Uninstall failure -> quarantine, retry, no resurrection.
    {
        FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)});
        rig.state->uninstall_fail_at_call = 1;
        RecordingHandler handler;
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        const Result<HookToken> token = InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), caps, &handler));
        CHECK_OK(token);
        if (!token)
        {
            return;
        }
        CHECK_OK(rig.provider->Post(MakeEvent(*token, event_kinds::GameFrame, Observe)));
        CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{1});

        CHECK_ERR(rig.runtime->Uninstall(*token), ErrorKind::Io);
        CHECK_EQ(rig.state->uninstall_calls, 1);
        CHECK_EQ(rig.state->live.count(Point(1)), std::size_t{1}); // provider still holds the physical install
        CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Quarantined);
        CHECK(!rig.runtime->ActiveToken(Point(1)).has_value());
        CHECK_EQ(rig.runtime->FaultedToken(Point(1)), *token);
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
        CHECK(!rig.runtime->IsActive(*token));

        // No dispatch to the old subscriber while quarantined.
        const Result<IngressDispatchReport> report = rig.runtime->DrainSafePoint();
        CHECK_OK(report);
        if (report)
        {
            CHECK_EQ(report->processed, std::size_t{1});
            CHECK_EQ(report->dispatched, std::size_t{0});
            CHECK_EQ(report->dropped_stale, std::size_t{1});
        }
        CHECK_EQ(handler.calls, 0);
        CHECK_ERR(rig.runtime->EmitEvent(MakeEvent(*token, event_kinds::GameFrame, Observe)), ErrorKind::NotFound);
        CHECK_ERR(rig.runtime->PostEvent(MakeEvent(*token, event_kinds::GameFrame, Observe)), ErrorKind::NotFound);
        CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});

        // Reinstall blocked while quarantined; provider not called.
        CHECK_ERR(InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(2), caps, &handler)), ErrorKind::Conflict);
        CHECK_EQ(rig.state->install_calls, 1);

        // Other/wrong tokens do not retry or clear the quarantine.
        CHECK_ERR(rig.runtime->Uninstall(HookToken{Point(1), Session(2), InstallGeneration::Valid(token->install.value() + 1)}),
                  ErrorKind::NotFound);
        CHECK_EQ(rig.state->uninstall_calls, 1);
        CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Quarantined);

        // Retry with the faulted token: provider's second Uninstall succeeds.
        CHECK_OK(rig.runtime->Uninstall(*token));
        CHECK_EQ(rig.state->uninstall_calls, 2);
        CHECK(rig.state->live.empty());
        CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Idle);
        CHECK(!rig.runtime->FaultedToken(Point(1)).has_value());
        CHECK_ERR(rig.runtime->Uninstall(*token), ErrorKind::NotFound);
        CHECK_EQ(rig.state->uninstall_calls, 2);

        // Fresh install gets a new generation and works.
        const Result<HookToken> fresh = InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(2), caps, &handler));
        CHECK_OK(fresh);
        if (fresh)
        {
            CHECK(fresh->install.value() > token->install.value());
            CHECK_EQ(rig.runtime->ActiveToken(Point(1)), *fresh);
            CHECK_OK(rig.runtime->PostEvent(MakeEvent(*fresh, event_kinds::GameFrame, Observe)));
            const Result<IngressDispatchReport> drained = rig.runtime->DrainSafePoint();
            CHECK_OK(drained);
            if (drained)
            {
                CHECK_EQ(drained->dispatched, std::size_t{1});
            }
            CHECK_EQ(handler.calls, 1);
        }
    }

    // (b) Provider throwing from Uninstall -> Internal error, still quarantined.
    {
        FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)});
        rig.state->throw_on_uninstall = true;
        const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
        const Result<HookToken> token = InstallRaw(*rig.runtime, MakeInstall(Point(3), Session(1), caps));
        CHECK_OK(token);
        if (!token)
        {
            return;
        }
        CHECK_ERR(rig.runtime->Uninstall(*token), ErrorKind::Internal);
        CHECK_EQ(rig.runtime->HookStateOf(Point(3)), HookPointState::Quarantined);
        CHECK_EQ(rig.runtime->FaultedToken(Point(3)), *token);
        rig.state->throw_on_uninstall = false;
        CHECK_OK(rig.runtime->Uninstall(*token));
        CHECK_EQ(rig.runtime->HookStateOf(Point(3)), HookPointState::Idle);
        CHECK(rig.state->live.empty());
    }

    // (c) Rollback Uninstall failure during install -> install returns
    // Internal and leaves the hook point quarantined with a retrievable token.
    {
        auto s1 = std::make_shared<FakeProviderState>();
        s1->capabilities = {Cap(event_kinds::GameFrame, Observe, false)};
        auto s2 = std::make_shared<FakeProviderState>();
        s2->capabilities = {Cap(event_kinds::Damage, Intercept, true)};
        s2->install_fail_at_call = 1;
        s2->partial_install_on_failure = true;
        s2->uninstall_fail_at_call = 1;
        std::vector<std::unique_ptr<FakeIngressProvider>> providers;
        providers.push_back(std::make_unique<FakeIngressProvider>(s1));
        providers.push_back(std::make_unique<FakeIngressProvider>(s2));
        auto runtime = MakeRuntime({}, std::move(providers));

        const std::array<IngressCapability, 2> caps{
            Cap(event_kinds::GameFrame, Observe, false),
            Cap(event_kinds::Damage, Intercept, true),
        };
        RecordingHandler handler;
        const Result<HookToken> failed = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps, &handler));
        CHECK_ERR(failed, ErrorKind::Internal);
        // Reverse rollback: s2 fails (kept), s1 still gets its idempotent Uninstall.
        CHECK_EQ(s1->install_calls, 1);
        CHECK_EQ(s1->uninstall_calls, 1);
        CHECK_EQ(s2->install_calls, 1);
        CHECK_EQ(s2->uninstall_calls, 1);
        CHECK_EQ(s1->live.count(Point(1)), std::size_t{0});
        CHECK_EQ(s2->live.count(Point(1)), std::size_t{1});

        CHECK_EQ(runtime->HookStateOf(Point(1)), HookPointState::Quarantined);
        CHECK(!runtime->ActiveToken(Point(1)).has_value());
        CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{0});
        const std::optional<HookToken> faulted = runtime->FaultedToken(Point(1));
        CHECK(faulted.has_value());
        if (!faulted)
        {
            return;
        }
        CHECK_EQ(faulted->point.value(), std::uint32_t{1});
        CHECK_EQ(faulted->session.value(), std::uint64_t{1});
        CHECK_EQ(faulted->install.value(), std::uint64_t{1});

        // Quarantine blocks reinstall and does not call providers.
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps, &handler)), ErrorKind::Conflict);
        CHECK_EQ(s1->install_calls, 1);
        CHECK_EQ(s2->install_calls, 1);

        // Retry teardown with the faulted token: both providers retried; the
        // second Uninstall call on s2 succeeds, s1's is an idempotent success.
        CHECK_OK(runtime->Uninstall(*faulted));
        CHECK_EQ(s1->uninstall_calls, 2);
        CHECK_EQ(s2->uninstall_calls, 2);
        CHECK(s1->live.empty());
        CHECK(s2->live.empty());
        CHECK_EQ(runtime->HookStateOf(Point(1)), HookPointState::Idle);

        // Next successful install consumes generation 2.
        s2->install_fail_at_call = 0;
        s2->uninstall_fail_at_call = 0;
        const Result<HookToken> token = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps));
        CHECK_OK(token);
        if (token)
        {
            CHECK_EQ(token->install.value(), std::uint64_t{2});
            CHECK_EQ(s1->live.at(Point(1)), *token);
            CHECK_EQ(s2->live.at(Point(1)), *token);
        }
    }
}

// ---------------------------------------------------------------------------
// Event validation, stale tokens, queue bounds and payload
// ---------------------------------------------------------------------------

void TestEventValidationAndStale()
{
    auto state = std::make_shared<FakeProviderState>();
    state->capabilities = {
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::SoundEmit, Observe, true),
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::ServerActivated, Observe, true),
    };
    auto provider = std::make_unique<FakeIngressProvider>(state);
    FakeIngressProvider* raw = provider.get();
    std::vector<std::unique_ptr<FakeIngressProvider>> providers;
    providers.push_back(std::move(provider));
    auto runtime = MakeRuntime({}, std::move(providers));

    RecordingHandler h_game;
    RecordingHandler h_sound;
    RecordingHandler h_damage;
    const std::array<IngressCapability, 1> game{Cap(event_kinds::GameFrame, Observe, false)};
    const std::array<IngressCapability, 1> sound{Cap(event_kinds::SoundEmit, Observe, true)};
    const std::array<IngressCapability, 1> damage{Cap(event_kinds::Damage, Intercept, true)};
    const Result<HookToken> t_game = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), game, &h_game));
    const Result<HookToken> t_sound = InstallRaw(*runtime, MakeInstall(Point(2), Session(1), sound, &h_sound));
    const Result<HookToken> t_damage = InstallRaw(*runtime, MakeInstall(Point(3), Session(1), damage, &h_damage));
    CHECK_OK(t_game);
    CHECK_OK(t_sound);
    CHECK_OK(t_damage);
    if (!t_game || !t_sound || !t_damage)
    {
        return;
    }

    // Synchronous/asynchronous capability mismatch.
    CHECK_ERR(runtime->EmitEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)), ErrorKind::Permission);
    CHECK_ERR(runtime->PostEvent(MakeEvent(*t_damage, event_kinds::Damage, Intercept)), ErrorKind::Permission);
    CHECK_ERR(raw->Post(MakeEvent(*t_damage, event_kinds::Damage, Intercept)), ErrorKind::Permission);
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(h_game.calls, 0);
    CHECK_EQ(h_damage.calls, 0);

    // Capability not installed under the token's hook point.
    CHECK_ERR(runtime->EmitEvent(MakeEvent(*t_sound, event_kinds::Damage, Intercept)), ErrorKind::Permission);
    CHECK_ERR(runtime->PostEvent(MakeEvent(*t_game, event_kinds::SoundEmit, Observe)), ErrorKind::Permission);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(*t_game, event_kinds::ServerActivated, Observe)), ErrorKind::Permission);
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(h_sound.calls, 0);
    CHECK_EQ(h_damage.calls, 0);

    // Structurally malformed event envelopes: InvalidArgument, no state change.
    const auto expect_invalid = [&](const IngressEvent& event) {
        CHECK_ERR(runtime->EmitEvent(event), ErrorKind::InvalidArgument);
        CHECK_ERR(runtime->PostEvent(event), ErrorKind::InvalidArgument);
        CHECK_EQ(runtime->QueueDepth(), std::size_t{0});
        CHECK_EQ(runtime->ActiveToken(Point(1)), *t_game);
        CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{1});
    };
    {
        IngressEvent e = MakeEvent(*t_game, event_kinds::GameFrame, Observe);
        e.kind = ForgedZero<EventKind>();
        expect_invalid(e);

        e = MakeEvent(*t_game, event_kinds::GameFrame, Observe);
        e.mode = static_cast<IngressMode>(2);
        expect_invalid(e);

        e = MakeEvent(*t_game, event_kinds::GameFrame, Observe);
        e.arg_count = static_cast<std::uint32_t>(kIngressMaxArgs + 1);
        expect_invalid(e);

        e = MakeEvent(*t_game, event_kinds::GameFrame, Observe);
        e.data_size = static_cast<std::uint32_t>(kIngressInlineBytes + 1);
        expect_invalid(e);

        e = MakeEvent(HookToken{t_game->point, t_game->session, ForgedZero<InstallGeneration>()},
                      event_kinds::GameFrame, Observe);
        expect_invalid(e);

        e = MakeEvent(HookToken{ForgedZero<HookPointId>(), t_game->session, t_game->install},
                      event_kinds::GameFrame, Observe);
        expect_invalid(e);

        e = MakeEvent(HookToken{t_game->point, ForgedZero<SessionGeneration>(), t_game->install},
                      event_kinds::GameFrame, Observe);
        expect_invalid(e);
    }

    // Structurally valid but stale/forged tokens: NotFound, no state change.
    const auto expect_stale = [&](const IngressEvent& event) {
        CHECK_ERR(runtime->EmitEvent(event), ErrorKind::NotFound);
        CHECK_ERR(runtime->PostEvent(event), ErrorKind::NotFound);
        CHECK_EQ(runtime->QueueDepth(), std::size_t{0});
    };
    expect_stale(MakeEvent(HookToken{t_game->point, t_game->session, InstallGeneration::Valid(t_game->install.value() + 1)},
                           event_kinds::GameFrame, Observe));
    expect_stale(MakeEvent(HookToken{t_game->point, Session(999), t_game->install}, event_kinds::GameFrame, Observe));
    expect_stale(MakeEvent(HookToken{Point(999), t_game->session, t_game->install}, event_kinds::GameFrame, Observe));

    CHECK_EQ(h_game.calls, 0);
    CHECK_EQ(h_sound.calls, 0);
    CHECK_EQ(h_damage.calls, 0);
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(runtime->ActiveToken(Point(1)), *t_game);
    CHECK_EQ(runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_EQ(runtime->SubscriberCount(Point(2)), std::size_t{1});

    // Self-contained payload: copied by value, caller mutation after Post has
    // no effect, bytes beyond the counts are ignored but preserved.
    IngressEvent payload = MakeEvent(*t_game, event_kinds::GameFrame, Observe);
    payload.source = 17;
    payload.sequence = 0x123456789ULL;
    payload.arg_count = 3;
    payload.args = {std::uint64_t{11}, std::uint64_t{22}, std::uint64_t{33}, std::uint64_t{44}};
    payload.data_size = 5;
    payload.data = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}, std::byte{0xAA}};
    const IngressEvent sent = payload;
    CHECK_OK(runtime->PostEvent(payload));
    payload.args[0] = 999;
    payload.data[0] = std::byte{0xFF};
    CHECK_EQ(runtime->QueueDepth(), std::size_t{1});
    const Result<IngressDispatchReport> payload_report = runtime->DrainSafePoint();
    CHECK_OK(payload_report);
    if (payload_report)
    {
        CHECK_EQ(payload_report->processed, std::size_t{1});
        CHECK_EQ(payload_report->dispatched, std::size_t{1});
        CHECK_EQ(payload_report->dropped_stale, std::size_t{0});
        CHECK_EQ(payload_report->dropped_invalid, std::size_t{0});
        CHECK_EQ(payload_report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(h_game.calls, 1);
    if (!h_game.events.empty())
    {
        CHECK(h_game.events[0] == sent);
        CHECK_EQ(h_game.events[0].args[0], std::uint64_t{11});
        CHECK_EQ(h_game.events[0].data[0], std::byte{1});
    }
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});

    // Synchronous Observe: inline Emit notifies, Post also allowed (deferred).
    CHECK_OK(runtime->EmitEvent(MakeEvent(*t_sound, event_kinds::SoundEmit, Observe)));
    CHECK_EQ(h_sound.calls, 1);
    CHECK_OK(runtime->PostEvent(MakeEvent(*t_sound, event_kinds::SoundEmit, Observe)));
    const Result<IngressDispatchReport> sound_report = runtime->DrainSafePoint();
    CHECK_OK(sound_report);
    if (sound_report)
    {
        CHECK_EQ(sound_report->dispatched, std::size_t{1});
    }
    CHECK_EQ(h_sound.calls, 2);

    // Race: event posted under the old token survives uninstall/reinstall in
    // the queue but is dropped at the safe point (never reaches old/new handler).
    CHECK_OK(runtime->PostEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)));
    CHECK_OK(runtime->Uninstall(*t_game));
    CHECK_EQ(runtime->QueueDepth(), std::size_t{1});
    CHECK_ERR(runtime->PostEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)), ErrorKind::NotFound);
    CHECK_EQ(runtime->QueueDepth(), std::size_t{1});

    RecordingHandler h_new;
    const Result<HookToken> t_game_new = InstallRaw(*runtime, MakeInstall(Point(1), Session(2), game, &h_new));
    CHECK_OK(t_game_new);
    if (!t_game_new)
    {
        return;
    }
    CHECK(t_game_new->install.value() > t_game->install.value());
    const Result<IngressDispatchReport> stale_report = runtime->DrainSafePoint();
    CHECK_OK(stale_report);
    if (stale_report)
    {
        CHECK_EQ(stale_report->processed, std::size_t{1});
        CHECK_EQ(stale_report->dispatched, std::size_t{0});
        CHECK_EQ(stale_report->dropped_stale, std::size_t{1});
        CHECK_EQ(stale_report->dropped_invalid, std::size_t{0});
        CHECK_EQ(stale_report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(h_game.calls, 1);
    CHECK_EQ(h_new.calls, 0);
    CHECK_EQ(runtime->QueueDepth(), std::size_t{0});

    // New token dispatches to the new handler; old token stays rejected.
    CHECK_OK(runtime->PostEvent(MakeEvent(*t_game_new, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> new_report = runtime->DrainSafePoint();
    CHECK_OK(new_report);
    if (new_report)
    {
        CHECK_EQ(new_report->dispatched, std::size_t{1});
    }
    CHECK_EQ(h_new.calls, 1);
    CHECK_EQ(h_game.calls, 1);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)), ErrorKind::NotFound);
    CHECK_EQ(h_new.calls, 1);
}

void TestQueueAndDrain()
{
    IngressRuntimeConfig config;
    config.queue_capacity = 2;
    FakeRig rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)}, config);

    RecordingHandler handler;
    const std::array<IngressCapability, 1> caps{Cap(event_kinds::GameFrame, Observe, false)};
    const Result<HookToken> token = InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), caps, &handler));
    CHECK_OK(token);
    if (!token)
    {
        return;
    }
    CHECK_EQ(rig.runtime->QueueCapacity(), std::size_t{2});
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});

    const auto make_event = [&](std::uint64_t sequence) {
        IngressEvent event = MakeEvent(*token, event_kinds::GameFrame, Observe);
        event.sequence = sequence;
        return event;
    };

    CHECK_OK(rig.provider->Post(make_event(1)));
    CHECK_OK(rig.runtime->PostEvent(make_event(2)));
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});

    // Full queue: explicit Conflict, no allocation/eviction, no handler call.
    CHECK_ERR(rig.runtime->PostEvent(make_event(3)), ErrorKind::Conflict);
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});
    CHECK_EQ(handler.calls, 0);

    // Partial drain pops FIFO and frees one slot.
    const Result<IngressDispatchReport> first = rig.runtime->DrainSafePoint(1);
    CHECK_OK(first);
    if (first)
    {
        CHECK_EQ(first->processed, std::size_t{1});
        CHECK_EQ(first->dispatched, std::size_t{1});
        CHECK_EQ(first->dropped_stale, std::size_t{0});
        CHECK_EQ(first->dropped_invalid, std::size_t{0});
        CHECK_EQ(first->handler_failures, std::size_t{0});
    }
    CHECK_EQ(handler.calls, 1);
    if (!handler.events.empty())
    {
        CHECK_EQ(handler.events[0].sequence, std::uint64_t{1});
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{1});
    CHECK_OK(rig.runtime->PostEvent(make_event(4)));
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});

    // max_events == 0 is a no-op.
    const Result<IngressDispatchReport> none = rig.runtime->DrainSafePoint(0);
    CHECK_OK(none);
    if (none)
    {
        CHECK(*none == IngressDispatchReport{});
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});

    // Ring-buffer wrap keeps FIFO order: queued events are 2 then 4.
    const Result<IngressDispatchReport> rest = rig.runtime->DrainSafePoint();
    CHECK_OK(rest);
    if (rest)
    {
        CHECK_EQ(rest->processed, std::size_t{2});
        CHECK_EQ(rest->dispatched, std::size_t{2});
        CHECK_EQ(rest->dropped_stale, std::size_t{0});
        CHECK_EQ(rest->dropped_invalid, std::size_t{0});
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(handler.calls, 3);
    if (handler.events.size() == 3)
    {
        CHECK_EQ(handler.events[0].sequence, std::uint64_t{1});
        CHECK_EQ(handler.events[1].sequence, std::uint64_t{2});
        CHECK_EQ(handler.events[2].sequence, std::uint64_t{4});
    }

    // Duplicate events are delivered as-is: transport does not deduplicate,
    // the protocol ticket layer owns idempotence.
    const IngressEvent duplicate = make_event(7);
    CHECK_OK(rig.runtime->PostEvent(duplicate));
    CHECK_OK(rig.runtime->PostEvent(duplicate));
    const Result<IngressDispatchReport> duplicate_report = rig.runtime->DrainSafePoint();
    CHECK_OK(duplicate_report);
    if (duplicate_report)
    {
        CHECK_EQ(duplicate_report->processed, std::size_t{2});
        CHECK_EQ(duplicate_report->dispatched, std::size_t{2});
    }
    CHECK_EQ(handler.calls, 5);
    if (handler.events.size() == 5)
    {
        CHECK_EQ(handler.events[3].sequence, std::uint64_t{7});
        CHECK_EQ(handler.events[4].sequence, std::uint64_t{7});
    }

    // Empty drain returns an all-zero report.
    const Result<IngressDispatchReport> empty = rig.runtime->DrainSafePoint();
    CHECK_OK(empty);
    if (empty)
    {
        CHECK(*empty == IngressDispatchReport{});
    }

    // Queue capacity 0: deferred delivery disabled, fail-closed, nothing queued.
    {
        IngressRuntimeConfig zero_config;
        zero_config.queue_capacity = 0;
        FakeRig zero_rig = MakeSingleRig({Cap(event_kinds::GameFrame, Observe, false)}, zero_config);
        RecordingHandler zero_handler;
        const Result<HookToken> zero_token =
            InstallRaw(*zero_rig.runtime, MakeInstall(Point(1), Session(1), caps, &zero_handler));
        CHECK_OK(zero_token);
        if (zero_token)
        {
            CHECK_EQ(zero_rig.runtime->QueueCapacity(), std::size_t{0});
            CHECK_ERR(zero_rig.runtime->PostEvent(MakeEvent(*zero_token, event_kinds::GameFrame, Observe)),
                      ErrorKind::Conflict);
            CHECK_EQ(zero_rig.runtime->QueueDepth(), std::size_t{0});
            const Result<IngressDispatchReport> zero_report = zero_rig.runtime->DrainSafePoint();
            CHECK_OK(zero_report);
            if (zero_report)
            {
                CHECK(*zero_report == IngressDispatchReport{});
            }
            CHECK_EQ(zero_handler.calls, 0);
        }
    }
}

// ---------------------------------------------------------------------------
// Intercept / Observe dispatch and decision folding
// ---------------------------------------------------------------------------

void TestInterceptAndObserveDispatch()
{
    FakeRig rig = MakeSingleRig({
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::SoundEmit, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
    });

    const std::array<IngressCapability, 1> damage_caps{Cap(event_kinds::Damage, Intercept, true)};
    const std::array<IngressCapability, 1> sound_caps{Cap(event_kinds::SoundEmit, Observe, true)};
    const std::array<IngressCapability, 1> game_caps{Cap(event_kinds::GameFrame, Observe, false)};
    const Result<HookToken> t_damage =
        InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), damage_caps));
    const Result<HookToken> t_sound = InstallRaw(*rig.runtime, MakeInstall(Point(2), Session(1), sound_caps));
    const Result<HookToken> t_game = InstallRaw(*rig.runtime, MakeInstall(Point(3), Session(1), game_caps));
    CHECK_OK(t_damage);
    CHECK_OK(t_sound);
    CHECK_OK(t_game);
    if (!t_damage || !t_sound || !t_game)
    {
        return;
    }

    // Zero subscribers: Intercept yields Ignore/0. Deferred Observe dispatches
    // with no handler invocations.
    const IngressEvent damage_event = MakeEvent(*t_damage, event_kinds::Damage, Intercept);
    Result<IngressVerdict> verdict = rig.provider->Emit(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Ignore, 0}));
    }
    CHECK_OK(rig.runtime->PostEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> bare_report = rig.runtime->DrainSafePoint();
    CHECK_OK(bare_report);
    if (bare_report)
    {
        CHECK_EQ(bare_report->processed, std::size_t{1});
        CHECK_EQ(bare_report->dispatched, std::size_t{1});
        CHECK_EQ(bare_report->handler_failures, std::size_t{0});
    }

    // Intercept chain: Ignore then two Overrides -> last Override wins.
    RecordingHandler h_ignore;
    RecordingHandler h_override1;
    RecordingHandler h_override2;
    h_ignore.verdict = IngressVerdict{IngressDecision::Ignore, 123};
    h_override1.verdict = IngressVerdict{IngressDecision::Override, 7};
    h_override2.verdict = IngressVerdict{IngressDecision::Override, 9};
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_damage, damage_caps[0], &h_ignore));
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_damage, damage_caps[0], &h_override1));
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_damage, damage_caps[0], &h_override2));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{3});

    verdict = rig.provider->Emit(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 9}));
    }
    CHECK_EQ(h_ignore.calls, 1);
    CHECK_EQ(h_override1.calls, 1);
    CHECK_EQ(h_override2.calls, 1);

    // Supercede wins over later Override and short-circuits later handlers.
    h_override1.verdict = IngressVerdict{IngressDecision::Supercede, 42};
    verdict = rig.provider->Emit(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Supercede, 42}));
    }
    CHECK_EQ(h_ignore.calls, 2);
    CHECK_EQ(h_override1.calls, 2);
    CHECK_EQ(h_override2.calls, 1);

    // First Supercede wins even if a later handler would also Supercede.
    h_override2.verdict = IngressVerdict{IngressDecision::Supercede, 100};
    verdict = rig.provider->Emit(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Supercede, 42}));
    }
    CHECK_EQ(h_override2.calls, 1);
    h_override2.verdict = IngressVerdict{IngressDecision::Override, 9};

    // Ignore verdicts: their result is not propagated; result is Ignore/0.
    h_ignore.verdict = IngressVerdict{IngressDecision::Ignore, 555};
    h_override1.verdict = IngressVerdict{IngressDecision::Ignore, 777};
    h_override2.verdict = IngressVerdict{IngressDecision::Ignore, 0};
    verdict = rig.provider->Emit(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Ignore, 0}));
    }
    CHECK_EQ(h_ignore.calls, 4);
    CHECK_EQ(h_override1.calls, 4);
    CHECK_EQ(h_override2.calls, 2);

    // Handler exception aborts the Intercept fold -> Internal (fail-closed);
    // runtime state is unchanged and later handlers are not called.
    h_override1.throw_on_call = 5;
    verdict = rig.provider->Emit(damage_event);
    CHECK_ERR(verdict, ErrorKind::Internal);
    CHECK_EQ(h_ignore.calls, 5);
    CHECK_EQ(h_override1.calls, 5);
    CHECK_EQ(h_override2.calls, 2);
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{3});
    CHECK_EQ(rig.runtime->ActiveToken(Point(1)), *t_damage);

    // Healthy handler chain works again after the fault.
    h_override1.throw_on_call = 0;
    h_override1.verdict = IngressVerdict{IngressDecision::Override, 21};
    verdict = rig.provider->Emit(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 21}));
    }
    CHECK_EQ(h_override2.calls, 3);
    CHECK_EQ(h_ignore.calls, 6);
    CHECK_EQ(h_override1.calls, 6);

    // Invalid decision value -> Internal, chain aborted (fail-closed).
    h_override1.verdict = IngressVerdict{static_cast<IngressDecision>(99), 1};
    verdict = rig.provider->Emit(damage_event);
    CHECK_ERR(verdict, ErrorKind::Internal);
    CHECK_EQ(h_ignore.calls, 7);
    CHECK_EQ(h_override1.calls, 7);
    CHECK_EQ(h_override2.calls, 3);
    CHECK_EQ(rig.runtime->ActiveToken(Point(1)), *t_damage);
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{3});

    // Same path through the public port.
    h_override1.verdict = IngressVerdict{IngressDecision::Override, 5};
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 5}));
    }
    CHECK_EQ(h_override2.calls, 4);

    // Synchronous Observe: verdicts ignored, all handlers notified inline,
    // Emit yields Ignore/0. Post is also allowed for Observe.
    RecordingHandler obs_override;
    RecordingHandler obs_other;
    obs_override.verdict = IngressVerdict{IngressDecision::Supercede, 88};
    obs_other.verdict = IngressVerdict{IngressDecision::Override, 77};
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_sound, sound_caps[0], &obs_override));
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_sound, sound_caps[0], &obs_other));
    const IngressEvent sound_event = MakeEvent(*t_sound, event_kinds::SoundEmit, Observe);
    verdict = rig.runtime->EmitEvent(sound_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Ignore, 0}));
    }
    CHECK_EQ(obs_override.calls, 1);
    CHECK_EQ(obs_other.calls, 1);
    CHECK_OK(rig.runtime->PostEvent(sound_event));
    const Result<IngressDispatchReport> sound_report = rig.runtime->DrainSafePoint();
    CHECK_OK(sound_report);
    if (sound_report)
    {
        CHECK_EQ(sound_report->processed, std::size_t{1});
        CHECK_EQ(sound_report->dispatched, std::size_t{1});
        CHECK_EQ(sound_report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(obs_override.calls, 2);
    CHECK_EQ(obs_other.calls, 2);

    // Asynchronous Observe: throwing handlers are counted per invocation;
    // other handlers still run, the drain continues and state survives.
    RecordingHandler async_good;
    RecordingHandler async_bad;
    async_bad.throw_always = true;
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_game, game_caps[0], &async_good));
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_game, game_caps[0], &async_bad));
    CHECK_OK(rig.runtime->PostEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)));
    CHECK_OK(rig.runtime->PostEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> fault_report = rig.runtime->DrainSafePoint();
    CHECK_OK(fault_report);
    if (fault_report)
    {
        CHECK_EQ(fault_report->processed, std::size_t{2});
        CHECK_EQ(fault_report->dispatched, std::size_t{2});
        CHECK_EQ(fault_report->handler_failures, std::size_t{2});
        CHECK_EQ(fault_report->dropped_stale, std::size_t{0});
        CHECK_EQ(fault_report->dropped_invalid, std::size_t{0});
    }
    CHECK_EQ(async_good.calls, 2);
    CHECK_EQ(async_bad.calls, 2);
    CHECK_EQ(rig.runtime->SubscriberCount(Point(3)), std::size_t{2});
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});

    async_bad.throw_always = false;
    CHECK_OK(rig.runtime->PostEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> recovered_report = rig.runtime->DrainSafePoint();
    CHECK_OK(recovered_report);
    if (recovered_report)
    {
        CHECK_EQ(recovered_report->processed, std::size_t{1});
        CHECK_EQ(recovered_report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(async_good.calls, 3);

    // Synchronous Observe with a throwing handler: all handlers are notified,
    // then Emit returns Internal; state stays intact.
    obs_other.throw_always = true;
    verdict = rig.runtime->EmitEvent(sound_event);
    CHECK_ERR(verdict, ErrorKind::Internal);
    CHECK_EQ(obs_override.calls, 3);
    CHECK_EQ(obs_other.calls, 3);
    CHECK_EQ(rig.runtime->SubscriberCount(Point(2)), std::size_t{2});
    CHECK_EQ(rig.runtime->ActiveToken(Point(2)), *t_sound);
    obs_other.throw_always = false;

    // Subscribers for another event kind are never invoked.
    CHECK_OK(rig.provider->Emit(damage_event));
    CHECK_EQ(obs_override.calls, 3);
    CHECK_EQ(async_good.calls, 3); // damage is not GameFrame; async subscriber unchanged
}

// ---------------------------------------------------------------------------
// Reentrancy guard
// ---------------------------------------------------------------------------

void TestReentrancyGuard()
{
    FakeRig rig = MakeSingleRig({
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::GameFrame, Observe, false),
    });
    const std::array<IngressCapability, 1> damage_caps{Cap(event_kinds::Damage, Intercept, true)};
    const std::array<IngressCapability, 1> game_caps{Cap(event_kinds::GameFrame, Observe, false)};
    ReentrantHandler handler;
    handler.ingress = rig.runtime.get();
    const Result<HookToken> t_damage = InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), damage_caps, &handler));
    const Result<HookToken> t_game = InstallRaw(*rig.runtime, MakeInstall(Point(2), Session(1), game_caps, &handler));
    CHECK_OK(t_damage);
    CHECK_OK(t_game);
    if (!t_damage || !t_game)
    {
        return;
    }

    // Inline Intercept dispatch: handler tries Uninstall/Post/Emit/Drain.
    handler.token = *t_damage;
    const Result<IngressVerdict> verdict = rig.runtime->EmitEvent(MakeEvent(*t_damage, event_kinds::Damage, Intercept));
    CHECK_OK(verdict);
    CHECK_EQ(handler.calls, 1);
    CHECK(handler.uninstall_rejected);
    CHECK(handler.post_rejected);
    CHECK(handler.emit_rejected);
    CHECK(handler.drain_rejected);
    CHECK(handler.read_only_ok);
    CHECK_EQ(rig.runtime->ActiveToken(Point(1)), *t_damage);
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_EQ(rig.state->live.count(Point(1)), std::size_t{1});
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(rig.state->uninstall_calls, 0);

    // Queued Observe dispatch: same guard.
    handler.token = *t_game;
    CHECK_OK(rig.runtime->PostEvent(MakeEvent(*t_game, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> report = rig.runtime->DrainSafePoint();
    CHECK_OK(report);
    if (report)
    {
        CHECK_EQ(report->processed, std::size_t{1});
        CHECK_EQ(report->dispatched, std::size_t{1});
        CHECK_EQ(report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(handler.calls, 2);
    CHECK(handler.uninstall_rejected);
    CHECK(handler.post_rejected);
    CHECK(handler.emit_rejected);
    CHECK(handler.drain_rejected);
    CHECK(handler.read_only_ok);
    CHECK_EQ(rig.runtime->ActiveToken(Point(2)), *t_game);
    CHECK_EQ(rig.runtime->SubscriberCount(Point(2)), std::size_t{1});
    CHECK_EQ(rig.state->uninstall_calls, 0);

    // Runtime is fully usable after dispatch returns.
    CHECK_OK(rig.runtime->Uninstall(*t_damage));
    CHECK_OK(rig.runtime->Uninstall(*t_game));
    CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Idle);
    CHECK_EQ(rig.runtime->HookStateOf(Point(2)), HookPointState::Idle);
    CHECK_EQ(rig.state->live.size(), std::size_t{0});
}

// ---------------------------------------------------------------------------
// Destruction
// ---------------------------------------------------------------------------

void TestDestructorTeardown()
{
    // Destroying the runtime tears down every active install; queued events
    // are never dispatched during destruction.
    {
        auto state = std::make_shared<FakeProviderState>();
        state->capabilities = {
            Cap(event_kinds::GameFrame, Observe, false),
            Cap(event_kinds::Damage, Intercept, true),
        };
        std::vector<std::unique_ptr<FakeIngressProvider>> providers;
        providers.push_back(std::make_unique<FakeIngressProvider>(state));
        RecordingHandler handler;
        auto runtime = MakeRuntime({}, std::move(providers));

        const std::array<IngressCapability, 1> game{Cap(event_kinds::GameFrame, Observe, false)};
        const std::array<IngressCapability, 1> damage{Cap(event_kinds::Damage, Intercept, true)};
        const Result<HookToken> t1 = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), game, &handler));
        const Result<HookToken> t2 = InstallRaw(*runtime, MakeInstall(Point(2), Session(1), damage, &handler));
        CHECK_OK(t1);
        CHECK_OK(t2);
        if (!t1 || !t2)
        {
            return;
        }
        CHECK_OK(runtime->PostEvent(MakeEvent(*t1, event_kinds::GameFrame, Observe)));

        runtime.reset();
        CHECK(state->live.empty());
        CHECK_EQ(state->uninstall_calls, 2);
        CHECK_EQ(handler.calls, 0);
        CHECK(state->sink == nullptr);
        bool saw_t1 = false;
        bool saw_t2 = false;
        for (const FakeProviderCall& call : state->calls)
        {
            if (call.op == FakeProviderCall::Op::Uninstall)
            {
                saw_t1 = saw_t1 || call.token == *t1;
                saw_t2 = saw_t2 || call.token == *t2;
            }
        }
        CHECK(saw_t1);
        CHECK(saw_t2);
    }

    // A failing Uninstall during destruction is ignored (no throw/terminate).
    {
        auto state = std::make_shared<FakeProviderState>();
        state->capabilities = {Cap(event_kinds::GameFrame, Observe, false)};
        state->uninstall_fail_at_call = 1;
        std::vector<std::unique_ptr<FakeIngressProvider>> providers;
        providers.push_back(std::make_unique<FakeIngressProvider>(state));
        auto runtime = MakeRuntime({}, std::move(providers));
        const std::array<IngressCapability, 1> game{Cap(event_kinds::GameFrame, Observe, false)};
        const Result<HookToken> token = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), game));
        CHECK_OK(token);
        if (!token)
        {
            return;
        }
        runtime.reset(); // must not throw
        CHECK_EQ(state->uninstall_calls, 1);
        CHECK_EQ(state->live.count(Point(1)), std::size_t{1});
    }
}

// ---------------------------------------------------------------------------
// Error hygiene: rejected calls do not perturb observable runtime state
// ---------------------------------------------------------------------------

void TestErrorHygiene()
{
    auto s1 = std::make_shared<FakeProviderState>();
    s1->capabilities = {
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::Damage, Intercept, true),
    };
    auto s2 = std::make_shared<FakeProviderState>();
    s2->capabilities = {Cap(event_kinds::SoundEmit, Observe, true)};
    auto p1 = std::make_unique<FakeIngressProvider>(s1);
    auto p2 = std::make_unique<FakeIngressProvider>(s2);
    FakeIngressProvider* raw1 = p1.get();
    std::vector<std::unique_ptr<FakeIngressProvider>> providers;
    providers.push_back(std::move(p1));
    providers.push_back(std::move(p2));
    auto runtime = MakeRuntime({}, std::move(providers));

    RecordingHandler h1;
    RecordingHandler h2;
    const std::array<IngressCapability, 2> mixed{
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::Damage, Intercept, true),
    };
    const std::array<IngressCapability, 1> sound{Cap(event_kinds::SoundEmit, Observe, true)};
    const Result<HookToken> t1 = InstallRaw(*runtime, MakeInstall(Point(1), Session(5), mixed, &h1));
    const Result<HookToken> t2 = InstallRaw(*runtime, MakeInstall(Point(2), Session(5), sound, &h2));
    CHECK_OK(t1);
    CHECK_OK(t2);
    if (!t1 || !t2)
    {
        return;
    }

    struct Snapshot
    {
        IngressStatus status;
        std::vector<IngressCapability> capabilities;
        std::optional<HookToken> active1;
        std::optional<HookToken> active2;
        std::optional<HookToken> faulted1;
        std::optional<HookToken> faulted2;
        HookPointState state1 = HookPointState::Idle;
        HookPointState state2 = HookPointState::Idle;
        std::size_t subscribers1 = 0;
        std::size_t subscribers2 = 0;
        std::size_t queue_depth = 0;
        int install_calls1 = 0;
        int uninstall_calls1 = 0;
        int install_calls2 = 0;
        int uninstall_calls2 = 0;
        std::size_t provider_calls1 = 0;
        std::size_t provider_calls2 = 0;
    };
    const auto take = [&]() {
        Snapshot snap;
        snap.status = runtime->Status();
        snap.capabilities = runtime->Capabilities();
        snap.active1 = runtime->ActiveToken(Point(1));
        snap.active2 = runtime->ActiveToken(Point(2));
        snap.faulted1 = runtime->FaultedToken(Point(1));
        snap.faulted2 = runtime->FaultedToken(Point(2));
        snap.state1 = runtime->HookStateOf(Point(1));
        snap.state2 = runtime->HookStateOf(Point(2));
        snap.subscribers1 = runtime->SubscriberCount(Point(1));
        snap.subscribers2 = runtime->SubscriberCount(Point(2));
        snap.queue_depth = runtime->QueueDepth();
        snap.install_calls1 = s1->install_calls;
        snap.uninstall_calls1 = s1->uninstall_calls;
        snap.install_calls2 = s2->install_calls;
        snap.uninstall_calls2 = s2->uninstall_calls;
        snap.provider_calls1 = s1->calls.size();
        snap.provider_calls2 = s2->calls.size();
        return snap;
    };
    const auto unchanged = [](const Snapshot& a, const Snapshot& b) {
        return a.status.verified == b.status.verified && a.status.available == b.status.available &&
               a.status.detail == b.status.detail && a.capabilities == b.capabilities &&
               a.active1 == b.active1 && a.active2 == b.active2 && a.faulted1 == b.faulted1 &&
               a.faulted2 == b.faulted2 && a.state1 == b.state1 && a.state2 == b.state2 &&
               a.subscribers1 == b.subscribers1 && a.subscribers2 == b.subscribers2 &&
               a.queue_depth == b.queue_depth && a.install_calls1 == b.install_calls1 &&
               a.uninstall_calls1 == b.uninstall_calls1 && a.install_calls2 == b.install_calls2 &&
               a.uninstall_calls2 == b.uninstall_calls2 && a.provider_calls1 == b.provider_calls1 &&
               a.provider_calls2 == b.provider_calls2;
    };

    const Snapshot before = take();
    CHECK(unchanged(before, before));

    // Every family of rejected operation...
    const std::array<IngressCapability, 1> unsupported{Cap(event_kinds::ServerActivated, Observe, true)};
    CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(9), Session(5), unsupported)), ErrorKind::Permission);
    CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(6), mixed)), ErrorKind::Conflict);
    CHECK_ERR(InstallRaw(*runtime, MakeInstall(ForgedZero<HookPointId>(), Session(5), mixed)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->Uninstall(HookToken{Point(1), Session(5), InstallGeneration::Valid(t1->install.value() + 1)}),
              ErrorKind::NotFound);
    CHECK_ERR(runtime->Uninstall(ForgedZeroToken()), ErrorKind::InvalidArgument);
    CHECK_ERR(SubscribeRaw(*runtime, *t1, Cap(event_kinds::ServerActivated, Observe, true), &h2), ErrorKind::NotFound);
    CHECK_ERR(SubscribeRaw(*runtime, *t1, sound[0], &h2), ErrorKind::NotFound);
    CHECK_ERR(SubscribeRaw(*runtime, *t1, mixed[0], nullptr), ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->Unsubscribe(*t1, &h2), ErrorKind::NotFound);
    CHECK_ERR(runtime->Unsubscribe(*t1, nullptr), ErrorKind::InvalidArgument);

    IngressEvent malformed = MakeEvent(*t1, event_kinds::GameFrame, Observe);
    malformed.arg_count = 99;
    CHECK_ERR(runtime->EmitEvent(malformed), ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->PostEvent(malformed), ErrorKind::InvalidArgument);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(*t1, event_kinds::GameFrame, Observe)), ErrorKind::Permission);
    CHECK_ERR(runtime->PostEvent(MakeEvent(*t1, event_kinds::Damage, Intercept)), ErrorKind::Permission);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(*t1, event_kinds::SoundEmit, Observe)), ErrorKind::Permission);
    CHECK_ERR(runtime->PostEvent(MakeEvent(HookToken{Point(1), Session(6), t1->install},
                                          event_kinds::GameFrame, Observe)),
              ErrorKind::NotFound);
    CHECK_ERR(runtime->EmitEvent(MakeEvent(HookToken{Point(3), Session(5), t1->install},
                                          event_kinds::Damage, Intercept)),
              ErrorKind::NotFound);

    // ...leaves observable state and provider call logs untouched.
    const Snapshot after = take();
    CHECK(unchanged(before, after));
    CHECK_EQ(h1.calls, 0);
    CHECK_EQ(h2.calls, 0);
    CHECK_EQ(raw1->state()->live.size(), std::size_t{1});
    CHECK_EQ(s2->live.size(), std::size_t{1});

    // The runtime is fully functional afterwards.
    CHECK_OK(runtime->PostEvent(MakeEvent(*t1, event_kinds::GameFrame, Observe)));
    const Result<IngressDispatchReport> report = runtime->DrainSafePoint();
    CHECK_OK(report);
    if (report)
    {
        CHECK_EQ(report->processed, std::size_t{1});
        CHECK_EQ(report->dispatched, std::size_t{1});
    }
    CHECK_EQ(h1.calls, 1);
    CHECK_EQ(h2.calls, 0);
}

// ---------------------------------------------------------------------------
// RAII leases
// ---------------------------------------------------------------------------

struct LeaseReentrantHandler final : IngressHandler
{
    IngressInstallLease* install_lease = nullptr;
    IngressSubscription* subscription = nullptr;
    int calls = 0;
    bool install_conflict = false;
    bool subscription_conflict = false;
    bool install_armed = false;
    bool subscription_armed = false;

    IngressVerdict OnEvent(const IngressEvent&) override
    {
        ++calls;
        if (install_lease != nullptr)
        {
            const Result<void> result = install_lease->Unbind();
            install_conflict = !result && result.error().kind == ErrorKind::Conflict;
            install_armed = install_lease->Active();
        }
        if (subscription != nullptr)
        {
            const Result<void> result = subscription->Unbind();
            subscription_conflict = !result && result.error().kind == ErrorKind::Conflict;
            subscription_armed = subscription->Active();
        }
        return IngressVerdict{};
    }
};

void TestLeaseTypesAndEmptyHandles()
{
    static_assert(!std::is_copy_constructible_v<IngressInstallLease>);
    static_assert(!std::is_copy_assignable_v<IngressInstallLease>);
    static_assert(std::is_move_constructible_v<IngressInstallLease>);
    static_assert(std::is_move_assignable_v<IngressInstallLease>);
    static_assert(std::is_nothrow_move_constructible_v<IngressInstallLease>);
    static_assert(std::is_nothrow_move_assignable_v<IngressInstallLease>);
    static_assert(std::is_nothrow_destructible_v<IngressInstallLease>);
    static_assert(std::is_default_constructible_v<IngressInstallLease>);
    static_assert(!std::is_copy_constructible_v<IngressSubscription>);
    static_assert(!std::is_copy_assignable_v<IngressSubscription>);
    static_assert(std::is_move_constructible_v<IngressSubscription>);
    static_assert(std::is_move_assignable_v<IngressSubscription>);
    static_assert(std::is_nothrow_move_constructible_v<IngressSubscription>);
    static_assert(std::is_nothrow_move_assignable_v<IngressSubscription>);
    static_assert(std::is_nothrow_destructible_v<IngressSubscription>);
    static_assert(std::is_default_constructible_v<IngressSubscription>);

    IngressInstallLease empty_install;
    CHECK(!empty_install.Active());
    CHECK(!static_cast<bool>(empty_install));
    CHECK(!empty_install.Token().has_value());
    CHECK_OK(empty_install.Unbind());
    CHECK(!empty_install.Release().has_value());
    CHECK(!empty_install.Active());

    IngressInstallLease empty_source;
    IngressInstallLease moved_empty(std::move(empty_source));
    CHECK(!moved_empty.Active());
    CHECK(!moved_empty.Token().has_value());
    IngressInstallLease empty_source2;
    moved_empty = std::move(empty_source2); // move-assign from an empty lease
    CHECK(!moved_empty.Active());

    IngressSubscription empty_sub;
    CHECK(!empty_sub.Active());
    CHECK(!static_cast<bool>(empty_sub));
    CHECK(!empty_sub.Token().has_value());
    CHECK_OK(empty_sub.Unbind());
    empty_sub.Release();
    CHECK(!empty_sub.Active());
}

void TestInstallLeaseLifecycle()
{
    const std::vector<IngressCapability> caps{Cap(event_kinds::GameFrame, Observe, true)};

    // Default/unbind/auto-uninstall and emit through the implicit subscription.
    {
        FakeRig rig = MakeSingleRig(caps);
        RecordingHandler handler;
        HookToken token{Point(1), Session(1), InstallGeneration::Valid(1)}; // overwritten from the lease
        int calls_after_unbind = 0;
        {
            auto lease = rig.runtime->Install(MakeInstall(Point(1), Session(1), caps, &handler));
            CHECK(lease.has_value());
            if (!lease)
            {
                return;
            }
            CHECK(lease->Active());
            CHECK(static_cast<bool>(*lease));
            const std::optional<HookToken> lease_token = lease->Token();
            CHECK(lease_token.has_value());
            if (!lease_token)
            {
                return;
            }
            token = *lease_token;
            CHECK(token.valid());
            CHECK((token == HookToken{Point(1), Session(1), token.install}));
            CHECK(rig.runtime->IsActive(token));
            CHECK(rig.runtime->ActiveToken(Point(1)) == std::optional<HookToken>{token});
            CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Installed);
            CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
            CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
            CHECK_EQ(handler.calls, 1);

            // Move construction empties the source and keeps the registration.
            IngressInstallLease moved(std::move(*lease));
            CHECK(!lease->Active());
            CHECK(!lease->Token().has_value());
            CHECK(!static_cast<bool>(*lease));
            CHECK(moved.Active());
            const std::optional<HookToken> moved_token = moved.Token();
            CHECK(moved_token.has_value());
            if (moved_token)
            {
                CHECK(*moved_token == token);
            }
            CHECK(rig.runtime->IsActive(token));

            // Move assignment onto itself is a no-op that keeps the lease armed.
            IngressInstallLease& alias = moved;
            moved = std::move(alias);
            CHECK(moved.Active());
            CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});

            // Explicit Unbind uninstalls once and disarms; repeating is ok.
            CHECK_OK(moved.Unbind());
            CHECK(!moved.Active());
            CHECK(!moved.Token().has_value());
            CHECK_OK(moved.Unbind());
            CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Idle);
            CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
            CHECK(!rig.runtime->IsActive(token));
            calls_after_unbind = handler.calls;
        }
        CHECK_EQ(handler.calls, calls_after_unbind);
        CHECK_ERR(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)),
                  ErrorKind::NotFound);
        CHECK_ERR(rig.runtime->Uninstall(token), ErrorKind::NotFound);
        CHECK_EQ(handler.calls, calls_after_unbind);
    }

    // Lease destructor performs Uninstall automatically.
    {
        FakeRig rig = MakeSingleRig(caps);
        RecordingHandler handler;
        HookToken token{Point(2), Session(1), InstallGeneration::Valid(1)}; // overwritten from the lease
        {
            auto lease = rig.runtime->Install(MakeInstall(Point(2), Session(1), caps, &handler));
            CHECK(lease.has_value());
            if (!lease)
            {
                return;
            }
            const std::optional<HookToken> lease_token = lease->Token();
            CHECK(lease_token.has_value());
            if (!lease_token)
            {
                return;
            }
            token = *lease_token;
            CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
            CHECK_EQ(handler.calls, 1);
        }
        CHECK_EQ(rig.runtime->HookStateOf(Point(2)), HookPointState::Idle);
        CHECK_EQ(rig.runtime->SubscriberCount(Point(2)), std::size_t{0});
        CHECK(rig.runtime->ActiveToken(Point(2)) == std::nullopt);
        CHECK_ERR(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)),
                  ErrorKind::NotFound);
        CHECK_EQ(handler.calls, 1);
    }

    // Move assignment unbinds the old value of the target before taking over.
    {
        FakeRig rig = MakeSingleRig(caps);
        FakeRig rig2 = MakeSingleRig(caps);
        auto first = rig.runtime->Install(MakeInstall(Point(3), Session(1), caps));
        auto other = rig2.runtime->Install(MakeInstall(Point(4), Session(1), caps));
        CHECK(first.has_value());
        CHECK(other.has_value());
        if (!first || !other)
        {
            return;
        }
        const std::optional<HookToken> first_opt = first->Token();
        const std::optional<HookToken> other_opt = other->Token();
        CHECK(first_opt.has_value());
        CHECK(other_opt.has_value());
        if (!first_opt || !other_opt)
        {
            return;
        }
        const HookToken first_token = *first_opt;
        const HookToken other_token = *other_opt;
        CHECK(rig.runtime->IsActive(first_token));
        CHECK(rig2.runtime->IsActive(other_token));

        *other = std::move(*first);
        CHECK(!first->Active());
        CHECK(!first->Token().has_value());
        CHECK(other->Active());
        const std::optional<HookToken> switched_token = other->Token();
        CHECK(switched_token.has_value());
        CHECK(switched_token == std::optional<HookToken>{first_token});
        // The old target registration (rig2, point 4) was uninstalled.
        CHECK_EQ(rig2.runtime->HookStateOf(Point(4)), HookPointState::Idle);
        CHECK(!rig2.runtime->IsActive(other_token));
        CHECK_EQ(rig2.runtime->SubscriberCount(Point(4)), std::size_t{0});
        // The new value is the first registration (rig, point 3).
        CHECK(rig.runtime->IsActive(first_token));
        CHECK_EQ(rig.runtime->HookStateOf(Point(3)), HookPointState::Installed);
    }

    // Release() hands the raw token back without uninstalling.
    {
        FakeRig rig = MakeSingleRig(caps);
        RecordingHandler handler;
        auto lease = rig.runtime->Install(MakeInstall(Point(5), Session(1), caps, &handler));
        CHECK(lease.has_value());
        if (!lease)
        {
            return;
        }
        const std::optional<HookToken> armed_token = lease->Token();
        CHECK(armed_token.has_value());
        if (!armed_token)
        {
            return;
        }
        const HookToken token = *armed_token;
        const std::optional<HookToken> released = lease->Release();
        CHECK(released.has_value());
        if (released)
        {
            CHECK(*released == token);
        }
        CHECK(!lease->Active());
        CHECK(!lease->Token().has_value());
        CHECK(!lease->Release().has_value());
        CHECK(rig.runtime->IsActive(token));
        CHECK_EQ(rig.runtime->HookStateOf(Point(5)), HookPointState::Installed);
        CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
        CHECK_EQ(handler.calls, 1);
        // Destroying the released lease must not uninstall.
        lease = Fail(ErrorKind::Other, "reset released lease");
        CHECK(rig.runtime->IsActive(token));
        CHECK_OK(rig.runtime->Uninstall(token));
        CHECK_EQ(rig.runtime->HookStateOf(Point(5)), HookPointState::Idle);
        CHECK_ERR(rig.runtime->Uninstall(token), ErrorKind::NotFound);
    }

    // Old token does not tear down a newer install.
    {
        FakeRig rig = MakeSingleRig(caps);
        RecordingHandler old_handler;
        RecordingHandler new_handler;
        auto first = rig.runtime->Install(MakeInstall(Point(6), Session(1), caps, &old_handler));
        CHECK(first.has_value());
        if (!first)
        {
            return;
        }
        const std::optional<HookToken> first_token_opt = first->Token();
        CHECK(first_token_opt.has_value());
        if (!first_token_opt)
        {
            return;
        }
        const HookToken old_token = *first_token_opt;
        CHECK_OK(first->Unbind());
        CHECK(!first->Active());
        CHECK_EQ(rig.runtime->HookStateOf(Point(6)), HookPointState::Idle);

        auto second = rig.runtime->Install(MakeInstall(Point(6), Session(2), caps, &new_handler));
        CHECK(second.has_value());
        if (!second)
        {
            return;
        }
        const std::optional<HookToken> second_token_opt = second->Token();
        CHECK(second_token_opt.has_value());
        if (!second_token_opt)
        {
            return;
        }
        const HookToken new_token = *second_token_opt;
        CHECK(new_token.install.value() > old_token.install.value());
        CHECK_ERR(rig.runtime->Uninstall(old_token), ErrorKind::NotFound);
        CHECK(rig.runtime->IsActive(new_token));
        CHECK_EQ(rig.runtime->SubscriberCount(Point(6)), std::size_t{1});
        // Destroying the old (disarmed) lease cannot touch the new install.
        first = Fail(ErrorKind::Other, "destroy old lease");
        CHECK(rig.runtime->IsActive(new_token));
        CHECK_OK(rig.runtime->EmitEvent(MakeEvent(new_token, event_kinds::GameFrame, Observe)));
        CHECK_EQ(new_handler.calls, 1);
        CHECK_EQ(old_handler.calls, 0);
    }

    // Caller-owned handler: the lease is destroyed before the handler, and the
    // runtime never touches the destroyed handler afterwards.
    {
        FakeRig rig = MakeSingleRig(caps);
        HookToken token{Point(7), Session(1), InstallGeneration::Valid(1)}; // overwritten from the lease
        auto handler = std::make_unique<RecordingHandler>();
        {
            auto lease = rig.runtime->Install(MakeInstall(Point(7), Session(1), caps, handler.get()));
            CHECK(lease.has_value());
            if (!lease)
            {
                return;
            }
            const std::optional<HookToken> lease_token = lease->Token();
            CHECK(lease_token.has_value());
            if (!lease_token)
            {
                return;
            }
            token = *lease_token;
        }
        // Lease destructor uninstalled the hook point and removed the implicit
        // subscription before the handler is destroyed.
        CHECK_EQ(rig.runtime->HookStateOf(Point(7)), HookPointState::Idle);
        CHECK_EQ(rig.runtime->SubscriberCount(Point(7)), std::size_t{0});
        handler.reset();
        CHECK_ERR(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)),
                  ErrorKind::NotFound);
        CHECK_EQ(rig.runtime->HookStateOf(Point(7)), HookPointState::Idle);
    }
}

void TestSubscriptionLeaseLifecycle()
{
    const std::vector<IngressCapability> caps{
        Cap(event_kinds::GameFrame, Observe, true),
        Cap(event_kinds::SoundEmit, Observe, true),
    };
    FakeRig rig = MakeSingleRig(caps);
    RecordingHandler handler;
    auto install = rig.runtime->Install(MakeInstall(Point(1), Session(1), caps));
    CHECK(install.has_value());
    if (!install)
    {
        return;
    }
    const std::optional<HookToken> install_token = install->Token();
    CHECK(install_token.has_value());
    if (!install_token)
    {
        return;
    }
    const HookToken token = *install_token;
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});

    // Same handler, two capabilities: two entries with independent leases.
    auto sub_game = rig.runtime->Subscribe(token, caps[0], &handler);
    auto sub_sound = rig.runtime->Subscribe(token, caps[1], &handler);
    CHECK(sub_game.has_value());
    CHECK(sub_sound.has_value());
    if (!sub_game || !sub_sound)
    {
        return;
    }
    const std::optional<HookToken> game_token = sub_game->Token();
    const std::optional<HookToken> sound_token = sub_sound->Token();
    CHECK(game_token.has_value());
    CHECK(sound_token.has_value());
    CHECK(game_token == std::optional<HookToken>{token});
    CHECK(sound_token == std::optional<HookToken>{token});
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::SoundEmit, Observe)));
    CHECK_EQ(handler.calls, 2);

    // Destroying one subscription lease removes only its own entry; the
    // sibling subscription of the same handler keeps receiving events.
    CHECK_OK(sub_game->Unbind());
    CHECK(!sub_game->Active());
    CHECK(!sub_game->Token().has_value());
    CHECK_OK(sub_game->Unbind());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
    CHECK_EQ(handler.calls, 2);
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::SoundEmit, Observe)));
    CHECK_EQ(handler.calls, 3);

    // Duplicate (token, handler, capability) subscriptions are separate entries.
    auto dup1 = rig.runtime->Subscribe(token, caps[1], &handler);
    auto dup2 = rig.runtime->Subscribe(token, caps[1], &handler);
    CHECK(dup1.has_value());
    CHECK(dup2.has_value());
    if (!dup1 || !dup2)
    {
        return;
    }
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{3});

    // Move construction + Release(): the entry stays registered but the lease
    // is no longer armed.
    IngressSubscription moved_sub(std::move(*dup1));
    CHECK(!dup1->Active());
    CHECK(!dup1->Token().has_value());
    CHECK(moved_sub.Active());
    CHECK(moved_sub.Token().has_value());
    moved_sub.Release();
    CHECK(!moved_sub.Active());
    CHECK(!moved_sub.Token().has_value());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{3});

    // Destroying dup2 removes exactly its own entry: two sound entries remain
    // (sub_sound + the released dup1 entry).
    CHECK_OK(dup2->Unbind());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::SoundEmit, Observe)));
    CHECK_EQ(handler.calls, 5);

    // Legacy aggregate Unsubscribe(token, handler) removes every entry of the
    // handler; the still-armed sub_sound lease then normalizes NotFound to ok.
    CHECK_OK(rig.runtime->Unsubscribe(token, &handler));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
    CHECK_OK(sub_sound->Unbind());
    CHECK(!sub_sound->Active());
    CHECK_OK(moved_sub.Unbind()); // already released: no-op
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::SoundEmit, Observe)));
    CHECK_EQ(handler.calls, 5);

    // Move assignment: unbinds the target's old entry before taking over the
    // source entry; self move-assignment keeps the entry armed.
    {
        auto game = rig.runtime->Subscribe(token, caps[0], &handler);
        auto sound = rig.runtime->Subscribe(token, caps[1], &handler);
        CHECK(game.has_value());
        CHECK(sound.has_value());
        if (!game || !sound)
        {
            return;
        }
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
        *game = std::move(*sound);
        CHECK(!sound->Active());
        CHECK(!sound->Token().has_value());
        CHECK(game->Active());
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
        const int calls_before = handler.calls;
        CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
        CHECK_EQ(handler.calls, calls_before); // game entry was removed
        CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::SoundEmit, Observe)));
        CHECK_EQ(handler.calls, calls_before + 1); // sound entry remains
        IngressSubscription& alias = *game;
        *game = std::move(alias);
        CHECK(game->Active());
        CHECK_OK(game->Unbind());
        CHECK(!game->Active());
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
    }

    // Subscription lease destructor removes its entry automatically.
    {
        {
            auto scoped = rig.runtime->Subscribe(token, caps[0], &handler);
            CHECK(scoped.has_value());
            if (!scoped)
            {
                return;
            }
            CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
        }
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
        const int calls_before = handler.calls;
        CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
        CHECK_EQ(handler.calls, calls_before);
    }

    CHECK_OK(install->Unbind());
    CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Idle);
}

void TestLeaseQuarantineAndRetry()
{
    const std::vector<IngressCapability> caps{Cap(event_kinds::Damage, Intercept, true)};

    // Explicit Unbind: provider teardown failure disarms the lease, returns the
    // error and leaves the hook point Quarantined; retry via FaultedToken.
    {
        FakeRig rig = MakeSingleRig(caps);
        RecordingHandler handler;
        rig.state->uninstall_fail_at_call = 1;
        HookToken token{Point(1), Session(1), InstallGeneration::Valid(1)}; // overwritten from the lease
        {
            auto lease = rig.runtime->Install(MakeInstall(Point(1), Session(1), caps, &handler));
            CHECK(lease.has_value());
            if (!lease)
            {
                return;
            }
            const std::optional<HookToken> lease_token = lease->Token();
            CHECK(lease_token.has_value());
            if (!lease_token)
            {
                return;
            }
            token = *lease_token;
            CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::Damage, Intercept)));
            CHECK_EQ(handler.calls, 1);

            const Result<void> unbound = lease->Unbind();
            CHECK(!unbound);
            if (!unbound)
            {
                CHECK(unbound.error().kind == ErrorKind::Io);
            }
            // Provider teardown failed: still disarmed (one-shot lease).
            CHECK(!lease->Active());
            CHECK(!lease->Token().has_value());
            CHECK_OK(lease->Unbind()); // disarmed: no provider call, ok
            CHECK_EQ(rig.state->uninstall_calls, 1);
            CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Quarantined);
            CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
            CHECK(!rig.runtime->IsActive(token));
            CHECK(rig.runtime->ActiveToken(Point(1)) == std::nullopt);
            const std::optional<HookToken> faulted = rig.runtime->FaultedToken(Point(1));
            CHECK(faulted.has_value());
            if (faulted)
            {
                CHECK(*faulted == token);
            }
            // No dispatch to the handler once the token visibility is revoked,
            // even though the provider still holds its physical install/sink.
            const int calls_before = handler.calls;
            CHECK_ERR(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::Damage, Intercept)),
                      ErrorKind::NotFound);
            CHECK_EQ(handler.calls, calls_before);
            CHECK_ERR(InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(2), caps)),
                      ErrorKind::Conflict);
            // Lease destructor must not retry with the old token.
        }
        CHECK_EQ(rig.state->uninstall_calls, 1);
        const std::optional<HookToken> faulted = rig.runtime->FaultedToken(Point(1));
        CHECK(faulted.has_value());
        if (faulted)
        {
            CHECK_OK(rig.runtime->Uninstall(*faulted));
            CHECK_EQ(rig.state->uninstall_calls, 2);
            CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Idle);
            CHECK(rig.runtime->FaultedToken(Point(1)) == std::nullopt);
        }
        // A fresh install works after the retry succeeded.
        auto fresh = rig.runtime->Install(MakeInstall(Point(1), Session(3), caps, &handler));
        CHECK(fresh.has_value());
        if (fresh)
        {
            CHECK(fresh->Active());
        }
    }

    // Destructor path: teardown failure is discarded, Quarantined remains and
    // FaultedToken + Uninstall retries successfully.
    {
        FakeRig rig = MakeSingleRig(caps);
        RecordingHandler handler;
        rig.state->uninstall_fail_at_call = 1;
        {
            auto lease = rig.runtime->Install(MakeInstall(Point(2), Session(1), caps, &handler));
            CHECK(lease.has_value());
            if (!lease)
            {
                return;
            }
            CHECK(lease->Token().has_value());
        }
        CHECK_EQ(rig.runtime->HookStateOf(Point(2)), HookPointState::Quarantined);
        CHECK_EQ(rig.runtime->SubscriberCount(Point(2)), std::size_t{0});
        const std::optional<HookToken> faulted = rig.runtime->FaultedToken(Point(2));
        CHECK(faulted.has_value());
        if (faulted)
        {
            CHECK_OK(rig.runtime->Uninstall(*faulted));
        }
        CHECK_EQ(rig.runtime->HookStateOf(Point(2)), HookPointState::Idle);
        CHECK_EQ(rig.state->uninstall_calls, 2);
    }
}

void TestLeaseReentrancy()
{
    const std::vector<IngressCapability> caps{Cap(event_kinds::GameFrame, Observe, true)};
    FakeRig rig = MakeSingleRig(caps);
    LeaseReentrantHandler handler;
    auto lease = rig.runtime->Install(MakeInstall(Point(1), Session(1), caps));
    CHECK(lease.has_value());
    if (!lease)
    {
        return;
    }
    const std::optional<HookToken> lease_token = lease->Token();
    CHECK(lease_token.has_value());
    if (!lease_token)
    {
        return;
    }
    const HookToken token = *lease_token;
    auto sub = rig.runtime->Subscribe(token, caps[0], &handler);
    CHECK(sub.has_value());
    if (!sub)
    {
        return;
    }
    handler.install_lease = &*lease;
    handler.subscription = &*sub;

    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
    CHECK_EQ(handler.calls, 1);
    CHECK(handler.install_conflict);
    CHECK(handler.subscription_conflict);
    CHECK(handler.install_armed);
    CHECK(handler.subscription_armed);
    CHECK(lease->Active());
    CHECK(sub->Active());
    CHECK(rig.runtime->IsActive(token));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});

    // After dispatch returned, the same leases unbind cleanly.
    CHECK_OK(sub->Unbind());
    CHECK(!sub->Active());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
    CHECK_OK(lease->Unbind());
    CHECK(!lease->Active());
    CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Idle);
    handler.install_lease = nullptr;
    handler.subscription = nullptr;
}

void TestLeaseOutlivesRuntime()
{
    const std::vector<IngressCapability> caps{
        Cap(event_kinds::GameFrame, Observe, true),
        Cap(event_kinds::SoundEmit, Observe, true),
    };
    // The handler is declared before the leases so it outlives them (the
    // caller owns handler lifetime).
    RecordingHandler handler;

    IngressInstallLease late_install;
    IngressSubscription late_sub;
    {
        FakeRig rig = MakeSingleRig(caps);
        auto lease = rig.runtime->Install(MakeInstall(Point(1), Session(1), caps));
        CHECK(lease.has_value());
        if (!lease)
        {
            return;
        }
        const std::optional<HookToken> lease_token = lease->Token();
        CHECK(lease_token.has_value());
        if (!lease_token)
        {
            return;
        }
        auto sub = rig.runtime->Subscribe(*lease_token, caps[0], &handler);
        CHECK(sub.has_value());
        if (!sub)
        {
            return;
        }
        late_install = std::move(*lease);
        late_sub = std::move(*sub);
        CHECK(late_install.Active());
        CHECK(late_sub.Active());
        CHECK(rig.runtime->IsActive(*lease_token));
        CHECK_OK(rig.runtime->EmitEvent(MakeEvent(*lease_token, event_kinds::GameFrame, Observe)));
        CHECK_EQ(handler.calls, 1);
    }
    // The runtime is gone; leases remain locally armed and safely disarm.
    CHECK(late_install.Active());
    CHECK(late_sub.Active());
    CHECK(late_install.Token().has_value());

    // A new runtime/install must not be affected by old leases either.
    {
        FakeRig fresh_rig = MakeSingleRig(caps);
        RecordingHandler fresh_handler;
        auto fresh =
            fresh_rig.runtime->Install(MakeInstall(Point(9), Session(1), caps, &fresh_handler));
        CHECK(fresh.has_value());
        if (!fresh)
        {
            return;
        }
        const std::optional<HookToken> fresh_token = fresh->Token();
        CHECK(fresh_token.has_value());
        if (!fresh_token)
        {
            return;
        }
        CHECK_OK(late_sub.Unbind());
        CHECK(!late_sub.Active());
        CHECK_OK(late_sub.Unbind());
        CHECK_OK(late_install.Unbind());
        CHECK(!late_install.Active());
        CHECK_OK(late_install.Unbind());
        CHECK(!late_install.Release().has_value());
        CHECK(fresh_rig.runtime->IsActive(*fresh_token));
        // The install request carries a handler for both installed capabilities.
        CHECK_EQ(fresh_rig.runtime->SubscriberCount(Point(9)), std::size_t{2});
        CHECK_OK(fresh_rig.runtime->EmitEvent(MakeEvent(*fresh_token, event_kinds::GameFrame, Observe)));
        CHECK_EQ(fresh_handler.calls, 1);
    }

    // Destructor path (no explicit Unbind): armed leases destroyed after the
    // runtime are safe under ASan/UBSan.
    IngressInstallLease dangling_install;
    IngressSubscription dangling_sub;
    {
        FakeRig rig = MakeSingleRig(caps);
        auto lease = rig.runtime->Install(MakeInstall(Point(2), Session(1), caps, &handler));
        CHECK(lease.has_value());
        if (!lease)
        {
            return;
        }
        const std::optional<HookToken> lease_token = lease->Token();
        CHECK(lease_token.has_value());
        if (!lease_token)
        {
            return;
        }
        auto sub = rig.runtime->Subscribe(*lease_token, caps[0], &handler);
        CHECK(sub.has_value());
        if (!sub)
        {
            return;
        }
        dangling_install = std::move(*lease);
        dangling_sub = std::move(*sub);
    }
    CHECK(dangling_install.Active());
    CHECK(dangling_sub.Active());
    // Destructors run at function exit after the runtime and its anchor are
    // gone; the weak anchor lock fails and no runtime call is made.

    // A lease destroyed inside the same scope after its runtime was reset.
    {
        std::optional<IngressInstallLease> reset_late;
        std::optional<IngressSubscription> reset_late_sub;
        {
            FakeRig rig = MakeSingleRig(caps);
            auto lease = rig.runtime->Install(MakeInstall(Point(3), Session(1), caps));
            CHECK(lease.has_value());
            if (!lease)
            {
                return;
            }
            const std::optional<HookToken> lease_token = lease->Token();
            CHECK(lease_token.has_value());
            if (!lease_token)
            {
                return;
            }
            auto sub = rig.runtime->Subscribe(*lease_token, caps[0], &handler);
            CHECK(sub.has_value());
            if (!sub)
            {
                return;
            }
            reset_late.emplace(std::move(*lease));
            reset_late_sub.emplace(std::move(*sub));
            rig.runtime.reset(); // runtime destroyed before the leases
        }
        CHECK(reset_late->Active());
        CHECK(reset_late_sub->Active());
        reset_late.reset();
        reset_late_sub.reset();
    }
}

void TestSubscriptionEntryIds()
{
    // Controllable counter: ids start at 1, never allocate 0, and wrap from
    // the maximum value straight back to 1.
    std::uint64_t counter = 0;
    CHECK_EQ(detail::NextSubscriptionEntryId(counter), std::uint64_t{1});
    CHECK_EQ(detail::NextSubscriptionEntryId(counter), std::uint64_t{2});
    counter = std::numeric_limits<std::uint64_t>::max() - 1;
    CHECK_EQ(detail::NextSubscriptionEntryId(counter), std::numeric_limits<std::uint64_t>::max());
    CHECK_EQ(detail::NextSubscriptionEntryId(counter), std::uint64_t{1});
    CHECK_EQ(counter, std::uint64_t{1});

    const std::vector<IngressCapability> caps{Cap(event_kinds::GameFrame, Observe, true)};
    FakeRig rig = MakeSingleRig(caps);
    RecordingHandler implicit_handler;
    RecordingHandler handler;
    auto install = rig.runtime->Install(MakeInstall(Point(1), Session(1), caps, &implicit_handler));
    CHECK(install.has_value());
    if (!install)
    {
        return;
    }
    const std::optional<HookToken> install_token = install->Token();
    CHECK(install_token.has_value());
    if (!install_token)
    {
        return;
    }
    const HookToken token = *install_token;
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});

    // A raw aggregate Unsubscribe removes the entry while its lease is armed;
    // a new subscription for the same handler gets a fresh entry id, and the
    // stale lease's Unbind (NotFound -> ok) must not remove the new entry.
    auto first = rig.runtime->Subscribe(token, caps[0], &handler);
    CHECK(first.has_value());
    if (!first)
    {
        return;
    }
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
    CHECK_OK(rig.runtime->Unsubscribe(token, &handler));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
    auto second = rig.runtime->Subscribe(token, caps[0], &handler);
    CHECK(second.has_value());
    if (!second)
    {
        return;
    }
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
    CHECK_OK(first->Unbind());
    CHECK(!first->Active());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
    CHECK_EQ(handler.calls, 1); // the new entry is still registered and delivered
    CHECK_EQ(implicit_handler.calls, 1);
    CHECK_OK(second->Unbind());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});

    // Repeated subscribe/unbind cycles keep counts and dispatch isolated.
    for (int i = 0; i < 4; ++i)
    {
        auto cycle = rig.runtime->Subscribe(token, caps[0], &handler);
        CHECK(cycle.has_value());
        if (!cycle)
        {
            return;
        }
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
        CHECK_OK(cycle->Unbind());
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
    }
    const int handler_calls_before = handler.calls;
    CHECK_OK(rig.runtime->EmitEvent(MakeEvent(token, event_kinds::GameFrame, Observe)));
    CHECK_EQ(handler.calls, handler_calls_before);
    CHECK_EQ(implicit_handler.calls, 2);

    // Aggregate Unsubscribe removes every entry of the handler; both armed
    // leases then normalize NotFound to ok.
    auto a = rig.runtime->Subscribe(token, caps[0], &handler);
    auto b = rig.runtime->Subscribe(token, caps[0], &handler);
    CHECK(a.has_value());
    CHECK(b.has_value());
    if (!a || !b)
    {
        return;
    }
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{3});
    CHECK_OK(rig.runtime->Unsubscribe(token, &handler));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
    CHECK_OK(a->Unbind());
    CHECK_OK(b->Unbind());
    CHECK(!a->Active());
    CHECK(!b->Active());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
}

// ---------------------------------------------------------------------------
// Handler-reference subscriptions (additive Subscribe overload)
// ---------------------------------------------------------------------------

struct RefProbe
{
    int id = 0;
    int calls = 0;
    std::vector<int>* order = nullptr;
    IngressDecision decision = IngressDecision::Ignore;
    std::uint64_t result = 0;
    bool throw_always = false;
    int throw_on_call = 0;
};

[[nodiscard]] IngressVerdict RefProbeCallback(void* context, const IngressEvent& event)
{
    auto* probe = static_cast<RefProbe*>(context);
    (void)event;
    ++probe->calls;
    if (probe->order != nullptr)
    {
        probe->order->push_back(probe->id);
    }
    if (probe->throw_always || (probe->throw_on_call != 0 && probe->calls == probe->throw_on_call))
    {
        throw std::runtime_error("ref handler threw");
    }
    return IngressVerdict{probe->decision, probe->result};
}

[[nodiscard]] IngressHandlerRef ProbeRef(RefProbe* probe)
{
    return IngressHandlerRef{probe, &RefProbeCallback};
}

[[nodiscard]] IngressVerdict RefNoopCallback(void*, const IngressEvent&)
{
    return IngressVerdict{};
}

[[nodiscard]] IngressVerdict RefThrowingCallback(void*, const IngressEvent&)
{
    throw std::runtime_error("throwing ref observer");
}

struct RefReentrantProbe
{
    RefReentrantProbe(EngineIngress* ingress_, HookToken token_, IngressCapability capability_)
        : ingress(ingress_), token(token_), capability(capability_)
    {
    }

    EngineIngress* ingress;
    HookToken token;
    IngressCapability capability;
    int calls = 0;
    bool subscribe_conflict = false;
    bool unsubscribe_conflict = false;
    bool emit_conflict = false;
    bool post_conflict = false;
    bool drain_conflict = false;
    bool read_only_ok = false;
};

[[nodiscard]] IngressVerdict RefReentrantCallback(void* context, const IngressEvent& event)
{
    auto* probe = static_cast<RefReentrantProbe*>(context);
    ++probe->calls;
    const Result<IngressSubscription> subscribe = probe->ingress->Subscribe(
        probe->token, probe->capability, IngressHandlerRef{nullptr, &RefNoopCallback});
    probe->subscribe_conflict = !subscribe && subscribe.error().kind == ErrorKind::Conflict &&
                                subscribe.error().message ==
                                    "ingress runtime is dispatching; reentrant Subscribe rejected";
    const Result<void> unsubscribe = probe->ingress->Unsubscribe(probe->token, nullptr);
    probe->unsubscribe_conflict = !unsubscribe && unsubscribe.error().kind == ErrorKind::Conflict;
    const Result<IngressVerdict> emit = probe->ingress->EmitEvent(event);
    probe->emit_conflict = !emit && emit.error().kind == ErrorKind::Conflict;
    const Result<void> post = probe->ingress->PostEvent(event);
    probe->post_conflict = !post && post.error().kind == ErrorKind::Conflict;
    const Result<IngressDispatchReport> drain = probe->ingress->DrainSafePoint();
    probe->drain_conflict = !drain && drain.error().kind == ErrorKind::Conflict;
    probe->read_only_ok = probe->ingress->IsActive(probe->token);
    return IngressVerdict{};
}

struct SimpleCountingHandler final : IngressHandler
{
    IngressDecision decision = IngressDecision::Ignore;
    std::uint64_t result = 0;
    int calls = 0;

    IngressVerdict OnEvent(const IngressEvent&) override
    {
        ++calls;
        return IngressVerdict{decision, result};
    }
};

void TestHandlerRefSubscriptions()
{
    FakeRig rig = MakeSingleRig({
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::SoundEmit, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
    });
    const std::array<IngressCapability, 1> damage_caps{Cap(event_kinds::Damage, Intercept, true)};
    const std::array<IngressCapability, 1> sound_caps{Cap(event_kinds::SoundEmit, Observe, true)};
    const std::array<IngressCapability, 1> game_caps{Cap(event_kinds::GameFrame, Observe, false)};
    const Result<HookToken> t_damage =
        InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), damage_caps));
    const Result<HookToken> t_sound =
        InstallRaw(*rig.runtime, MakeInstall(Point(2), Session(1), sound_caps));
    const Result<HookToken> t_game =
        InstallRaw(*rig.runtime, MakeInstall(Point(3), Session(1), game_caps));
    CHECK_OK(t_damage);
    CHECK_OK(t_sound);
    CHECK_OK(t_game);
    if (!t_damage || !t_sound || !t_game)
    {
        return;
    }

    // Intercept fold across legacy and handler-reference entries in
    // registration order: Ignore -> Override -> Override -> Supercede.
    const IngressEvent damage_event = MakeEvent(*t_damage, event_kinds::Damage, Intercept);
    std::vector<int> ref_order;
    SimpleCountingHandler h0;
    h0.decision = IngressDecision::Override;
    h0.result = 3;
    RefProbe p1;
    p1.id = 10;
    p1.order = &ref_order;
    p1.decision = IngressDecision::Ignore;
    p1.result = 111;
    SimpleCountingHandler h2;
    h2.decision = IngressDecision::Override;
    h2.result = 8;
    RefProbe p3;
    p3.id = 30;
    p3.order = &ref_order;
    p3.decision = IngressDecision::Supercede;
    p3.result = 42;
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_damage, damage_caps[0], &h0));
    auto lease1 = rig.runtime->Subscribe(*t_damage, damage_caps[0], ProbeRef(&p1));
    CHECK(lease1.has_value());
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_damage, damage_caps[0], &h2));
    auto lease3 = rig.runtime->Subscribe(*t_damage, damage_caps[0], ProbeRef(&p3));
    CHECK(lease3.has_value());
    if (!lease1 || !lease3)
    {
        return;
    }
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{4});

    Result<IngressVerdict> verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Supercede, 42}));
    }
    CHECK_EQ(h0.calls, 1);
    CHECK_EQ(p1.calls, 1);
    CHECK_EQ(h2.calls, 1);
    CHECK_EQ(p3.calls, 1);
    CHECK(ref_order == (std::vector<int>{10, 30}));

    // Last Override wins when no Supercede is returned; the later reference
    // handler now overrides the earlier legacy handler.
    p3.decision = IngressDecision::Override;
    p3.result = 9;
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 9}));
    }
    CHECK_EQ(h0.calls, 2);
    CHECK_EQ(p1.calls, 2);
    CHECK_EQ(h2.calls, 2);
    CHECK_EQ(p3.calls, 2);
    CHECK(ref_order == (std::vector<int>{10, 30, 10, 30}));

    // Invalid decision from a reference handler aborts the Intercept chain
    // with the legacy message; later handlers are not called.
    p1.decision = static_cast<IngressDecision>(77);
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_ERR(verdict, ErrorKind::Internal);
    if (!verdict)
    {
        CHECK_EQ(verdict.error().message, std::string("ingress handler returned an invalid decision"));
    }
    CHECK_EQ(p1.calls, 3);
    CHECK_EQ(h2.calls, 2);
    CHECK_EQ(p3.calls, 2);

    // Throwing reference handler -> Internal "ingress handler threw an
    // exception", chain aborted, state intact.
    p1.decision = IngressDecision::Ignore;
    p1.throw_on_call = p1.calls + 1;
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_ERR(verdict, ErrorKind::Internal);
    if (!verdict)
    {
        CHECK_EQ(verdict.error().message, std::string("ingress handler threw an exception"));
    }
    CHECK_EQ(p1.calls, 4);
    CHECK_EQ(h2.calls, 2);
    CHECK_EQ(p3.calls, 2);
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{4});
    p1.throw_on_call = 0;

    // Exact entry unbind removes only the reference subscription; the legacy
    // entries and the other reference entry keep their order.
    CHECK_OK(lease1->Unbind());
    CHECK(!lease1->Active());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{3});
    p3.decision = IngressDecision::Override;
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 9}));
    }
    CHECK_EQ(h0.calls, 5);
    CHECK_EQ(p1.calls, 4);
    CHECK_EQ(h2.calls, 3);
    CHECK_EQ(p3.calls, 3);

    // Raw aggregate Unsubscribe(token, legacy_handler) matches legacy
    // registrations only and leaves handler-reference entries intact.
    CHECK_OK(rig.runtime->Unsubscribe(*t_damage, &h0));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{2});
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 9}));
    }
    CHECK_EQ(h0.calls, 5);
    CHECK_EQ(h2.calls, 4);
    CHECK_EQ(p3.calls, 4);
    CHECK(lease3->Active());
    CHECK_OK(lease3->Unbind());
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 8}));
    }
    CHECK_EQ(h2.calls, 5);
    CHECK_EQ(p3.calls, 4);
    CHECK_OK(rig.runtime->Unsubscribe(*t_damage, &h2));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{0});
    verdict = rig.runtime->EmitEvent(damage_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Ignore, 0}));
    }

    // Additive overload validation / error parity.
    const Result<IngressSubscription> null_callback =
        rig.runtime->Subscribe(*t_damage, damage_caps[0], IngressHandlerRef{});
    CHECK(!null_callback.has_value());
    if (!null_callback)
    {
        CHECK(null_callback.error().kind == ErrorKind::InvalidArgument);
        CHECK_EQ(null_callback.error().message, std::string("subscribe requires a handler"));
    }
    const IngressCapability malformed_cap{EventKind::Valid(1), static_cast<IngressMode>(9), true};
    const Result<IngressSubscription> malformed =
        rig.runtime->Subscribe(*t_damage, malformed_cap, IngressHandlerRef{nullptr, &RefNoopCallback});
    CHECK(!malformed.has_value());
    if (!malformed)
    {
        CHECK(malformed.error().kind == ErrorKind::InvalidArgument);
        CHECK_EQ(malformed.error().message, std::string("subscribe requires a well-formed capability"));
    }
    const IngressCapability wrong_cap = Cap(event_kinds::Damage, Observe, false);
    const Result<IngressSubscription> wrong =
        rig.runtime->Subscribe(*t_damage, wrong_cap, IngressHandlerRef{nullptr, &RefNoopCallback});
    CHECK(!wrong.has_value());
    if (!wrong)
    {
        CHECK(wrong.error().kind == ErrorKind::NotFound);
        CHECK_EQ(wrong.error().message, std::string("capability is not installed for this hook token"));
    }
    // The legacy overload is still selected for IngressHandler* and still
    // rejects a null handler first, exactly as before.
    CHECK_ERR(rig.runtime->Subscribe(*t_damage, damage_caps[0], nullptr), ErrorKind::InvalidArgument);

    // Reentrant mutating calls from a handler-reference callback are rejected
    // with Conflict, including the additive Subscribe overload; read-only
    // queries still work.
    RefReentrantProbe reentrant{rig.runtime.get(), *t_damage, damage_caps[0]};
    auto reentrant_lease = rig.runtime->Subscribe(
        *t_damage, damage_caps[0], IngressHandlerRef{&reentrant, &RefReentrantCallback});
    CHECK(reentrant_lease.has_value());
    if (reentrant_lease)
    {
        verdict = rig.runtime->EmitEvent(damage_event);
        CHECK_OK(verdict);
        CHECK_EQ(reentrant.calls, 1);
        CHECK(reentrant.subscribe_conflict);
        CHECK(reentrant.unsubscribe_conflict);
        CHECK(reentrant.emit_conflict);
        CHECK(reentrant.post_conflict);
        CHECK(reentrant.drain_conflict);
        CHECK(reentrant.read_only_ok);
        CHECK_EQ(rig.runtime->SubscriberCount(Point(1)), std::size_t{1});
        CHECK_OK(reentrant_lease->Unbind());
    }

    // Synchronous Observe: verdicts are ignored, all reference/legacy
    // handlers run inline, a throwing reference handler makes the call return
    // Internal after notifying every handler.
    const IngressEvent sound_event = MakeEvent(*t_sound, event_kinds::SoundEmit, Observe);
    std::vector<int> observe_order;
    SimpleCountingHandler obs_legacy;
    obs_legacy.decision = IngressDecision::Override;
    obs_legacy.result = 7;
    RefProbe p4;
    p4.id = 40;
    p4.order = &observe_order;
    p4.decision = IngressDecision::Supercede;
    p4.result = 88;
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_sound, sound_caps[0], &obs_legacy));
    auto lease4 = rig.runtime->Subscribe(*t_sound, sound_caps[0], ProbeRef(&p4));
    CHECK(lease4.has_value());
    if (!lease4)
    {
        return;
    }
    verdict = rig.runtime->EmitEvent(sound_event);
    CHECK_OK(verdict);
    if (verdict)
    {
        CHECK(*verdict == (IngressVerdict{IngressDecision::Ignore, 0}));
    }
    CHECK_EQ(obs_legacy.calls, 1);
    CHECK_EQ(p4.calls, 1);
    CHECK(observe_order == (std::vector<int>{40}));
    p4.throw_always = true;
    verdict = rig.runtime->EmitEvent(sound_event);
    CHECK_ERR(verdict, ErrorKind::Internal);
    if (!verdict)
    {
        CHECK_EQ(verdict.error().message, std::string("ingress observer threw an exception"));
    }
    CHECK_EQ(obs_legacy.calls, 2);
    CHECK_EQ(p4.calls, 2);
    p4.throw_always = false;
    CHECK_OK(lease4->Unbind());
    CHECK_OK(rig.runtime->Unsubscribe(*t_sound, &obs_legacy));

    // Deferred Observe through the ring queue: throwing reference handler is
    // counted per invocation, other handlers still run, and the cached
    // (slot, group) fast path dispatches reference handlers.
    RefProbe p5;
    p5.id = 50;
    p5.order = &observe_order;
    p5.decision = IngressDecision::Override;
    p5.result = 5;
    auto lease5 = rig.runtime->Subscribe(*t_game, game_caps[0], ProbeRef(&p5));
    CHECK(lease5.has_value());
    if (!lease5)
    {
        return;
    }
    auto lease6 = rig.runtime->Subscribe(
        *t_game, game_caps[0], IngressHandlerRef{nullptr, &RefThrowingCallback});
    CHECK(lease6.has_value());
    if (!lease6)
    {
        return;
    }
    SimpleCountingHandler good_legacy;
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_game, game_caps[0], &good_legacy));
    IngressEvent game_event = MakeEvent(*t_game, event_kinds::GameFrame, Observe);
    game_event.sequence = 1;
    CHECK_OK(rig.runtime->PostEvent(game_event));
    game_event.sequence = 2;
    CHECK_OK(rig.runtime->PostEvent(game_event));
    const Result<IngressDispatchReport> drain_report = rig.runtime->DrainSafePoint();
    CHECK_OK(drain_report);
    if (drain_report)
    {
        CHECK_EQ(drain_report->processed, std::size_t{2});
        CHECK_EQ(drain_report->dispatched, std::size_t{2});
        CHECK_EQ(drain_report->dropped_stale, std::size_t{0});
        CHECK_EQ(drain_report->dropped_invalid, std::size_t{0});
        CHECK_EQ(drain_report->handler_failures, std::size_t{2});
    }
    CHECK_EQ(p5.calls, 2);
    CHECK_EQ(good_legacy.calls, 2);
    // Reference-only subscription with no legacy entry in the group.
    CHECK_OK(lease6->Unbind());
    game_event.sequence = 3;
    CHECK_OK(rig.runtime->PostEvent(game_event));
    const Result<IngressDispatchReport> clean_report = rig.runtime->DrainSafePoint();
    CHECK_OK(clean_report);
    if (clean_report)
    {
        CHECK_EQ(clean_report->processed, std::size_t{1});
        CHECK_EQ(clean_report->dispatched, std::size_t{1});
        CHECK_EQ(clean_report->handler_failures, std::size_t{0});
    }
    CHECK_EQ(p5.calls, 3);
    CHECK_EQ(good_legacy.calls, 3);
    CHECK_OK(lease5->Unbind());
    CHECK_OK(rig.runtime->Unsubscribe(*t_game, &good_legacy));
    CHECK_EQ(rig.runtime->SubscriberCount(Point(3)), std::size_t{0});
}

// ---------------------------------------------------------------------------
// Fixed ring queue, cached resolution and stale classification
// ---------------------------------------------------------------------------

void TestQueueCacheAndStaleness()
{
    IngressRuntimeConfig config;
    config.queue_capacity = 4;
    FakeRig rig = MakeSingleRig({
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::SoundEmit, Observe, true),
    }, config);
    const std::array<IngressCapability, 1> game_caps{Cap(event_kinds::GameFrame, Observe, false)};
    const std::array<IngressCapability, 2> two_caps{
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::SoundEmit, Observe, true),
    };
    SimpleCountingHandler handler;
    CHECK_EQ(rig.runtime->QueueCapacity(), std::size_t{4});
    const Result<HookToken> t_a = InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), game_caps));
    CHECK_OK(t_a);
    if (!t_a)
    {
        return;
    }
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_a, game_caps[0], &handler));

    IngressEvent event = MakeEvent(*t_a, event_kinds::GameFrame, Observe);
    event.sequence = 1;
    CHECK_OK(rig.runtime->PostEvent(event));
    event.sequence = 2;
    CHECK_OK(rig.runtime->PostEvent(event));
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});

    // Rejected PostEvent calls leave depth and cached entries untouched.
    event.token = ForgedZeroToken();
    CHECK_ERR(rig.runtime->PostEvent(event), ErrorKind::InvalidArgument);
    event.token = *t_a;
    event.mode = Intercept; // GameFrame has only an Observe capability.
    CHECK_ERR(rig.runtime->PostEvent(event), ErrorKind::Permission);
    event.mode = Observe;
    event.arg_count = kIngressMaxArgs + 1;
    CHECK_ERR(rig.runtime->PostEvent(event), ErrorKind::InvalidArgument);
    event.arg_count = 0;
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});

    // Uninstall withdraws the hot slot without scanning the queue; queued
    // events stay put (stale until drained) and new posts for the old token
    // fail with NotFound.
    CHECK_OK(rig.runtime->Uninstall(*t_a));
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});
    event.token = *t_a;
    event.sequence = 99;
    CHECK_ERR(rig.runtime->PostEvent(event), ErrorKind::NotFound);
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{2});

    // Reinstall at the same point (same point index slot / group slot is
    // reused): the cached token no longer matches, so the fallback full
    // validation classifies both queued events as stale.
    const Result<HookToken> t_b = InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), game_caps));
    CHECK_OK(t_b);
    if (!t_b)
    {
        return;
    }
    CHECK(t_b->install.value() > t_a->install.value());
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_b, game_caps[0], &handler));
    event.token = *t_b;
    event.sequence = 3;
    CHECK_OK(rig.runtime->PostEvent(event));
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{3});
    const Result<IngressDispatchReport> partial = rig.runtime->DrainSafePoint(2);
    CHECK_OK(partial);
    if (partial)
    {
        CHECK_EQ(partial->processed, std::size_t{2});
        CHECK_EQ(partial->dispatched, std::size_t{0});
        CHECK_EQ(partial->dropped_stale, std::size_t{2});
        CHECK_EQ(partial->dropped_invalid, std::size_t{0});
        CHECK_EQ(partial->handler_failures, std::size_t{0});
    }
    CHECK_EQ(handler.calls, 0);
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{1});
    const Result<IngressDispatchReport> last = rig.runtime->DrainSafePoint(1);
    CHECK_OK(last);
    if (last)
    {
        CHECK_EQ(last->processed, std::size_t{1});
        CHECK_EQ(last->dispatched, std::size_t{1});
        CHECK_EQ(last->dropped_stale, std::size_t{0});
        CHECK_EQ(last->handler_failures, std::size_t{0});
    }
    CHECK_EQ(handler.calls, 1);

    // Cached fast path: one-by-one drain dispatches in FIFO order.
    event.sequence = 4;
    CHECK_OK(rig.runtime->PostEvent(event));
    event.sequence = 5;
    CHECK_OK(rig.runtime->PostEvent(event));
    const Result<IngressDispatchReport> fifo = rig.runtime->DrainSafePoint(1);
    CHECK_OK(fifo);
    if (fifo)
    {
        CHECK_EQ(fifo->processed, std::size_t{1});
        CHECK_EQ(fifo->dispatched, std::size_t{1});
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{1});
    CHECK_EQ(handler.calls, 2);
    const Result<IngressDispatchReport> fifo2 = rig.runtime->DrainSafePoint();
    CHECK_OK(fifo2);
    if (fifo2)
    {
        CHECK_EQ(fifo2->processed, std::size_t{1});
        CHECK_EQ(fifo2->dispatched, std::size_t{1});
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(handler.calls, 3);

    // Full ring: capacity fixed, no eviction, existing capacity message.
    for (std::uint64_t seq = 6; seq < 10; ++seq)
    {
        event.sequence = seq;
        CHECK_OK(rig.runtime->PostEvent(event));
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{4});
    event.sequence = 10;
    const Result<void> full = rig.runtime->PostEvent(event);
    CHECK_ERR(full, ErrorKind::Conflict);
    if (!full)
    {
        CHECK_EQ(full.error().message, std::string("ingress queue full (capacity=4)"));
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{4});
    const Result<IngressDispatchReport> zero = rig.runtime->DrainSafePoint(0);
    CHECK_OK(zero);
    if (zero)
    {
        CHECK(*zero == IngressDispatchReport{});
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{4});
    const Result<IngressDispatchReport> all = rig.runtime->DrainSafePoint();
    CHECK_OK(all);
    if (all)
    {
        CHECK_EQ(all->processed, std::size_t{4});
        CHECK_EQ(all->dispatched, std::size_t{4});
    }
    CHECK_EQ(handler.calls, 7);

    // Provider teardown failure quarantines the hook; a queued event for the
    // quarantined token is classified stale at drain time.
    event.sequence = 11;
    CHECK_OK(rig.runtime->PostEvent(event));
    rig.state->uninstall_fail_at_call = rig.state->uninstall_calls + 1;
    const Result<void> failed_uninstall = rig.runtime->Uninstall(*t_b);
    CHECK_ERR(failed_uninstall, ErrorKind::Io);
    CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Quarantined);
    CHECK(rig.runtime->FaultedToken(Point(1)) == *t_b);
    event.sequence = 12;
    CHECK_ERR(rig.runtime->PostEvent(event), ErrorKind::NotFound);
    const Result<IngressDispatchReport> stale = rig.runtime->DrainSafePoint();
    CHECK_OK(stale);
    if (stale)
    {
        CHECK_EQ(stale->processed, std::size_t{1});
        CHECK_EQ(stale->dispatched, std::size_t{0});
        CHECK_EQ(stale->dropped_stale, std::size_t{1});
        CHECK_EQ(stale->dropped_invalid, std::size_t{0});
    }
    CHECK_EQ(handler.calls, 7);
    // Retrying Uninstall(faulted_token) tears the quarantined record down.
    CHECK_OK(rig.runtime->Uninstall(*t_b));
    CHECK_EQ(rig.runtime->HookStateOf(Point(1)), HookPointState::Idle);
    CHECK(!rig.runtime->FaultedToken(Point(1)).has_value());

    // Cycle install / queue / uninstall several times, then reinstall and
    // drain: cached slot indices have been reused, but only the event queued
    // under the current token is dispatched; the older ones are stale.
    Result<HookToken> current = InstallRaw(*rig.runtime, MakeInstall(Point(2), Session(1), game_caps));
    CHECK_OK(current);
    if (!current)
    {
        return;
    }
    for (std::uint64_t round = 0; round < 3; ++round)
    {
        CHECK_OK(SubscribeRaw(*rig.runtime, *current, game_caps[0], &handler));
        event.token = *current;
        event.sequence = 20 + round;
        CHECK_OK(rig.runtime->PostEvent(event));
        CHECK_OK(rig.runtime->Uninstall(*current));
        current = InstallRaw(*rig.runtime, MakeInstall(Point(2), Session(1), game_caps));
        CHECK_OK(current);
        if (!current)
        {
            return;
        }
    }
    // The loop left three queued events; only the last install has no event,
    // so all three are stale. Queue one event under the final token.
    event.token = *current;
    event.sequence = 30;
    CHECK_OK(rig.runtime->PostEvent(event));
    const Result<IngressDispatchReport> reuse_report = rig.runtime->DrainSafePoint();
    CHECK_OK(reuse_report);
    if (reuse_report)
    {
        CHECK_EQ(reuse_report->processed, std::size_t{4});
        CHECK_EQ(reuse_report->dispatched, std::size_t{1});
        CHECK_EQ(reuse_report->dropped_stale, std::size_t{3});
        CHECK_EQ(reuse_report->dropped_invalid, std::size_t{0});
    }
    CHECK_EQ(handler.calls, 7);
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});

    // Multi-capability install (group index path instead of the single-group
    // fast path): each group keeps its own handler list and cached dispatch.
    CHECK_OK(rig.runtime->Uninstall(*current));
    const Result<HookToken> t_multi = InstallRaw(*rig.runtime, MakeInstall(Point(3), Session(2), two_caps));
    CHECK_OK(t_multi);
    if (!t_multi)
    {
        return;
    }
    CHECK_OK(SubscribeRaw(*rig.runtime, *t_multi, two_caps[1], &handler));
    IngressEvent game = MakeEvent(*t_multi, event_kinds::GameFrame, Observe);
    game.sequence = 40;
    IngressEvent sound = MakeEvent(*t_multi, event_kinds::SoundEmit, Observe);
    sound.sequence = 41;
    CHECK_OK(rig.runtime->PostEvent(game));
    CHECK_OK(rig.runtime->PostEvent(sound));
    const Result<IngressDispatchReport> multi = rig.runtime->DrainSafePoint();
    CHECK_OK(multi);
    if (multi)
    {
        CHECK_EQ(multi->processed, std::size_t{2});
        CHECK_EQ(multi->dispatched, std::size_t{2});
        CHECK_EQ(multi->dropped_stale, std::size_t{0});
        CHECK_EQ(multi->dropped_invalid, std::size_t{0});
    }
    CHECK_EQ(handler.calls, 8); // only the SoundEmit subscription fires
}

// ---------------------------------------------------------------------------
// Hot table growth, slot/group reuse and churn
// ---------------------------------------------------------------------------

void TestHotTableGrowthAndChurn()
{
    FakeRig rig = MakeSingleRig({
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::SoundEmit, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
    });
    const IngressCapability damage = Cap(event_kinds::Damage, Intercept, true);
    const IngressCapability sound = Cap(event_kinds::SoundEmit, Observe, true);
    const IngressCapability game = Cap(event_kinds::GameFrame, Observe, false);
    constexpr std::size_t kPoints = 40;

    struct SlotState
    {
        std::optional<HookToken> token;
        std::unique_ptr<SimpleCountingHandler> handler;
    };
    std::vector<SlotState> slots(kPoints + 1);

    // 40 simultaneous installs force multiple point-index growth/rehash
    // steps; every third install carries three capabilities (group index),
    // the others exercise the single-group fast path.
    for (std::size_t i = 1; i <= kPoints; ++i)
    {
        std::vector<IngressCapability> caps;
        if (i % 3 == 0)
        {
            caps = {damage, sound, game};
        }
        else if (i % 3 == 1)
        {
            caps = {damage};
        }
        else
        {
            caps = {game};
        }
        const Result<HookToken> token =
            InstallRaw(*rig.runtime, MakeInstall(Point(static_cast<std::uint32_t>(i)), Session(1), caps));
        CHECK_OK(token);
        if (!token)
        {
            return;
        }
        slots[i].token = *token;
        slots[i].handler = std::make_unique<SimpleCountingHandler>();
        slots[i].handler->decision = IngressDecision::Override;
        slots[i].handler->result = i;
        const IngressCapability subscribe_cap = (i % 3 == 2) ? game : damage;
        CHECK_OK(SubscribeRaw(*rig.runtime, *token, subscribe_cap, slots[i].handler.get()));
    }
    for (std::size_t i = 1; i <= kPoints; ++i)
    {
        const HookToken& token = *slots[i].token;
        if (i % 3 == 2)
        {
            IngressEvent event = MakeEvent(token, event_kinds::GameFrame, Observe);
            event.sequence = i;
            CHECK_OK(rig.runtime->PostEvent(event));
            continue;
        }
        const IngressEvent event = MakeEvent(token, event_kinds::Damage, Intercept);
        const Result<IngressVerdict> verdict = rig.runtime->EmitEvent(event);
        CHECK_OK(verdict);
        if (verdict)
        {
            CHECK(*verdict == (IngressVerdict{IngressDecision::Override, i}));
        }
        if (i % 3 == 0)
        {
            // Unrelated capability group on the same install is not invoked.
            const Result<IngressVerdict> sound_verdict =
                rig.runtime->EmitEvent(MakeEvent(token, event_kinds::SoundEmit, Observe));
            CHECK_OK(sound_verdict);
            if (sound_verdict)
            {
                CHECK(*sound_verdict == (IngressVerdict{IngressDecision::Ignore, 0}));
            }
        }
    }
    const Result<IngressDispatchReport> async = rig.runtime->DrainSafePoint();
    CHECK_OK(async);
    if (async)
    {
        CHECK_EQ(async->dispatched, kPoints / 3);
    }
    for (std::size_t i = 1; i <= kPoints; ++i)
    {
        if (i % 3 == 2)
        {
            CHECK_EQ(slots[i].handler->calls, 1);
        }
        else if (i % 3 == 1 || i % 3 == 0)
        {
            // damage handler is subscribed for i%3==1 and i%3==0; the
            // i%3==2 points subscribe their handler to game instead.
            CHECK_EQ(slots[i].handler->calls, 1);
        }
    }
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});

    // Uninstall half of the points (freeing slots/groups), verify the rest is
    // untouched, then reinstall the evens with new tokens and check old
    // tokens no longer dispatch.
    for (std::size_t i = 2; i <= kPoints; i += 2)
    {
        CHECK_OK(rig.runtime->Uninstall(*slots[i].token));
        slots[i].token.reset();
        slots[i].handler.reset();
    }
    std::size_t pending_async = 0;
    for (std::size_t i = 1; i <= kPoints; i += 2)
    {
        if (i % 3 == 2)
        {
            IngressEvent event = MakeEvent(*slots[i].token, event_kinds::GameFrame, Observe);
            event.sequence = 500 + i;
            CHECK_OK(rig.runtime->PostEvent(event));
            ++pending_async;
            continue;
        }
        const IngressEvent event = MakeEvent(*slots[i].token, event_kinds::Damage, Intercept);
        const Result<IngressVerdict> verdict = rig.runtime->EmitEvent(event);
        CHECK_OK(verdict);
        if (verdict)
        {
            CHECK(*verdict == (IngressVerdict{IngressDecision::Override, i}));
        }
    }
    if (pending_async > 0)
    {
        const Result<IngressDispatchReport> drained = rig.runtime->DrainSafePoint();
        CHECK_OK(drained);
        if (drained)
        {
            CHECK_EQ(drained->processed, pending_async);
            CHECK_EQ(drained->dispatched, pending_async);
            CHECK_EQ(drained->dropped_stale, std::size_t{0});
        }
    }
    for (std::size_t i = 2; i <= kPoints; i += 2)
    {
        const std::array<IngressCapability, 1> caps{damage};
        const Result<HookToken> token =
            InstallRaw(*rig.runtime, MakeInstall(Point(static_cast<std::uint32_t>(i)), Session(2), caps));
        CHECK_OK(token);
        if (!token)
        {
            return;
        }
        slots[i].token = *token;
        slots[i].handler = std::make_unique<SimpleCountingHandler>();
        slots[i].handler->decision = IngressDecision::Override;
        slots[i].handler->result = 100 + i;
        CHECK_OK(SubscribeRaw(*rig.runtime, *token, damage, slots[i].handler.get()));
        const Result<IngressVerdict> verdict =
            rig.runtime->EmitEvent(MakeEvent(*token, event_kinds::Damage, Intercept));
        CHECK_OK(verdict);
        if (verdict)
        {
            CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 100 + i}));
        }
    }
    // Old points on i%3==2 (uninstalled subset) reject stale tokens.
    {
        const HookToken stale{Point(2), Session(1), InstallGeneration::Valid(1)};
        CHECK_ERR(rig.runtime->EmitEvent(MakeEvent(stale, event_kinds::Damage, Intercept)),
                  ErrorKind::NotFound);
    }

    // Churn: repeated install/dispatch/uninstall on a small point set, with
    // slot/group index tombstones and free-list reuse.
    SimpleCountingHandler churn_handler;
    churn_handler.decision = IngressDecision::Override;
    churn_handler.result = 5;
    int expected_churn_calls = 0;
    std::vector<std::optional<HookToken>> churn_tokens(24);
    for (int i = 0; i < 120; ++i)
    {
        const std::size_t index = static_cast<std::size_t>(i % 23) + 1;
        if (churn_tokens[index].has_value())
        {
            CHECK_OK(rig.runtime->Uninstall(*churn_tokens[index]));
            churn_tokens[index].reset();
        }
        const IngressCapability cap = (i % 2 == 0) ? damage : sound;
        const std::array<IngressCapability, 1> caps{cap};
        const Result<HookToken> token =
            InstallRaw(*rig.runtime,
                       MakeInstall(Point(static_cast<std::uint32_t>(100 + index)), Session(3), caps));
        CHECK_OK(token);
        if (!token)
        {
            return;
        }
        churn_tokens[index] = *token;
        CHECK_OK(SubscribeRaw(*rig.runtime, *token, cap, &churn_handler));
        const Result<IngressVerdict> verdict =
            rig.runtime->EmitEvent(MakeEvent(*token, cap.event_kind, cap.mode));
        CHECK_OK(verdict);
        ++expected_churn_calls;
        if (verdict && cap.mode == Intercept)
        {
            CHECK(*verdict == (IngressVerdict{IngressDecision::Override, 5}));
        }
    }
    CHECK_EQ(churn_handler.calls, expected_churn_calls);
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});
}

// ---------------------------------------------------------------------------
// Successful hot dispatch performs zero heap allocations
// ---------------------------------------------------------------------------

void TestHotDispatchZeroAllocation()
{
    IngressRuntimeConfig config;
    config.queue_capacity = 8;
    FakeRig rig = MakeSingleRig({
        Cap(event_kinds::Damage, Intercept, true),
        Cap(event_kinds::SoundEmit, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
    }, config);
    const IngressCapability damage = Cap(event_kinds::Damage, Intercept, true);
    const IngressCapability sound = Cap(event_kinds::SoundEmit, Observe, true);
    const IngressCapability game = Cap(event_kinds::GameFrame, Observe, false);
    const std::array<IngressCapability, 3> caps{damage, sound, game};
    const Result<HookToken> token =
        InstallRaw(*rig.runtime, MakeInstall(Point(1), Session(1), caps));
    CHECK_OK(token);
    if (!token)
    {
        return;
    }
    SimpleCountingHandler intercept_handler;
    intercept_handler.decision = IngressDecision::Override;
    intercept_handler.result = 5;
    CHECK_OK(SubscribeRaw(*rig.runtime, *token, damage, &intercept_handler));
    RefProbe inline_observer;
    inline_observer.id = 1;
    inline_observer.decision = IngressDecision::Supercede; // ignored for Observe
    auto inline_lease = rig.runtime->Subscribe(*token, sound, ProbeRef(&inline_observer));
    CHECK(inline_lease.has_value());
    RefProbe deferred_observer;
    deferred_observer.id = 2;
    auto deferred_lease = rig.runtime->Subscribe(*token, game, ProbeRef(&deferred_observer));
    CHECK(deferred_lease.has_value());
    if (!inline_lease || !deferred_lease)
    {
        return;
    }

    IngressEvent intercept_event = MakeEvent(*token, event_kinds::Damage, Intercept);
    IngressEvent inline_event = MakeEvent(*token, event_kinds::SoundEmit, Observe);
    IngressEvent deferred_event = MakeEvent(*token, event_kinds::GameFrame, Observe);
    std::uint64_t expected_intercept_calls = 0;
    std::uint64_t expected_inline_calls = 0;
    std::uint64_t expected_deferred_calls = 0;

    // Warm up every path once outside the counted scope.
    {
        intercept_event.sequence = 1;
        CHECK_OK(rig.runtime->EmitEvent(intercept_event));
        inline_event.sequence = 2;
        CHECK_OK(rig.runtime->EmitEvent(inline_event));
        deferred_event.sequence = 3;
        CHECK_OK(rig.runtime->PostEvent(deferred_event));
        const Result<IngressDispatchReport> drained = rig.runtime->DrainSafePoint();
        CHECK_OK(drained);
        expected_intercept_calls = 1;
        expected_inline_calls = 1;
        expected_deferred_calls = 1;
    }

    constexpr std::uint64_t kRounds = 64;
    std::uint64_t alloc_count = 0;
    std::uint64_t alloc_bytes = 0;
    std::uint64_t sink = 0;
    ingress_alloc_probe::Begin();
    for (std::uint64_t round = 0; round < kRounds; ++round)
    {
        intercept_event.sequence = 100 + round * 3;
        const Result<IngressVerdict> intercept = rig.runtime->EmitEvent(intercept_event);
        sink += intercept ? intercept->result : 0;
        ++expected_intercept_calls;

        inline_event.sequence = 101 + round * 3;
        const Result<IngressVerdict> inline_result = rig.runtime->EmitEvent(inline_event);
        sink += inline_result ? inline_result->result : 0;
        ++expected_inline_calls;

        deferred_event.sequence = 102 + round * 3;
        const Result<void> posted = rig.runtime->PostEvent(deferred_event);
        sink += posted ? 1U : 0U;
        const Result<IngressDispatchReport> drained = rig.runtime->DrainSafePoint();
        sink += drained ? drained->dispatched : 0U;
        ++expected_deferred_calls;
    }
    ingress_alloc_probe::End(alloc_count, alloc_bytes);
    (void)sink;
    CHECK_EQ(alloc_count, std::uint64_t{0});
    CHECK_EQ(alloc_bytes, std::uint64_t{0});
    CHECK_EQ(intercept_handler.calls, static_cast<int>(expected_intercept_calls));
    CHECK_EQ(inline_observer.calls, static_cast<int>(expected_inline_calls));
    CHECK_EQ(deferred_observer.calls, static_cast<int>(expected_deferred_calls));
    CHECK_EQ(rig.runtime->QueueDepth(), std::size_t{0});
}

// ---------------------------------------------------------------------------
// Differential test against a reference model of the legacy
// scan-based dispatch / queue semantics (independent of the hot tables)
// ---------------------------------------------------------------------------

template <typename T>
void CheckSameResult(const char* file, int line, int step, const Result<T>& actual,
                     const Result<T>& expected)
{
    ++g_checks;
    bool same = actual.has_value() == expected.has_value();
    if (same)
    {
        if (actual.has_value())
        {
            if constexpr (!std::is_void_v<T>)
            {
                same = *actual == *expected;
            }
        }
        else
        {
            same = actual.error().kind == expected.error().kind &&
                   actual.error().message == expected.error().message;
        }
    }
    if (!same)
    {
        ++g_failures;
        std::cerr << "FAIL " << file << ':' << line << " (step " << step << "): result mismatch";
        if (actual.has_value())
        {
            std::cerr << " actual=ok";
        }
        else
        {
            std::cerr << " actual=error(" << static_cast<int>(actual.error().kind) << ",\""
                      << actual.error().message << "\")";
        }
        if (expected.has_value())
        {
            std::cerr << " expected=ok";
        }
        else
        {
            std::cerr << " expected=error(" << static_cast<int>(expected.error().kind) << ",\""
                      << expected.error().message << "\")";
        }
        std::cerr << '\n';
    }
}

struct DiffSubscription
{
    IngressCapability capability;
    std::uint64_t serial = 0;
    IngressHandler* legacy = nullptr;
    IngressHandlerRef ref{};
};

struct DiffInstall
{
    explicit DiffInstall(HookToken token_) noexcept : token(token_) {}

    HookToken token;
    std::vector<IngressCapability> capabilities;
    // std::list keeps iterators/references to non-erased entries valid, which
    // matches the reference model's "erase this entry only" operations.
    std::list<DiffSubscription> subscriptions;
    bool active = false;
};

struct DiffModel
{
    std::map<HookPointId, DiffInstall> hooks;
    std::deque<IngressEvent> queue;
    std::uint64_t next_serial = 0;
};

[[nodiscard]] bool DiffWellFormedMode(IngressMode mode) noexcept
{
    return mode == IngressMode::Observe || mode == IngressMode::Intercept;
}

[[nodiscard]] bool DiffWellFormedEvent(const IngressEvent& event) noexcept
{
    return event.token.point.value() != 0 && event.token.session.value() != 0 &&
           event.token.install.value() != 0 && event.kind.value() != 0 &&
           DiffWellFormedMode(event.mode) && event.arg_count <= kIngressMaxArgs &&
           event.data_size <= kIngressInlineBytes;
}

[[nodiscard]] DiffInstall* DiffFindActive(DiffModel& model, const HookToken& token)
{
    auto it = model.hooks.find(token.point);
    if (it == model.hooks.end() || !it->second.active || !(it->second.token == token))
    {
        return nullptr;
    }
    return &it->second;
}

[[nodiscard]] const IngressCapability* DiffFindCapability(const DiffInstall& installed, EventKind kind,
                                                          IngressMode mode) noexcept
{
    for (const IngressCapability& capability : installed.capabilities)
    {
        if (capability.event_kind == kind && capability.mode == mode)
        {
            return &capability;
        }
    }
    return nullptr;
}

[[nodiscard]] IngressVerdict DiffInvoke(const DiffSubscription& subscription, const IngressEvent& event)
{
    if (subscription.legacy != nullptr)
    {
        return subscription.legacy->OnEvent(event);
    }
    return subscription.ref.callback(subscription.ref.context, event);
}

[[nodiscard]] Result<IngressVerdict> DiffDispatchIntercept(DiffInstall& installed,
                                                           const IngressEvent& event)
{
    IngressVerdict folded{};
    for (const DiffSubscription& subscription : installed.subscriptions)
    {
        if (!(subscription.capability.event_kind == event.kind &&
              subscription.capability.mode == event.mode))
        {
            continue;
        }
        IngressVerdict verdict{};
        try
        {
            verdict = DiffInvoke(subscription, event);
        }
        catch (...)
        {
            return Fail(ErrorKind::Internal, "ingress handler threw an exception");
        }
        switch (verdict.decision)
        {
        case IngressDecision::Ignore:
            break;
        case IngressDecision::Override:
            folded = IngressVerdict{IngressDecision::Override, verdict.result};
            break;
        case IngressDecision::Supercede:
            return IngressVerdict{IngressDecision::Supercede, verdict.result};
        default:
            return Fail(ErrorKind::Internal, "ingress handler returned an invalid decision");
        }
    }
    return folded;
}

[[nodiscard]] Result<IngressVerdict> DiffDispatchObserve(DiffInstall& installed,
                                                         const IngressEvent& event)
{
    bool faulted = false;
    for (const DiffSubscription& subscription : installed.subscriptions)
    {
        if (!(subscription.capability.event_kind == event.kind &&
              subscription.capability.mode == event.mode))
        {
            continue;
        }
        try
        {
            (void)DiffInvoke(subscription, event);
        }
        catch (...)
        {
            faulted = true;
        }
    }
    if (faulted)
    {
        return Fail(ErrorKind::Internal, "ingress observer threw an exception");
    }
    return IngressVerdict{};
}

[[nodiscard]] Result<IngressVerdict> DiffEmit(DiffModel& model, const IngressEvent& event)
{
    if (!DiffWellFormedEvent(event))
    {
        return Fail(ErrorKind::InvalidArgument, "malformed ingress event");
    }
    DiffInstall* installed = DiffFindActive(model, event.token);
    if (installed == nullptr)
    {
        return Fail(ErrorKind::NotFound, "hook token is stale or unknown");
    }
    const IngressCapability* capability = DiffFindCapability(*installed, event.kind, event.mode);
    if (capability == nullptr)
    {
        return Fail(ErrorKind::Permission, "event kind/mode is not installed for this hook token");
    }
    if (!capability->synchronous)
    {
        return Fail(ErrorKind::Permission, "capability is asynchronous; use PostEvent");
    }
    if (event.mode == IngressMode::Intercept)
    {
        return DiffDispatchIntercept(*installed, event);
    }
    return DiffDispatchObserve(*installed, event);
}

[[nodiscard]] Result<void> DiffPost(DiffModel& model, const IngressEvent& event, std::size_t capacity)
{
    if (!DiffWellFormedEvent(event))
    {
        return Fail(ErrorKind::InvalidArgument, "malformed ingress event");
    }
    DiffInstall* installed = DiffFindActive(model, event.token);
    if (installed == nullptr)
    {
        return Fail(ErrorKind::NotFound, "hook token is stale or unknown");
    }
    const IngressCapability* capability = DiffFindCapability(*installed, event.kind, event.mode);
    if (capability == nullptr)
    {
        return Fail(ErrorKind::Permission, "event kind/mode is not installed for this hook token");
    }
    if (event.mode == IngressMode::Intercept)
    {
        return Fail(ErrorKind::Permission, "Intercept events require synchronous EmitEvent delivery");
    }
    if (model.queue.size() >= capacity)
    {
        return Fail(ErrorKind::Conflict,
                    "ingress queue full (capacity=" + std::to_string(capacity) + ")");
    }
    model.queue.push_back(event);
    return {};
}

[[nodiscard]] Result<IngressDispatchReport> DiffDrain(DiffModel& model, std::size_t max_events)
{
    IngressDispatchReport report;
    while (!model.queue.empty() && report.processed < max_events)
    {
        const IngressEvent event = model.queue.front();
        model.queue.pop_front();
        ++report.processed;
        if (!DiffWellFormedEvent(event))
        {
            ++report.dropped_invalid;
            continue;
        }
        DiffInstall* installed = DiffFindActive(model, event.token);
        if (installed == nullptr)
        {
            ++report.dropped_stale;
            continue;
        }
        const IngressCapability* capability = DiffFindCapability(*installed, event.kind, event.mode);
        if (capability == nullptr || event.mode == IngressMode::Intercept)
        {
            ++report.dropped_invalid;
            continue;
        }
        ++report.dispatched;
        for (const DiffSubscription& subscription : installed->subscriptions)
        {
            if (!(subscription.capability.event_kind == event.kind &&
                  subscription.capability.mode == event.mode))
            {
                continue;
            }
            try
            {
                (void)DiffInvoke(subscription, event);
            }
            catch (...)
            {
                ++report.handler_failures;
            }
        }
    }
    return report;
}

[[nodiscard]] IngressVerdict DiffScriptedVerdict(std::uint32_t handler_id, const IngressEvent& event,
                                                 int call_index)
{
    std::uint64_t hash = static_cast<std::uint64_t>(handler_id) * 0x9E3779B97F4A7C15ULL;
    hash ^= static_cast<std::uint64_t>(event.sequence) * 0xBF58476D1CE4E5B9ULL;
    hash ^= static_cast<std::uint64_t>(event.kind.value()) << 32U;
    hash ^= static_cast<std::uint64_t>(call_index) * 0x94D049BB133111EBULL;
    hash ^= hash >> 29U;
    switch (hash % 12U)
    {
    case 0:
        throw std::runtime_error("scripted handler threw");
    case 1:
        return IngressVerdict{static_cast<IngressDecision>(3), hash};
    case 2:
        return IngressVerdict{IngressDecision::Supercede, hash};
    case 3:
    case 4:
    case 5:
        return IngressVerdict{IngressDecision::Override, hash};
    default:
        return IngressVerdict{IngressDecision::Ignore, hash};
    }
}

class DiffLegacyHandler final : public IngressHandler
{
public:
    DiffLegacyHandler(std::uint32_t id, std::vector<std::pair<std::uint32_t, std::uint64_t>>* log) noexcept
        : id_(id), log_(log)
    {
    }

    IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++calls_;
        log_->emplace_back(id_, event.sequence);
        return DiffScriptedVerdict(id_, event, calls_);
    }

private:
    std::uint32_t id_;
    std::vector<std::pair<std::uint32_t, std::uint64_t>>* log_;
    int calls_ = 0;
};

struct DiffRefHandler
{
    std::uint32_t id = 0;
    std::vector<std::pair<std::uint32_t, std::uint64_t>>* log = nullptr;
    int calls = 0;

    [[nodiscard]] IngressVerdict Invoke(const IngressEvent& event)
    {
        ++calls;
        log->emplace_back(id, event.sequence);
        return DiffScriptedVerdict(id, event, calls);
    }
};

[[nodiscard]] IngressVerdict DiffRefCallback(void* context, const IngressEvent& event)
{
    return static_cast<DiffRefHandler*>(context)->Invoke(event);
}

void TestHotDispatchDifferential()
{
    const std::array<IngressCapability, 5> all_caps{
        Cap(EventKind::Valid(1), Intercept, true),
        Cap(EventKind::Valid(1), Observe, false),
        Cap(EventKind::Valid(2), Intercept, true),
        Cap(EventKind::Valid(2), Observe, true),
        Cap(EventKind::Valid(3), Observe, false),
    };
    IngressRuntimeConfig config;
    config.queue_capacity = 8;
    FakeRig rig = MakeSingleRig(std::vector<IngressCapability>(all_caps.begin(), all_caps.end()), config);

    constexpr std::uint32_t kHandlerCount = 6;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> real_log;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> ref_log;
    std::vector<std::unique_ptr<DiffLegacyHandler>> real_legacy;
    std::vector<std::unique_ptr<DiffLegacyHandler>> ref_legacy;
    std::vector<std::unique_ptr<DiffRefHandler>> real_ref;
    std::vector<std::unique_ptr<DiffRefHandler>> ref_ref;
    for (std::uint32_t i = 0; i < kHandlerCount; ++i)
    {
        real_legacy.push_back(std::make_unique<DiffLegacyHandler>(i, &real_log));
        ref_legacy.push_back(std::make_unique<DiffLegacyHandler>(i, &ref_log));
        real_ref.push_back(std::make_unique<DiffRefHandler>(DiffRefHandler{i, &real_log}));
        ref_ref.push_back(std::make_unique<DiffRefHandler>(DiffRefHandler{i, &ref_log}));
    }

    struct LiveLease
    {
        std::uint64_t serial = 0;
        IngressSubscription lease;
    };
    std::vector<LiveLease> leases;
    // Heap indirection keep the lifetime-safety analysis from treating
    // reference-model mutations (std::vector assignment) as invalidating the
    // model for later steps; the model is test-only reference state.
    auto model = std::make_unique<DiffModel>();
    std::vector<HookToken> history;
    std::mt19937 rng(0x5EED2026U);
    auto pick = [&rng](std::size_t count) -> std::size_t {
        return std::uniform_int_distribution<std::size_t>(0, count - 1)(rng);
    };
    std::uint64_t sequence = 0;

    auto pick_token = [&]() -> HookToken {
        const unsigned roll = rng() % 100U;
        if (!history.empty() && roll < 85U)
        {
            return history[pick(history.size())];
        }
        if (roll < 92U)
        {
            return ForgedZeroToken();
        }
        return HookToken{Point(1 + static_cast<std::uint32_t>(rng() % 3U)),
                         Session(1 + static_cast<std::uint64_t>(rng() % 2U)),
                         InstallGeneration::Valid(1 + static_cast<std::uint64_t>(rng() % 1000U))};
    };
    auto collect_active = [&model]() {
        std::vector<HookPointId> points;
        for (const auto& entry : model->hooks)
        {
            if (entry.second.active)
            {
                points.push_back(entry.first);
            }
        }
        return points;
    };
    auto make_event = [&]() -> IngressEvent {
        // Bias most events towards a currently active install and one of its
        // installed capabilities so successful dispatch, verdict folding,
        // handler exceptions and the queue fast path are exercised often;
        // the remaining events cover stale tokens, malformed envelopes,
        // missing capabilities and invalid modes.
        const std::vector<HookPointId> active = collect_active();
        const bool hit = !active.empty() && (rng() % 100U) < 65U;
        HookToken token = pick_token();
        EventKind kind = all_caps[pick(all_caps.size())].event_kind;
        IngressMode mode = all_caps[pick(all_caps.size())].mode;
        if (hit)
        {
            const DiffInstall& installed =
                model->hooks.find(active[pick(active.size())])->second;
            token = installed.token;
            const IngressCapability capability =
                installed.capabilities[pick(installed.capabilities.size())];
            kind = capability.event_kind;
            mode = (rng() % 100U) < 82U
                       ? capability.mode
                       : (capability.mode == Observe ? Intercept : Observe);
        }
        else
        {
            const IngressCapability capability = all_caps[pick(all_caps.size())];
            kind = (rng() % 100U) < 12U
                       ? EventKind::Valid(70U + static_cast<std::uint32_t>(rng() % 3U))
                       : capability.event_kind;
            mode = (rng() % 100U) < 8U ? static_cast<IngressMode>(7U) : capability.mode;
        }
        IngressEvent event{token, kind, mode};
        event.sequence = ++sequence;
        event.arg_count = (rng() % 100U) < 10U ? static_cast<std::uint32_t>(kIngressMaxArgs + 1)
                                               : static_cast<std::uint32_t>(rng() % 5U);
        event.data_size = (rng() % 100U) < 10U
                              ? static_cast<std::uint32_t>(kIngressInlineBytes + 1)
                              : static_cast<std::uint32_t>(rng() % (kIngressInlineBytes + 1));
        return event;
    };

    std::uint64_t emit_ok = 0;
    std::uint64_t post_ok = 0;
    std::uint64_t drained_events = 0;
    std::uint64_t stale_dropped = 0;
    std::uint64_t invalid_dropped = 0;
    std::uint64_t handler_faults = 0;
    std::uint64_t handler_invocations = 0;
    constexpr int kSteps = 1000;

    for (int step = 0; step < kSteps; ++step)
    {
        const std::size_t log_before = real_log.size();
        const unsigned op = rng() % 100U;
        if (op < 24U)
        {
            const IngressEvent event = make_event();
            const Result<IngressVerdict> actual = rig.runtime->EmitEvent(event);
            const Result<IngressVerdict> expected = DiffEmit(*model, event);
            CheckSameResult(__FILE__, __LINE__, step, actual, expected);
            if (actual)
            {
                ++emit_ok;
            }
        }
        else if (op < 44U)
        {
            const IngressEvent event = make_event();
            const Result<void> actual = rig.runtime->PostEvent(event);
            const Result<void> expected = DiffPost(*model, event, config.queue_capacity);
            CheckSameResult(__FILE__, __LINE__, step, actual, expected);
            if (actual)
            {
                ++post_ok;
            }
        }
        else if (op < 60U)
        {
            const std::size_t max_events = pick(6);
            const Result<IngressDispatchReport> actual = rig.runtime->DrainSafePoint(max_events);
            const Result<IngressDispatchReport> expected = DiffDrain(*model, max_events);
            CheckSameResult(__FILE__, __LINE__, step, actual, expected);
            if (actual)
            {
                drained_events += actual->processed;
                stale_dropped += actual->dropped_stale;
                invalid_dropped += actual->dropped_invalid;
                handler_faults += actual->handler_failures;
            }
        }
        else if (op < 72U)
        {
            const std::vector<HookPointId> active = collect_active();
            if (!active.empty())
            {
                const HookPointId point = active[pick(active.size())];
                DiffInstall& installed = model->hooks.find(point)->second;
                const IngressCapability capability =
                    installed.capabilities[pick(installed.capabilities.size())];
                const std::uint32_t handler_index = static_cast<std::uint32_t>(rng() % kHandlerCount);
                const bool use_ref = (rng() % 2U) == 0U;
                Result<IngressSubscription> actual =
                    use_ref ? rig.runtime->Subscribe(
                                  installed.token, capability,
                                  IngressHandlerRef{real_ref[handler_index].get(), &DiffRefCallback})
                            : rig.runtime->Subscribe(installed.token, capability,
                                                     real_legacy[handler_index].get());
                CHECK(actual.has_value());
                if (actual)
                {
                    const std::uint64_t serial = ++model->next_serial;
                    if (use_ref)
                    {
                        installed.subscriptions.push_back(DiffSubscription{
                            capability, serial, nullptr,
                            IngressHandlerRef{ref_ref[handler_index].get(), &DiffRefCallback}});
                    }
                    else
                    {
                        installed.subscriptions.push_back(DiffSubscription{
                            capability, serial, ref_legacy[handler_index].get(), IngressHandlerRef{}});
                    }
                    leases.push_back(LiveLease{serial, std::move(*actual)});
                }
            }
        }
        else if (op < 80U)
        {
            if (!leases.empty())
            {
                const std::size_t index = pick(leases.size());
                const std::uint64_t serial = leases[index].serial;
                IngressSubscription lease = std::move(leases[index].lease);
                leases.erase(leases.begin() + static_cast<std::ptrdiff_t>(index));
                CHECK_OK(lease.Unbind());
                for (auto& entry : model->hooks)
                {
                    auto& subscriptions = entry.second.subscriptions;
                    for (auto it = subscriptions.begin(); it != subscriptions.end();)
                    {
                        if (it->serial == serial)
                        {
                            it = subscriptions.erase(it);
                        }
                        else
                        {
                            ++it;
                        }
                    }
                }
            }
        }
        else if (op < 86U)
        {
                const std::vector<HookPointId> active = collect_active();
            if (!active.empty())
            {
                DiffInstall& installed = model->hooks.find(active[pick(active.size())])->second;
                const std::uint32_t handler_index = static_cast<std::uint32_t>(rng() % kHandlerCount);
                IngressHandler* real_handler = real_legacy[handler_index].get();
                IngressHandler* model_handler = ref_legacy[handler_index].get();
                const Result<void> actual = rig.runtime->Unsubscribe(installed.token, real_handler);
                bool removed = false;
                for (auto it = installed.subscriptions.begin();
                     it != installed.subscriptions.end();)
                {
                    if (it->legacy == model_handler)
                    {
                        removed = true;
                        it = installed.subscriptions.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }
                Result<void> expected;
                if (!removed)
                {
                    expected = Fail(ErrorKind::NotFound,
                                    "handler is not subscribed under this hook token");
                }
                else
                {
                    expected = {};
                }
                CheckSameResult(__FILE__, __LINE__, step, actual, expected);
            }
        }
        else if (op < 93U)
        {
            if (!history.empty())
            {
                const HookToken token = history[pick(history.size())];
                const int call_index = rig.state->uninstall_calls + 1;
                const bool fail = (rng() % 6U) == 0U;
                rig.state->uninstall_fail_at_call = fail ? call_index : 0;
                const Result<void> actual = rig.runtime->Uninstall(token);
                Result<void> expected;
                const auto found = model->hooks.find(token.point);
                if (found == model->hooks.end() || !(found->second.token == token))
                {
                    expected = Fail(ErrorKind::NotFound,
                                    "hook token is stale or does not belong to this hook point");
                }
                else
                {
                    found->second.active = false;
                    found->second.subscriptions.clear();
                    if (fail)
                    {
                        expected = Fail(ErrorKind::Io,
                                        "fake provider Uninstall failed on call " +
                                            std::to_string(call_index));
                    }
                    else
                    {
                        model->hooks.erase(found);
                        expected = {};
                    }
                }
                CheckSameResult(__FILE__, __LINE__, step, actual, expected);
                rig.state->uninstall_fail_at_call = 0;
            }
        }
        else
        {
            const HookPointId point = Point(1 + static_cast<std::uint32_t>(rng() % 3U));
            std::vector<IngressCapability> requested;
            for (const IngressCapability& capability : all_caps)
            {
                if ((rng() % 2U) == 0U)
                {
                    requested.push_back(capability);
                }
            }
            if (requested.empty())
            {
                requested.push_back(all_caps[pick(all_caps.size())]);
            }
            const SessionGeneration session = Session(1 + static_cast<std::uint64_t>(rng() % 2U));
            const Result<HookToken> actual =
                InstallRaw(*rig.runtime, MakeInstall(point, session, requested));
            const auto found = model->hooks.find(point);
            if (found != model->hooks.end())
            {
                const std::string message =
                    "hook point " + std::to_string(point.value()) +
                    (found->second.active ? " is already installed"
                                          : " has pending teardown from a failed uninstall");
                const Result<HookToken> expected = Fail(ErrorKind::Conflict, message);
                CheckSameResult(__FILE__, __LINE__, step, actual, expected);
            }
            else
            {
                CHECK(actual.has_value());
                if (actual)
                {
                    std::vector<IngressCapability> sorted = requested;
                    std::sort(sorted.begin(), sorted.end());
                    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
                    DiffInstall installed{*actual};
                    installed.active = true;
                    installed.capabilities = std::move(sorted);
                    model->hooks.emplace(point, std::move(installed));
                    history.push_back(*actual);
                }
            }
        }

        handler_invocations += real_log.size() - log_before;
        if (real_log != ref_log)
        {
            ++g_checks;
            ++g_failures;
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << " (step " << step
                      << "): handler call logs differ (real=" << real_log.size()
                      << " ref=" << ref_log.size() << ")\n";
            real_log = ref_log;
        }
        CHECK_EQ(rig.runtime->QueueDepth(), model->queue.size());
        for (const HookPointId point : {Point(1), Point(2), Point(3)})
        {
            const auto found = model->hooks.find(point);
            const bool model_active = found != model->hooks.end() && found->second.active;
            CHECK_EQ(rig.runtime->ActiveToken(point).has_value(), model_active);
            if (found == model->hooks.end())
            {
                CHECK_EQ(rig.runtime->HookStateOf(point), HookPointState::Idle);
                CHECK(!rig.runtime->FaultedToken(point).has_value());
                CHECK_EQ(rig.runtime->SubscriberCount(point), std::size_t{0});
                continue;
            }
            CHECK(rig.runtime->IsActive(found->second.token) == model_active);
            if (model_active)
            {
                CHECK(rig.runtime->ActiveToken(point) ==
                      std::optional<HookToken>{found->second.token});
                CHECK_EQ(rig.runtime->HookStateOf(point), HookPointState::Installed);
                CHECK(!rig.runtime->FaultedToken(point).has_value());
                CHECK_EQ(rig.runtime->SubscriberCount(point), found->second.subscriptions.size());
            }
            else
            {
                CHECK_EQ(rig.runtime->HookStateOf(point), HookPointState::Quarantined);
                CHECK(rig.runtime->FaultedToken(point) ==
                      std::optional<HookToken>{found->second.token});
                CHECK_EQ(rig.runtime->SubscriberCount(point), std::size_t{0});
            }
        }
    }

    CHECK(emit_ok > 20);
    CHECK(post_ok > 20);
    CHECK(drained_events > 20);
    CHECK(stale_dropped > 0);
    // A queued event always passed PostEvent's validation, and capabilities
    // cannot change while a token stays active, so the public API never feeds
    // the defensive dropped_invalid branch at drain time.
    CHECK_EQ(invalid_dropped, std::uint64_t{0});
    CHECK(handler_faults > 0);
    CHECK(handler_invocations > 100);
}

} // namespace

int main()
{
    struct TestCase
    {
        const char* name;
        void (*run)();
    };
    const TestCase tests[] = {
        {"types_and_capabilities", TestTypesAndCapabilities},
        {"no_provider_fail_closed", TestNoProviderFailClosed},
        {"provider_status_fail_closed", TestProviderStatusFailClosed},
        {"capabilities_conflicts_and_routing", TestCapabilitiesConflictsAndRouting},
        {"install_rollback_and_transactions", TestInstallRollbackAndTransactions},
        {"install_prechecks_and_generation", TestInstallPrechecksAndGeneration},
        {"uninstall_semantics", TestUninstallSemantics},
        {"quarantine_and_rollback_failure", TestQuarantineAndRollbackFailure},
        {"event_validation_and_stale", TestEventValidationAndStale},
        {"queue_and_drain", TestQueueAndDrain},
        {"intercept_and_observe_dispatch", TestInterceptAndObserveDispatch},
        {"reentrancy_guard", TestReentrancyGuard},
        {"destructor_teardown", TestDestructorTeardown},
        {"error_hygiene", TestErrorHygiene},
        {"lease_types_and_empty_handles", TestLeaseTypesAndEmptyHandles},
        {"install_lease_lifecycle", TestInstallLeaseLifecycle},
        {"subscription_lease_lifecycle", TestSubscriptionLeaseLifecycle},
        {"lease_quarantine_and_retry", TestLeaseQuarantineAndRetry},
        {"lease_reentrancy", TestLeaseReentrancy},
        {"lease_outlives_runtime", TestLeaseOutlivesRuntime},
        {"subscription_entry_ids", TestSubscriptionEntryIds},
        {"handler_ref_subscriptions", TestHandlerRefSubscriptions},
        {"queue_cache_and_staleness", TestQueueCacheAndStaleness},
        {"hot_table_growth_and_churn", TestHotTableGrowthAndChurn},
        {"hot_dispatch_zero_allocation", TestHotDispatchZeroAllocation},
        {"hot_dispatch_differential", TestHotDispatchDifferential},
    };

    for (const TestCase& test : tests)
    {
        const int failures_before = g_failures;
        const int checks_before = g_checks;
        test.run();
        const int checks = g_checks - checks_before;
        const int failures = g_failures - failures_before;
        if (failures == 0)
        {
            std::cout << "[PASS] " << test.name << " (" << checks << " checks)\n";
        }
        else
        {
            std::cout << "[FAIL] " << test.name << " (" << failures << " new failures, " << checks
                      << " checks)\n";
        }
    }
    std::cout << "ingress tests: " << g_checks << " checks, " << g_failures << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
