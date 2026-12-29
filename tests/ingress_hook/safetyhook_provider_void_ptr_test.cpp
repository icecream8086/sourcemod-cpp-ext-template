// Host tests for the SafetyHookProvider void pointer signature
// (void(const void*, const void*)) on Linux x86_64 and Linux x86 32-bit
// (i386), using the real SafetyHook/Zydis static archives.
//
// This signature matches the Linux i386 C++ member-function ABI used by the
// L4D2 reference binding's CBaseEntity::TakeDamage hook point: `this` and
// `const CTakeDamageInfo&` are passed on the stack, void return. The detour
// forwards the original pointer arguments to the trampoline unchanged and
// never places them into IngressEvent (arg_count == 0, args all zero).

#include "binding/ingress/safetyhook_provider.h"

#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iostream>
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

using Provider = SafetyHookProvider<TypedInlineVoidPtrPtrSignature>;
using Config = SafetyHookProviderConfig<TypedInlineVoidPtrPtrSignature>;
using TargetFn = TypedInlineVoidPtrPtrSignature;

constexpr IngressMode Intercept = IngressMode::Intercept;
constexpr IngressMode Observe = IngressMode::Observe;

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
// Real, hookable void pointer target functions with large optnone bodies.
// ---------------------------------------------------------------------------

volatile std::uint32_t g_original_side_effects = 0;
volatile const void* g_last_self = nullptr;
volatile const void* g_last_info = nullptr;

template <int Tag>
__attribute__((noinline, optnone)) void TypedVoidTarget(const void* self, const void* info)
{
    g_original_side_effects = g_original_side_effects + 1u;
    g_last_self = self;
    g_last_info = info;
    const std::uintptr_t self_bits = reinterpret_cast<std::uintptr_t>(self);
    const std::uintptr_t info_bits = reinterpret_cast<std::uintptr_t>(info);
    volatile std::uintptr_t mix = self_bits * 3u + info_bits * 5u + static_cast<std::uintptr_t>(Tag);
    (void)mix;
    volatile std::uintptr_t mix2 = (self_bits ^ 0x5a5a5a5au) + (info_bits << 1u);
    (void)mix2;
    volatile std::uintptr_t mix3 = self_bits + info_bits + static_cast<std::uintptr_t>(Tag);
    (void)mix3;
}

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
    return Config{Point(point), EventKind::Valid(kind), &TypedVoidTarget<Tag>, source};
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

struct ScriptedHandler final : IngressHandler
{
    IngressVerdict verdict{};
    std::vector<IngressEvent> events{};
    int calls = 0;
    bool throw_on_call = false;

    [[nodiscard]] IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++calls;
        events.push_back(event);
        if (throw_on_call)
        {
            throw std::runtime_error("scripted handler failure");
        }
        return verdict;
    }
};

// ---------------------------------------------------------------------------
// Test 1: types, creation validation, status and capabilities.
// ---------------------------------------------------------------------------

void TestTypesAndCreation()
{
    static_assert(IsSafetyHookPlatformSupported(), "these tests require Linux x86 (32-bit or 64-bit)");
    static_assert(std::is_same_v<Provider::Function, TargetFn>);
    static_assert(std::is_same_v<Provider::Traits::Return, void>);
    static_assert(std::is_same_v<Provider::Traits::Argument, const void*>);
    static_assert(Provider::Traits::kArity == 2);
    static_assert(!Provider::Traits::kExposeArguments);
    CHECK(std::string_view(Provider::Traits::kName) == std::string_view("void(const void*, const void*)"));

    {
        const Config config{Point(9001), EventKind::Valid(300), nullptr, 0};
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider requires a non-null target function");
    }
    {
        Config config = Config{ForgedZero<HookPointId>(), EventKind::Valid(360), &TypedVoidTarget<1>, 0};
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider requires a valid hook point");
    }
    {
        Config config = Config{Point(9501), ForgedZero<EventKind>(), &TypedVoidTarget<1>, 0};
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider requires a valid event kind");
    }
    {
        static std::uint32_t data_storage = 0;
        Config config = MakeConfig<1>(9501, 360);
        config.target = reinterpret_cast<TargetFn>(&data_storage);
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider target is not readable executable code");
    }
    {
        Config config = MakeConfig<1>(9501, 360);
        config.target = reinterpret_cast<TargetFn>(static_cast<std::uintptr_t>(0x1000));
        CHECK_ERR_MSG(Provider::Create(config), ErrorKind::InvalidArgument,
                      "safetyhook provider target is not readable executable code");
    }
    Result<std::unique_ptr<Provider>> created = Provider::Create(MakeConfig<1>(9501, 360, 9));
    CHECK_OK(created);
    if (!created)
    {
        return;
    }
    CHECK((*created)->Status().verified);
    CHECK((*created)->Status().available);
    const std::vector<IngressCapability> capabilities = (*created)->Capabilities();
    CHECK_EQ(capabilities.size(), std::size_t{1});
    if (capabilities.size() == 1)
    {
        CHECK(capabilities.front() == InterceptCap(EventKind::Valid(360)));
    }
}

// ---------------------------------------------------------------------------
// Test 2: direct Install/Uninstall, pointer forwarding, void verdict
// semantics, fail-closed sink errors/exceptions and token handling.
// ---------------------------------------------------------------------------

void TestDirectInstallVerdictsAndTokens()
{
    Result<std::unique_ptr<Provider>> created = Provider::Create(MakeConfig<2>(9502, 362, 77));
    CHECK_OK(created);
    if (!created)
    {
        return;
    }
    Provider& provider = **created;
    const HookPointId point = Point(9502);
    const EventKind kind = EventKind::Valid(362);
    const IngressCapability capability = InterceptCap(kind);
    const std::array<IngressCapability, 1> capability_list{capability};
    const std::span<const IngressCapability> capabilities(capability_list);
    const void* const self = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x11112222u));
    const void* const info = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x33334444u));
    const void* const other_self = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x12345678u));

    // Before Install the target is untouched and no sink exists.
    g_original_side_effects = 0;
    g_last_self = nullptr;
    g_last_info = nullptr;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK(g_last_self == self);
    CHECK(g_last_info == info);

    RecordingSink sink;
    const HookToken token1 = Token(9502, 11, 1);
    CHECK_OK(provider.Install(DetailInstall(point, token1, capabilities, &sink)));
    CHECK_EQ(sink.events.size(), std::size_t{0});

    // Ignore (default): original runs with the exact pointer arguments, event
    // is self-contained with arg_count 0 and zero args; pointers are not
    // exposed through the event envelope.
    g_original_side_effects = 0;
    g_last_self = nullptr;
    g_last_info = nullptr;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK(g_last_self == self);
    CHECK(g_last_info == info);
    CHECK_EQ(sink.events.size(), std::size_t{1});
    if (!sink.events.empty())
    {
        IngressEvent expected{token1, kind, Intercept};
        expected.source = 77;
        expected.sequence = 1;
        expected.arg_count = 0;
        expected.args = {std::uint64_t{0}, std::uint64_t{0}, std::uint64_t{0}, std::uint64_t{0}};
        expected.data_size = 0;
        CHECK(sink.events.front() == expected);
        CHECK_EQ(sink.events.front().arg_count, std::uint32_t{0});
        CHECK_EQ(sink.events.front().args.at(0), std::uint64_t{0});
        CHECK_EQ(sink.events.front().args.at(1), std::uint64_t{0});
        CHECK_EQ(sink.events.front().data_size, std::uint32_t{0});
    }

    // Override: original still runs with the exact pointers; there is no
    // return value to replace.
    sink.verdict = IngressVerdict{IngressDecision::Override, 0xDEADBEEFULL};
    g_original_side_effects = 0;
    g_last_self = nullptr;
    g_last_info = nullptr;
    TypedVoidTarget<2>(other_self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK(g_last_self == other_self);
    CHECK(g_last_info == info);
    CHECK_EQ(sink.events.size(), std::size_t{2});
    if (sink.events.size() == 2)
    {
        CHECK_EQ(sink.events.back().sequence, std::uint64_t{2});
        CHECK_EQ(sink.events.back().arg_count, std::uint32_t{0});
        const std::array<std::uint64_t, kIngressMaxArgs> zero_args{};
        CHECK(sink.events.back().args == zero_args);
    }

    // Supercede: original does not run at all.
    sink.verdict = IngressVerdict{IngressDecision::Supercede, 0x1234ULL};
    g_original_side_effects = 0;
    g_last_self = other_self;
    g_last_info = info;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{0});
    CHECK(g_last_self == other_self);
    CHECK_EQ(sink.events.size(), std::size_t{3});
    if (sink.events.size() == 3)
    {
        CHECK_EQ(sink.events.back().sequence, std::uint64_t{3});
        CHECK(sink.events.back().token == token1);
    }

    // Sink error: fail closed as Ignore -> original runs.
    sink.verdict = IngressVerdict{IngressDecision::Supercede, 1};
    sink.return_error = true;
    g_original_side_effects = 0;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), std::size_t{4});
    sink.return_error = false;

    // Sink exception: never escapes into the caller; fail closed.
    sink.throw_exception = true;
    g_original_side_effects = 0;
    bool escaped = false;
    try
    {
        TypedVoidTarget<2>(self, info);
    }
    catch (...)
    {
        escaped = true;
    }
    CHECK(!escaped);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(sink.events.size(), std::size_t{5});
    sink.throw_exception = false;

    // Unknown decision value: fail closed as Ignore.
    sink.raw_decision = 99;
    g_original_side_effects = 0;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
   CHECK_EQ(sink.events.size(), std::size_t{6});
    sink.raw_decision = -1;
    sink.verdict = IngressVerdict{};

    // Duplicate install is rejected and leaves the live install untouched.
    RecordingSink other_sink;
    CHECK_ERR_MSG(provider.Install(DetailInstall(point, Token(9502, 12, 2), capabilities, &other_sink)),
                  ErrorKind::Conflict, "safetyhook provider is already installed");
    sink.verdict = IngressVerdict{IngressDecision::Supercede, 0};
    g_original_side_effects = 0;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{0});
    CHECK_EQ(sink.events.size(), std::size_t{7});
    CHECK_EQ(other_sink.events.size(), std::size_t{0});
    CHECK(sink.events.back().token == token1);
    sink.verdict = IngressVerdict{};

    // Stale/foreign tokens are idempotent no-ops and never disturb the live
    // install.
    const std::array<HookToken, 4> foreign_tokens{
        Token(9502, 11, 99), Token(9502, 99, 1), Token(9503, 11, 1), ForgedZeroToken()};
    for (const HookToken& foreign : foreign_tokens)
    {
        CHECK_OK(provider.Uninstall(DetailUninstall(point, foreign, capabilities)));
        sink.verdict = IngressVerdict{IngressDecision::Supercede, 0};
        g_original_side_effects = 0;
        TypedVoidTarget<2>(self, info);
        CHECK_EQ(g_original_side_effects, std::uint32_t{0});
        CHECK_EQ(other_sink.events.size(), std::size_t{0});
    }
    sink.verdict = IngressVerdict{};

    // Matching uninstall restores the original and stops delivery.
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token1, capabilities)));
    const std::size_t events_before_uninstall = sink.events.size();
    g_original_side_effects = 0;
    g_last_self = nullptr;
    g_last_info = nullptr;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK(g_last_self == self);
    CHECK(g_last_info == info);
    CHECK_EQ(sink.events.size(), events_before_uninstall);
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token1, capabilities)));

    // Reinstall with a new token: sequence restarts at 1 and an old token
    // uninstall never tears down the new install.
    RecordingSink second_sink;
    const HookToken token2 = Token(9502, 12, 2);
    CHECK_OK(provider.Install(DetailInstall(point, token2, capabilities, &second_sink)));
    second_sink.verdict = IngressVerdict{IngressDecision::Supercede, 0};
    g_original_side_effects = 0;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{0});
    CHECK_EQ(second_sink.events.size(), std::size_t{1});
    CHECK(second_sink.events.front().token == token2);
    CHECK_EQ(second_sink.events.front().sequence, std::uint64_t{1});
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token1, capabilities)));
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(second_sink.events.size(), std::size_t{2});
    CHECK(second_sink.events.back().token == token2);
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token2, capabilities)));
    g_original_side_effects = 0;
    TypedVoidTarget<2>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(second_sink.events.size(), std::size_t{2});
}

// ---------------------------------------------------------------------------
// Test 3: real IngressRuntime end to end with the void pointer signature.
// ---------------------------------------------------------------------------

void TestRuntimeEndToEnd()
{
    Result<std::unique_ptr<Provider>> created = Provider::Create(MakeConfig<3>(9600, 363, 33));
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
    if (runtime == nullptr)
    {
        return;
    }
    const HookPointId point = Point(9600);
    const EventKind kind = EventKind::Valid(363);
    const IngressCapability capability = InterceptCap(kind);
    const std::array<IngressCapability, 1> capability_list{capability};
    const std::span<const IngressCapability> capabilities(capability_list);
    const void* const self = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x55667788u));
    const void* const info = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x99aabbccu));

    CHECK(runtime->Status().verified);
    CHECK(runtime->Status().available);
    CHECK(runtime->Supports(capability));
    CHECK(!runtime->Supports(IngressCapability{kind, Observe, false}));
    CHECK(!runtime->Supports(IngressCapability{kind, Intercept, false}));
    CHECK(runtime->ActiveToken(point) == std::nullopt);
    CHECK(runtime->HookStateOf(point) == HookPointState::Idle);

    // Invalid requests fail closed before touching the target.
    {
        const std::array<IngressCapability, 1> observe{IngressCapability{kind, Observe, false}};
        CHECK_ERR(InstallRaw(*runtime, RuntimeInstall(point, Session(66), observe, nullptr)),
                  ErrorKind::Permission);
        g_original_side_effects = 0;
        TypedVoidTarget<3>(self, info);
        CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    }

    ScriptedHandler handler;
    auto installed = InstallRaw(*runtime, RuntimeInstall(point, Session(66), capabilities, &handler));
    CHECK_OK(installed);
    if (!installed)
    {
        return;
    }
    const HookToken token = *installed;
    CHECK(runtime->IsActive(token));
    CHECK(runtime->SubscriberCount(point) == std::size_t{1});

    // Ignore through runtime: full event envelope, pointers still forwarded.
    g_original_side_effects = 0;
    g_last_self = nullptr;
    g_last_info = nullptr;
    TypedVoidTarget<3>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK(g_last_self == self);
    CHECK(g_last_info == info);
    CHECK_EQ(handler.calls, 1);
    CHECK_EQ(handler.events.size(), std::size_t{1});
    if (!handler.events.empty())
    {
        IngressEvent expected{token, kind, Intercept};
        expected.source = 33;
        expected.sequence = 1;
        expected.arg_count = 0;
        expected.data_size = 0;
        CHECK(handler.events.front() == expected);
    }

    // Override through runtime: original side effect happens.
    handler.verdict = IngressVerdict{IngressDecision::Override, 0x123456789ULL};
    g_original_side_effects = 0;
    TypedVoidTarget<3>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, 2);

    // Supercede through runtime: original skipped.
    handler.verdict = IngressVerdict{IngressDecision::Supercede, 1u};
    g_original_side_effects = 0;
    TypedVoidTarget<3>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{0});
    CHECK_EQ(handler.calls, 3);

    // Handler exception: runtime rejects the emit, provider fails closed as
    // Ignore, so the original still runs and nothing escapes.
    handler.verdict = IngressVerdict{IngressDecision::Supercede, 1u};
    handler.throw_on_call = true;
    g_original_side_effects = 0;
    bool escaped = false;
    try
    {
        TypedVoidTarget<3>(self, info);
    }
    catch (...)
    {
        escaped = true;
    }
    CHECK(!escaped);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, 4);
    handler.throw_on_call = false;
    handler.verdict = IngressVerdict{};

    CHECK_OK(runtime->Uninstall(token));
    g_original_side_effects = 0;
    TypedVoidTarget<3>(self, info);
    CHECK_EQ(g_original_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, 4);
}

// ---------------------------------------------------------------------------
// Test 4: failed SafetyHook decode leaves no install state; the same provider
// succeeds after the target holds decodable instructions, then uninstall
// restores the stub bytes.
// ---------------------------------------------------------------------------

alignas(4096) std::array<std::uint8_t, 4096> g_void_stub_page{};

void TestInstallFailureNoResidue()
{
    auto* const page_bytes = g_void_stub_page.data();
    std::span<std::uint8_t> stub(g_void_stub_page);
    std::ranges::fill(stub, std::uint8_t{0xFF});
    int protect_result =
        ::mprotect(reinterpret_cast<void*>(page_bytes), g_void_stub_page.size(),
                   PROT_READ | PROT_EXEC);
    CHECK_EQ(protect_result, 0);
    if (protect_result != 0)
    {
        return;
    }
    std::array<std::uint8_t, 16> before{};
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        before.at(i) = g_void_stub_page.at(i);
    }

    Config config = MakeConfig<4>(9604, 364, 7);
    config.target = reinterpret_cast<TargetFn>(page_bytes);
    Result<std::unique_ptr<Provider>> created = Provider::Create(config);
    CHECK_OK(created);
    if (!created)
    {
        (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_void_stub_page.size(),
                         PROT_READ | PROT_WRITE);
        return;
    }
    Provider& provider = **created;
    const HookPointId point = Point(9604);
    const std::array<IngressCapability, 1> capability_list{InterceptCap(EventKind::Valid(364))};
    const std::span<const IngressCapability> capabilities(capability_list);
    const HookToken token = Token(9604, 41, 1);
    RecordingSink sink;
    const auto request = DetailInstall(point, token, capabilities, &sink);

    CHECK_ERR_MSG(provider.Install(request), ErrorKind::Internal,
                  "safetyhook InlineHook::create failed: FAILED_TO_DECODE_INSTRUCTION");
    CHECK_ERR_MSG(provider.Install(request), ErrorKind::Internal,
                  "safetyhook InlineHook::create failed: FAILED_TO_DECODE_INSTRUCTION");
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token, capabilities)));
    CHECK_EQ(sink.events.size(), std::size_t{0});
    CHECK(provider.Status().verified);
    CHECK(provider.Status().available);
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        CHECK_EQ(g_void_stub_page.at(i), before.at(i));
    }

    // Replace the invalid bytes with a valid tiny void function for the
    // current architecture, then retry with the same provider and token.
#if defined(__i386__)
    const std::array<std::uint8_t, 8> valid_stub{0x55, 0x89, 0xe5, 0x5d, 0xc3, 0x90, 0x90, 0x90};
#else
    const std::array<std::uint8_t, 8> valid_stub{0x55, 0x48, 0x89, 0xe5, 0x5d, 0xc3, 0x90, 0x90};
#endif
    protect_result =
        ::mprotect(reinterpret_cast<void*>(page_bytes), g_void_stub_page.size(),
                   PROT_READ | PROT_WRITE);
    CHECK_EQ(protect_result, 0);
    if (protect_result != 0)
    {
        created->reset();
        return;
    }
    std::ranges::copy(valid_stub, stub.begin());
    protect_result =
        ::mprotect(reinterpret_cast<void*>(page_bytes), g_void_stub_page.size(),
                   PROT_READ | PROT_EXEC);
    CHECK_EQ(protect_result, 0);
    if (protect_result != 0)
    {
        created->reset();
        (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_void_stub_page.size(),
                         PROT_READ | PROT_WRITE);
        return;
    }
    CHECK_OK(provider.Install(request));
    sink.verdict = IngressVerdict{IngressDecision::Supercede, 1u};
    config.target(nullptr, nullptr);
    CHECK_EQ(sink.events.size(), std::size_t{1});
    sink.verdict = IngressVerdict{};
    config.target(nullptr, nullptr); // Ignore: runs the trampoline stub
    CHECK_EQ(sink.events.size(), std::size_t{2});
    if (sink.events.size() == 2)
    {
        CHECK(sink.events.front().token == token);
        CHECK(sink.events.back().token == token);
        CHECK_EQ(sink.events.back().sequence, std::uint64_t{2});
        CHECK_EQ(sink.events.back().arg_count, std::uint32_t{0});
    }
    CHECK_OK(provider.Uninstall(DetailUninstall(point, token, capabilities)));
    config.target(nullptr, nullptr); // restored original stub
    CHECK_EQ(sink.events.size(), std::size_t{2});
    created->reset();
    (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_void_stub_page.size(),
                     PROT_READ | PROT_WRITE);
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
        {"types_and_creation", TestTypesAndCreation},
        {"direct_install_verdicts_and_tokens", TestDirectInstallVerdictsAndTokens},
        {"runtime_end_to_end", TestRuntimeEndToEnd},
        {"install_failure_no_residue", TestInstallFailureNoResidue},
    };
    for (const TestCase& test : tests)
    {
        const int failures_before = g_failures;
        const int checks_before = g_checks;
        test.run();
        if (g_failures == failures_before)
        {
            std::cout << "[PASS] " << test.name << " (" << (g_checks - checks_before) << " checks)\n";
        }
        else
        {
            std::cout << "[FAIL] " << test.name << " (" << (g_failures - failures_before)
                      << " failures, " << (g_checks - checks_before) << " checks)\n";
        }
    }
    std::cout << "void pointer safetyhook provider tests: " << g_checks << " checks, " << g_failures
              << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
