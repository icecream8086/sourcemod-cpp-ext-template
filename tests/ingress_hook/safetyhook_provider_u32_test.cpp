// Host tests for the SafetyHookProvider 32-bit integer signature
// (uint32_t(uint32_t, uint32_t)) on Linux x86_64 and Linux x86 32-bit (i386).
//
// These tests exercise the real SafetyHook/Zydis static archives inside the
// strict Clang toolchain with the hook SDK, using the
// linux64 archives on x86_64 and the linux32 archives on i386. They install,
// invoke, uninstall and destroy real inline hooks on real uint32_t functions
// defined in this executable, drive the SDK-free IngressRuntime end to end,
// and check the shared slot registry against a U64-signature provider.
//
// Build and run command: see tests/ingress_hook/README.md.

#include "binding/ingress/safetyhook_provider.h"

#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

using namespace template_ext;
using namespace template_ext::binding::ingress;
namespace detail = template_ext::ingress_detail;

using Provider = SafetyHookProvider<TypedInlineU32U32Signature>;
using Config = SafetyHookProviderConfig<TypedInlineU32U32Signature>;
using TargetFn = TypedInlineU32U32Signature;

using Provider64 = SafetyHookProvider<TypedInlineU64U64Signature>;
using Config64 = SafetyHookProviderConfig<TypedInlineU64U64Signature>;
using Target64Fn = TypedInlineU64U64Signature;

constexpr IngressMode Intercept = IngressMode::Intercept;
constexpr IngressMode Observe = IngressMode::Observe;
constexpr std::uint32_t kMax32 = std::numeric_limits<std::uint32_t>::max();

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
        auto&& result_ = (expr);                                                                                       \
        if (!result_)                                                                                                  \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " failed: " + result_.error().message);             \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR(expr, expected_kind)                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        auto&& result_ = (expr);                                                                                       \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " unexpectedly succeeded");                         \
        }                                                                                                              \
        else if (result_.error().kind != (expected_kind))                                                              \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " wrong error kind: " + result_.error().message);   \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR_MSG(expr, expected_kind, expected_message)                                                           \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        auto&& result_ = (expr);                                                                                       \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " unexpectedly succeeded");                         \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            ++g_checks;                                                                                                \
            if (result_.error().kind != (expected_kind))                                                               \
            {                                                                                                          \
                ReportFailure(__FILE__, __LINE__, std::string(#expr) + " wrong error kind");                           \
            }                                                                                                          \
            ++g_checks;                                                                                                \
            if (result_.error().message != (expected_message))                                                         \
            {                                                                                                          \
                ReportFailure(__FILE__, __LINE__,                                                                      \
                              std::string(#expr) + " wrong error message: [" + result_.error().message + "]");          \
            }                                                                                                          \
        }                                                                                                              \
    } while (false)

// ---------------------------------------------------------------------------
// Real, hookable typed target functions.
//
// Every target is a distinct, non-inlined function with a large -O0 body
// (optnone), so SafetyHook always has enough whole instructions to relocate
// and can never run out of trampoline space, regardless of the optimisation
// level of this test binary. Each invocation bumps a volatile side-effect
// counter; that is how the tests observe whether the original ran.
// ---------------------------------------------------------------------------

volatile std::uint32_t g_original_side_effects = 0;

template <int Tag>
__attribute__((noinline, optnone)) std::uint32_t Typed32Target(std::uint32_t a, std::uint32_t b)
{
    g_original_side_effects = g_original_side_effects + 1u;
    const std::uint32_t value = a * 3u + b * 5u + static_cast<std::uint32_t>(Tag);
    volatile std::uint32_t result = value;
    return result;
}

template <int Tag>
[[nodiscard]] constexpr std::uint32_t Original32Result(std::uint32_t a, std::uint32_t b) noexcept
{
    return a * 3u + b * 5u + static_cast<std::uint32_t>(Tag);
}

volatile std::uint32_t g_original64_side_effects = 0;

template <int Tag>
__attribute__((noinline, optnone)) std::uint64_t Typed64Target(std::uint64_t a, std::uint64_t b)
{
    g_original64_side_effects = g_original64_side_effects + 1u;
    const std::uint64_t value = a * 3u + b * 5u + static_cast<std::uint64_t>(Tag);
    volatile std::uint64_t result = value;
    return result;
}

// ---------------------------------------------------------------------------
// Small helpers.
// ---------------------------------------------------------------------------

[[nodiscard]] HookPointId Point(std::uint32_t id) noexcept { return HookPointId::Valid(id); }
[[nodiscard]] SessionGeneration Session(std::uint64_t id) noexcept { return SessionGeneration::Valid(id); }

[[nodiscard]] HookToken Token(std::uint32_t point, std::uint64_t session, std::uint64_t install) noexcept
{
    return HookToken{Point(point), Session(session), InstallGeneration::Valid(install)};
}

// Test-only forge: construct a strongly typed id whose raw value is 0 (only
// reachable through forged memory / a raw decoder), so the provider's
// defensive zero checks stay exercised.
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

[[nodiscard]] IngressCapability InterceptCap(EventKind kind) noexcept
{
    return IngressCapability{kind, Intercept, true};
}

template <int Tag>
[[nodiscard]] Config MakeConfig(std::uint32_t point, std::uint32_t kind, std::uint32_t source = 0) noexcept
{
    return Config{Point(point), EventKind::Valid(kind), &Typed32Target<Tag>, source};
}

template <int Tag>
[[nodiscard]] Config64 MakeConfig64(std::uint32_t point, std::uint32_t kind, std::uint32_t source = 0) noexcept
{
    return Config64{Point(point), EventKind::Valid(kind), &Typed64Target<Tag>, source};
}

[[nodiscard]] detail::IngressProviderInstallRequest DetailInstall(
    HookPointId point, HookToken token, std::span<const IngressCapability> capabilities,
    detail::IIngressEventSink* sink)
{
    return detail::IngressProviderInstallRequest{point, token, capabilities, sink};
}

[[nodiscard]] detail::IngressProviderUninstallRequest DetailUninstall(
    HookPointId point, HookToken token, std::span<const IngressCapability> capabilities)
{
    return detail::IngressProviderUninstallRequest{point, token, capabilities};
}

[[nodiscard]] IngressInstallRequest RuntimeInstall(HookPointId point, SessionGeneration session,
                                                   std::span<const IngressCapability> capabilities,
                                                   IngressHandler* handler)
{
    return IngressInstallRequest{point, session, capabilities, handler};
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

// Sink handed directly to the provider. Scriptable like the fake provider in
// tests/ingress, recording every event and optionally failing.
struct RecordingSink final : detail::IIngressEventSink
{
    std::vector<IngressEvent> events{};
    IngressVerdict verdict{};
    bool return_error = false;
    bool throw_exception = false;
    int raw_decision = -1;

    [[nodiscard]] Result<IngressVerdict> Emit(const IngressEvent& event) override
    {
        events.push_back(event);
        if (throw_exception)
        {
            throw std::runtime_error("recording sink throws");
        }
        if (return_error)
        {
            return Fail(ErrorKind::Internal, "recording sink error");
        }
        if (raw_decision >= 0)
        {
            IngressVerdict raw{};
            raw.decision = static_cast<IngressDecision>(raw_decision);
            raw.result = verdict.result;
            return raw;
        }
        return verdict;
    }

    [[nodiscard]] Result<void> Post(const IngressEvent&) override
    {
        return Fail(ErrorKind::Permission, "safetyhook provider must never Post");
    }
};

// Handler driven through IngressRuntime; supports verdicts, throwing and a
// reentrant Uninstall attempt from inside dispatch.
struct ScriptedHandler final : IngressHandler
{
    IngressVerdict verdict{};
    std::vector<IngressEvent> events{};
    int calls = 0;
    bool throw_on_call = false;

    IngressRuntime* runtime = nullptr;
    std::optional<HookToken> reentrant_token;
    bool attempt_reentrant_uninstall = false;
    bool reentrant_attempted = false;
    ErrorKind reentrant_error = ErrorKind::Other;

    [[nodiscard]] IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++calls;
        events.push_back(event);
        if (throw_on_call)
        {
            throw std::runtime_error("scripted handler failure");
        }
        if (attempt_reentrant_uninstall && runtime != nullptr && reentrant_token.has_value())
        {
            reentrant_attempted = true;
            const Result<void> result = runtime->Uninstall(*reentrant_token);
            if (!result)
            {
                reentrant_error = result.error().kind;
            }
        }
        return verdict;
    }

    void ResetCounters() noexcept
    {
        calls = 0;
        events.clear();
    }
};

[[nodiscard]] bool ActiveIs(const IngressRuntime& runtime, HookPointId point, HookToken token)
{
    const std::optional<HookToken> active = runtime.ActiveToken(point);
    return active.has_value() && *active == token;
}

// ---------------------------------------------------------------------------
// Test 1: types, creation validation, status, capabilities and slot claims.
// ---------------------------------------------------------------------------

void TestTypesCapabilitiesAndClaims()
{
    static_assert(IsSafetyHookPlatformSupported(), "these tests require Linux x86 (32-bit or 64-bit)");
    CHECK(IsSafetyHookPlatformSupported());

    static_assert(std::is_same_v<Provider::Function, TargetFn>);
    static_assert(std::is_same_v<Config::Function, TargetFn>);
    static_assert(std::is_same_v<Provider::Traits::Function, TargetFn>);
    static_assert(std::is_same_v<typename Provider::Traits::Return, std::uint32_t>);
    static_assert(std::is_same_v<typename Provider::Traits::Argument, std::uint32_t>);
    static_assert(Provider::Traits::kArity == 2);
    CHECK(std::string_view(Provider::Traits::kName) == std::string_view("uint32(uint32, uint32)"));

    // Null target, invalid hook point and invalid event kind are rejected
    // before any SafetyHook call with fixed messages and no slot claimed.
    {
        const Config config{Point(9001), EventKind::Valid(300), nullptr, 0};
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider requires a non-null target function");
    }
    {
        Config config = Config{ForgedZero<HookPointId>(), EventKind::Valid(300), &Typed32Target<1>, 0};
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider requires a valid hook point");
    }
    {
        Config config = Config{Point(9001), ForgedZero<EventKind>(), &Typed32Target<1>, 0};
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider requires a valid event kind");
    }

    // A readable but non-executable address and an unmapped address are
    // rejected without asking Zydis to decode them.
    {
        static std::uint32_t data_storage = 0;
        Config config = MakeConfig<1>(9001, 300);
        config.target = reinterpret_cast<TargetFn>(&data_storage);
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider target is not readable executable code");
    }
    {
        Config config = MakeConfig<1>(9001, 300);
        config.target = reinterpret_cast<TargetFn>(static_cast<std::uintptr_t>(0x1000));
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider target is not readable executable code");
    }

    const IngressCapability expected_capability{EventKind::Valid(300), Intercept, true};
    {
        Config config = MakeConfig<1>(9001, 300, 42);
        Result<std::unique_ptr<Provider>> created = Provider::Create(config);
        CHECK_OK(created);
        if (!created)
        {
            return;
        }
        const std::unique_ptr<Provider>& provider = *created;
        CHECK(provider != nullptr);
        const IngressStatus status = provider->Status();
        CHECK(status.verified);
        CHECK(status.available);
        CHECK_EQ(status.detail, std::string("safetyhook typed inline provider ready"));

        const std::vector<IngressCapability> capabilities = provider->Capabilities();
        CHECK_EQ(capabilities.size(), std::size_t{1});
        if (capabilities.size() == 1)
        {
            CHECK(capabilities.front() == expected_capability);
            CHECK(capabilities.front().synchronous);
            CHECK(capabilities.front().mode == Intercept);
        }

        // The same target cannot be claimed twice while the first provider is
        // alive, even with another hook point and event kind.
        {
            Config same_target = MakeConfig<1>(9002, 301);
            CHECK_ERR_MSG(Provider::Create(same_target), ErrorKind::Conflict,
                          "safetyhook target address is already claimed by another live provider");
        }
        // The same hook point cannot be claimed by a second live provider even
        // with a different target and event kind.
        {
            Config same_point = MakeConfig<2>(9001, 301);
            CHECK_ERR_MSG(Provider::Create(same_point), ErrorKind::Conflict,
                          "safetyhook hook point is already claimed by another live provider");
        }
        // A second, distinct hook point is fine while the first is alive.
        {
            Config other = MakeConfig<2>(9002, 301);
            Result<std::unique_ptr<Provider>> second = Provider::Create(other);
            CHECK_OK(second);
            if (second)
            {
                CHECK((*second)->Status().verified);
                CHECK((*second)->Capabilities().size() == std::size_t{1});
            }
        }
    }

    // Provider destruction released the slot, target and hook point claims.
    {
        Config config = MakeConfig<1>(9001, 300, 42);
        Result<std::unique_ptr<Provider>> recreated = Provider::Create(config);
        CHECK_OK(recreated);
    }
}

// ---------------------------------------------------------------------------
// Test 2: the fixed slot registry capacity and release on destruction.
// ---------------------------------------------------------------------------

void TestSlotRegistryCapacity()
{
    CHECK_EQ(kSafetyHookProviderMaxSlots, std::size_t{8});
    const std::array<TargetFn, kSafetyHookProviderMaxSlots> targets{
        &Typed32Target<40>, &Typed32Target<41>, &Typed32Target<42>, &Typed32Target<43>,
        &Typed32Target<44>, &Typed32Target<45>, &Typed32Target<46>, &Typed32Target<47>};
    std::vector<std::unique_ptr<Provider>> providers;
    std::uint32_t index = 0;
    for (const TargetFn target : targets)
    {
        const Config config{Point(9400 + index), EventKind::Valid(340 + index), target, index};
        ++index;
        Result<std::unique_ptr<Provider>> created = Provider::Create(config);
        CHECK_OK(created);
        if (created)
        {
            providers.push_back(std::move(*created));
        }
    }
    CHECK_EQ(providers.size(), kSafetyHookProviderMaxSlots);

    // Every slot is owned: one more distinct provider fails with a fixed
    // Conflict error and claims nothing.
    Config overflow = MakeConfig<48>(9499, 399);
    CHECK_ERR_MSG(Provider::Create(overflow), ErrorKind::Conflict, "safetyhook provider slot table is full");

    // Destroying one provider releases exactly its slot; the new provider can
    // then be created, and the released target/hook point can be reused too.
    CHECK(!providers.empty());
    if (!providers.empty())
    {
        providers.pop_back();
        Result<std::unique_ptr<Provider>> created = Provider::Create(overflow);
        CHECK_OK(created);
        if (created)
        {
            providers.push_back(std::move(*created));
        }
    }
    providers.clear();
    // Destroying all providers released every slot and claim.
    Result<std::unique_ptr<Provider>> after_clear = Provider::Create(MakeConfig<48>(9499, 399));
    CHECK_OK(after_clear);
}

// ---------------------------------------------------------------------------
// Test 3: direct provider Install/Uninstall, 32-bit argument widening, event
// fields, verdict semantics (including low-32-bit result conversion),
// fail-closed sink failures, idempotent stale-token uninstall and cycles.
// ---------------------------------------------------------------------------

void TestDirectInstallUninstallAndVerdicts()
{
    Result<std::unique_ptr<Provider>> created = Provider::Create(MakeConfig<3>(9100, 310, 77));
    CHECK_OK(created);
    if (!created)
    {
        return;
    }
    Provider& provider = **created;
    const HookPointId point = Point(9100);
    const EventKind kind = EventKind::Valid(310);
    const IngressCapability capability = InterceptCap(kind);
    const std::array<IngressCapability, 1> capability_list{capability};
    const std::span<const IngressCapability> capabilities(capability_list);

    // Before Install the target behaves exactly as the original function.
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(0, 0), Original32Result<3>(0, 0));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(kMax32, 1), Original32Result<3>(kMax32, 1));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});

    RecordingSink sink;
    const HookToken token1 = Token(9100, 11, 1);
    CHECK_OK(provider.Install(DetailInstall(point, token1, capabilities, &sink)));
    CHECK(provider.Status().verified);
    CHECK(provider.Status().available);

    std::uint64_t expected_sequence = 0;

    // Checks a call whose sink returned Ignore / Error / unknown decision:
    // the original runs with the 32-bit arguments and its 32-bit result is
    // returned, while the event carries zero-extended uint64_t arguments.
    const auto expect_original = [&](std::uint32_t a, std::uint32_t b)
    {
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<3>(a, b), Original32Result<3>(a, b));
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
        ++expected_sequence;
        CHECK_EQ(sink.events.size(), static_cast<std::size_t>(expected_sequence));
        if (sink.events.empty())
        {
            return;
        }
        CHECK_EQ(sink.events.back().sequence, expected_sequence);
        CHECK_EQ(sink.events.back().args.at(0), static_cast<std::uint64_t>(a));
        CHECK_EQ(sink.events.back().args.at(1), static_cast<std::uint64_t>(b));
        CHECK_EQ(sink.events.back().args.at(2), std::uint64_t{0});
        CHECK_EQ(sink.events.back().args.at(3), std::uint64_t{0});
    };

    // Checks a call whose verdict replaces the result: the original side
    // effect count is expected_side_effects (1 for Override, 0 for Supercede)
    // and the returned value must be the low 32 bits of verdict.result.
    const auto expect_verdict = [&](std::uint32_t a, std::uint32_t b, std::uint32_t expected_return,
                                    std::uint32_t expected_side_effects)
    {
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<3>(a, b), expected_return);
        CHECK_EQ(g_original_side_effects, expected_side_effects);
        ++expected_sequence;
        CHECK_EQ(sink.events.size(), static_cast<std::size_t>(expected_sequence));
        if (sink.events.empty())
        {
            return;
        }
        CHECK_EQ(sink.events.back().sequence, expected_sequence);
        CHECK_EQ(sink.events.back().args.at(0), static_cast<std::uint64_t>(a));
        CHECK_EQ(sink.events.back().args.at(1), static_cast<std::uint64_t>(b));
    };

    // Ignore (the default verdict): the original runs, returns its value, and
    // the sink sees the full event envelope.
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(2, 5), Original32Result<3>(2, 5));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    ++expected_sequence;
    CHECK_EQ(sink.events.size(), std::size_t{1});
    if (!sink.events.empty())
    {
        IngressEvent expected{token1, kind, Intercept};
        expected.source = 77;
        expected.sequence = 1;
        expected.arg_count = 2;
        expected.args = {std::uint64_t{2}, std::uint64_t{5}, std::uint64_t{0}, std::uint64_t{0}};
        expected.data_size = 0;
        // Full-envelope equality also proves data is all zero: the provider
        // stores no pointer-sized payload in the event.
        CHECK(sink.events.front() == expected);
        CHECK_EQ(sink.events.front().arg_count, std::uint32_t{2});
        CHECK_EQ(sink.events.front().data_size, std::uint32_t{0});
    }

    // Boundary values: 0, UINT32_MAX, high-bit / carry cases. Every argument
    // reaches the sink zero-extended in uint64_t, never sign-extended, and the
    // original still sees the exact 32-bit values.
    expect_original(0u, 0u);
    expect_original(kMax32, 0u);
    expect_original(0u, kMax32);
    expect_original(kMax32, kMax32);
    expect_original(0x80000000u, 1u);
    expect_original(0xFFFFFFFEu, 0x7FFFFFFFu);
    if (!sink.events.empty())
    {
        // Explicitly distinguish zero-extension from sign-extension for the
        // last call: args[0] must be 0x00000000FFFFFFFE, not 0xFFFFFFFFFFFFFFFE.
        CHECK_EQ(sink.events.back().args.at(0), std::uint64_t{0x00000000FFFFFFFEULL});
        CHECK_EQ(sink.events.back().args.at(1), std::uint64_t{0x000000007FFFFFFFULL});
        const std::uint64_t high_bit_event_args = sink.events.at(5).args.at(0);
        CHECK_EQ(high_bit_event_args, std::uint64_t{0x0000000080000000ULL});
    }

    // Override: the original side effect happens, the handler result wins. The
    // U32 signature returns static_cast<uint32_t>(verdict.result): the low 32
    // bits are returned and the upper 32 bits are dropped.
    sink.verdict = IngressVerdict{IngressDecision::Override, 0xDEADBEEFULL};
    expect_verdict(7, 9, 0xDEADBEEFu, 1u);
    sink.verdict = IngressVerdict{IngressDecision::Override, 0x12345678AABBCCDDULL};
    expect_verdict(kMax32, 0u, 0xAABBCCDDu, 1u);
    sink.verdict = IngressVerdict{IngressDecision::Override, 0xFFFFFFFFFFFFFFFFULL};
    expect_verdict(0u, kMax32, 0xFFFFFFFFu, 1u);
    sink.verdict = IngressVerdict{IngressDecision::Override, 0x0ULL};
    expect_verdict(0x80000000u, 0x80000000u, 0u, 1u);

    // Supercede: the original does not run at all, the low 32 bits of
    // verdict.result are returned.
    sink.verdict = IngressVerdict{IngressDecision::Supercede, 0x123456789ABCDEF0ULL};
    expect_verdict(7, 9, 0x9ABCDEF0u, 0u);
    sink.verdict = IngressVerdict{IngressDecision::Supercede, 0x0000000000000001ULL};
    expect_verdict(kMax32, kMax32, 1u, 0u);

    // Sink returns an Error: fail closed as Ignore (original runs and returns).
    sink.verdict = IngressVerdict{IngressDecision::Override, 111};
    sink.return_error = true;
    expect_original(3, 4);
    sink.return_error = false;

    // Sink throws: the exception never escapes into the caller; fail closed.
    sink.throw_exception = true;
    g_original_side_effects = 0;
    bool escaped = false;
    std::uint32_t observed = 0;
    try
    {
        observed = Typed32Target<3>(3, 4);
    }
    catch (...)
    {
        escaped = true;
    }
    CHECK(!escaped);
    CHECK_EQ(observed, Original32Result<3>(3, 4));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    ++expected_sequence;
    CHECK_EQ(sink.events.size(), static_cast<std::size_t>(expected_sequence));
    CHECK_EQ(sink.events.back().sequence, expected_sequence);
    sink.throw_exception = false;

    // Unknown/invalid decision value: fail closed as Ignore.
    sink.raw_decision = 99;
    expect_original(3, 4);
    sink.raw_decision = -1;
    sink.verdict = IngressVerdict{};

    // A duplicate Install fails with Conflict and leaves the live token, sink
    // and hook untouched.
    RecordingSink other_sink;
    const HookToken duplicate_token = Token(9100, 12, 2);
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, duplicate_token, capabilities, &other_sink)),
                  ErrorKind::Conflict, "safetyhook provider is already installed");
    sink.verdict = IngressVerdict{IngressDecision::Override, 555};
    expect_verdict(1, 1, 555u, 1u);
    CHECK_EQ(other_sink.events.size(), std::size_t{0});
    CHECK(sink.events.back().token == token1);

    // Stale, foreign, invalid and old-generation tokens are idempotent no-op
    // successes and never tear down the live install.
    const std::array<HookToken, 4> foreign_tokens{
        Token(9100, 11, 99), Token(9100, 99, 1), Token(9101, 11, 1), ForgedZeroToken()};
    for (const HookToken& foreign : foreign_tokens)
    {
        CHECK_OK(provider.Uninstall(DetailUninstall(point, foreign, capabilities)));
        expect_verdict(1, 1, 555u, 1u);
        CHECK(other_sink.events.size() == 0);
    }

    // Matching token uninstalls: hook disabled, trampoline freed, sink gone.
    sink.verdict = IngressVerdict{};
    const std::size_t sink_calls_before_uninstall = sink.events.size();
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token1, capabilities)));
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(4, 6), Original32Result<3>(4, 6));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), sink_calls_before_uninstall);

    // Duplicate Uninstall is an idempotent success.
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token1, capabilities)));
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(5, 7), Original32Result<3>(5, 7));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), sink_calls_before_uninstall);

    // Reinstall with a new token: delivery uses the new token and sequence
    // restarts at 1. Uninstall with the old token must not tear it down.
    RecordingSink second_sink;
    const HookToken token2 = Token(9100, 12, 2);
    CHECK_OK(provider.Install(DetailInstall(point, token2, capabilities, &second_sink)));
    second_sink.verdict = IngressVerdict{IngressDecision::Override, 777};
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(2, 2), 777u);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(second_sink.events.size(), std::size_t{1});
    CHECK(second_sink.events.front().token == token2);
    CHECK_EQ(second_sink.events.front().sequence, std::uint64_t{1});

    CHECK_OK(provider.Uninstall(DetailUninstall(point, token1, capabilities)));
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(2, 2), 777u);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), sink_calls_before_uninstall);
    CHECK_EQ(second_sink.events.size(), std::size_t{2});
    CHECK(second_sink.events.back().token == token2);
    CHECK_EQ(second_sink.events.back().sequence, std::uint64_t{2});

    CHECK_OK(provider.Uninstall(DetailUninstall(point, token2, capabilities)));
    second_sink.verdict = IngressVerdict{};
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<3>(6, 8), Original32Result<3>(6, 8));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(second_sink.events.size(), std::size_t{2});

    // Repeated Install/Uninstall cycles keep restoring the exact original.
    for (std::uint32_t cycle = 0; cycle < 3; ++cycle)
    {
        RecordingSink cycle_sink;
        const HookToken cycle_token = Token(9100, 20 + cycle, 10 + cycle);
        CHECK_OK(provider.Install(DetailInstall(point, cycle_token, capabilities, &cycle_sink)));
        cycle_sink.verdict = IngressVerdict{IngressDecision::Override, 1000u + cycle};
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<3>(1, 2), 1000u + cycle);
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
        CHECK_EQ(cycle_sink.events.size(), std::size_t{1});
        CHECK(cycle_sink.events.front().token == cycle_token);
        CHECK_EQ(cycle_sink.events.front().sequence, std::uint64_t{1});
        CHECK_OK(provider.Uninstall(DetailUninstall(point, cycle_token, capabilities)));
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<3>(1, 2), Original32Result<3>(1, 2));
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
        CHECK_EQ(cycle_sink.events.size(), std::size_t{1});
    }
}

// ---------------------------------------------------------------------------
// Test 4: provider Install validation errors (fixed messages, no state change).
// ---------------------------------------------------------------------------

void TestInstallValidation()
{
    Result<std::unique_ptr<Provider>> created = Provider::Create(MakeConfig<4>(9104, 314, 5));
    CHECK_OK(created);
    if (!created)
    {
        return;
    }
    Provider& provider = **created;
    const HookPointId point = Point(9104);
    const IngressCapability good = InterceptCap(EventKind::Valid(314));
    const std::array<IngressCapability, 1> good_list{good};
    const std::span<const IngressCapability> good_span(good_list);
    RecordingSink sink;

    // Empty capability list.
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, Token(9104, 1, 1), {}, &sink)),
                  ErrorKind::InvalidArgument, "safetyhook install requires at least one capability");

    // Null sink.
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, Token(9104, 1, 1), good_span, nullptr)),
                  ErrorKind::InvalidArgument, "safetyhook install requires an event sink");

    // Hook point mismatch between request and configuration.
    CHECK_ERR_MSG(provider.Install(DetailInstall(Point(9999), Token(9999, 1, 1), good_span, &sink)),
                  ErrorKind::InvalidArgument,
                  "safetyhook install hook point does not match the configured hook point");
    CHECK_ERR_MSG(provider.Install(DetailInstall(Point(9999), Token(9104, 1, 1), good_span, &sink)),
                  ErrorKind::InvalidArgument,
                  "safetyhook install hook point does not match the configured hook point");
    CHECK_ERR_MSG(provider.Install(DetailInstall(ForgedZero<HookPointId>(), Token(9104, 1, 1), good_span, &sink)),
                  ErrorKind::InvalidArgument,
                  "safetyhook install hook point does not match the configured hook point");

    // Invalid or foreign token.
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, ForgedZeroToken(), good_span, &sink)),
                  ErrorKind::InvalidArgument,
                  "safetyhook install requires a valid hook token for the configured hook point");
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, Token(9105, 1, 1), good_span, &sink)),
                  ErrorKind::InvalidArgument,
                  "safetyhook install requires a valid hook token for the configured hook point");
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, HookToken{Point(9104), ForgedZero<SessionGeneration>(), InstallGeneration::Valid(1)}, good_span, &sink)),
                  ErrorKind::InvalidArgument,
                  "safetyhook install requires a valid hook token for the configured hook point");
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, HookToken{Point(9104), Session(1), ForgedZero<InstallGeneration>()}, good_span, &sink)),
                  ErrorKind::InvalidArgument,
                  "safetyhook install requires a valid hook token for the configured hook point");

    // Capability mismatches: wrong kind, Observe, asynchronous Intercept,
    // asynchronous Observe. The provider reports only (314, Intercept, true).
    const std::array<IngressCapability, 5> bad_caps{
        IngressCapability{EventKind::Valid(315), Intercept, true},
        IngressCapability{EventKind::Valid(314), Observe, false},
        IngressCapability{EventKind::Valid(314), Observe, true},
        IngressCapability{EventKind::Valid(314), Intercept, false},
        IngressCapability{EventKind::Valid(315), Observe, false}};
    for (const IngressCapability& bad : bad_caps)
    {
        const std::array<IngressCapability, 1> bad_list{bad};
        CHECK_ERR_MSG(provider.Install(DetailInstall(point, Token(9104, 1, 1), bad_list, &sink)),
                      ErrorKind::Permission, "safetyhook provider does not offer the requested capability");
    }

    // None of the rejected installs touched the target or the sink.
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<4>(1, 1), Original32Result<4>(1, 1));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), std::size_t{0});

    // A valid install works immediately after all rejections. A duplicated
    // supported capability entry is still exactly the supported capability.
    const std::array<IngressCapability, 2> duplicate_good{good, good};
    const HookToken token = Token(9104, 1, 1);
    CHECK_OK(provider.Install(DetailInstall(point, token, duplicate_good, &sink)));
    sink.verdict = IngressVerdict{IngressDecision::Override, 31337};
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<4>(3, 5), 31337u);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), std::size_t{1});
    CHECK(sink.events.front().token == token);
    CHECK_EQ(sink.events.front().kind.value(), std::uint32_t{314});
    CHECK_EQ(sink.events.front().source, std::uint32_t{5});
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token, good_span)));
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<4>(3, 5), Original32Result<4>(3, 5));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
}

// ---------------------------------------------------------------------------
// Test 5: a failed SafetyHook creation leaves no residue; the same provider
// succeeds afterwards once the target holds decodable instructions.
// ---------------------------------------------------------------------------

alignas(4096) std::array<std::uint8_t, 4096> g_stub_page{};

void TestInstallFailureLeavesNoResidue()
{
    // A page-aligned data buffer made executable just for this test; the
    // provider only requires the target to be readable executable memory.
    auto* const page_bytes = g_stub_page.data();
    std::span<std::uint8_t> stub(g_stub_page);
    // 0xFF 0xFF is the invalid ModRM /7 encoding of opcode FF (group 5) in
    // both 32-bit and 64-bit mode: Zydis decoding fails.
    std::ranges::fill(stub, std::uint8_t{0xFF});
    int protect_result = ::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                                    PROT_READ | PROT_EXEC);
    CHECK_EQ(protect_result, 0);
    if (protect_result != 0)
    {
        return;
    }

    Config config = MakeConfig<5>(9105, 315, 9);
    config.target = reinterpret_cast<TargetFn>(page_bytes);
    Result<std::unique_ptr<Provider>> created = Provider::Create(config);
    CHECK_OK(created);
    if (!created)
    {
        (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(), PROT_READ | PROT_WRITE);
        return;
    }
    Provider& provider = **created;
    const HookPointId point = Point(9105);
    const std::array<IngressCapability, 1> capability_list{InterceptCap(EventKind::Valid(315))};
    const std::span<const IngressCapability> capabilities(capability_list);
    const HookToken token = Token(9105, 41, 1);
    RecordingSink sink;

    // First attempt: SafetyHook fails to decode the stub. The error is
    // explicit, the provider is not marked installed, and no hook remains.
    const auto request = DetailInstall(point, token, capabilities, &sink);
    CHECK_ERR_MSG(provider.Install(request), ErrorKind::Internal,
                  "safetyhook InlineHook::create failed: FAILED_TO_DECODE_INSTRUCTION");

    // A second attempt reaches SafetyHook again (it is not rejected as
    // "already installed"), proving the failed attempt left no install state.
    CHECK_ERR_MSG(provider.Install(request), ErrorKind::Internal,
                  "safetyhook InlineHook::create failed: FAILED_TO_DECODE_INSTRUCTION");
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token, capabilities)));
    CHECK_EQ(sink.events.size(), std::size_t{0});
    CHECK(provider.Status().verified);
    CHECK(provider.Status().available);

    // Now make the stub a real uint32_t add function for the current
    // architecture.
#if defined(__i386__)
    // i386 System V: arguments are on the stack.
    //   mov eax, [esp+4] ; add eax, [esp+8] ; ret
    const std::array<std::uint8_t, 10> valid_stub{0x8b, 0x44, 0x24, 0x04, 0x03,
                                                  0x44, 0x24, 0x08, 0xc3, 0x90};
#else
    // x86_64 System V: arguments are in EDI/ESI, result in EAX.
    //   mov eax, edi ; add eax, esi ; ret
    const std::array<std::uint8_t, 6> valid_stub{0x89, 0xf8, 0x01, 0xf0, 0xc3, 0x90};
#endif
    // Rewrite the stub through a writable (non-executable) window, then make
    // it executable again: never request writable+executable at once.
    protect_result = ::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                                PROT_READ | PROT_WRITE);
    CHECK_EQ(protect_result, 0);
    if (protect_result != 0)
    {
        created->reset();
        return;
    }
    std::ranges::copy(valid_stub, stub.begin());
    protect_result = ::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                                PROT_READ | PROT_EXEC);
    CHECK_EQ(protect_result, 0);
    if (protect_result != 0)
    {
        created->reset();
        (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                         PROT_READ | PROT_WRITE);
        return;
    }
    g_original_side_effects = 0;

    // The same provider and token install successfully after the failed
    // attempts; the trampoline runs the stub's own instructions.
    CHECK_OK(provider.Install(request));
    sink.verdict = IngressVerdict{IngressDecision::Override, 4242};
    CHECK_EQ(config.target(10, 32), std::uint32_t{4242});
    CHECK_EQ(sink.events.size(), std::size_t{1});
    if (!sink.events.empty())
    {
        CHECK_EQ(sink.events.front().args.at(0), std::uint64_t{10});
        CHECK_EQ(sink.events.front().args.at(1), std::uint64_t{32});
        CHECK(sink.events.front().token == token);
    }
    sink.verdict = IngressVerdict{};
    CHECK_EQ(config.target(10, 32), std::uint32_t{42}); // 10 + 32 via the trampoline
    CHECK_EQ(config.target(0u, 0u), std::uint32_t{0});
    CHECK_EQ(config.target(kMax32, 1u), std::uint32_t{0}); // wraps modulo 2^32
    CHECK_EQ(config.target(0x7FFFFFFFu, 2u), std::uint32_t{0x80000001u});
    CHECK_EQ(sink.events.size(), std::size_t{5});
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token, capabilities)));
    CHECK_EQ(config.target(10, 32), std::uint32_t{42});
    CHECK_EQ(sink.events.size(), std::size_t{5});

    created->reset();
    (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(), PROT_READ | PROT_WRITE);
}

// ---------------------------------------------------------------------------
// Test 6: real IngressRuntime end to end with the U32 signature.
// ---------------------------------------------------------------------------

void TestRuntimeEndToEnd()
{
    Result<std::unique_ptr<Provider>> created = Provider::Create(MakeConfig<6>(9200, 320, 33));
    CHECK_OK(created);
    if (!created)
    {
        return;
    }
    detail::IngressRuntimeDependencies dependencies;
    dependencies.config.queue_capacity = 8;
    dependencies.providers.push_back(std::move(*created));
    std::unique_ptr<IngressRuntime> runtime = detail::MakeIngressRuntime(std::move(dependencies));
    CHECK(runtime != nullptr);

    const HookPointId point = Point(9200);
    const EventKind kind = EventKind::Valid(320);
    const IngressCapability capability = InterceptCap(kind);
    const std::array<IngressCapability, 1> capability_list{capability};
    const std::span<const IngressCapability> capabilities(capability_list);

    // Runtime sees exactly the provider's Intercept capability, verified.
    const IngressStatus status = runtime->Status();
    CHECK(status.verified);
    CHECK(status.available);
    const std::vector<IngressCapability> runtime_caps = runtime->Capabilities();
    CHECK_EQ(runtime_caps.size(), std::size_t{1});
    if (runtime_caps.size() == 1)
    {
        CHECK(runtime_caps.front() == capability);
    }
    CHECK(runtime->Supports(capability));
    CHECK(!runtime->Supports(IngressCapability{kind, Observe, false}));
    CHECK(!runtime->Supports(IngressCapability{kind, Intercept, false}));

    // Before Install: original behaviour, no active token.
    CHECK(runtime->ActiveToken(point) == std::nullopt);
    CHECK(runtime->HookStateOf(point) == HookPointState::Idle);
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(0, 0), Original32Result<6>(0, 0));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});

    // Requests the runtime/provider cannot satisfy fail closed and install
    // nothing.
    {
        const std::array<IngressCapability, 1> async_intercept{IngressCapability{kind, Intercept, false}};
        // Intercept with synchronous=false is malformed and rejected by the
        // runtime itself before any provider is asked.
        CHECK_ERR(InstallRaw(*runtime, RuntimeInstall(point, Session(55), async_intercept, nullptr)),
                  ErrorKind::InvalidArgument);
        const std::array<IngressCapability, 1> observe{IngressCapability{kind, Observe, false}};
        CHECK_ERR(InstallRaw(*runtime, RuntimeInstall(point, Session(55), observe, nullptr)),
                  ErrorKind::Permission);
        // Provider rejects a foreign hook point; the runtime rolls back.
        CHECK_ERR(InstallRaw(*runtime, RuntimeInstall(Point(9999), Session(55), capabilities, nullptr)),
                  ErrorKind::InvalidArgument);
        CHECK(runtime->ActiveToken(point) == std::nullopt);
        CHECK(runtime->HookStateOf(Point(9999)) == HookPointState::Idle);
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<6>(3, 4), Original32Result<6>(3, 4));
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    }

    ScriptedHandler handler;
    Result<HookToken> installed = InstallRaw(*runtime, RuntimeInstall(point, Session(55), capabilities, &handler));
    CHECK_OK(installed);
    if (!installed)
    {
        return;
    }
    const HookToken token = *installed;
    CHECK(ActiveIs(*runtime, point, token));
    CHECK(runtime->IsActive(token));
    CHECK(runtime->HookStateOf(point) == HookPointState::Installed);
    CHECK_EQ(runtime->SubscriberCount(point), std::size_t{1});
    CHECK(runtime->FaultedToken(point) == std::nullopt);

    // Ignore: handler is called with the full envelope, zero-extended args,
    // original runs and returns its uint32 result.
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(0x80000001u, kMax32), Original32Result<6>(0x80000001u, kMax32));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, 1);
    CHECK_EQ(handler.events.size(), std::size_t{1});
    if (!handler.events.empty())
    {
        IngressEvent expected{token, kind, Intercept};
        expected.source = 33;
        expected.sequence = 1;
        expected.arg_count = 2;
        expected.args = {std::uint64_t{0x0000000080000001ULL}, std::uint64_t{0x00000000FFFFFFFFULL},
                         std::uint64_t{0}, std::uint64_t{0}};
        expected.data_size = 0;
        CHECK(handler.events.front() == expected);
        CHECK_EQ(handler.events.front().args.at(0), std::uint64_t{0x0000000080000001ULL});
        CHECK_EQ(handler.events.front().args.at(1), std::uint64_t{0x00000000FFFFFFFFULL});
        CHECK_EQ(handler.events.front().data_size, std::uint32_t{0});
    }

    // Override through the runtime: original side effect happens, the low 32
    // bits of the handler verdict result are returned.
    handler.verdict = IngressVerdict{IngressDecision::Override, 0x0000000123456789ULL};
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(1, 2), std::uint32_t{0x23456789u});
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.events.back().sequence, std::uint64_t{2});
    CHECK_EQ(handler.events.back().args.at(0), std::uint64_t{1});
    CHECK_EQ(handler.events.back().args.at(1), std::uint64_t{2});

    // Supercede through the runtime: original is skipped.
    handler.verdict = IngressVerdict{IngressDecision::Supercede, 0x00000000FFFFFFFEULL};
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(1, 2), std::uint32_t{0xFFFFFFFEu});
    CHECK_EQ(g_original_side_effects, std::uint32_t{0});
    CHECK_EQ(handler.events.back().sequence, std::uint64_t{3});

    // Multiple subscribers: last Override wins, Ignore afterwards keeps it.
    ScriptedHandler handler2;
    ScriptedHandler handler3;
    CHECK_OK(SubscribeRaw(*runtime, token, capability, &handler2));
    CHECK_OK(SubscribeRaw(*runtime, token, capability, &handler3));
    CHECK_EQ(runtime->SubscriberCount(point), std::size_t{3});
    handler.verdict = IngressVerdict{IngressDecision::Override, 100};
    handler2.verdict = IngressVerdict{IngressDecision::Override, 200};
    handler3.verdict = IngressVerdict{IngressDecision::Ignore, 0};
    handler.ResetCounters();
    handler2.ResetCounters();
    handler3.ResetCounters();
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(4, 5), std::uint32_t{200});
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, 1);
    CHECK_EQ(handler2.calls, 1);
    CHECK_EQ(handler3.calls, 1);
    CHECK_EQ(handler.events.back().sequence, std::uint64_t{4});
    CHECK(handler2.events.back().token == token);
    CHECK(handler3.events.back().token == token);

    // First Supercede wins and stops the chain; original is skipped.
    handler.verdict = IngressVerdict{IngressDecision::Override, 100};
    handler2.verdict = IngressVerdict{IngressDecision::Supercede, 300};
    handler3.verdict = IngressVerdict{IngressDecision::Override, 400};
    handler.ResetCounters();
    handler2.ResetCounters();
    handler3.ResetCounters();
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(4, 5), std::uint32_t{300});
    CHECK_EQ(g_original_side_effects, std::uint32_t{0});
    CHECK_EQ(handler.calls, 1);
    CHECK_EQ(handler2.calls, 1);
    CHECK_EQ(handler3.calls, 0);

    // A throwing handler is converted to an Error by the runtime; the
    // provider fails closed to the original, discarding earlier Override, and
    // no exception escapes the target call.
    handler.verdict = IngressVerdict{IngressDecision::Override, 111};
    handler2.verdict = IngressVerdict{IngressDecision::Ignore, 0};
    handler2.throw_on_call = true;
    handler3.verdict = IngressVerdict{IngressDecision::Override, 222};
    handler.ResetCounters();
    handler2.ResetCounters();
    handler3.ResetCounters();
    g_original_side_effects = 0;
    bool escaped = false;
    std::uint32_t observed = 0;
    try
    {
        observed = Typed32Target<6>(4, 5);
    }
    catch (...)
    {
        escaped = true;
    }
    CHECK(!escaped);
    CHECK_EQ(observed, Original32Result<6>(4, 5));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, 1);
    CHECK_EQ(handler2.calls, 1);
    CHECK_EQ(handler3.calls, 0);
    handler2.throw_on_call = false;

    // Remove the second and third subscribers; handler remains.
    CHECK_OK(runtime->Unsubscribe(token, &handler2));
    CHECK_OK(runtime->Unsubscribe(token, &handler3));
    CHECK_EQ(runtime->SubscriberCount(point), std::size_t{1});

    // Reentrant Uninstall from inside a handler is rejected by the runtime as
    // Conflict, state stays unchanged and the original still runs.
    handler.verdict = IngressVerdict{};
    handler.runtime = runtime.get();
    handler.reentrant_token = token;
    handler.attempt_reentrant_uninstall = true;
    handler.reentrant_attempted = false;
    handler.ResetCounters();
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(6, 7), Original32Result<6>(6, 7));
    CHECK(handler.reentrant_attempted);
    CHECK(handler.reentrant_error == ErrorKind::Conflict);
    CHECK(ActiveIs(*runtime, point, token));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    handler.attempt_reentrant_uninstall = false;
    handler.runtime = nullptr;

    // Runtime Uninstall: restores the original, stops handler delivery, removes
    // the subscription; stale tokens are NotFound at the runtime layer.
    handler.ResetCounters();
    CHECK_OK(runtime->Uninstall(token));
    CHECK(runtime->ActiveToken(point) == std::nullopt);
    CHECK(runtime->HookStateOf(point) == HookPointState::Idle);
    CHECK_EQ(runtime->SubscriberCount(point), std::size_t{0});
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(5, 6), Original32Result<6>(5, 6));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, 0);
    CHECK_ERR(runtime->Uninstall(token), ErrorKind::NotFound);

    // Install with handler = nullptr: no subscribers, Emit yields Ignore and
    // the original still runs and returns its value.
    Result<HookToken> installed_plain =
        InstallRaw(*runtime, RuntimeInstall(point, Session(56), capabilities, nullptr));
    CHECK_OK(installed_plain);
    if (installed_plain)
    {
        const HookToken plain_token = *installed_plain;
        CHECK(plain_token != token);
        CHECK_EQ(runtime->SubscriberCount(point), std::size_t{0});
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<6>(9, 10), Original32Result<6>(9, 10));
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
        CHECK_OK(runtime->Uninstall(plain_token));
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<6>(9, 10), Original32Result<6>(9, 10));
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    }

    // Destroying the runtime while a hook is installed performs best-effort
    // teardown: the target is restored and no handler runs during destruction.
    ScriptedHandler last_handler;
    Result<HookToken> installed_last =
        InstallRaw(*runtime, RuntimeInstall(point, Session(57), capabilities, &last_handler));
    CHECK_OK(installed_last);
    last_handler.verdict = IngressVerdict{IngressDecision::Override, 1234};
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(2, 3), std::uint32_t{1234});
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(last_handler.calls, 1);
    runtime.reset();
    CHECK_EQ(last_handler.calls, 1);
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<6>(2, 3), Original32Result<6>(2, 3));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(last_handler.calls, 1);
}

// ---------------------------------------------------------------------------
// Test 7: provider destructor while installed restores the target, never
// calls the sink and releases its slot.
// ---------------------------------------------------------------------------

void TestProviderDestructorCleansUp()
{
    const HookPointId point = Point(9207);
    const EventKind kind = EventKind::Valid(327);
    const IngressCapability capability = InterceptCap(kind);
    const std::array<IngressCapability, 1> capability_list{capability};
    const std::span<const IngressCapability> capabilities(capability_list);
    RecordingSink sink;

    {
        Result<std::unique_ptr<Provider>> created = Provider::Create(MakeConfig<7>(9207, 327, 44));
        CHECK_OK(created);
        if (!created)
        {
            return;
        }
        const HookToken token = Token(9207, 31, 1);
        CHECK_OK((*created)->Install(DetailInstall(point, token, capabilities, &sink)));
        sink.verdict = IngressVerdict{IngressDecision::Override, 888};
        g_original_side_effects = 0;
        CHECK_EQ(Typed32Target<7>(1, 2), std::uint32_t{888});
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
        CHECK_EQ(sink.events.size(), std::size_t{1});
        // Destroy the provider without Uninstall. Its destructor must restore
        // the target, clear the slot and never call the sink.
        created->reset();
    }
    CHECK_EQ(sink.events.size(), std::size_t{1});
    g_original_side_effects = 0;
    CHECK_EQ(Typed32Target<7>(1, 2), Original32Result<7>(1, 2));
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), std::size_t{1});

    // The destroyed provider released its slot/target/hook point, so a new
    // provider for the same target and hook point can be created and used.
    {
        Result<std::unique_ptr<Provider>> recreated = Provider::Create(MakeConfig<7>(9207, 327, 44));
        CHECK_OK(recreated);
        if (recreated)
        {
            const HookToken token = Token(9207, 32, 2);
            CHECK_OK((*recreated)->Install(DetailInstall(point, token, capabilities, &sink)));
            sink.verdict = IngressVerdict{IngressDecision::Override, 999};
            g_original_side_effects = 0;
            CHECK_EQ(Typed32Target<7>(2, 3), std::uint32_t{999});
            CHECK_EQ(g_original_side_effects, std::uint32_t{1});
            CHECK_EQ(sink.events.size(), std::size_t{2});
            CHECK(sink.events.back().token == token);
            CHECK_OK((*recreated)->Uninstall(DetailUninstall(point, token, capabilities)));
            g_original_side_effects = 0;
            CHECK_EQ(Typed32Target<7>(2, 3), Original32Result<7>(2, 3));
            CHECK_EQ(g_original_side_effects, std::uint32_t{1});
        }
    }
}

// ---------------------------------------------------------------------------
// Test 8: the single slot registry is shared across signatures. A U32 and a
// U64 provider can be live at the same time on distinct targets/hook points,
// each delivers its own typed calling convention and result width, and target
// / hook-point conflicts and the capacity limit apply across signatures.
// ---------------------------------------------------------------------------

void TestSharedRegistryAcrossSignatures()
{
    const HookPointId point32 = Point(9301);
    const HookPointId point64 = Point(9302);
    const EventKind kind32 = EventKind::Valid(331);
    const EventKind kind64 = EventKind::Valid(332);

    Result<std::unique_ptr<Provider>> created32 = Provider::Create(MakeConfig<8>(9301, 331, 81));
    CHECK_OK(created32);
    if (!created32)
    {
        return;
    }
    Result<std::unique_ptr<Provider64>> created64 = Provider64::Create(MakeConfig64<9>(9302, 332, 82));
    CHECK_OK(created64);
    if (!created64)
    {
        return;
    }

    // Cross-signature target conflict: the same code address cannot be
    // claimed through the other typed signature.
    {
        // Deliberately reinterpret the already-claimed U32 target address
        // through the U64 signature (via uintptr_t, as the registry stores
        // addresses) to prove the claim check is cross-signature.
        const std::uintptr_t claimed_address = reinterpret_cast<std::uintptr_t>(&Typed32Target<8>);
        const Config64 same_target{Point(9303), EventKind::Valid(333),
                                   reinterpret_cast<Target64Fn>(claimed_address), 0};
        CHECK_ERR_MSG(Provider64::Create(same_target), ErrorKind::Conflict,
                      "safetyhook target address is already claimed by another live provider");
    }
    // Cross-signature hook-point conflict: the same hook point cannot be
    // claimed through the other typed signature.
    {
        Config64 same_point = MakeConfig64<10>(9301, 333);
        CHECK_ERR_MSG(Provider64::Create(same_point), ErrorKind::Conflict,
                      "safetyhook hook point is already claimed by another live provider");
    }

    const IngressCapability cap32 = InterceptCap(kind32);
    const IngressCapability cap64 = InterceptCap(kind64);
    const std::array<IngressCapability, 1> list32{cap32};
    const std::array<IngressCapability, 1> list64{cap64};

    RecordingSink sink32;
    RecordingSink sink64;
    const HookToken token32 = Token(9301, 71, 1);
    const HookToken token64 = Token(9302, 72, 1);
    CHECK_OK((*created32)->Install(DetailInstall(point32, token32, list32, &sink32)));
    CHECK_OK((*created64)->Install(DetailInstall(point64, token64, list64, &sink64)));

    // Both hooks are live at once. The U32 provider returns the low 32 bits of
    // a verdict result; the U64 provider returns the full 64 bits.
    sink32.verdict = IngressVerdict{IngressDecision::Override, 0x1122334455667788ULL};
    sink64.verdict = IngressVerdict{IngressDecision::Override, 0x1122334455667788ULL};
    g_original_side_effects = 0;
    g_original64_side_effects = 0;
    CHECK_EQ(Typed32Target<8>(0xFFFFFFFFu, 0x80000000u), std::uint32_t{0x55667788u});
    CHECK_EQ(Typed64Target<9>(0xFEDCBA9876543210ULL, 0x0123456789ABCDEFULL),
             std::uint64_t{0x1122334455667788ULL});
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(g_original64_side_effects, std::uint32_t{1});
    CHECK_EQ(sink32.events.size(), std::size_t{1});
    CHECK_EQ(sink64.events.size(), std::size_t{1});
    if (!sink32.events.empty())
    {
        CHECK_EQ(sink32.events.front().args.at(0), std::uint64_t{0x00000000FFFFFFFFULL});
        CHECK_EQ(sink32.events.front().args.at(1), std::uint64_t{0x0000000080000000ULL});
    }
    if (!sink64.events.empty())
    {
        CHECK_EQ(sink64.events.front().args.at(0), std::uint64_t{0xFEDCBA9876543210ULL});
        CHECK_EQ(sink64.events.front().args.at(1), std::uint64_t{0x0123456789ABCDEFULL});
    }

    // Uninstalling the U32 hook restores only its target; the U64 hook keeps
    // delivering its full-width result.
    sink32.verdict = IngressVerdict{};
    sink64.verdict = IngressVerdict{IngressDecision::Override, 0xAABBCCDDEEFF0011ULL};
    CHECK_OK((*created32)->Uninstall(DetailUninstall(point32, token32, list32)));
    g_original_side_effects = 0;
    g_original64_side_effects = 0;
    CHECK_EQ(Typed32Target<8>(2, 3), Original32Result<8>(2, 3));
    CHECK_EQ(Typed32Target<8>(2, 3), Original32Result<8>(2, 3));
    CHECK_EQ(Typed64Target<9>(1, 2), std::uint64_t{0xAABBCCDDEEFF0011ULL});
    CHECK_EQ(g_original_side_effects, std::uint32_t{2});
    CHECK_EQ(g_original64_side_effects, std::uint32_t{1});
    CHECK_EQ(sink32.events.size(), std::size_t{1});
    CHECK_EQ(sink64.events.size(), std::size_t{2});

    // The slot capacity is shared: one slot is already owned by the U64
    // provider, so seven more providers fill the registry, alternating
    // signatures. The ninth live provider of either signature fails.
    std::vector<std::unique_ptr<Provider>> providers32;
    std::vector<std::unique_ptr<Provider64>> providers64;
    const std::array<TargetFn, 3> more_u32_targets{
        &Typed32Target<20>, &Typed32Target<21>, &Typed32Target<22>};
    const std::array<Target64Fn, 3> more_u64_targets{
        &Typed64Target<31>, &Typed64Target<33>, &Typed64Target<35>};
    // created32 + created64 already occupy two slots; five more fill slots
    // three through seven, leaving exactly one slot for the eighth provider.
    for (std::uint32_t i = 0; i < 5; ++i)
    {
        const std::size_t target_index = static_cast<std::size_t>(i / 2u);
        if ((i % 2u) == 0u)
        {
            const Config config{Point(9500 + i), EventKind::Valid(350 + i),
                                more_u32_targets[target_index], i};
            Result<std::unique_ptr<Provider>> created = Provider::Create(config);
            CHECK_OK(created);
            if (created)
            {
                providers32.push_back(std::move(*created));
            }
        }
        else
        {
            const Config64 config{Point(9500 + i), EventKind::Valid(350 + i),
                                  more_u64_targets[target_index], i};
            Result<std::unique_ptr<Provider64>> created = Provider64::Create(config);
            CHECK_OK(created);
            if (created)
            {
                providers64.push_back(std::move(*created));
            }
        }
    }
    // 1 existing U64 provider + 6 new providers = 7 slots occupied; one more
    // U32 provider fills the eighth slot, and then any ninth provider fails.
    {
        Result<std::unique_ptr<Provider>> eighth = Provider::Create(MakeConfig<23>(9599, 399, 7));
        CHECK_OK(eighth);
        if (eighth)
        {
            providers32.push_back(std::move(*eighth));
        }
    }
    CHECK_ERR_MSG(Provider::Create(MakeConfig<24>(9600, 400, 8)), ErrorKind::Conflict,
                  "safetyhook provider slot table is full");
    Config64 overflow64 = MakeConfig64<25>(9601, 401, 9);
    CHECK_ERR_MSG(Provider64::Create(overflow64), ErrorKind::Conflict,
                  "safetyhook provider slot table is full");

    // Releasing one provider of either signature frees one shared slot.
    providers32.clear();
    {
        Result<std::unique_ptr<Provider>> after_release = Provider::Create(MakeConfig<24>(9600, 400, 8));
        CHECK_OK(after_release);
    }
    providers64.clear();
    sink64.verdict = IngressVerdict{};
    CHECK_OK((*created64)->Uninstall(DetailUninstall(point64, token64, list64)));
    g_original64_side_effects = 0;
    CHECK_EQ(Typed64Target<9>(1, 2), std::uint64_t{1u * 3u + 2u * 5u + 9u});
    CHECK_EQ(g_original64_side_effects, std::uint32_t{1});
}

} // namespace

int main()
{
    std::cout << std::unitbuf;
    struct TestCase
    {
        const char* name;
        void (*run)();
    };
    const TestCase tests[] = {
        {"u32_types_capabilities_and_claims", TestTypesCapabilitiesAndClaims},
        {"u32_slot_registry_capacity", TestSlotRegistryCapacity},
        {"u32_direct_install_uninstall_and_verdicts", TestDirectInstallUninstallAndVerdicts},
        {"u32_install_validation", TestInstallValidation},
        {"u32_install_failure_leaves_no_residue", TestInstallFailureLeavesNoResidue},
        {"u32_runtime_end_to_end", TestRuntimeEndToEnd},
        {"u32_provider_destructor_cleans_up", TestProviderDestructorCleansUp},
        {"shared_registry_across_u32_and_u64_signatures", TestSharedRegistryAcrossSignatures},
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
    std::cout << "safetyhook u32 provider tests: " << g_checks << " checks, " << g_failures << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
