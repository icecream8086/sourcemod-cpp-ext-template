// L4D2 TakeDamage reference binding vertical test.
//
// Real components in one host process:
//   * real template_protocol ProtocolKernel (sessions/resources, handles/epoch,
//     jobs/tickets/payloads, try_write/try_commit gates);
//   * real IngressRuntime / EngineIngress;
//   * real SafetyHookProvider<TypedInlineVoidPtrPtrSignature> and real inline
//     detour via SafetyHook/Zydis on a host fixture function;
//   * real L4D2 gamedata parsing, BuildID gate, target plan and runtime helper.
//
// Fake-only boundary: L4D2Environment returns a fixture function address and a
// synthetic expected BuildID. No L4D2 server process is loaded, no real game
// function is patched here; real server_srv.so BuildID/symbol verification is
// exercised offline by test_l4d2_reference_data.cpp when a real file is passed.
// Positive installation runs only on Linux i386; other hosts must fail closed
// at the platform gate.

#include "l4d2_test_harness.h"

#include "binding/l4d2/l4d2_reference.h"
#include "template_ext/engine_ingress.h"
#include "template_ext/protocol.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <utility>
#include <vector>

namespace
{

using namespace template_ext;
using namespace template_ext::binding::l4d2;
using l4d2_test::ReportFailure;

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

struct AddCommit
{
    [[nodiscard]] std::uint64_t operator()(const std::uint64_t& op,
                                           const std::uint64_t& mem) const noexcept
    {
        return mem + op;
    }
};

using Kernel = ProtocolKernel<std::uint64_t, std::uint64_t, AddCommit>;
using Snapshot = ProtocolSnapshot<std::uint64_t, std::uint64_t>;

inline constexpr PluginId kPlugin = PluginId::Valid(1);
inline constexpr EntitySlotId kEntitySlot = EntitySlotId::Valid(1);
inline constexpr JobId kJob = JobId::Valid(1);
constexpr std::string_view kValidBuildId = "0123456789abcdef0123456789abcdef01234567";
inline const BuildId kValidBuildIdValue = BuildId::Parse(kValidBuildId).value();

// Wraps the CMake-provided gamedata path macro in the strong GamedataPath.
[[nodiscard]] GamedataPath GamedataFile()
{
    auto parsed = GamedataPath::From(TEMPLATE_L4D2_GAMEDATA_FILE);
    if (!parsed)
    {
        ReportFailure(__FILE__, __LINE__, "TEMPLATE_L4D2_GAMEDATA_FILE is not a valid GamedataPath");
        return GamedataPath::From("/nonexistent/l4d2-gamedata.txt").value();
    }
    return *parsed;
}

[[nodiscard]] std::optional<EntityHandle> HandleOf(Kernel& kernel, EntitySlotId slot)
{
    auto result = kernel.handle_of(slot);
    if (!result)
    {
        ReportFailure(__FILE__, __LINE__, "handle_of failed: " + result.error().message);
        return std::nullopt;
    }
    const std::optional<EntityHandle>& token = *result;
    if (!token.has_value())
    {
        ReportFailure(__FILE__, __LINE__, "handle_of returned no token for a never-bound slot");
        return std::nullopt;
    }
    return *token;
}

[[nodiscard]] Result<Kernel> MakeKernel()
{
    ProtocolConfig config;
    config.allow_overlap = false;
    config.enable_direct_write = true;
    config.max_sess_gen = 8;
    config.max_slot_gen = 8;
    config.max_epoch = 8;
    config.max_ticket = 8;
    ProtocolLayout layout{{kPlugin}, {}, {kEntitySlot}, {JobBinding{kJob, kPlugin}}};
    return MakeProtocolKernel<std::uint64_t, std::uint64_t>(config, layout, 0u, AddCommit{});
}

volatile std::uint32_t g_side_effects = 0;
volatile const void* g_last_self = nullptr;
volatile const void* g_last_info = nullptr;

template <int Tag>
__attribute__((noinline, optnone)) void TakeDamageFixture(const void* self, const void* info)
{
    g_side_effects = g_side_effects + 1u;
    g_last_self = self;
    g_last_info = info;
    const std::uintptr_t self_bits = reinterpret_cast<std::uintptr_t>(self);
    const std::uintptr_t info_bits = reinterpret_cast<std::uintptr_t>(info);
    volatile std::uintptr_t mix1 =
        self_bits * 3u + info_bits * 5u + static_cast<std::uintptr_t>(Tag);
    (void)mix1;
    volatile std::uintptr_t mix2 = (self_bits ^ 0x5a5a5a5au) + (info_bits << 1u);
    (void)mix2;
    volatile std::uintptr_t mix3 = self_bits + info_bits + static_cast<std::uintptr_t>(Tag);
    (void)mix3;
}

class FakeL4D2Environment final : public L4D2Environment
{
public:
    mutable int find_calls = 0;
    mutable int resolve_calls = 0;
    mutable std::string last_symbol;
    mutable std::uintptr_t last_resolved = 0;
    bool find_fails = false;
    Error find_error{ErrorKind::NotFound, "fake server_srv.so missing"};
    bool resolve_fails = false;
    Error resolve_error{ErrorKind::NotFound, "fake symbol missing"};
    std::optional<L4D2ServerModule> module;
    std::uintptr_t resolve_address = 0;

    [[nodiscard]] Result<L4D2ServerModule> FindServerModule() const override
    {
        ++find_calls;
        if (find_fails)
        {
            return Fail(find_error.kind, find_error.message);
        }
        if (!module.has_value())
        {
            return Fail(ErrorKind::NotFound, "fake module is not configured");
        }
        return *module;
    }

    [[nodiscard]] Result<std::uintptr_t>
    ResolveServerSymbol(const L4D2ServerModule&, std::string_view linux_symbol) const override
    {
        ++resolve_calls;
        last_symbol = std::string(linux_symbol);
        if (resolve_fails)
        {
            return Fail(resolve_error.kind, resolve_error.message);
        }
        last_resolved = resolve_address;
        return resolve_address;
    }
};

class TakeDamageHandler final : public IngressHandler
{
public:
    enum class Action : std::uint8_t
    {
        Ignore = 0,
        WriteIfValid = 1,
        CompleteStaleTicket = 2,
        CompleteCurrentTicket = 3,
    };

    Kernel* kernel = nullptr;
    std::optional<SessionGeneration> session;
    std::optional<EntityHandle> handle;
    Action action = Action::Ignore;
    std::uint64_t op = 0;
    std::optional<JobTicket> ticket;
    std::uint64_t calls = 0;
    std::uint64_t accepted = 0;
    std::uint64_t rejected_session = 0;
    std::uint64_t rejected_kernel = 0;
    std::uint64_t malformed = 0;
    std::vector<IngressEvent> events;

    [[nodiscard]] IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++calls;
        events.push_back(event);
        if (event.kind != event_kinds::Damage || event.mode != IngressMode::Intercept ||
            event.arg_count != 0u || event.data_size != 0u)
        {
            ++malformed;
            return IngressVerdict{};
        }
        if (!session.has_value() || event.token.session != *session)
        {
            ++rejected_session;
            return IngressVerdict{};
        }
        if (kernel == nullptr)
        {
            ++rejected_session;
            return IngressVerdict{};
        }
        const auto active = kernel->active_session(kPlugin);
        if (!active || !active->has_value() || active->value() != *session)
        {
            ++rejected_session;
            return IngressVerdict{};
        }
        switch (action)
        {
        case Action::Ignore:
            return IngressVerdict{};
        case Action::WriteIfValid:
        {
            if (!handle.has_value())
            {
                ++rejected_kernel;
                return IngressVerdict{};
            }
            const Result<void> write = kernel->try_write(kPlugin, *session, *handle, op);
            if (!write)
            {
                ++rejected_kernel;
                return IngressVerdict{};
            }
            ++accepted;
            return IngressVerdict{IngressDecision::Supercede, kernel->memory()};
        }
        case Action::CompleteStaleTicket:
        {
            if (!ticket.has_value())
            {
                ++rejected_kernel;
                return IngressVerdict{};
            }
            const Result<void> complete = kernel->complete(kJob, *ticket, op);
            if (!complete)
            {
                ++rejected_kernel;
                return IngressVerdict{};
            }
            ++accepted;
            return IngressVerdict{};
        }
        case Action::CompleteCurrentTicket:
        {
            if (!ticket.has_value())
            {
                ++rejected_kernel;
                return IngressVerdict{};
            }
            const Result<void> complete = kernel->complete(kJob, *ticket, op);
            if (!complete)
            {
                ++rejected_kernel;
                return IngressVerdict{};
            }
            const Result<void> commit = kernel->try_commit(kPlugin, *session, kJob);
            if (!commit)
            {
                ++rejected_kernel;
                return IngressVerdict{};
            }
            ++accepted;
            return IngressVerdict{IngressDecision::Supercede, kernel->memory()};
        }
        }
        return IngressVerdict{};
    }
};

void ConfigureFakeEnv(FakeL4D2Environment& env, std::uintptr_t address)
{
    env.module = L4D2ServerModule{
        ModulePath::From("/tmp/l4d2-reference-fake-server_srv.so").value(), 0x50000000u,
        std::optional<BuildId>{kValidBuildIdValue}};
    env.resolve_address = address;
}

[[nodiscard]] TypedInlineVoidPtrPtrSignature FixtureTarget() noexcept
{
    return &TakeDamageFixture<0>;
}

void TestPlatformAndSystemFailClosed()
{
    CHECK(IsL4D2SupportedPlatform(L4D2HostPlatform::LinuxI386));
    CHECK(!IsL4D2SupportedPlatform(L4D2HostPlatform::LinuxX86_64));
    CHECK(!IsL4D2SupportedPlatform(L4D2HostPlatform::Other));
#if defined(__linux__) && defined(__i386__) && defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 4
    CHECK(IsL4D2ReferencePlatformSupported());
#else
    CHECK(!IsL4D2ReferencePlatformSupported());
#endif

    auto gamedata = LoadL4D2GamedataFile(GamedataFile());
    CHECK_OK(gamedata);
    if (!gamedata)
    {
        return;
    }
    L4D2TakeDamageConfig config{kValidBuildIdValue, 91};

    // The real system environment must fail closed in this host test process:
    // server_srv.so is not loaded (no real L4D2 server exists in the image).
    SystemL4D2Environment system_env;
    auto module = system_env.FindServerModule();
    CHECK_ERR_CONTAINS(module, ErrorKind::NotFound, "is not loaded");
    if (module)
    {
        const auto& module_build_id = module->build_id;
        CHECK(!module_build_id.has_value() || module_build_id->Hex().size() == 40u);
    }

    auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, system_env);
    if (IsL4D2ReferencePlatformSupported())
    {
        CHECK_ERR_CONTAINS(plan, ErrorKind::NotFound, "server_srv.so");
    }
    else
    {
        CHECK_ERR_CONTAINS(plan, ErrorKind::Permission, "Linux i386");
    }
}

void RunPositiveFlow()
{
    if (!IsL4D2ReferencePlatformSupported())
    {
        std::cout << "[SKIP] positive L4D2 TakeDamage hook flow requires Linux i386\n";
        return;
    }
    auto gamedata = LoadL4D2GamedataFile(GamedataFile());
    CHECK_OK(gamedata);
    if (!gamedata)
    {
        return;
    }
    L4D2TakeDamageConfig config{kValidBuildIdValue, 91};
    const TypedInlineVoidPtrPtrSignature target = FixtureTarget();
    const std::uintptr_t target_address = reinterpret_cast<std::uintptr_t>(target);

    // A resolver returning non-executable data fails before provider creation;
    // the fixture target is not touched and a later valid prepare succeeds.
    static int data_storage = 0;
    {
        FakeL4D2Environment bad_env;
        ConfigureFakeEnv(bad_env, reinterpret_cast<std::uintptr_t>(&data_storage));
        auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, bad_env);
        CHECK_ERR_CONTAINS(plan, ErrorKind::InvalidArgument, "not readable executable memory");
        CHECK_EQ(bad_env.find_calls, 1);
        CHECK_EQ(bad_env.resolve_calls, 1);
    }

    FakeL4D2Environment env;
    ConfigureFakeEnv(env, target_address);
    auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, env);
    CHECK_OK(plan);
    if (!plan)
    {
        return;
    }
    CHECK_EQ(env.find_calls, 1);
    CHECK_EQ(env.resolve_calls, 1);
    CHECK_EQ(env.last_symbol, std::string(kL4D2TakeDamageLinuxSymbol));
    CHECK_EQ(plan->target_address, target_address);
    CHECK(plan->build_id == kValidBuildIdValue);
    CHECK(plan->provider != nullptr);

    // Preparation alone never patches the target: calling it still runs the
    // original function and no handler exists yet.
    g_side_effects = 0;
    const void* const self = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x22220000u));
    const void* const info = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x33330000u));
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{1});
    CHECK(g_last_self == self);
    CHECK(g_last_info == info);

    auto kernel_result = MakeKernel();
    CHECK_OK(kernel_result);
    if (!kernel_result)
    {
        return;
    }
    Kernel& kernel = *kernel_result;
    auto attached = kernel.attach(kPlugin);
    CHECK_OK(attached);
    if (!attached)
    {
        return;
    }
    const SessionGeneration g1 = *attached;
    CHECK_OK(kernel.bind_handle(kEntitySlot));
    CHECK_OK(kernel.new_epoch());
    const std::optional<EntityHandle> h1_opt = HandleOf(kernel, kEntitySlot);
    CHECK(h1_opt.has_value());
    if (!h1_opt)
    {
        return;
    }
    const EntityHandle h1 = *h1_opt;
    CHECK_EQ(h1.generation.value(), 1u);
    CHECK_EQ(h1.epoch.value(), 1u);
    CHECK(kernel.valid_handle(h1));

    IngressRuntimeConfig runtime_config;
    runtime_config.queue_capacity = 8;
    std::unique_ptr<IngressRuntime> runtime =
        MakeL4D2TakeDamageRuntime(std::move(*plan), runtime_config);
    CHECK(runtime != nullptr);
    if (runtime == nullptr)
    {
        return;
    }
    EngineIngress& ingress = *runtime;
    CHECK(ingress.Status().verified);
    CHECK(ingress.Status().available);
    const std::vector<IngressCapability> capabilities = ingress.Capabilities();
    CHECK_EQ(capabilities.size(), std::size_t{1});
    if (capabilities.size() == 1)
    {
        CHECK(capabilities.front() == kL4D2TakeDamageCapability);
    }
    CHECK(ingress.Supports(kL4D2TakeDamageCapability));
    CHECK(ingress.ActiveToken(kL4D2TakeDamageHookPoint) == std::nullopt);
    CHECK(ingress.HookStateOf(kL4D2TakeDamageHookPoint) == HookPointState::Idle);

    TakeDamageHandler handler;
    handler.kernel = &kernel;
    handler.session = g1;
    handler.handle = h1;
    handler.action = TakeDamageHandler::Action::Ignore;

    auto installed1 = InstallRaw(ingress, MakeL4D2TakeDamageInstallRequest(g1, &handler));
    CHECK_OK(installed1);
    if (!installed1)
    {
        return;
    }
    const HookToken hook1 = *installed1;
    CHECK_EQ(hook1.point.value(), kL4D2TakeDamageHookPoint.value());
    CHECK_EQ(hook1.session.value(), g1.value());
    CHECK(hook1.install.valid());
    CHECK(ingress.IsActive(hook1));
    CHECK_EQ(ingress.SubscriberCount(kL4D2TakeDamageHookPoint), std::size_t{1});
    CHECK(ingress.HookStateOf(kL4D2TakeDamageHookPoint) == HookPointState::Installed);

    // Ignore: the handler sees the token/kind/mode/source/sequence, the event
    // has no pointers (arg_count 0), and the original receives the exact
    // pointer arguments.
    g_side_effects = 0;
    g_last_self = nullptr;
    g_last_info = nullptr;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{1});
    CHECK(g_last_self == self);
    CHECK(g_last_info == info);
    CHECK_EQ(handler.calls, std::uint64_t{1});
    CHECK_EQ(handler.events.size(), std::size_t{1});
    if (!handler.events.empty())
    {
        IngressEvent expected{hook1, event_kinds::Damage, IngressMode::Intercept};
        expected.source = 91;
        expected.sequence = 1;
        expected.arg_count = 0;
        expected.data_size = 0;
        CHECK(handler.events.front() == expected);
    }

    // Valid epoch-1 handle: handler writes through ProtocolKernel try_write
    // and Supercedes the original (side effect skipped).
    handler.action = TakeDamageHandler::Action::WriteIfValid;
    handler.handle = h1;
    handler.op = 5;
    g_side_effects = 0;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{0});
    CHECK_EQ(kernel.memory(), std::uint64_t{5});
    CHECK_EQ(handler.accepted, std::uint64_t{1});
    CHECK_EQ(handler.rejected_kernel, std::uint64_t{0});
    {
        const Snapshot committed = kernel.snapshot();
        CHECK(committed.last_commit.has_value());
        if (committed.last_commit)
        {
            CHECK(committed.last_commit->generation == g1);
            CHECK(committed.last_commit->handle == h1);
        }
        CHECK(committed.handle_last_write == std::optional<EntityHandle>{h1});
    }
    CHECK_OK(kernel.check_invariants());

    // Ticket high-water 1: submit/complete/commit payload 3 (memory 8).
    auto ticket1 = kernel.submit(kPlugin, g1, h1, kJob);
    CHECK_OK(ticket1);
    if (!ticket1)
    {
        return;
    }
    CHECK_EQ(ticket1->value(), 1u);
    CHECK_OK(kernel.complete(kJob, *ticket1, 3u));
    CHECK_OK(kernel.try_commit(kPlugin, g1, kJob));
    CHECK_EQ(kernel.memory(), std::uint64_t{8});

    // Ticket 2 pending; handler tries to complete stale ticket 1 -> real
    // kernel rejects ("protocol: ticket is stale"), handler fails closed to
    // Ignore (original runs) and the whole protocol snapshot is unchanged.
    auto ticket2 = kernel.submit(kPlugin, g1, h1, kJob);
    CHECK_OK(ticket2);
    if (!ticket2)
    {
        return;
    }
    CHECK_EQ(ticket2->value(), 2u);
    handler.action = TakeDamageHandler::Action::CompleteStaleTicket;
    handler.ticket = JobTicket::Valid(1);
    handler.op = 999;
    {
        const Snapshot before = kernel.snapshot();
        const std::uint64_t accepted_before = handler.accepted;
        const std::uint64_t rejected_before = handler.rejected_kernel;
        g_side_effects = 0;
        target(self, info);
        CHECK_EQ(g_side_effects, std::uint32_t{1}); // Ignore -> original ran
        CHECK_EQ(handler.accepted, accepted_before);
        CHECK_EQ(handler.rejected_kernel, rejected_before + 1u);
        CHECK_EQ(kernel.memory(), std::uint64_t{8});
        CHECK(kernel.snapshot() == before);
    }

    // Current ticket 2 completes and commits payload 7 -> memory 15; handler
    // returns Supercede so the original is skipped.
    handler.action = TakeDamageHandler::Action::CompleteCurrentTicket;
    handler.ticket = *ticket2;
    handler.op = 7;
    g_side_effects = 0;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{0});
    CHECK_EQ(kernel.memory(), std::uint64_t{15});
    {
        auto job_view = kernel.job(kJob);
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK(job_view->state == JobState::Idle);
            const auto& ticket = job_view->ticket;
            CHECK(ticket.has_value());
            if (ticket)
            {
                CHECK_EQ(ticket->value(), 2u);
            }
            CHECK(!job_view->payload.has_value());
        }
    }

    // Old epoch: epoch 1 handle h1 becomes invalid after new_epoch(). The
    // handler's try_write is rejected by the kernel; it returns Ignore so the
    // original runs and no protocol state changes.
    CHECK_OK(kernel.new_epoch());
    CHECK_EQ(kernel.epoch().value(), std::uint64_t{2});
    CHECK(!kernel.valid_handle(h1));
    handler.action = TakeDamageHandler::Action::WriteIfValid;
    handler.handle = h1;
    handler.op = 9;
    {
        const Snapshot before = kernel.snapshot();
        const std::uint64_t rejected_before = handler.rejected_kernel;
        g_side_effects = 0;
        target(self, info);
        CHECK_EQ(g_side_effects, std::uint32_t{1});
        CHECK_EQ(kernel.memory(), std::uint64_t{15});
        CHECK_EQ(handler.rejected_kernel, rejected_before + 1u);
        CHECK(kernel.snapshot() == before);
    }
    const std::optional<EntityHandle> h2_opt = HandleOf(kernel, kEntitySlot);
    CHECK(h2_opt.has_value());
    if (!h2_opt)
    {
        return;
    }
    const EntityHandle h2 = *h2_opt;
    CHECK_EQ(h2.generation.value(), 1u);
    CHECK_EQ(h2.epoch.value(), 2u);
    CHECK(kernel.valid_handle(h2));
    handler.handle = h2;
    handler.op = 4;
    g_side_effects = 0;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{0});
    CHECK_EQ(kernel.memory(), std::uint64_t{19});

    // Session reload: detach/drain/attach generation 2, rotate entity
    // generation and epoch. The old hook token (session g1) is still active
    // in the runtime while the handler runs: the handler re-validates the
    // event session against the real protocol kernel and fails closed.
    CHECK_OK(kernel.detach_session(kPlugin, g1));
    CHECK_OK(kernel.finish_drain(kPlugin, g1));
    auto attached2 = kernel.attach(kPlugin);
    CHECK_OK(attached2);
    if (!attached2)
    {
        return;
    }
    const SessionGeneration g2 = *attached2;
    CHECK_EQ(g2.value(), 2u);
    CHECK_OK(kernel.detach_handle(kEntitySlot, h2.generation));
    CHECK_OK(kernel.bind_handle(kEntitySlot));
    CHECK_OK(kernel.new_epoch());
    const std::optional<EntityHandle> h3_opt = HandleOf(kernel, kEntitySlot);
    CHECK(h3_opt.has_value());
    if (!h3_opt)
    {
        return;
    }
    const EntityHandle h3 = *h3_opt;
    CHECK_EQ(h3.generation.value(), 2u);
    CHECK_EQ(h3.epoch.value(), 3u);
    CHECK(kernel.valid_handle(h3));
    CHECK(!kernel.valid_handle(h2));
    {
        handler.action = TakeDamageHandler::Action::WriteIfValid;
        handler.handle = h3;
        handler.op = 1;
        const Snapshot before = kernel.snapshot();
        const std::uint64_t rejected_before = handler.rejected_session;
        g_side_effects = 0;
        target(self, info);
        CHECK_EQ(g_side_effects, std::uint32_t{1}); // stale session -> Ignore
        CHECK_EQ(handler.rejected_session, rejected_before + 1u);
        CHECK_EQ(kernel.memory(), std::uint64_t{19});
        CHECK(kernel.snapshot() == before);
        CHECK(handler.events.back().token == hook1);
        CHECK_EQ(handler.events.back().token.session.value(), g1.value());
    }

    // Withdraw old hook; install new token for session g2. Old token never
    // tears down or delivers to the new install.
    CHECK_OK(ingress.Uninstall(hook1));
    CHECK(ingress.HookStateOf(kL4D2TakeDamageHookPoint) == HookPointState::Idle);
    CHECK(ingress.ActiveToken(kL4D2TakeDamageHookPoint) == std::nullopt);
    handler.session = g2;
    handler.handle = h3;
    handler.op = 6;
    auto installed2 = InstallRaw(ingress, MakeL4D2TakeDamageInstallRequest(g2, &handler));
    CHECK_OK(installed2);
    if (!installed2)
    {
        return;
    }
    const HookToken hook2 = *installed2;
    CHECK_EQ(hook2.point.value(), kL4D2TakeDamageHookPoint.value());
    CHECK_EQ(hook2.session.value(), g2.value());
    CHECK(hook2.install.value() > hook1.install.value());
    CHECK(ingress.IsActive(hook2));

    // Old token / old install generation: Uninstall and EmitEvent return
    // NotFound and leave hook2 active and delivering.
    CHECK_ERR(ingress.Uninstall(hook1), ErrorKind::NotFound);
    CHECK_ERR(ingress.Uninstall(HookToken{kL4D2TakeDamageHookPoint, g2, hook1.install}),
              ErrorKind::NotFound);
    CHECK(!ingress.IsActive(hook1));
    CHECK(ingress.IsActive(hook2));
    CHECK(ingress.ActiveToken(kL4D2TakeDamageHookPoint) == std::optional<HookToken>{hook2});
    {
        IngressEvent stale_event{hook1, event_kinds::Damage, IngressMode::Intercept};
        const std::uint64_t calls_before = handler.calls;
        CHECK_ERR(ingress.EmitEvent(stale_event), ErrorKind::NotFound);
        CHECK_EQ(handler.calls, calls_before);
        CHECK(ingress.IsActive(hook2));

        // Corrupted/mismatched events never reach the handler and never
        // disturb the active install.
        stale_event.token = hook2;
        stale_event.arg_count = static_cast<std::uint32_t>(kIngressMaxArgs + 1u);
        CHECK_ERR(ingress.EmitEvent(stale_event), ErrorKind::InvalidArgument);
        CHECK_EQ(handler.calls, calls_before);
        stale_event.arg_count = 0;
        stale_event.kind = event_kinds::GameFrame;
        CHECK_ERR(ingress.EmitEvent(stale_event), ErrorKind::Permission);
        CHECK_EQ(handler.calls, calls_before);
        CHECK(ingress.IsActive(hook2));
        CHECK_EQ(ingress.SubscriberCount(kL4D2TakeDamageHookPoint), std::size_t{1});
    }

    // New token delivers and the new session/handle writes.
    g_side_effects = 0;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{0});
    CHECK_EQ(kernel.memory(), std::uint64_t{25});
    CHECK(handler.events.back().token == hook2);
    CHECK_EQ(handler.events.back().token.session.value(), g2.value());

    // A previous-session/epoch handle through the NEW valid token is still
    // rejected by the protocol handle gate (fail-closed Ignore).
    handler.handle = h2;
    handler.op = 100;
    {
        const Snapshot before = kernel.snapshot();
        const std::uint64_t rejected_before = handler.rejected_kernel;
        g_side_effects = 0;
        target(self, info);
        CHECK_EQ(g_side_effects, std::uint32_t{1});
        CHECK_EQ(kernel.memory(), std::uint64_t{25});
        CHECK_EQ(handler.rejected_kernel, rejected_before + 1u);
        CHECK(kernel.snapshot() == before);
    }
    handler.handle = h3;
    handler.op = 2;
    g_side_effects = 0;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{0});
    CHECK_EQ(kernel.memory(), std::uint64_t{27});

    // Uninstall hook2 restores the original and stops delivery.
    CHECK_OK(ingress.Uninstall(hook2));
    CHECK(ingress.HookStateOf(kL4D2TakeDamageHookPoint) == HookPointState::Idle);
    CHECK(ingress.ActiveToken(kL4D2TakeDamageHookPoint) == std::nullopt);
    CHECK_EQ(ingress.SubscriberCount(kL4D2TakeDamageHookPoint), std::size_t{0});
    {
        const std::uint64_t calls_before = handler.calls;
        g_side_effects = 0;
        g_last_self = nullptr;
        g_last_info = nullptr;
        target(self, info);
        CHECK_EQ(g_side_effects, std::uint32_t{1});
        CHECK(g_last_self == self);
        CHECK(g_last_info == info);
        CHECK_EQ(handler.calls, calls_before);
    }
    CHECK_ERR(ingress.Uninstall(hook2), ErrorKind::NotFound);

    // Reinstall hook3 and verify runtime destruction restores the original and
    // releases the provider slot (a fresh prepare on the same target works).
    handler.action = TakeDamageHandler::Action::Ignore;
    auto installed3 = InstallRaw(ingress, MakeL4D2TakeDamageInstallRequest(g2, &handler));
    CHECK_OK(installed3);
    if (!installed3)
    {
        return;
    }
    const HookToken hook3 = *installed3;
    const std::uint64_t calls_before_destroy = handler.calls;
    g_side_effects = 0;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{1});
    CHECK_EQ(handler.calls, calls_before_destroy + 1u);
    runtime.reset();
    g_side_effects = 0;
    g_last_self = nullptr;
    g_last_info = nullptr;
    target(self, info);
    CHECK_EQ(g_side_effects, std::uint32_t{1});
    CHECK(g_last_self == self);
    CHECK_EQ(handler.calls, calls_before_destroy + 1u);
    CHECK_EQ(kernel.memory(), std::uint64_t{27});
    CHECK_OK(kernel.check_invariants());
    {
        auto prepared_again = PrepareL4D2TakeDamageHook(*gamedata, config, env);
        CHECK_OK(prepared_again);
        if (prepared_again)
        {
            CHECK_EQ(prepared_again->target_address, target_address);
        }
    }
    (void)hook3;
}

alignas(4096) std::array<std::uint8_t, 4096> g_stub_page{};

void TestInstallFailureRollbackAndRetry()
{
    if (!IsL4D2ReferencePlatformSupported())
    {
        std::cout << "[SKIP] install-failure rollback fixture requires Linux i386\n";
        return;
    }
    auto gamedata = LoadL4D2GamedataFile(GamedataFile());
    CHECK_OK(gamedata);
    if (!gamedata)
    {
        return;
    }
    auto* const page_bytes = g_stub_page.data();
    const int protect_result =
        ::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                   PROT_READ | PROT_WRITE);
    CHECK_EQ(protect_result, 0);
    if (protect_result != 0)
    {
        return;
    }
    std::span<std::uint8_t> stub(g_stub_page);
    std::ranges::fill(stub, std::uint8_t{0xFF});
    std::array<std::uint8_t, 16> before{};
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        before.at(i) = g_stub_page.at(i);
    }
    // PrepareL4D2TakeDamageHook validates that the target page is readable
    // executable memory. Switch to RX after the writable setup phase.
    const int setup_exec_result =
        ::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                   PROT_READ | PROT_EXEC);
    CHECK_EQ(setup_exec_result, 0);
    if (setup_exec_result != 0)
    {
        return;
    }

    L4D2TakeDamageConfig config{kValidBuildIdValue, 17};
    FakeL4D2Environment env;
    ConfigureFakeEnv(env, reinterpret_cast<std::uintptr_t>(page_bytes));
    auto plan = PrepareL4D2TakeDamageHook(*gamedata, config, env);
    CHECK_OK(plan);
    if (!plan)
    {
        return;
    }
    std::unique_ptr<IngressRuntime> runtime = MakeL4D2TakeDamageRuntime(std::move(*plan));
    CHECK(runtime != nullptr);
    if (runtime == nullptr)
    {
        return;
    }

    auto kernel_result = MakeKernel();
    CHECK_OK(kernel_result);
    if (!kernel_result)
    {
        return;
    }
    Kernel& kernel = *kernel_result;
    auto attached = kernel.attach(kPlugin);
    CHECK_OK(attached);
    if (!attached)
    {
        return;
    }
    const SessionGeneration session = *attached;
    CHECK_OK(kernel.bind_handle(kEntitySlot));
    auto handle = kernel.handle_of(kEntitySlot);
    CHECK_OK(handle);
    if (!handle)
    {
        return;
    }
    const auto& maybe_handle = *handle;
    CHECK(maybe_handle.has_value());
    if (!maybe_handle)
    {
        return;
    }
    TakeDamageHandler handler;
    handler.kernel = &kernel;
    handler.session = session;
    handler.handle = *maybe_handle;
    handler.action = TakeDamageHandler::Action::Ignore;

    // 0xFF 0xFF is an invalid opcode stream on i386: SafetyHook create fails;
    // runtime rolls back, provider stays usable and target bytes are intact.
    auto failed = InstallRaw(*runtime, MakeL4D2TakeDamageInstallRequest(session, &handler));
    CHECK_ERR_CONTAINS(failed, ErrorKind::Internal, "FAILED_TO_DECODE_INSTRUCTION");
    CHECK(runtime->HookStateOf(kL4D2TakeDamageHookPoint) == HookPointState::Idle);
    CHECK(runtime->ActiveToken(kL4D2TakeDamageHookPoint) == std::nullopt);
    CHECK(runtime->FaultedToken(kL4D2TakeDamageHookPoint) == std::nullopt);
    CHECK_EQ(runtime->SubscriberCount(kL4D2TakeDamageHookPoint), std::size_t{0});
    CHECK_EQ(handler.calls, std::uint64_t{0});
    CHECK(runtime->Status().verified);
    CHECK(runtime->Status().available);
    for (std::size_t i = 0; i < before.size(); ++i)
    {
        CHECK_EQ(g_stub_page.at(i), before.at(i));
    }

    // Valid tiny i386 void function: push ebp; mov ebp,esp; pop ebp; ret.
    // Rewrites need a writable phase; never make the page writable+executable
    // at the same time.
    const int rewritable_result =
        ::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                   PROT_READ | PROT_WRITE);
    CHECK_EQ(rewritable_result, 0);
    if (rewritable_result != 0)
    {
        runtime.reset();
        return;
    }
    const std::array<std::uint8_t, 8> valid_stub{0x55, 0x89, 0xe5, 0x5d, 0xc3, 0x90, 0x90, 0x90};
    std::ranges::copy(valid_stub, stub.begin());
    // Switch back to read+execute only before installing the valid hook and
    // calling it.
    const int exec_result =
        ::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(),
                   PROT_READ | PROT_EXEC);
    CHECK_EQ(exec_result, 0);
    if (exec_result != 0)
    {
        runtime.reset();
        return;
    }
    auto installed = InstallRaw(*runtime, MakeL4D2TakeDamageInstallRequest(session, &handler));
    CHECK_OK(installed);
    if (!installed)
    {
        runtime.reset();
        (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(), PROT_READ | PROT_WRITE);
        return;
    }
    const HookToken token = *installed;
    CHECK(runtime->IsActive(token));
    const auto stub_target = reinterpret_cast<TypedInlineVoidPtrPtrSignature>(page_bytes);
    handler.action = TakeDamageHandler::Action::Ignore;
    stub_target(nullptr, nullptr);
    CHECK_EQ(handler.calls, std::uint64_t{1});
    CHECK_EQ(handler.events.size(), std::size_t{1});
    if (!handler.events.empty())
    {
        CHECK(handler.events.front().token == token);
        CHECK_EQ(handler.events.front().sequence, std::uint64_t{1});
        CHECK_EQ(handler.events.front().arg_count, std::uint32_t{0});
    }
    CHECK_OK(runtime->Uninstall(token));
    stub_target(nullptr, nullptr);
    CHECK_EQ(handler.calls, std::uint64_t{1});
    CHECK(runtime->HookStateOf(kL4D2TakeDamageHookPoint) == HookPointState::Idle);
    runtime.reset();
    (void)::mprotect(reinterpret_cast<void*>(page_bytes), g_stub_page.size(), PROT_READ | PROT_WRITE);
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
        {"platform_and_system_fail_closed", TestPlatformAndSystemFailClosed},
        {"take_damage_positive_flow", RunPositiveFlow},
        {"install_failure_rollback_and_retry", TestInstallFailureRollbackAndRetry},
    };
    for (const TestCase& test : tests)
    {
        const int failures_before = l4d2_test::g_failures;
        const int checks_before = l4d2_test::g_checks;
        test.run();
        if (l4d2_test::g_failures == failures_before)
        {
            std::cout << "[PASS] " << test.name << " (" << (l4d2_test::g_checks - checks_before)
                      << " checks)\n";
        }
        else
        {
            std::cout << "[FAIL] " << test.name << " ("
                      << (l4d2_test::g_failures - failures_before) << " failures, "
                      << (l4d2_test::g_checks - checks_before) << " checks)\n";
        }
    }
    L4D2_TEST_RESULT("l4d2_take_damage_reference_tests");
}
