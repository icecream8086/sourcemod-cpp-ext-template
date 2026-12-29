// Host-side tests for the zero-hook HostCallbackProvider and safe-point driver.
//
// These tests are SDK-free: they compile without any SourceMod/HL2SDK/hook
// header and never claim that a real server ran. The SourceMod adapter
// (src/binding/ingress/sourcemod_host_callback.cpp) is only compile-verified
// with the strict Clang toolchain; here an injectable fake port simulates host callback
// timing on the owning main thread.
//
// Build (strict Clang configuration, artifacts outside the source tree):
//   clang++-strict -std=c++20 -Wall -Wextra -Werror -Wpedantic \
//     -Iinclude -Isrc -Isrc/runtime -Ithird_party/tl_expected/include \
//     -Itests/ingress -Itests/ingress_host \
//     tests/ingress_host/test_host_callback_provider.cpp \
//     src/binding/ingress/host_callback_provider.cpp \
//     src/runtime/ingress/ingress_runtime.cpp \
//     -o /tmp/template_host_callback_test
//   /tmp/template_host_callback_test

#include "fake_host_callbacks.h"
#include "fake_provider.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

using namespace template_ext;
using namespace template_ext::test;
namespace binding = template_ext::binding;
namespace detail = template_ext::ingress_detail;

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
        const auto result_ = (expr);                                                                                   \
        if (!result_)                                                                                                  \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " failed: " + result_.error().message);             \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR(expr, expected_kind)                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        const auto result_ = (expr);                                                                                   \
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
[[nodiscard]] constexpr InstallGeneration InstallGen(std::uint64_t id) noexcept { return InstallGeneration::Valid(id); }

[[nodiscard]] HookToken Token(std::uint32_t point, std::uint64_t session, std::uint64_t install)
{
    return HookToken{Point(point), Session(session), InstallGen(install)};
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

[[nodiscard]] IngressCapability Cap(EventKind kind, IngressMode mode, bool synchronous)
{
    return IngressCapability{kind, mode, synchronous};
}

[[nodiscard]] std::vector<IngressCapability> AllCaps()
{
    return std::vector<IngressCapability>{
        Cap(event_kinds::ClientConnected, Observe, false),
        Cap(event_kinds::ClientPutInServer, Observe, false),
        Cap(event_kinds::ClientDisconnected, Observe, false),
        Cap(event_kinds::ServerActivated, Observe, false),
        Cap(event_kinds::GameFrame, Observe, true),
    };
}

[[nodiscard]] IngressInstallRequest MakeInstall(HookPointId point, SessionGeneration session,
                                                std::span<const IngressCapability> capabilities,
                                                IngressHandler* handler = nullptr)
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

[[nodiscard]] detail::IngressProviderInstallRequest MakeDirectInstall(
    HookPointId point, HookToken token, std::span<const IngressCapability> capabilities,
    detail::IIngressEventSink* sink)
{
    return detail::IngressProviderInstallRequest{point, token, capabilities, sink};
}

[[nodiscard]] detail::IngressProviderUninstallRequest MakeDirectUninstall(
    HookPointId point, HookToken token, std::span<const IngressCapability> capabilities)
{
    return detail::IngressProviderUninstallRequest{point, token, capabilities};
}

[[nodiscard]] Result<void> InstallDirect(binding::HostCallbackProvider& provider,
                                         detail::IIngressEventSink& sink, const HookToken& token,
                                         std::span<const IngressCapability> capabilities)
{
    return provider.Install(MakeDirectInstall(token.point, token, capabilities, &sink));
}

[[nodiscard]] Result<void> UninstallDirect(binding::HostCallbackProvider& provider,
                                           const HookToken& token,
                                           std::span<const IngressCapability> capabilities)
{
    return provider.Uninstall(MakeDirectUninstall(token.point, token, capabilities));
}

class RecordingHandler final : public IngressHandler
{
public:
    IngressVerdict OnEvent(const IngressEvent& event) override
    {
        events.push_back(event);
        return IngressVerdict{};
    }

    std::vector<IngressEvent> events;
};

void CheckEvent(const IngressEvent& event, const HookToken& token, EventKind kind,
                std::uint32_t source, std::uint64_t arg0)
{
    CHECK(event.token == token);
    CHECK(event.kind == kind);
    CHECK(event.mode == Observe);
    CHECK_EQ(event.source, source);
    CHECK_EQ(event.arg_count, std::uint32_t{1});
    CHECK_EQ(event.args[0], arg0);
    CHECK_EQ(event.args[1], std::uint64_t{0});
    CHECK_EQ(event.args[2], std::uint64_t{0});
    CHECK_EQ(event.args[3], std::uint64_t{0});
    CHECK_EQ(event.data_size, std::uint32_t{0});
    for (const std::byte value : event.data)
    {
        CHECK(value == std::byte{0});
    }
}

// Provider owned directly by the test (not by a runtime) plus an empty
// IngressRuntime used only as the bound safe-point drain target. Events go to
// the recording stand-alone sink.
struct DirectHost
{
    std::shared_ptr<FakeHostPortState> port_state = std::make_shared<FakeHostPortState>();
    std::shared_ptr<RecordingSinkState> sink_state = std::make_shared<RecordingSinkState>();
    std::unique_ptr<IngressRuntime> drain_runtime;
    RecordingEventSink sink;
    std::unique_ptr<binding::HostCallbackProvider> provider;

    DirectHost()
        : drain_runtime(detail::MakeIngressRuntime(detail::IngressRuntimeDependencies{})), sink(sink_state)
    {
        auto port = std::make_unique<FakeHostCallbackPort>(port_state);
        provider = std::make_unique<binding::HostCallbackProvider>(std::move(port));
        provider->BindSafePoint(*drain_runtime);
    }
};

binding::HostCallbackProvider* AddHostProvider(detail::IngressRuntimeDependencies& deps,
                                               const std::shared_ptr<FakeHostPortState>& port_state)
{
    deps.providers.push_back(std::make_unique<binding::HostCallbackProvider>(
        std::make_unique<FakeHostCallbackPort>(port_state)));
    return static_cast<binding::HostCallbackProvider*>(deps.providers.back().get());
}

// Real IngressRuntime owning one HostCallbackProvider backed by the fake port;
// safe point bound to that runtime after creation (composition-root wiring).
struct RuntimeHost
{
    std::shared_ptr<FakeHostPortState> port_state = std::make_shared<FakeHostPortState>();
    binding::HostCallbackProvider* provider = nullptr;
    std::unique_ptr<IngressRuntime> runtime;

    explicit RuntimeHost(std::size_t queue_capacity = 64,
                         std::size_t max_events = binding::HostSafePointDriver::kDrainAll)
    {
        detail::IngressRuntimeDependencies deps;
        deps.config.queue_capacity = queue_capacity;
        provider = AddHostProvider(deps, port_state);
        runtime = detail::MakeIngressRuntime(std::move(deps));
        provider->BindSafePoint(*runtime, max_events);
    }
};

void TestCapabilityMatrixAndStatusFailClosed()
{
    const std::vector<IngressCapability> expected = AllCaps();
    const std::span<const IngressCapability> advertised = binding::HostCallbackCapabilities();
    CHECK_EQ(advertised.size(), std::size_t{5});
    const std::vector<IngressCapability> advertised_vector(advertised.begin(), advertised.end());
    CHECK(advertised_vector == expected);
    for (const IngressCapability& capability : advertised)
    {
        CHECK(capability.mode == Observe);
        CHECK(!(capability.event_kind == event_kinds::SoundEmit));
        CHECK(!(capability.event_kind == event_kinds::Damage));
        CHECK(!(capability.mode == Intercept));
    }
    CHECK(advertised[0] == Cap(event_kinds::ClientConnected, Observe, false));
    CHECK(advertised[1] == Cap(event_kinds::ClientPutInServer, Observe, false));
    CHECK(advertised[2] == Cap(event_kinds::ClientDisconnected, Observe, false));
    CHECK(advertised[3] == Cap(event_kinds::ServerActivated, Observe, false));
    CHECK(advertised[4] == Cap(event_kinds::GameFrame, Observe, true));

    // Null port: permanently unavailable, fail closed.
    {
        binding::HostCallbackProvider null_provider(nullptr);
        const IngressStatus status = null_provider.Status();
        CHECK(!status.verified);
        CHECK(!status.available);
        CHECK(!status.detail.empty());
        CHECK(null_provider.Capabilities().empty());
        CHECK(!null_provider.Installed());
        const std::vector<IngressCapability> caps{Cap(event_kinds::ClientConnected, Observe, false)};
        const auto sink_state = std::make_shared<RecordingSinkState>();
        RecordingEventSink sink(sink_state);
        CHECK_ERR(InstallDirect(null_provider, sink, Token(1, 1, 1), caps), ErrorKind::Permission);
        CHECK_OK(UninstallDirect(null_provider, Token(1, 1, 1), caps));
        CHECK(sink_state->posted.empty());
        CHECK(sink_state->emitted.empty());
    }

    // Fake port availability drives verified/available.
    {
        DirectHost host;
        const IngressStatus ready = host.provider->Status();
        CHECK(ready.verified);
        CHECK(ready.available);
        CHECK(!ready.detail.empty());
        CHECK(host.provider->Capabilities() == expected);
        CHECK(!host.provider->Installed());

        host.port_state->status = IngressStatus{false, false, "host not loaded"};
        const IngressStatus unavailable = host.provider->Status();
        CHECK(!unavailable.verified);
        CHECK(!unavailable.available);
        CHECK(unavailable.detail.find("host not loaded") != std::string::npos);
        CHECK(host.provider->Capabilities().empty());
        CHECK_ERR(InstallDirect(*host.provider, host.sink, Token(1, 1, 1), expected), ErrorKind::Permission);
        CHECK_EQ(host.port_state->register_client_calls, 0);
        CHECK_EQ(host.port_state->register_frame_calls, 0);
        CHECK(!host.provider->Installed());

        for (const IngressStatus& partial :
             {IngressStatus{true, false, "available=false"}, IngressStatus{false, true, "verified=false"}})
        {
            host.port_state->status = partial;
            CHECK(!host.provider->Status().verified);
            CHECK(!host.provider->Status().available);
            CHECK(host.provider->Capabilities().empty());
            CHECK_ERR(InstallDirect(*host.provider, host.sink, Token(1, 1, 1), expected), ErrorKind::Permission);
        }
        CHECK_EQ(host.port_state->register_client_calls, 0);

        host.port_state->status = IngressStatus{true, true, "restored"};
        host.port_state->throw_on_status = true;
        CHECK(!host.provider->Status().verified);
        CHECK(!host.provider->Status().available);
        CHECK(host.provider->Capabilities().empty());
        CHECK_ERR(InstallDirect(*host.provider, host.sink, Token(1, 1, 1), expected), ErrorKind::Permission);
        CHECK_EQ(host.port_state->register_client_calls, 0);
        CHECK_EQ(host.port_state->register_frame_calls, 0);

        host.port_state->throw_on_status = false;
        CHECK(host.provider->Status().verified);
        CHECK(host.provider->Status().available);
        CHECK(host.provider->Capabilities() == expected);
    }

    // Runtime view over a null-port host provider is fail-closed too.
    {
        detail::IngressRuntimeDependencies deps;
        deps.providers.push_back(std::make_unique<binding::HostCallbackProvider>(nullptr));
        const std::unique_ptr<IngressRuntime> runtime = detail::MakeIngressRuntime(std::move(deps));
        const IngressStatus status = runtime->Status();
        CHECK(!status.verified);
        CHECK(!status.available);
        CHECK(runtime->Capabilities().empty());
        RecordingHandler handler;
        const std::vector<IngressCapability> caps{Cap(event_kinds::ClientConnected, Observe, false)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps, &handler)), ErrorKind::Permission);
        CHECK(runtime->HookStateOf(Point(1)) == HookPointState::Idle);
    }
}

void TestRuntimeCapabilitiesAndUnsupportedRequests()
{
    RuntimeHost host;
    const std::vector<IngressCapability> expected = AllCaps();
    const IngressStatus status = host.runtime->Status();
    CHECK(status.verified);
    CHECK(status.available);
    CHECK(!status.detail.empty());
    CHECK(host.runtime->Capabilities() == expected);
    CHECK_EQ(host.runtime->QueueCapacity(), std::size_t{64});

    RecordingHandler handler;

    // Requests outside the advertised matrix fail before provider Install.
    const std::vector<IngressCapability> unsupported{
        Cap(event_kinds::SoundEmit, Observe, false),
        Cap(event_kinds::Damage, Observe, false),
        Cap(event_kinds::ClientConnected, Intercept, true),
        Cap(event_kinds::GameFrame, Intercept, true),
        Cap(event_kinds::ClientConnected, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
        Cap(event_kinds::ServerActivated, Observe, true),
    };
    for (const IngressCapability& capability : unsupported)
    {
        const std::array<IngressCapability, 1> single{capability};
        CHECK_ERR(InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), single, &handler)),
                  ErrorKind::Permission);
    }

    const std::vector<IngressCapability> malformed{
        Cap(ForgedZero<EventKind>(), Observe, false),
        Cap(event_kinds::ClientConnected, static_cast<IngressMode>(7), false),
        Cap(event_kinds::ClientConnected, Intercept, false),
    };
    for (const IngressCapability& capability : malformed)
    {
        const std::array<IngressCapability, 1> single{capability};
        CHECK_ERR(InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), single, &handler)),
                  ErrorKind::InvalidArgument);
    }

    CHECK(host.runtime->Status().verified);
    CHECK(host.runtime->Status().available);
    CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Idle);
    CHECK(!host.runtime->ActiveToken(Point(1)).has_value());
    CHECK(!host.runtime->FaultedToken(Point(1)).has_value());
    CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
    CHECK_EQ(host.port_state->register_client_calls, 0);
    CHECK_EQ(host.port_state->register_frame_calls, 0);
    CHECK_EQ(host.port_state->unregister_client_calls, 0);
    CHECK_EQ(host.port_state->unregister_frame_calls, 0);
    CHECK(handler.events.empty());

    // Full supported set installs and reports matching runtime capabilities.
    const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(2), expected, &handler));
    CHECK(installed.has_value());
    if (!installed)
    {
        return;
    }
    const HookToken token = *installed;
    CHECK(token.valid());
    CHECK(token.point == Point(1));
    CHECK(token.session == Session(2));
    CHECK(token.install.valid());
    CHECK_EQ(host.port_state->register_client_calls, 1);
    CHECK_EQ(host.port_state->register_frame_calls, 1);
    CHECK(host.port_state->client_sink != nullptr);
    CHECK(host.port_state->frame_sink != nullptr);
    CHECK(host.provider->Installed());
    CHECK(host.runtime->ActiveToken(Point(1)) == token);
    CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Installed);
    CHECK_EQ(host.runtime->SubscriberCount(Point(1)), expected.size());
    CHECK(host.runtime->Capabilities() == expected);
}

void TestDirectInstallValidationAndSingleActive()
{
    DirectHost host;
    RecordingEventSink second_sink;
    const std::vector<IngressCapability> client_only{Cap(event_kinds::ClientConnected, Observe, false)};
    const std::vector<IngressCapability> mix{
        Cap(event_kinds::GameFrame, Observe, true),
        Cap(event_kinds::ClientConnected, Observe, false),
    };
    const HookToken token1 = Token(10, 2, 1);

    // Invalid request shapes: InvalidArgument, no port calls and no state.
    CHECK_ERR(host.provider->Install(MakeDirectInstall(ForgedZero<HookPointId>(), token1, client_only, &host.sink)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(host.provider->Install(MakeDirectInstall(Point(10), ForgedZeroToken(), client_only, &host.sink)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(host.provider->Install(MakeDirectInstall(Point(11), token1, client_only, &host.sink)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(host.provider->Install(MakeDirectInstall(Point(10), token1, client_only, nullptr)),
              ErrorKind::InvalidArgument);
    CHECK_ERR(host.provider->Install(
                  MakeDirectInstall(Point(10), token1, std::span<const IngressCapability>{}, &host.sink)),
              ErrorKind::InvalidArgument);

    // Malformed capabilities: InvalidArgument.
    const std::vector<IngressCapability> malformed{
        Cap(ForgedZero<EventKind>(), Observe, false),
        Cap(event_kinds::ClientConnected, static_cast<IngressMode>(9), false),
        Cap(event_kinds::ClientConnected, Intercept, false),
    };
    for (const IngressCapability& capability : malformed)
    {
        const std::array<IngressCapability, 1> single{capability};
        CHECK_ERR(InstallDirect(*host.provider, host.sink, token1, single), ErrorKind::InvalidArgument);
    }

    // Well-formed but unsupported/mismatched capabilities: Permission.
    const std::vector<IngressCapability> unsupported{
        Cap(event_kinds::SoundEmit, Observe, false),
        Cap(event_kinds::Damage, Observe, false),
        Cap(event_kinds::ClientConnected, Intercept, true),
        Cap(event_kinds::GameFrame, Intercept, true),
        Cap(event_kinds::ClientConnected, Observe, true),
        Cap(event_kinds::GameFrame, Observe, false),
    };
    for (const IngressCapability& capability : unsupported)
    {
        const std::array<IngressCapability, 1> single{capability};
        CHECK_ERR(InstallDirect(*host.provider, host.sink, token1, single), ErrorKind::Permission);
    }

    CHECK_EQ(host.port_state->register_client_calls, 0);
    CHECK_EQ(host.port_state->register_frame_calls, 0);
    CHECK(!host.provider->Installed());
    CHECK(host.sink_state->posted.empty());
    CHECK(host.sink_state->emitted.empty());

    // A valid install requires a bound safe-point driver (fail closed).
    {
        auto port = std::make_unique<FakeHostCallbackPort>(host.port_state);
        binding::HostCallbackProvider unbound_provider(std::move(port));
        CHECK(!unbound_provider.SafePointDriver().Bound());
        CHECK(!unbound_provider.Status().verified);
        CHECK(!unbound_provider.Status().available);
        CHECK(unbound_provider.Capabilities().empty());
        CHECK_ERR(InstallDirect(unbound_provider, host.sink, token1, client_only), ErrorKind::Permission);
        CHECK_EQ(host.port_state->register_client_calls, 0);
        CHECK_EQ(host.port_state->register_frame_calls, 0);
        CHECK(!unbound_provider.Installed());
        // Standalone driver reports fail-closed Permission.
        const auto drain = unbound_provider.SafePointDriver().Run();
        CHECK(!drain.has_value());
        if (!drain)
        {
            CHECK_EQ(drain.error().kind, ErrorKind::Permission);
        }
    }

    // Successful install (capabilities given out of order are normalized).
    CHECK_OK(InstallDirect(*host.provider, host.sink, token1, mix));
    CHECK(host.provider->Installed());
    CHECK_EQ(host.port_state->register_client_calls, 1);
    CHECK_EQ(host.port_state->register_frame_calls, 1);
    CHECK(host.port_state->client_sink != nullptr);
    CHECK(host.port_state->frame_sink != nullptr);

    // Single active record: a second hook point / token is Conflict and does
    // not disturb the first install.
    CHECK_ERR(InstallDirect(*host.provider, second_sink, Token(10, 2, 2), mix), ErrorKind::Conflict);
    CHECK_ERR(InstallDirect(*host.provider, second_sink, Token(20, 2, 1), mix), ErrorKind::Conflict);
    CHECK_EQ(host.port_state->register_client_calls, 1);
    CHECK_EQ(host.port_state->register_frame_calls, 1);
    CHECK(host.provider->Installed());
    CHECK(second_sink.state()->posted.empty());
    CHECK(second_sink.state()->emitted.empty());

    host.port_state->FireClient(event_kinds::ClientConnected, 8);
    host.port_state->FireGameFrame(true);
    CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
    CHECK_EQ(host.sink_state->emitted.size(), std::size_t{1});
    if (!host.sink_state->posted.empty())
    {
        CheckEvent(host.sink_state->posted[0], token1, event_kinds::ClientConnected,
                   binding::host_callback_sources::ClientListener, 8);
    }
    if (!host.sink_state->emitted.empty())
    {
        CheckEvent(host.sink_state->emitted[0], token1, event_kinds::GameFrame,
                   binding::host_callback_sources::GameFrameHook, 1);
    }
    CHECK(second_sink.state()->posted.empty());
    CHECK(second_sink.state()->emitted.empty());

    // Wrong tokens uninstall as idempotent no-ops; current install stays live.
    CHECK_OK(UninstallDirect(*host.provider, Token(20, 2, 1), mix));
    CHECK_OK(UninstallDirect(*host.provider, Token(10, 3, 1), mix));
    CHECK_OK(UninstallDirect(*host.provider, Token(10, 2, 2), mix));
    CHECK_EQ(host.port_state->unregister_client_calls, 0);
    CHECK_EQ(host.port_state->unregister_frame_calls, 0);
    CHECK(host.provider->Installed());

    // Exact token uninstalls both registrations once; repeat is a no-op.
    binding::IHostCallbackSink* saved_client = host.port_state->client_sink;
    binding::IHostCallbackSink* saved_frame = host.port_state->frame_sink;
    CHECK(saved_client != nullptr);
    CHECK(saved_frame != nullptr);
    CHECK_OK(UninstallDirect(*host.provider, token1, mix));
    CHECK_EQ(host.port_state->unregister_frame_calls, 1);
    CHECK_EQ(host.port_state->unregister_client_calls, 1);
    CHECK(host.port_state->client_sink == nullptr);
    CHECK(host.port_state->frame_sink == nullptr);
    CHECK(!host.provider->Installed());
    CHECK_OK(UninstallDirect(*host.provider, token1, mix));
    CHECK_EQ(host.port_state->unregister_frame_calls, 1);
    CHECK_EQ(host.port_state->unregister_client_calls, 1);

    // A callback delivered through a saved sink pointer after teardown is
    // dropped (no delivery after Uninstall succeeds).
    if (saved_client != nullptr)
    {
        saved_client->OnHostClientCallback(event_kinds::ClientConnected, 9);
    }
    if (saved_frame != nullptr)
    {
        saved_frame->OnHostGameFrame(true);
    }
    CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
    CHECK_EQ(host.sink_state->emitted.size(), std::size_t{1});

    // New install on another hook point succeeds; old token still no-op.
    CHECK_OK(InstallDirect(*host.provider, second_sink, Token(20, 2, 1), mix));
    CHECK_EQ(host.port_state->register_client_calls, 2);
    CHECK_EQ(host.port_state->register_frame_calls, 2);
    CHECK(host.provider->Installed());
    CHECK_OK(UninstallDirect(*host.provider, token1, mix));
    CHECK_EQ(host.port_state->unregister_client_calls, 1);
    CHECK_EQ(host.port_state->unregister_frame_calls, 1);
    CHECK(host.provider->Installed());
    host.port_state->FireClient(event_kinds::ClientConnected, 11);
    CHECK_EQ(second_sink.state()->posted.size(), std::size_t{1});
    CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
    if (!second_sink.state()->posted.empty())
    {
        CheckEvent(second_sink.state()->posted[0], Token(20, 2, 1), event_kinds::ClientConnected,
                   binding::host_callback_sources::ClientListener, 11);
    }
}

void TestInstallRegistersOnlyNeededCallbacks()
{
    // Client-only install still registers the frame hook: it is the safe
    // point, but it must not emit a GameFrame event that was not installed.
    {
        DirectHost host;
        const std::vector<IngressCapability> caps{Cap(event_kinds::ClientConnected, Observe, false)};
        CHECK_OK(InstallDirect(*host.provider, host.sink, Token(1, 1, 1), caps));
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK(host.port_state->client_sink != nullptr);
        CHECK(host.port_state->frame_sink != nullptr);

        host.port_state->FireClient(event_kinds::ClientConnected, 7);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        CHECK(host.sink_state->emitted.empty());
        host.port_state->FireGameFrame(true);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        CHECK(host.sink_state->emitted.empty());
        CHECK_OK(UninstallDirect(*host.provider, Token(1, 1, 1), caps));
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
    }

    // GameFrame-only install registers only the frame hook (no client listener).
    {
        DirectHost host;
        const std::vector<IngressCapability> caps{Cap(event_kinds::GameFrame, Observe, true)};
        CHECK_OK(InstallDirect(*host.provider, host.sink, Token(2, 1, 1), caps));
        CHECK_EQ(host.port_state->register_client_calls, 0);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(host.port_state->frame_sink != nullptr);

        host.port_state->FireGameFrame(false);
        CHECK_EQ(host.sink_state->emitted.size(), std::size_t{1});
        CHECK(host.sink_state->posted.empty());
        if (!host.sink_state->emitted.empty())
        {
            CheckEvent(host.sink_state->emitted[0], Token(2, 1, 1), event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 0);
        }
        CHECK_OK(UninstallDirect(*host.provider, Token(2, 1, 1), caps));
        CHECK_EQ(host.port_state->unregister_client_calls, 0);
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
    }

    // ServerActivated payload carries max_clients through the same async channel.
    {
        DirectHost host;
        const std::vector<IngressCapability> caps{Cap(event_kinds::ServerActivated, Observe, false)};
        CHECK_OK(InstallDirect(*host.provider, host.sink, Token(3, 1, 1), caps));
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        host.port_state->FireClient(event_kinds::ServerActivated, 33);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        CHECK(host.sink_state->emitted.empty());
        if (!host.sink_state->posted.empty())
        {
            CheckEvent(host.sink_state->posted[0], Token(3, 1, 1), event_kinds::ServerActivated,
                       binding::host_callback_sources::ClientListener, 33);
        }
    }
}

void TestInstallFailureRollback()
{
    const std::vector<IngressCapability> all = AllCaps();

    // Client registration returns an error: nothing registered, no rollback call.
    {
        DirectHost host;
        host.port_state->register_client_failures_remaining = 1;
        const HookToken token = Token(1, 1, 1);
        const auto result = InstallDirect(*host.provider, host.sink, token, all);
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Io);
        }
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 0);
        CHECK_EQ(host.port_state->unregister_client_calls, 0);
        CHECK_EQ(host.port_state->unregister_frame_calls, 0);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(!host.provider->Installed());
        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        host.port_state->FireGameFrame(true);
        CHECK(host.sink_state->posted.empty());
        CHECK(host.sink_state->emitted.empty());
        // Retry works after the transient failure.
        CHECK_OK(InstallDirect(*host.provider, host.sink, token, all));
        CHECK(host.provider->Installed());
    }

    // Frame registration fails, client rollback succeeds: usable again.
    {
        DirectHost host;
        host.port_state->register_frame_failures_remaining = 1;
        const HookToken first = Token(1, 1, 1);
        const auto result = InstallDirect(*host.provider, host.sink, first, all);
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Io);
        }
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK_EQ(host.port_state->unregister_frame_calls, 0);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(!host.provider->Installed());
        const HookToken second = Token(1, 2, 2);
        CHECK_OK(InstallDirect(*host.provider, host.sink, second, all));
        CHECK(host.provider->Installed());
        CHECK_EQ(host.port_state->register_client_calls, 2);
        CHECK_EQ(host.port_state->register_frame_calls, 2);
        // Events after the retry carry the new token only.
        host.port_state->FireClient(event_kinds::ClientConnected, 2);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        if (!host.sink_state->posted.empty())
        {
            CheckEvent(host.sink_state->posted[0], second, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 2);
        }
    }

    // Frame registration fails and client rollback fails: pending record keeps
    // only the residual client registration until Uninstall(exact token).
    {
        DirectHost host;
        host.port_state->register_frame_failures_remaining = 1;
        host.port_state->unregister_client_failures_remaining = 1;
        const HookToken token = Token(1, 1, 1);
        const auto result = InstallDirect(*host.provider, host.sink, token, all);
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Internal);
        }
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK_EQ(host.port_state->unregister_frame_calls, 0);
        CHECK(host.port_state->client_sink != nullptr);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(!host.provider->Installed());

        // No delivery from a failed/unpublished record.
        host.port_state->FireClient(event_kinds::ClientConnected, 5);
        CHECK(host.sink_state->posted.empty());
        CHECK(host.sink_state->emitted.empty());

        // A new install is blocked while teardown is pending.
        CHECK_ERR(InstallDirect(*host.provider, host.sink, Token(2, 1, 1), all), ErrorKind::Conflict);
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);

        // A wrong token does not tear down the pending record.
        CHECK_OK(UninstallDirect(*host.provider, Token(2, 1, 1), all));
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK(host.port_state->client_sink != nullptr);

        // Exact-token defensive Uninstall retries and clears the residual.
        CHECK_OK(UninstallDirect(*host.provider, token, all));
        CHECK_EQ(host.port_state->unregister_client_calls, 2);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(!host.provider->Installed());

        CHECK_OK(InstallDirect(*host.provider, host.sink, Token(2, 1, 1), all));
        CHECK(host.provider->Installed());
    }

    // Frame registration throws after retaining partial state: ambiguous, so
    // both unregistrations are attempted and successful cleanup permits retry.
    {
        DirectHost host;
        host.port_state->throw_on_register_frame = true;
        host.port_state->partial_on_register_throw = true;
        const HookToken token = Token(1, 1, 1);
        const auto result = InstallDirect(*host.provider, host.sink, token, all);
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Internal);
        }
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(!host.provider->Installed());
        host.port_state->throw_on_register_frame = false;
        CHECK_OK(InstallDirect(*host.provider, host.sink, token, all));
        CHECK(host.provider->Installed());
    }

    // Client registration throws after retaining partial state: pending record
    // is kept for defensive Uninstall(token) to clean up.
    {
        DirectHost host;
        host.port_state->throw_on_register_client = true;
        host.port_state->partial_on_register_throw = true;
        const HookToken token = Token(1, 1, 1);
        const auto result = InstallDirect(*host.provider, host.sink, token, all);
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Internal);
        }
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 0);
        CHECK_EQ(host.port_state->unregister_client_calls, 0);
        CHECK(host.port_state->client_sink != nullptr);
        CHECK(!host.provider->Installed());
        CHECK_OK(UninstallDirect(*host.provider, token, all));
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK(host.port_state->client_sink == nullptr);
        host.port_state->throw_on_register_client = false;
        CHECK_OK(InstallDirect(*host.provider, host.sink, token, all));
    }

    // Rollback itself throws: caught, pending record retried later.
    {
        DirectHost host;
        host.port_state->register_frame_failures_remaining = 1;
        host.port_state->throw_on_unregister_client = true;
        const HookToken token = Token(1, 1, 1);
        const auto result = InstallDirect(*host.provider, host.sink, token, all);
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Internal);
        }
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK(host.port_state->client_sink != nullptr);
        CHECK(!host.provider->Installed());
        host.port_state->throw_on_unregister_client = false;
        CHECK_OK(UninstallDirect(*host.provider, token, all));
        CHECK_EQ(host.port_state->unregister_client_calls, 2);
        CHECK(host.port_state->client_sink == nullptr);
    }

    // Frame rollback failure after an ambiguous register throw leaves only
    // the frame registration pending; client rollback still proceeds.
    {
        DirectHost host;
        host.port_state->throw_on_register_frame = true;
        host.port_state->partial_on_register_throw = true;
        host.port_state->unregister_frame_failures_remaining = 1;
        const HookToken token = Token(1, 1, 1);
        const auto result = InstallDirect(*host.provider, host.sink, token, all);
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Internal);
        }
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK(host.port_state->frame_sink != nullptr);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(!host.provider->Installed());
        host.port_state->FireGameFrame(true);
        CHECK(host.sink_state->emitted.empty());
        host.port_state->throw_on_register_frame = false;
        CHECK_OK(UninstallDirect(*host.provider, token, all));
        CHECK_EQ(host.port_state->unregister_frame_calls, 2);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK_OK(InstallDirect(*host.provider, host.sink, token, all));
    }
}

void TestRuntimeInstallRollbackAndQuarantine()
{
    const std::vector<IngressCapability> all = AllCaps();

    // Rollback fails once, then the runtime's defensive Uninstall succeeds:
    // no quarantine, hook point stays usable.
    {
        RuntimeHost host;
        RecordingHandler handler;
        host.port_state->register_frame_failures_remaining = 1;
        host.port_state->unregister_client_failures_remaining = 1;
        const auto result = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), all, &handler));
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Internal);
        }
        CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Idle);
        CHECK(!host.runtime->ActiveToken(Point(1)).has_value());
        CHECK(!host.runtime->FaultedToken(Point(1)).has_value());
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 2);
        CHECK_EQ(host.port_state->unregister_frame_calls, 0);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(!host.provider->Installed());
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK(handler.events.empty());

        const auto retry = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(2), all, &handler));
        CHECK(retry.has_value());
        if (retry)
        {
            CHECK(host.runtime->ActiveToken(Point(1)) == *retry);
            CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Installed);
        }
    }

    // Persistent teardown failure: runtime quarantines the hook point; retry
    // with FaultedToken cleans it up and reinstall then succeeds.
    {
        RuntimeHost host;
        RecordingHandler handler;
        host.port_state->register_frame_failures_remaining = 1;
        host.port_state->unregister_client_failures_remaining = 2;
        const auto result = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), all, &handler));
        CHECK(!result.has_value());
        if (!result)
        {
            CHECK_EQ(result.error().kind, ErrorKind::Internal);
        }
        CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Quarantined);
        CHECK(!host.runtime->ActiveToken(Point(1)).has_value());
        const std::optional<HookToken> faulted = host.runtime->FaultedToken(Point(1));
        CHECK(faulted.has_value());
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 2);
        CHECK_EQ(host.port_state->unregister_frame_calls, 0);
        CHECK(host.port_state->client_sink != nullptr);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(!host.provider->Installed());
        CHECK(handler.events.empty());

        // Callbacks while quarantined are dropped (not queued/dispatched).
        host.port_state->FireClient(event_kinds::ClientConnected, 9);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK(handler.events.empty());

        // Reinstall is rejected until the faulted token's teardown is retried.
        CHECK_ERR(InstallRaw(*host.runtime, MakeInstall(Point(1), Session(2), all, &handler)), ErrorKind::Conflict);
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);

        if (faulted.has_value())
        {
            CHECK_OK(host.runtime->Uninstall(*faulted));
            CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Idle);
            CHECK(!host.runtime->FaultedToken(Point(1)).has_value());
            CHECK(!host.runtime->ActiveToken(Point(1)).has_value());
            CHECK_EQ(host.port_state->unregister_client_calls, 3);
            CHECK(host.port_state->client_sink == nullptr);
            CHECK(host.port_state->frame_sink == nullptr);
        }

        const auto retry = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(3), all, &handler));
        CHECK(retry.has_value());
        if (retry)
        {
            CHECK(host.runtime->ActiveToken(Point(1)) == *retry);
            CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Installed);
            CHECK_EQ(host.port_state->register_client_calls, 2);
            CHECK_EQ(host.port_state->register_frame_calls, 2);
            host.port_state->FireClient(event_kinds::ClientConnected, 10);
            CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});
            const auto report = host.runtime->DrainSafePoint();
            CHECK(report.has_value());
            if (report)
            {
                CHECK_EQ(report->processed, std::size_t{1});
                CHECK_EQ(report->dispatched, std::size_t{1});
                CHECK_EQ(handler.events.size(), std::size_t{1});
                if (!handler.events.empty())
                {
                    CheckEvent(handler.events[0], *retry, event_kinds::ClientConnected,
                               binding::host_callback_sources::ClientListener, 10);
                }
            }
        }
    }
}

void TestRuntimeClientCallbacksAndEventPayload()
{
    // Full install: all four client lifecycle events are deferred and carry
    // the exact token/kind/args; unsupported kinds are dropped before the sink.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const std::vector<IngressCapability> all = AllCaps();
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(3), Session(7), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        const HookToken token = *installed;

        host.port_state->FireClient(event_kinds::ClientConnected, 3);
        host.port_state->FireClient(event_kinds::ClientPutInServer, 4);
        host.port_state->FireClient(event_kinds::ClientDisconnected, 5);
        host.port_state->FireClient(event_kinds::ServerActivated, 33);

        CHECK(handler.events.empty());
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{4});

        // Outside the client capability matrix / wrong channel: dropped.
        host.port_state->FireClient(event_kinds::SoundEmit, 1);
        host.port_state->FireClient(event_kinds::Damage, 1);
        host.port_state->FireClient(event_kinds::GameFrame, 1);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{4});
        CHECK(handler.events.empty());

        const auto report = host.runtime->DrainSafePoint();
        CHECK(report.has_value());
        if (!report)
        {
            return;
        }
        CHECK_EQ(report->processed, std::size_t{4});
        CHECK_EQ(report->dispatched, std::size_t{4});
        CHECK_EQ(report->dropped_stale, std::size_t{0});
        CHECK_EQ(report->dropped_invalid, std::size_t{0});
        CHECK_EQ(report->handler_failures, std::size_t{0});
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK_EQ(handler.events.size(), std::size_t{4});
        if (handler.events.size() == 4)
        {
            CheckEvent(handler.events[0], token, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 3);
            CheckEvent(handler.events[1], token, event_kinds::ClientPutInServer,
                       binding::host_callback_sources::ClientListener, 4);
            CheckEvent(handler.events[2], token, event_kinds::ClientDisconnected,
                       binding::host_callback_sources::ClientListener, 5);
            CheckEvent(handler.events[3], token, event_kinds::ServerActivated,
                       binding::host_callback_sources::ClientListener, 33);
            for (std::size_t index = 1; index < handler.events.size(); ++index)
            {
                CHECK(handler.events[index].sequence > handler.events[index - 1].sequence);
            }
        }

        // Client capabilities are asynchronous: inline Emit must be rejected by
        // the runtime, confirming the provider's Post mode is the matching one.
        IngressEvent inline_client{token, event_kinds::ClientConnected, Observe};
        inline_client.arg_count = 1;
        inline_client.args[0] = 99;
        CHECK_ERR(host.runtime->EmitEvent(inline_client), ErrorKind::Permission);
    }

    // Subset install: only installed kinds are delivered; frame tick drains
    // queued client events first, then emits GameFrame inline.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const std::vector<IngressCapability> subset{
            Cap(event_kinds::ClientPutInServer, Observe, false),
            Cap(event_kinds::GameFrame, Observe, true),
        };
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(4), Session(8), subset, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        const HookToken token = *installed;
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);

        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        host.port_state->FireClient(event_kinds::ClientPutInServer, 9);
        host.port_state->FireClient(event_kinds::ServerActivated, 33);
        host.port_state->FireClient(event_kinds::ClientDisconnected, 2);
        CHECK(handler.events.empty());
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});

        host.port_state->FireGameFrame(false);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK_EQ(handler.events.size(), std::size_t{2});
        if (handler.events.size() == 2)
        {
            CheckEvent(handler.events[0], token, event_kinds::ClientPutInServer,
                       binding::host_callback_sources::ClientListener, 9);
            CheckEvent(handler.events[1], token, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 0);
            CHECK(handler.events[0].sequence < handler.events[1].sequence);
        }

        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        host.port_state->FireGameFrame(true);
        CHECK_EQ(handler.events.size(), std::size_t{3});
        if (handler.events.size() == 3)
        {
            CheckEvent(handler.events[2], token, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }
    }
}

void TestFrameTickSafePointDrainAndDriver()
{
    // One frame tick drains all queued deferred events then emits GameFrame.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const std::vector<IngressCapability> all = AllCaps();
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        const HookToken token = *installed;

        host.port_state->FireClient(event_kinds::ClientConnected, 11);
        host.port_state->FireClient(event_kinds::ClientPutInServer, 12);
        CHECK(handler.events.empty());
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});

        host.port_state->FireGameFrame(true);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK_EQ(handler.events.size(), std::size_t{3});
        if (handler.events.size() == 3)
        {
            CheckEvent(handler.events[0], token, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 11);
            CheckEvent(handler.events[1], token, event_kinds::ClientPutInServer,
                       binding::host_callback_sources::ClientListener, 12);
            CheckEvent(handler.events[2], token, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }
    }

    // Client-only install: the frame hook still drains the queue, and no
    // GameFrame event is emitted because it was not installed.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const std::vector<IngressCapability> caps{Cap(event_kinds::ClientConnected, Observe, false)};
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(2), Session(1), caps, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        const HookToken token = *installed;
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);

        host.port_state->FireClient(event_kinds::ClientConnected, 21);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});
        CHECK(handler.events.empty());
        host.port_state->FireGameFrame(true);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK_EQ(handler.events.size(), std::size_t{1});
        if (!handler.events.empty())
        {
            CheckEvent(handler.events[0], token, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 21);
        }
    }

    // Driver max_events limits one safe point; leftovers drain on the next
    // frame tick, each tick still emitting its synchronous GameFrame.
    {
        RuntimeHost host(64, 1);
        RecordingHandler handler;
        const std::vector<IngressCapability> all = AllCaps();
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(3), Session(1), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        const HookToken token = *installed;
        CHECK_EQ(host.provider->SafePointDriver().MaxEvents(), std::size_t{1});

        host.port_state->FireClient(event_kinds::ClientConnected, 31);
        host.port_state->FireClient(event_kinds::ClientPutInServer, 32);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});
        host.port_state->FireGameFrame(true);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});
        CHECK_EQ(handler.events.size(), std::size_t{2});
        if (handler.events.size() == 2)
        {
            CheckEvent(handler.events[0], token, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 31);
            CheckEvent(handler.events[1], token, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }
        host.port_state->FireGameFrame(false);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK_EQ(handler.events.size(), std::size_t{4});
        if (handler.events.size() == 4)
        {
            CheckEvent(handler.events[2], token, event_kinds::ClientPutInServer,
                       binding::host_callback_sources::ClientListener, 32);
            CheckEvent(handler.events[3], token, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 0);
        }
    }

    // HostSafePointDriver can be driven directly; unbound Run fails closed and
    // Unbind restores that state.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const std::vector<IngressCapability> all = AllCaps();
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(4), Session(1), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        host.port_state->FireClient(event_kinds::ClientConnected, 41);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});

        binding::HostSafePointDriver driver;
        CHECK(!driver.Bound());
        const auto unbound = driver.Run();
        CHECK(!unbound.has_value());
        if (!unbound)
        {
            CHECK_EQ(unbound.error().kind, ErrorKind::Permission);
        }

        driver.Bind(host.runtime.get(), 1);
        CHECK(driver.Bound());
        CHECK_EQ(driver.MaxEvents(), std::size_t{1});
        const auto drained = driver.Run();
        CHECK(drained.has_value());
        if (drained)
        {
            CHECK_EQ(drained->processed, std::size_t{1});
            CHECK_EQ(drained->dispatched, std::size_t{1});
            CHECK_EQ(handler.events.size(), std::size_t{1});
        }
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});

        driver.Unbind();
        CHECK(!driver.Bound());
        CHECK(!driver.Run().has_value());
        driver.Bind(nullptr);
        CHECK(!driver.Bound());
        CHECK(!driver.Run().has_value());
    }
}

void TestQueueFullAndSinkFailuresFailClosed()
{
    // Runtime queue full: excess client events are dropped, no crash, queued
    // events still drain at the next frame tick.
    {
        RuntimeHost host(2);
        RecordingHandler handler;
        const std::vector<IngressCapability> all = AllCaps();
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        CHECK_EQ(host.runtime->QueueCapacity(), std::size_t{2});
        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        host.port_state->FireClient(event_kinds::ClientPutInServer, 2);
        host.port_state->FireClient(event_kinds::ClientDisconnected, 3);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});
        CHECK(handler.events.empty());

        host.port_state->FireGameFrame(true);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK_EQ(handler.events.size(), std::size_t{3});
        if (handler.events.size() == 3)
        {
            CheckEvent(handler.events[0], *installed, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 1);
            CheckEvent(handler.events[1], *installed, event_kinds::ClientPutInServer,
                       binding::host_callback_sources::ClientListener, 2);
            CheckEvent(handler.events[2], *installed, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }

        // The queue is usable again after the drain.
        host.port_state->FireClient(event_kinds::ClientDisconnected, 4);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});
        host.port_state->FireGameFrame(true);
        CHECK_EQ(handler.events.size(), std::size_t{5});
        if (handler.events.size() == 5)
        {
            CheckEvent(handler.events[3], *installed, event_kinds::ClientDisconnected,
                       binding::host_callback_sources::ClientListener, 4);
            CheckEvent(handler.events[4], *installed, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }
    }

    // Queue capacity zero disables deferred delivery (Post fails Conflict);
    // client events are dropped, GameFrame still arrives inline.
    {
        RuntimeHost host(0);
        RecordingHandler handler;
        const std::vector<IngressCapability> all = AllCaps();
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(2), Session(1), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        CHECK_EQ(host.runtime->QueueCapacity(), std::size_t{0});
        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        host.port_state->FireClient(event_kinds::ClientConnected, 2);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK(handler.events.empty());
        host.port_state->FireGameFrame(true);
        CHECK_EQ(handler.events.size(), std::size_t{1});
        if (!handler.events.empty())
        {
            CheckEvent(handler.events[0], *installed, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
    }

    // Stand-alone sink failures: Post/Emit errors are swallowed, delivery
    // stops for the failed event only, and no exception escapes the callback.
    {
        DirectHost host;
        host.sink_state->fail_post = true;
        const std::vector<IngressCapability> all = AllCaps();
        const HookToken token = Token(1, 1, 1);
        CHECK_OK(InstallDirect(*host.provider, host.sink, token, all));
        host.port_state->FireClient(event_kinds::ClientConnected, 5);
        CHECK(host.sink_state->posted.empty());
        host.port_state->FireGameFrame(true);
        CHECK(host.sink_state->posted.empty());
        CHECK_EQ(host.sink_state->emitted.size(), std::size_t{1});
        if (!host.sink_state->emitted.empty())
        {
            CheckEvent(host.sink_state->emitted[0], token, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }
        host.sink_state->fail_post = false;
        host.port_state->FireClient(event_kinds::ClientConnected, 6);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        if (!host.sink_state->posted.empty())
        {
            CheckEvent(host.sink_state->posted[0], token, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 6);
        }
    }

    // Throwing sinks must not escape into the host callback (the fake calls
    // the noexcept provider callback directly; an escape would terminate).
    {
        DirectHost host;
        host.sink_state->throw_on_post = true;
        host.sink_state->throw_on_emit = true;
        const std::vector<IngressCapability> all = AllCaps();
        const HookToken token = Token(2, 1, 1);
        CHECK_OK(InstallDirect(*host.provider, host.sink, token, all));
        host.port_state->FireClient(event_kinds::ClientConnected, 7);
        host.port_state->FireGameFrame(true);
        CHECK(host.sink_state->posted.empty());
        CHECK(host.sink_state->emitted.empty());
        CHECK(host.provider->Installed());

        host.sink_state->throw_on_post = false;
        host.sink_state->throw_on_emit = false;
        host.port_state->FireClient(event_kinds::ClientConnected, 8);
        host.port_state->FireGameFrame(false);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        CHECK_EQ(host.sink_state->emitted.size(), std::size_t{1});
    }

    // Recording sink queue limit (analogous to a bounded runtime queue).
    {
        DirectHost host;
        host.sink_state->post_limit = 1;
        const std::vector<IngressCapability> caps{Cap(event_kinds::ClientConnected, Observe, false)};
        const HookToken token = Token(3, 1, 1);
        CHECK_OK(InstallDirect(*host.provider, host.sink, token, caps));
        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        host.port_state->FireClient(event_kinds::ClientConnected, 2);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        if (!host.sink_state->posted.empty())
        {
            CheckEvent(host.sink_state->posted[0], token, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 1);
        }
    }
}

void TestUninstallStopsDeliveryAndStaleTokens()
{
    const std::vector<IngressCapability> all = AllCaps();

    // Uninstall stops delivery immediately; queued stale events are dropped at
    // the safe point and repeat uninstall is NotFound without provider calls.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        const HookToken token = *installed;
        binding::IHostCallbackSink* saved_client = host.port_state->client_sink;
        binding::IHostCallbackSink* saved_frame = host.port_state->frame_sink;
        CHECK(saved_client != nullptr);
        CHECK(saved_frame != nullptr);

        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        host.port_state->FireClient(event_kinds::ClientPutInServer, 2);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});

        CHECK_OK(host.runtime->Uninstall(token));
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(!host.provider->Installed());
        CHECK(!host.runtime->ActiveToken(Point(1)).has_value());
        CHECK(host.runtime->HookStateOf(Point(1)) == HookPointState::Idle);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});

        if (saved_client != nullptr)
        {
            saved_client->OnHostClientCallback(event_kinds::ClientConnected, 3);
        }
        if (saved_frame != nullptr)
        {
            saved_frame->OnHostGameFrame(true);
        }
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});
        CHECK(handler.events.empty());

        CHECK_ERR(host.runtime->Uninstall(token), ErrorKind::NotFound);
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 1);

        const auto report = host.runtime->DrainSafePoint();
        CHECK(report.has_value());
        if (report)
        {
            CHECK_EQ(report->processed, std::size_t{2});
            CHECK_EQ(report->dispatched, std::size_t{0});
            CHECK_EQ(report->dropped_stale, std::size_t{2});
            CHECK_EQ(report->dropped_invalid, std::size_t{0});
        }
        CHECK(handler.events.empty());
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
    }

    // Reinstall on the same hook point gets a new token; stale queued events
    // from the old token never reach the new handler; old token is rejected.
    {
        RuntimeHost host;
        RecordingHandler old_handler;
        RecordingHandler new_handler;
        const auto first = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), all, &old_handler));
        CHECK(first.has_value());
        if (!first)
        {
            return;
        }
        const HookToken token1 = *first;
        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        host.port_state->FireClient(event_kinds::ClientPutInServer, 2);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});
        CHECK_OK(host.runtime->Uninstall(token1));
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});

        const auto second = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(2), all, &new_handler));
        CHECK(second.has_value());
        if (!second)
        {
            return;
        }
        const HookToken token2 = *second;
        CHECK(!(token2 == token1));
        CHECK_EQ(host.port_state->register_client_calls, 2);
        CHECK_EQ(host.port_state->register_frame_calls, 2);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});

        const std::size_t frame_unregs_before = static_cast<std::size_t>(host.port_state->unregister_frame_calls);
        const std::size_t client_unregs_before = static_cast<std::size_t>(host.port_state->unregister_client_calls);
        CHECK_ERR(host.runtime->Uninstall(token1), ErrorKind::NotFound);
        CHECK_EQ(static_cast<std::size_t>(host.port_state->unregister_frame_calls), frame_unregs_before);
        CHECK_EQ(static_cast<std::size_t>(host.port_state->unregister_client_calls), client_unregs_before);
        CHECK(host.runtime->ActiveToken(Point(1)) == token2);
        CHECK(host.provider->Installed());

        const auto report = host.runtime->DrainSafePoint();
        CHECK(report.has_value());
        if (report)
        {
            CHECK_EQ(report->processed, std::size_t{2});
            CHECK_EQ(report->dispatched, std::size_t{0});
            CHECK_EQ(report->dropped_stale, std::size_t{2});
        }
        CHECK(new_handler.events.empty());
        CHECK(old_handler.events.empty());
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});

        // New events under token2 are delivered, in frame-tick order.
        host.port_state->FireClient(event_kinds::ClientConnected, 7);
        host.port_state->FireGameFrame(true);
        CHECK_EQ(new_handler.events.size(), std::size_t{2});
        if (new_handler.events.size() == 2)
        {
            CheckEvent(new_handler.events[0], token2, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 7);
            CheckEvent(new_handler.events[1], token2, event_kinds::GameFrame,
                       binding::host_callback_sources::GameFrameHook, 1);
        }
        CHECK(old_handler.events.empty());
    }

    // Unsubscribe stops handler delivery even though the provider still
    // queues for the installed capability; no stale handler invocation.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const auto installed = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), all, &handler));
        CHECK(installed.has_value());
        if (!installed)
        {
            return;
        }
        const HookToken token = *installed;
        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});
        CHECK_OK(host.runtime->Unsubscribe(token, &handler));
        CHECK_EQ(host.runtime->SubscriberCount(Point(1)), std::size_t{0});
        host.port_state->FireClient(event_kinds::ClientConnected, 2);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{2});
        host.port_state->FireGameFrame(true);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});
        CHECK(handler.events.empty());
    }
}

void TestMultiHookPointAndProviderConflictPolicy()
{
    // One HostCallbackProvider serves one hook point at a time; a second
    // hook point is rejected with Conflict without disturbing the first.
    {
        RuntimeHost host;
        RecordingHandler handler;
        const std::vector<IngressCapability> client_caps{Cap(event_kinds::ClientConnected, Observe, false)};
        const std::vector<IngressCapability> frame_caps{Cap(event_kinds::GameFrame, Observe, true)};
        const auto first = InstallRaw(*host.runtime, MakeInstall(Point(1), Session(1), client_caps, &handler));
        CHECK(first.has_value());
        if (!first)
        {
            return;
        }
        const HookToken token1 = *first;

        const auto second = InstallRaw(*host.runtime, MakeInstall(Point(2), Session(1), frame_caps, &handler));
        CHECK(!second.has_value());
        if (!second)
        {
            CHECK_EQ(second.error().kind, ErrorKind::Conflict);
        }
        CHECK(host.runtime->HookStateOf(Point(2)) == HookPointState::Idle);
        CHECK(!host.runtime->ActiveToken(Point(2)).has_value());
        CHECK(!host.runtime->FaultedToken(Point(2)).has_value());
        CHECK_EQ(host.port_state->register_client_calls, 1);
        CHECK_EQ(host.port_state->register_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 0);
        CHECK_EQ(host.port_state->unregister_frame_calls, 0);
        CHECK(host.runtime->ActiveToken(Point(1)) == token1);
        CHECK(host.provider->Installed());

        host.port_state->FireClient(event_kinds::ClientConnected, 4);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});
        host.port_state->FireGameFrame(true);
        CHECK_EQ(handler.events.size(), std::size_t{1});
        if (!handler.events.empty())
        {
            CheckEvent(handler.events[0], token1, event_kinds::ClientConnected,
                       binding::host_callback_sources::ClientListener, 4);
        }

        CHECK_OK(host.runtime->Uninstall(token1));
        host.port_state->FireClient(event_kinds::ClientConnected, 5);
        CHECK_EQ(host.runtime->QueueDepth(), std::size_t{0});

        const auto third = InstallRaw(*host.runtime, MakeInstall(Point(2), Session(2), frame_caps, &handler));
        CHECK(third.has_value());
        if (third)
        {
            CHECK(host.runtime->ActiveToken(Point(2)) == *third);
            CHECK_EQ(host.port_state->register_client_calls, 1);
            CHECK_EQ(host.port_state->register_frame_calls, 2);
            host.port_state->FireGameFrame(true);
            CHECK_EQ(handler.events.size(), std::size_t{2});
            if (handler.events.size() == 2)
            {
                CheckEvent(handler.events[1], *third, event_kinds::GameFrame,
                           binding::host_callback_sources::GameFrameHook, 1);
            }
        }
    }

    // Two HostCallbackProviders claim the same capabilities: runtime reports
    // the conflict and rejects installs before any provider registration, so
    // no duplicate delivery can be set up.
    {
        detail::IngressRuntimeDependencies deps;
        const auto state_a = std::make_shared<FakeHostPortState>();
        const auto state_b = std::make_shared<FakeHostPortState>();
        binding::HostCallbackProvider* provider_a = AddHostProvider(deps, state_a);
        binding::HostCallbackProvider* provider_b = AddHostProvider(deps, state_b);
        const std::unique_ptr<IngressRuntime> runtime = detail::MakeIngressRuntime(std::move(deps));
        provider_a->BindSafePoint(*runtime);
        provider_b->BindSafePoint(*runtime);

        const IngressStatus status = runtime->Status();
        CHECK(!status.verified);
        CHECK(!status.available);
        CHECK(status.detail.find("conflict") != std::string::npos);
        CHECK(runtime->Capabilities().empty());

        RecordingHandler handler;
        const std::vector<IngressCapability> caps{Cap(event_kinds::ClientConnected, Observe, false)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), caps, &handler)), ErrorKind::Conflict);
        CHECK_EQ(state_a->register_client_calls, 0);
        CHECK_EQ(state_b->register_client_calls, 0);
        CHECK_EQ(state_a->register_frame_calls, 0);
        CHECK_EQ(state_b->register_frame_calls, 0);
        CHECK(runtime->HookStateOf(Point(1)) == HookPointState::Idle);
        CHECK(!runtime->ActiveToken(Point(1)).has_value());
    }

    // Cross-provider conflict: a Synthetic provider claiming one host
    // capability conflicts with the host provider for that capability and
    // blocks the install; unaffected capabilities remain installable.
    {
        detail::IngressRuntimeDependencies deps;
        const auto host_state = std::make_shared<FakeHostPortState>();
        binding::HostCallbackProvider* host_provider = AddHostProvider(deps, host_state);
        const auto fake_state = std::make_shared<FakeProviderState>();
        fake_state->capabilities = {Cap(event_kinds::ClientConnected, Observe, false)};
        deps.providers.push_back(std::make_unique<FakeIngressProvider>(fake_state));
        const std::unique_ptr<IngressRuntime> runtime = detail::MakeIngressRuntime(std::move(deps));
        host_provider->BindSafePoint(*runtime);

        const IngressStatus status = runtime->Status();
        CHECK(!status.verified);
        CHECK(status.available);
        const std::vector<IngressCapability> advertised = runtime->Capabilities();
        CHECK(std::find(advertised.begin(), advertised.end(),
                        Cap(event_kinds::ClientConnected, Observe, false)) == advertised.end());
        CHECK(std::find(advertised.begin(), advertised.end(),
                        Cap(event_kinds::GameFrame, Observe, true)) != advertised.end());

        RecordingHandler handler;
        const std::vector<IngressCapability> conflicting{Cap(event_kinds::ClientConnected, Observe, false)};
        CHECK_ERR(InstallRaw(*runtime, MakeInstall(Point(1), Session(1), conflicting, &handler)),
                  ErrorKind::Conflict);
        CHECK_EQ(host_state->register_client_calls, 0);
        CHECK_EQ(host_state->register_frame_calls, 0);

        const std::vector<IngressCapability> unique{Cap(event_kinds::GameFrame, Observe, true)};
        const auto installed = InstallRaw(*runtime, MakeInstall(Point(1), Session(2), unique, &handler));
        CHECK(installed.has_value());
        if (installed)
        {
            CHECK_EQ(host_state->register_client_calls, 0);
            CHECK_EQ(host_state->register_frame_calls, 1);
            host_state->FireGameFrame(true);
            CHECK_EQ(handler.events.size(), std::size_t{1});
            if (!handler.events.empty())
            {
                CheckEvent(handler.events[0], *installed, event_kinds::GameFrame,
                           binding::host_callback_sources::GameFrameHook, 1);
            }
        }
    }
}

void TestEventsSelfContainedAndDestructorCleanup()
{
    static_assert(std::is_trivially_copyable_v<IngressEvent>);
    static_assert(std::is_trivially_copyable_v<HookToken>);
    static_assert(std::is_trivially_copyable_v<IngressCapability>);
    static_assert(!std::is_pointer_v<decltype(IngressEvent::args)>);
    static_assert(!std::is_pointer_v<decltype(IngressEvent::data)>);

    // Event copies remain valid and complete after the provider, port and
    // runtime that produced them are destroyed. No pointer/lifetime escape.
    std::shared_ptr<FakeHostPortState> port_state;
    std::optional<IngressEvent> saved_event;
    {
        DirectHost host;
        port_state = host.port_state;
        const std::vector<IngressCapability> all = AllCaps();
        CHECK_OK(InstallDirect(*host.provider, host.sink, Token(5, 9, 4), all));
        host.port_state->FireClient(event_kinds::ClientPutInServer, 42);
        CHECK_EQ(host.sink_state->posted.size(), std::size_t{1});
        if (!host.sink_state->posted.empty())
        {
            saved_event = host.sink_state->posted.front();
        }
        // Destroying the provider directly without Uninstall (host teardown
        // fallback) must unregister callbacks and never call the sink.
        const std::size_t posted_before_destroy = host.sink_state->posted.size();
        host.provider.reset();
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK(host.port_state->frame_sink == nullptr);
        CHECK(host.port_state->client_sink == nullptr);
        CHECK_EQ(host.sink_state->posted.size(), posted_before_destroy);
        CHECK(host.sink_state->emitted.empty());
    }
    CHECK(port_state != nullptr);
    if (port_state != nullptr)
    {
        CHECK_EQ(port_state->register_client_calls, 1);
        CHECK_EQ(port_state->register_frame_calls, 1);
        CHECK_EQ(port_state->unregister_client_calls, 1);
        CHECK_EQ(port_state->unregister_frame_calls, 1);
        CHECK(port_state->client_sink == nullptr);
        CHECK(port_state->frame_sink == nullptr);
    }
    CHECK(saved_event.has_value());
    if (saved_event.has_value())
    {
        const IngressEvent copy = *saved_event;
        CheckEvent(copy, Token(5, 9, 4), event_kinds::ClientPutInServer,
                   binding::host_callback_sources::ClientListener, 42);
        CHECK(copy.sequence >= 1);
    }
}

void TestRuntimeDestructorAndReentrancyGuard()
{
    // Runtime destruction tears down an active install and never dispatches
    // queued events to handlers.
    {
        const auto port_state = std::make_shared<FakeHostPortState>();
        RecordingHandler handler;
        {
            detail::IngressRuntimeDependencies deps;
            binding::HostCallbackProvider* provider = AddHostProvider(deps, port_state);
            const std::unique_ptr<IngressRuntime> runtime = detail::MakeIngressRuntime(std::move(deps));
            provider->BindSafePoint(*runtime);
            const std::vector<IngressCapability> all = AllCaps();
            const auto installed = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), all, &handler));
            CHECK(installed.has_value());
            if (installed)
            {
                port_state->FireClient(event_kinds::ClientConnected, 1);
                CHECK_EQ(runtime->QueueDepth(), std::size_t{1});
            }
        }
        CHECK_EQ(port_state->register_client_calls, 1);
        CHECK_EQ(port_state->register_frame_calls, 1);
        CHECK_EQ(port_state->unregister_client_calls, 1);
        CHECK_EQ(port_state->unregister_frame_calls, 1);
        CHECK(port_state->client_sink == nullptr);
        CHECK(port_state->frame_sink == nullptr);
        CHECK(handler.events.empty());
    }

    // Runtime teardown failure is best-effort; provider destruction retries
    // the remaining unregistrations and never throws or calls the sink.
    {
        const auto port_state = std::make_shared<FakeHostPortState>();
        port_state->unregister_client_failures_remaining = 1;
        port_state->unregister_frame_failures_remaining = 1;
        {
            detail::IngressRuntimeDependencies deps;
            binding::HostCallbackProvider* provider = AddHostProvider(deps, port_state);
            const std::unique_ptr<IngressRuntime> runtime = detail::MakeIngressRuntime(std::move(deps));
            provider->BindSafePoint(*runtime);
            const std::vector<IngressCapability> all = AllCaps();
            const auto installed = InstallRaw(*runtime, MakeInstall(Point(1), Session(1), all, nullptr));
            CHECK(installed.has_value());
        }
        CHECK_EQ(port_state->unregister_frame_calls, 2);
        CHECK_EQ(port_state->unregister_client_calls, 2);
        CHECK(port_state->frame_sink == nullptr);
        CHECK(port_state->client_sink == nullptr);
    }

    // Direct provider calls made from inside a provider callback are rejected
    // with Conflict; the active install remains untouched and later normal
    // teardown succeeds.
    {
        class ReentrantSink final : public detail::IIngressEventSink
        {
        public:
            explicit ReentrantSink(binding::HostCallbackProvider& provider)
                : provider_(provider),
                  caps_{Cap(event_kinds::ClientConnected, Observe, false)}
            {
            }

            [[nodiscard]] Result<IngressVerdict> Emit(const IngressEvent& event) override
            {
                ++emit_calls;
                const detail::IngressProviderInstallRequest install{
                    event.token.point, event.token, std::span<const IngressCapability>(caps_), this};
                const auto install_result = provider_.Install(install);
                if (!install_result)
                {
                    last_install_error = install_result.error().kind;
                }
                const detail::IngressProviderUninstallRequest uninstall{
                    event.token.point, event.token, std::span<const IngressCapability>(caps_)};
                const auto uninstall_result = provider_.Uninstall(uninstall);
                if (!uninstall_result)
                {
                    last_uninstall_error = uninstall_result.error().kind;
                }
                return IngressVerdict{};
            }

            [[nodiscard]] Result<void> Post(const IngressEvent& event) override
            {
                ++post_calls;
                const detail::IngressProviderUninstallRequest uninstall{
                    event.token.point, event.token, std::span<const IngressCapability>(caps_)};
                const auto uninstall_result = provider_.Uninstall(uninstall);
                if (!uninstall_result)
                {
                    last_uninstall_error = uninstall_result.error().kind;
                }
                return {};
            }

            int emit_calls = 0;
            int post_calls = 0;
            std::optional<ErrorKind> last_install_error;
            std::optional<ErrorKind> last_uninstall_error;

        private:
            binding::HostCallbackProvider& provider_;
            std::array<IngressCapability, 1> caps_;
        };

        DirectHost host;
        ReentrantSink reentrant(*host.provider);
        const std::vector<IngressCapability> all = AllCaps();
        const HookToken token = Token(1, 1, 1);
        CHECK_OK(InstallDirect(*host.provider, reentrant, token, all));
        CHECK(host.provider->Installed());

        host.port_state->FireClient(event_kinds::ClientConnected, 1);
        CHECK_EQ(reentrant.post_calls, 1);
        CHECK(reentrant.last_uninstall_error.has_value());
        if (reentrant.last_uninstall_error.has_value())
        {
            CHECK_EQ(*reentrant.last_uninstall_error, ErrorKind::Conflict);
        }
        CHECK(host.provider->Installed());
        CHECK(host.port_state->client_sink != nullptr);
        CHECK(host.port_state->frame_sink != nullptr);

        host.port_state->FireGameFrame(true);
        CHECK_EQ(reentrant.emit_calls, 1);
        CHECK(reentrant.last_install_error.has_value());
        if (reentrant.last_install_error.has_value())
        {
            CHECK_EQ(*reentrant.last_install_error, ErrorKind::Conflict);
        }
        CHECK(reentrant.last_uninstall_error.has_value());
        if (reentrant.last_uninstall_error.has_value())
        {
            CHECK_EQ(*reentrant.last_uninstall_error, ErrorKind::Conflict);
        }
        CHECK(host.provider->Installed());
        CHECK_EQ(host.port_state->unregister_client_calls, 0);
        CHECK_EQ(host.port_state->unregister_frame_calls, 0);

        CHECK_OK(UninstallDirect(*host.provider, token, all));
        CHECK(!host.provider->Installed());
        CHECK_EQ(host.port_state->unregister_client_calls, 1);
        CHECK_EQ(host.port_state->unregister_frame_calls, 1);
    }
}

// Lease interaction and destruction order. The provider keeps only
// borrowed sink pointers; the runtime owns both the provider and the event
// sink and must tear down (unregister callbacks) before destroying them.
void TestLeaseInteractionAndDestructionOrder()
{
    const std::vector<IngressCapability> all = AllCaps();

    // Install lease destructor synchronously unregisters both host callbacks
    // and revokes subscriptions; queued events become stale and are dropped.
    {
        RuntimeHost host;
        RecordingHandler handler;
        HookToken token{Point(1), Session(1), InstallGen(1)}; // overwritten from the lease
        {
            auto lease = host.runtime->Install(MakeInstall(Point(1), Session(1), all, &handler));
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
            CHECK(host.provider->Installed());
            CHECK(host.port_state->client_sink != nullptr);
            CHECK(host.port_state->frame_sink != nullptr);
            host.port_state->FireClient(event_kinds::ClientConnected, 3);
            CHECK_EQ(host.runtime->QueueDepth(), std::size_t{1});
            CHECK_EQ(host.runtime->SubscriberCount(Point(1)), all.size());
        }
        CHECK_EQ(host.runtime->HookStateOf(Point(1)), HookPointState::Idle);
        CHECK_EQ(host.runtime->SubscriberCount(Point(1)), std::size_t{0});
        CHECK(!host.provider->Installed());
        CHECK(host.port_state->client_sink == nullptr);
        CHECK(host.port_state->frame_sink == nullptr);
        const Result<IngressDispatchReport> drained = host.runtime->DrainSafePoint();
        CHECK_OK(drained);
        if (drained)
        {
            CHECK_EQ(drained->processed, std::size_t{1});
            CHECK_EQ(drained->dispatched, std::size_t{0});
            CHECK_EQ(drained->dropped_stale, std::size_t{1});
        }
        CHECK(handler.events.empty());
        IngressEvent stale{token, event_kinds::ClientConnected, Observe};
        stale.arg_count = 1;
        CHECK_ERR(host.runtime->PostEvent(stale), ErrorKind::NotFound);
    }

    // A subscription lease unbinds exactly its own entry; the install-owned
    // subscription of the other handler keeps delivering on frame ticks.
    {
        RuntimeHost host;
        RecordingHandler first;
        RecordingHandler second;
        auto install = host.runtime->Install(MakeInstall(Point(2), Session(1), all, &first));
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
        auto sub = host.runtime->Subscribe(token, Cap(event_kinds::GameFrame, Observe, true), &second);
        CHECK(sub.has_value());
        if (!sub)
        {
            return;
        }
        CHECK_EQ(host.runtime->SubscriberCount(Point(2)), all.size() + 1);
        host.port_state->FireGameFrame(true);
        CHECK_EQ(first.events.size(), std::size_t{1});
        CHECK_EQ(second.events.size(), std::size_t{1});
        CHECK_OK(sub->Unbind());
        CHECK(!sub->Active());
        CHECK_EQ(host.runtime->SubscriberCount(Point(2)), all.size());
        host.port_state->FireGameFrame(true);
        CHECK_EQ(first.events.size(), std::size_t{2});
        CHECK_EQ(second.events.size(), std::size_t{1});
        CHECK(host.provider->Installed());
        CHECK(host.port_state->frame_sink != nullptr);
    }

    // Runtime destroyed before the leases: ~Impl unregisters both callbacks
    // first, so the provider/port never keep a dangling sink, and late lease
    // destruction is a safe local no-op.
    {
        std::optional<IngressInstallLease> late_install;
        std::optional<IngressSubscription> late_sub;
        std::shared_ptr<FakeHostPortState> port_state;
        RecordingHandler handler;
        {
            RuntimeHost host;
            port_state = host.port_state;
            auto lease = host.runtime->Install(MakeInstall(Point(3), Session(1), all, &handler));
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
            auto sub = host.runtime->Subscribe(*lease_token,
                                               Cap(event_kinds::GameFrame, Observe, true), &handler);
            CHECK(sub.has_value());
            if (!sub)
            {
                return;
            }
            late_install.emplace(std::move(*lease));
            late_sub.emplace(std::move(*sub));
            CHECK(port_state->client_sink != nullptr);
            CHECK(port_state->frame_sink != nullptr);
            CHECK(late_install->Active());
            CHECK(late_sub->Active());
        }
        CHECK(port_state->client_sink == nullptr);
        CHECK(port_state->frame_sink == nullptr);
        CHECK(late_install->Active());
        CHECK(late_sub->Active());
        // No sink is reachable from the port state after runtime teardown.
        port_state->FireClient(event_kinds::ClientConnected, 4);
        port_state->FireGameFrame(true);
        CHECK(handler.events.empty());
        CHECK_OK(late_sub->Unbind());
        CHECK(!late_sub->Active());
        CHECK_OK(late_sub->Unbind());
        CHECK_OK(late_install->Unbind());
        CHECK(!late_install->Active());
        CHECK(!late_install->Release().has_value());
        CHECK(handler.events.empty());
    }
}

} // namespace

int main()
{
    TestCapabilityMatrixAndStatusFailClosed();
    TestRuntimeCapabilitiesAndUnsupportedRequests();
    TestDirectInstallValidationAndSingleActive();
    TestInstallRegistersOnlyNeededCallbacks();
    TestInstallFailureRollback();
    TestRuntimeInstallRollbackAndQuarantine();
    TestRuntimeClientCallbacksAndEventPayload();
    TestFrameTickSafePointDrainAndDriver();
    TestQueueFullAndSinkFailuresFailClosed();
    TestUninstallStopsDeliveryAndStaleTokens();
    TestMultiHookPointAndProviderConflictPolicy();
    TestEventsSelfContainedAndDestructorCleanup();
    TestRuntimeDestructorAndReentrancyGuard();
    TestLeaseInteractionAndDestructionOrder();

    std::cout << "host_callback_provider_tests: checks=" << g_checks << " failures=" << g_failures << '\n';
    if (g_failures != 0)
    {
        std::cerr << "host_callback_provider_tests: FAILED (" << g_failures << ")\n";
        return 1;
    }
    std::cout << "host_callback_provider_tests: PASS\n";
    return 0;
}
