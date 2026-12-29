// Vertical slice end-to-end test for EngineIngress.
//
// REAL components exercised in one process:
//   * real template_protocol ProtocolKernel (sessions/resources, handles/epoch,
//     tickets/payloads, try_write / try_commit gates) via slice_support.h;
//   * real IngressRuntime / EngineIngress (capability routing, HookToken and
//     install generation, safe-point FIFO, subscriber dispatch);
//   * real HostCallbackProvider (zero-hook) fed by the SDK-free fake host port
//     from tests/ingress_host/fake_host_callbacks.h (no game process exists,
//     so the host port is the only fake; the SourceMod adapter itself is
//     compile/link-verified in the extension build, not executed here);
//   * real SafetyHookProvider<TypedInlineU64U64Signature> installed on a real
//     typed fixture function in this executable (real inline detour through
//     SafetyHook/Zydis), triggered by calling the fixture target;
//   * real HostSafePointDriver binding: the host provider drains the runtime
//     queue on every fake game-frame tick before emitting inline GameFrame.
//
// This is a host-process vertical slice. It does NOT load a SourceMod
// extension into srcds, does not resolve gamedata signatures and does not hook
// a real engine function. See README.md for the verified scope and limits.
//
// Scenario:
//   1. typed hook write through the protocol direct-write gate (Supercede);
//   2. host ClientConnected/ClientPutInServer queued, drained and completed at
//      the GameFrame safe point -> ticket 1 and ticket 2 committed;
//   3. stale ticket 1 completion rejected by the kernel, ticket 3 keeps its
//      sealed payload and commits it (payload not overwritten);
//   4. ServerActivated advances the epoch while ticket 4 is pending: complete
//      succeeds, try_commit is rejected (old-epoch handle), payload reclaimed
//      and mem untouched; ticket 5 with the new-epoch handle commits;
//   5. typed hook with the old-epoch handle is rejected by the protocol gate
//      (Ignore, original target runs, mem unchanged); the new handle writes;
//   6. reload: old session Detach -> FinishDrain -> Attach new generation,
//      handle generation + epoch rotated; old handler invocations rejected by
//      the handler's session gate; old hook token uninstalled (target restored)
//      and old host token uninstalled; new tokens installed for the new session;
//      a queued old-session host event is dropped as stale at the safe point;
//      new session events and new hook writes work;
//   7. uninstall/destruction regression: callbacks/saved sink pointers do not
//      enqueue after uninstall; target restored to original; queued events are
//      never dispatched during runtime destruction; zero-hook-only runtime
//      advertises only the five host capabilities and rejects Intercept.

#include "binding/ingress/host_callback_provider.h"
#include "binding/ingress/safetyhook_provider.h"
#include "fake_host_callbacks.h"
#include "slice_support.h"
#include "template_ext/engine_ingress.h"
#include "vertical_checks.h"

#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace
{

using namespace template_ext;
using namespace template_ext::binding;
using namespace template_ext::binding::ingress;
using namespace template_ext::test;
using namespace vertical_slice;

// Raw-semantics migration helper: Install() now returns a move-only RAII
// lease. This vertical regression keeps its explicit Uninstall() calls and
// therefore releases the lease immediately; lease lifetime itself is covered
// by the dedicated lease tests in tests/ingress/test_ingress_runtime.cpp.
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


using Provider = SafetyHookProvider<TypedInlineU64U64Signature>;
using Config = SafetyHookProviderConfig<TypedInlineU64U64Signature>;

// ---------------------------------------------------------------------------
// Real typed fixture target. Distinct optnone/noinline function with a large
// -O0 body so SafetyHook always has whole instructions to relocate, and a
// volatile side-effect counter so "original ran" vs "Supercede skipped it" is
// observable. TargetFn = uint64_t (*)(uint64_t, uint64_t).
// ---------------------------------------------------------------------------

volatile std::uint64_t g_target_calls = 0;

template <int Tag>
__attribute__((noinline, optnone)) std::uint64_t TypedTarget(std::uint64_t a, std::uint64_t b)
{
    g_target_calls = g_target_calls + 1;
    const std::uint64_t value = a * 3u + b * 5u + static_cast<std::uint64_t>(Tag);
    volatile std::uint64_t result = value;
    return result;
}

template <int Tag>
[[nodiscard]] constexpr std::uint64_t OriginalResult(std::uint64_t a, std::uint64_t b) noexcept
{
    return a * 3u + b * 5u + static_cast<std::uint64_t>(Tag);
}

void RunHostAndHookSlice()
{
    // --- 0. Baseline original target behavior before any hook is installed.
    g_target_calls = 0;
    const std::uint64_t baseline = TypedTarget<0>(7, 8);
    CHECK_EQ(baseline, OriginalResult<0>(7, 8));
    CHECK_EQ(g_target_calls, 1u);

    // --- 1. Real protocol kernel behind the slice coordinator.
    auto created_coordinator = SliceCoordinator::Create();
    CHECK_OK(created_coordinator);
    if (!created_coordinator)
    {
        return;
    }
    SliceCoordinator &coordinator = *created_coordinator;
    CHECK_OK(coordinator.kernel().check_invariants());

    auto attached = coordinator.AttachSession();
    CHECK_OK(attached);
    if (!attached)
    {
        return;
    }
    const SessionGeneration g1 = coordinator.session().value();
    const EntityHandle h1 = coordinator.handle().value();
    CHECK_EQ(g1.value(), 1u);
    CHECK_EQ(coordinator.epoch(), 1u);
    CHECK_EQ(h1.slot.value(), kEntitySlot.value());
    CHECK_EQ(h1.generation.value(), 1u);
    CHECK_EQ(h1.epoch.value(), 1u);
    CHECK(coordinator.valid_handle(h1));
    CHECK(coordinator.session_live(g1));
    CHECK_OK(coordinator.kernel().check_invariants());

    // --- 2. Real host port + real HostCallbackProvider + real SafetyHook
    // provider inside one real IngressRuntime.
    auto fake_state = std::make_shared<FakeHostPortState>();
    auto host_provider = std::make_unique<HostCallbackProvider>(
        std::make_unique<FakeHostCallbackPort>(fake_state));
    HostCallbackProvider *const host_provider_ref = host_provider.get();

    const Config hook_config{kHookPoint, kInterceptKind, &TypedTarget<0>, kHookSource};
    auto hook_created = Provider::Create(hook_config);
    CHECK_OK(hook_created);
    if (!hook_created)
    {
        return;
    }
    CHECK(*hook_created != nullptr);

    ingress_detail::IngressRuntimeDependencies deps;
    deps.config.queue_capacity = 8;
    deps.providers.push_back(std::move(host_provider));
    deps.providers.push_back(std::move(*hook_created));
    std::unique_ptr<IngressRuntime> ingress_runtime = ingress_detail::MakeIngressRuntime(std::move(deps));
    CHECK(ingress_runtime != nullptr);
    if (ingress_runtime == nullptr)
    {
        return;
    }
    EngineIngress &ingress = *ingress_runtime;

    // Before BindSafePoint the host provider is fail-closed, so the aggregate
    // runtime cannot be verified. The independent typed hook provider alone
    // still contributes its one capability (available, but verified=false).
    const IngressStatus before_bind = ingress.Status();
    CHECK(!before_bind.verified);
    CHECK(before_bind.available);
    CHECK_EQ(ingress.Capabilities().size(), 1u);
    CHECK(ingress.Supports(IngressCapability{kInterceptKind, kIntercept, true}));
    CHECK(!ingress.Supports(IngressCapability{event_kinds::GameFrame, kObserve, true}));

    host_provider_ref->BindSafePoint(ingress); // required BEFORE Status()/Install()
    const IngressStatus ready = ingress.Status();
    CHECK(ready.verified);
    CHECK(ready.available);

    const std::vector<IngressCapability> caps = ingress.Capabilities();
    CHECK_EQ(caps.size(), 6u); // 5 host Observe capabilities + 1 typed Intercept
    CHECK(ingress.Supports(IngressCapability{event_kinds::ClientConnected, kObserve, false}));
    CHECK(ingress.Supports(IngressCapability{event_kinds::ClientPutInServer, kObserve, false}));
    CHECK(ingress.Supports(IngressCapability{event_kinds::ClientDisconnected, kObserve, false}));
    CHECK(ingress.Supports(IngressCapability{event_kinds::ServerActivated, kObserve, false}));
    CHECK(ingress.Supports(IngressCapability{event_kinds::GameFrame, kObserve, true}));
    CHECK(ingress.Supports(IngressCapability{kInterceptKind, kIntercept, true}));
    CHECK(!ingress.Supports(IngressCapability{event_kinds::GameFrame, kIntercept, true}));
    CHECK(!ingress.Supports(IngressCapability{kInterceptKind, kObserve, false}));

    HostSliceHandler host_handler(coordinator);
    HookSliceHandler hook_handler(coordinator);

    const std::span<const IngressCapability> host_caps = HostCallbackCapabilities();
    CHECK_EQ(host_caps.size(), 5u);
    const std::array<IngressCapability, 1> hook_caps{IngressCapability{kInterceptKind, kIntercept, true}};
    const std::span<const IngressCapability> hook_cap_span = hook_caps;

    auto host_installed = InstallRaw(ingress, MakeRequest(kHostPoint, g1, host_caps, &host_handler));
    CHECK_OK(host_installed);
    if (!host_installed)
    {
        return;
    }
    const HookToken host1 = *host_installed;
    CHECK_EQ(host1.point.value(), kHostPoint.value());
    CHECK_EQ(host1.session.value(), g1.value());
    CHECK(host1.install.valid());

    auto hook_installed = InstallRaw(ingress, MakeRequest(kHookPoint, g1, hook_cap_span, &hook_handler));
    CHECK_OK(hook_installed);
    if (!hook_installed)
    {
        return;
    }
    const HookToken hook1 = *hook_installed;
    CHECK_EQ(hook1.point.value(), kHookPoint.value());
    CHECK_EQ(hook1.session.value(), g1.value());
    CHECK(hook1.install.value() > host1.install.value());

    CHECK(ingress.IsActive(host1));
    CHECK(ingress.IsActive(hook1));
    CHECK(ingress.ActiveToken(kHostPoint) == std::optional<HookToken>{host1});
    CHECK(ingress.ActiveToken(kHookPoint) == std::optional<HookToken>{hook1});
    CHECK_EQ(ingress.SubscriberCount(kHostPoint), 5u);
    CHECK_EQ(ingress.SubscriberCount(kHookPoint), 1u);
    CHECK_EQ(ingress.HookStateOf(kHostPoint), HookPointState::Installed);
    CHECK_EQ(ingress.HookStateOf(kHookPoint), HookPointState::Installed);
    CHECK(fake_state->client_sink != nullptr);
    CHECK(fake_state->frame_sink != nullptr);
    CHECK_EQ(fake_state->register_client_calls, 1);
    CHECK_EQ(fake_state->register_frame_calls, 1);

    // --- 3. Typed inline hook -> Intercept handler -> protocol try_write gate.
    // Valid session + epoch-1 handle: Supercede with mem as the result; the
    // original target is skipped (side-effect counter unchanged).
    const std::uint64_t packed_h1 = PackHandle(h1);
    const std::uint64_t calls_before_hook = g_target_calls;
    const std::uint64_t hook_result = TypedTarget<0>(packed_h1, 5);
    CHECK_EQ(hook_result, 5u);
    CHECK_EQ(coordinator.memory(), 5u);
    CHECK_EQ(coordinator.writes(), 1u);
    CHECK_EQ(g_target_calls, calls_before_hook);
    CHECK_EQ(hook_handler.events_received, 1u);
    CHECK_EQ(hook_handler.accepted, 1u);
    CHECK_EQ(hook_handler.rejected_by_kernel, 0u);
    {
        const Snapshot after_hook = coordinator.snapshot();
        CHECK(after_hook.last_commit.has_value());
        CHECK(after_hook.last_commit->plugin == kPlugin);
        CHECK(after_hook.last_commit->generation == g1);
        CHECK(after_hook.last_commit->handle == h1);
        CHECK(after_hook.handle_last_write == std::optional<EntityHandle>{h1});
        CHECK(after_hook.memory == 5u);
    }
    CHECK_OK(coordinator.kernel().check_invariants());

    // --- 4. Host events: client callbacks are queued by the provider and
    // dispatched only at the safe point; the GameFrame tick drains first and
    // then completes + commits ticket 1 with the queued payload.
    fake_state->FireClient(event_kinds::ClientConnected, 2);
    fake_state->FireClient(event_kinds::ClientPutInServer, 2);
    CHECK_EQ(ingress.QueueDepth(), 2u);
    CHECK_EQ(host_handler.events_received, 0u);
    CHECK_EQ(host_handler.put_in_server, 0u);
    CHECK(!coordinator.has_pending_ticket());
    CHECK_EQ(coordinator.memory(), 5u); // deferred: nothing committed before the safe point

    coordinator.QueuePayload(10);
    fake_state->FireGameFrame(true);

    CHECK_EQ(ingress.QueueDepth(), 0u);
    CHECK_EQ(host_handler.client_connected, 1u);
    CHECK_EQ(host_handler.put_in_server, 1u);
    CHECK_EQ(host_handler.submitted, 1u);
    CHECK_EQ(host_handler.submit_failures, 0u);
    CHECK_EQ(host_handler.frame_ticks, 1u);
    CHECK_EQ(host_handler.completions, 1u);
    CHECK_EQ(host_handler.commits, 1u);
    CHECK_EQ(host_handler.reclaims, 0u);
    CHECK(!coordinator.has_pending_ticket());
    CHECK_EQ(coordinator.memory(), 15u); // 5 + payload 10, committed once
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(job_view->ticket->value(), 1u);
            CHECK(!job_view->confirmed_ticket.has_value());
            CHECK(!job_view->payload.has_value());
        }
        const Snapshot committed = coordinator.snapshot();
        CHECK(committed.last_commit.has_value());
        CHECK(committed.last_commit->generation == g1);
        CHECK(committed.last_commit->handle == h1);
        CHECK(committed.memory == 15u);
    }
    CHECK_OK(coordinator.kernel().check_invariants());

    // Ticket 2: same path, payload 20, high-water ticket becomes 2.
    coordinator.QueuePayload(20);
    fake_state->FireClient(event_kinds::ClientPutInServer, 2);
    fake_state->FireGameFrame(true);
    CHECK_EQ(coordinator.memory(), 35u);
    CHECK_EQ(host_handler.submitted, 2u);
    CHECK_EQ(host_handler.commits, 2u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(job_view->ticket->value(), 2u);
        }
    }

    // --- 5. Ticket/payload regression. Drain (without the inline frame tick)
    // so ticket 3 is pending, then attempt a late ticket 1 completion with a
    // different payload: the kernel rejects it and the whole snapshot stays
    // identical. The accepted ticket 3 completion then commits only its own
    // payload; a duplicate completion after commit is also rejected.
    coordinator.QueuePayload(300);
    fake_state->FireClient(event_kinds::ClientPutInServer, 3);
    auto drained = ingress.DrainSafePoint();
    CHECK_OK(drained);
    if (drained)
    {
        CHECK_EQ(drained->processed, 1u);
        CHECK_EQ(drained->dispatched, 1u);
        CHECK_EQ(drained->dropped_stale, 0u);
        CHECK_EQ(drained->dropped_invalid, 0u);
        CHECK_EQ(drained->handler_failures, 0u);
    }
    CHECK_EQ(ingress.QueueDepth(), 0u);
    CHECK_EQ(host_handler.put_in_server, 3u);
    CHECK_EQ(host_handler.submitted, 3u);
    CHECK_EQ(host_handler.frame_ticks, 2u);
    CHECK_EQ(coordinator.pending_ticket()->value(), 3u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Pending);
            CHECK_EQ(job_view->ticket->value(), 3u);
            CHECK(!job_view->payload.has_value());
        }
    }
    CHECK_EQ(coordinator.memory(), 35u);

    const Snapshot before_stale_ticket = coordinator.snapshot();
    auto stale_complete = coordinator.kernel().complete(kJob, JobTicket::Valid(1), 999u);
    CHECK_ERR_MSG(stale_complete, ErrorKind::Conflict, "protocol: ticket is stale");
    CHECK(coordinator.snapshot() == before_stale_ticket);
    CHECK_EQ(coordinator.memory(), 35u);
    CHECK_OK(coordinator.kernel().check_invariants());

    fake_state->FireGameFrame(false); // drains nothing; inline frame completes ticket 3
    CHECK_EQ(coordinator.memory(), 335u); // 35 + 300
    CHECK_EQ(host_handler.frame_ticks, 3u);
    CHECK_EQ(host_handler.completions, 3u);
    CHECK_EQ(host_handler.commits, 3u);
    CHECK_EQ(host_handler.reclaims, 0u);
    CHECK(!coordinator.has_pending_ticket());
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(job_view->ticket->value(), 3u);
            CHECK(!job_view->payload.has_value());
        }
    }
    const Snapshot before_duplicate = coordinator.snapshot();
    auto duplicate_complete = coordinator.kernel().complete(kJob, JobTicket::Valid(3), 777u);
    CHECK_ERR_MSG(duplicate_complete, ErrorKind::Conflict, "protocol: job is not pending");
    CHECK(coordinator.snapshot() == before_duplicate);
    CHECK_EQ(coordinator.memory(), 335u);

    // --- 6. Epoch regression through the host event path. Ticket 4 is
    // submitted with the epoch-1 handle, then ServerActivated (queued after it
    // in FIFO order) advances the epoch at the same safe point. complete()
    // seals the payload, but try_commit() rejects the old-epoch handle, so the
    // sealed payload is reclaimed and mem is unchanged. Ticket 5, submitted
    // with the refreshed epoch-2 handle, commits normally.
    coordinator.QueuePayload(400);
    fake_state->FireClient(event_kinds::ClientPutInServer, 4);
    fake_state->FireClient(event_kinds::ServerActivated, 32);
    CHECK_EQ(ingress.QueueDepth(), 2u);
    const EntityHandle old_handle = coordinator.handle().value(); // {slot 1, gen 1, epoch 1}
    CHECK_EQ(old_handle.epoch.value(), 1u);
    fake_state->FireGameFrame(true);

    CHECK_EQ(coordinator.epoch(), 2u);
    CHECK_EQ(host_handler.put_in_server, 4u);
    CHECK_EQ(host_handler.submitted, 4u);
    CHECK_EQ(host_handler.server_activated, 1u);
    CHECK_EQ(host_handler.epoch_advances, 1u);
    CHECK_EQ(host_handler.epoch_failures, 0u);
    CHECK_EQ(host_handler.frame_ticks, 4u);
    CHECK_EQ(host_handler.completions, 4u);
    CHECK_EQ(host_handler.commits, 3u); // ticket 4 was NOT committed
    CHECK_EQ(host_handler.reclaims, 1u);
    CHECK_EQ(coordinator.completions(), 4u);
    CHECK_EQ(coordinator.commits(), 3u);
    CHECK_EQ(coordinator.commit_rejections(), 1u);
    CHECK_EQ(coordinator.memory(), 335u);
    CHECK_EQ(coordinator.last_commit_error(), std::string("protocol: handle is invalid"));
    CHECK(!coordinator.has_pending_ticket());
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(job_view->ticket->value(), 4u); // high-water kept, payload dropped
            CHECK(!job_view->payload.has_value());
        }
        const Snapshot after_epoch = coordinator.snapshot();
        CHECK(!after_epoch.last_commit.has_value()); // new_epoch cleared it; rejected commit never set it
    }
    const EntityHandle epoch2_handle = coordinator.handle().value();
    CHECK_EQ(epoch2_handle.slot.value(), kEntitySlot.value());
    CHECK_EQ(epoch2_handle.generation.value(), 1u);
    CHECK_EQ(epoch2_handle.epoch.value(), 2u);
    CHECK(!coordinator.valid_handle(old_handle));
    CHECK(coordinator.valid_handle(epoch2_handle));
    CHECK_OK(coordinator.kernel().check_invariants());

    coordinator.QueuePayload(50);
    fake_state->FireClient(event_kinds::ClientPutInServer, 5);
    fake_state->FireGameFrame(true);
    CHECK_EQ(coordinator.memory(), 385u); // 335 + 50
    CHECK_EQ(host_handler.frame_ticks, 5u);
    CHECK_EQ(host_handler.commits, 4u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(job_view->ticket->value(), 5u);
            CHECK(!job_view->confirmed_ticket.has_value());
        }
    }

    // --- 7. Typed hook with the old-epoch handle: the protocol gate rejects
    // try_write ("handle is invalid"), the handler returns Ignore, so the
    // original target runs and returns its own result; no protocol state
    // changes. The refreshed epoch-2 handle writes and Supercedes.
    const std::uint64_t packed_old = PackHandle(old_handle);
    const std::uint64_t packed_epoch2 = PackHandle(epoch2_handle);
    const std::uint64_t calls_before_epoch = g_target_calls;
    const Snapshot before_old_epoch = coordinator.snapshot();
    const std::uint64_t old_epoch_result = TypedTarget<0>(packed_old, 7);
    CHECK_EQ(old_epoch_result, OriginalResult<0>(packed_old, 7));
    CHECK_EQ(g_target_calls, calls_before_epoch + 1u); // original ran
    CHECK(coordinator.snapshot() == before_old_epoch);
    CHECK_EQ(coordinator.memory(), 385u);
    CHECK_EQ(hook_handler.events_received, 2u);
    CHECK_EQ(hook_handler.accepted, 1u);
    CHECK_EQ(hook_handler.rejected_by_kernel, 1u);
    CHECK_EQ(hook_handler.rejected_session, 0u);
    CHECK_EQ(coordinator.last_write_error(), std::string("protocol: handle is invalid"));

    {
        // The same gate when calling the protocol kernel directly.
        const Snapshot before_direct = coordinator.snapshot();
        auto direct = coordinator.kernel().try_write(kPlugin, g1, old_handle, 7u);
        CHECK_ERR_MSG(direct, ErrorKind::Conflict, "protocol: handle is invalid");
        CHECK(coordinator.snapshot() == before_direct);
    }

    const std::uint64_t epoch2_result = TypedTarget<0>(packed_epoch2, 7);
    CHECK_EQ(epoch2_result, 392u); // 385 + 7, Supercede result = new mem
    CHECK_EQ(coordinator.memory(), 392u);
    CHECK_EQ(g_target_calls, calls_before_epoch + 1u); // Supercede skipped the original
    CHECK_EQ(hook_handler.events_received, 3u);
    CHECK_EQ(hook_handler.accepted, 2u);
    CHECK_EQ(hook_handler.rejected_by_kernel, 1u);

    // --- 8. Reload: save state, queue one old-session host event, then
    // Detach -> FinishDrain -> Attach generation 2 with a rotated handle
    // generation and epoch. The old tokens are still installed in the runtime
    // at this instant, so handler-side session re-validation is what rejects
    // direct stale-token calls; old events are later dropped by the runtime
    // once the tokens are replaced.
    const EntityHandle pre_reload_handle = coordinator.handle().value(); // {1, 1, 2}
    fake_state->FireClient(event_kinds::ClientPutInServer, 6);
    CHECK_EQ(ingress.QueueDepth(), 1u);
    const std::uint64_t put_before_reload = host_handler.put_in_server;

    auto reloaded = coordinator.ReloadSession();
    CHECK_OK(reloaded);
    if (!reloaded)
    {
        return;
    }
    const SessionGeneration g2 = coordinator.session().value();
    CHECK_EQ(g2.value(), 2u);
    CHECK(coordinator.session_live(g2));
    CHECK(!coordinator.session_live(g1));
    CHECK_EQ(coordinator.epoch(), 3u);
    const EntityHandle reload_handle = coordinator.handle().value();
    CHECK_EQ(reload_handle.slot.value(), kEntitySlot.value());
    CHECK_EQ(reload_handle.generation.value(), 2u);
    CHECK_EQ(reload_handle.epoch.value(), 3u);
    CHECK(!coordinator.valid_handle(pre_reload_handle));
    CHECK(!coordinator.valid_handle(epoch2_handle));
    CHECK(coordinator.valid_handle(reload_handle));
    {
        auto session_view = coordinator.kernel().session(kPlugin);
        CHECK_OK(session_view);
        if (session_view)
        {
            CHECK(session_view->active == SessionGeneration::Valid(2u));
            CHECK(session_view->sess_gen == SessionGeneration::Valid(2u));
            CHECK(session_view->draining.empty());
            CHECK_EQ(session_view->dead.size(), 1u);
            if (session_view->dead.size() == 1u)
            {
                CHECK_EQ(session_view->dead.at(0).value(), 1u);
            }
            CHECK(!session_view->last_writer.has_value()); // no commit in the new generation yet
        }
        const Snapshot reloaded_snapshot = coordinator.snapshot();
        CHECK(!reloaded_snapshot.last_commit.has_value());
        CHECK(reloaded_snapshot.memory == 392u);
    }
    CHECK_EQ(coordinator.memory(), 392u);
    CHECK_OK(coordinator.kernel().check_invariants());

    // Handler-side stale session gates: the events carry the old tokens that
    // are still active in the runtime, but their session generation is dead.
    {
        IngressEvent stale_host{host1, event_kinds::ClientPutInServer, kObserve};
        stale_host.arg_count = 1;
        stale_host.args[0] = 6u;
        const Snapshot before_stale_host = coordinator.snapshot();
        const std::uint64_t submits_before = coordinator.submits();
        const IngressVerdict verdict = host_handler.OnEvent(stale_host);
        CHECK(verdict.decision == IngressDecision::Ignore);
        CHECK_EQ(host_handler.rejected_stale_session, 1u);
        CHECK_EQ(host_handler.put_in_server, put_before_reload);
        CHECK_EQ(coordinator.submits(), submits_before);
        CHECK(coordinator.snapshot() == before_stale_host);
        CHECK_EQ(ingress.QueueDepth(), 1u); // queued old event untouched by the direct call
    }
    {
        IngressEvent stale_hook{hook1, kInterceptKind, kIntercept};
        stale_hook.arg_count = 2;
        stale_hook.args[0] = PackHandle(reload_handle);
        stale_hook.args[1] = 9u;
        const Snapshot before_stale_hook = coordinator.snapshot();
        const IngressVerdict verdict = hook_handler.OnEvent(stale_hook);
        CHECK(verdict.decision == IngressDecision::Ignore);
        CHECK_EQ(hook_handler.rejected_session, 1u);
        CHECK_EQ(hook_handler.accepted, 2u); // unchanged: the new handle was not written
        CHECK(coordinator.snapshot() == before_stale_hook);
        CHECK_EQ(coordinator.memory(), 392u);
    }

    // --- 9. Withdraw the old-session tokens. The old hook target is restored
    // to its original implementation; old tokens are inert; a callback through
    // a saved sink pointer no longer enqueues anything.
    IHostCallbackSink *const saved_old_client_sink = fake_state->client_sink;
    CHECK(saved_old_client_sink != nullptr);

    auto uninstall_host1 = ingress.Uninstall(host1);
    CHECK_OK(uninstall_host1);
    CHECK(!ingress.IsActive(host1));
    CHECK_EQ(fake_state->client_sink, nullptr);
    CHECK_EQ(fake_state->frame_sink, nullptr);
    CHECK_EQ(ingress.HookStateOf(kHostPoint), HookPointState::Idle);

    auto uninstall_hook1 = ingress.Uninstall(hook1);
    CHECK_OK(uninstall_hook1);
    CHECK(!ingress.IsActive(hook1));
    CHECK_EQ(ingress.HookStateOf(kHookPoint), HookPointState::Idle);

    auto repeat_host1 = ingress.Uninstall(host1);
    CHECK_ERR(repeat_host1, ErrorKind::NotFound);
    auto repeat_hook1 = ingress.Uninstall(hook1);
    CHECK_ERR(repeat_hook1, ErrorKind::NotFound);

    // Saved sink pointer from the uninstalled host install: the provider has
    // no record, so neither a client callback nor a frame tick is delivered
    // and nothing is queued or drained.
    saved_old_client_sink->OnHostClientCallback(event_kinds::ClientConnected, 9);
    saved_old_client_sink->OnHostGameFrame(true);
    CHECK_EQ(ingress.QueueDepth(), 1u); // only the stale queued event from before the reload
    CHECK_EQ(host_handler.client_connected, 1u);

    // Old hook target behavior is the original function again.
    const std::uint64_t packed_reload = PackHandle(reload_handle);
    const std::uint64_t calls_before_restored = g_target_calls;
    const std::uint64_t restored_result = TypedTarget<0>(packed_reload, 4);
    CHECK_EQ(restored_result, OriginalResult<0>(packed_reload, 4));
    CHECK_EQ(g_target_calls, calls_before_restored + 1u);
    CHECK_EQ(coordinator.memory(), 392u);
    CHECK_EQ(hook_handler.events_received, 4u); // only the direct stale call so far

    // Install new tokens for the new session generation. Tokens carry the new
    // session and strictly newer install generations.
    auto host_installed2 = InstallRaw(ingress, MakeRequest(kHostPoint, g2, host_caps, &host_handler));
    CHECK_OK(host_installed2);
    if (!host_installed2)
    {
        return;
    }
    const HookToken host2 = *host_installed2;
    CHECK_EQ(host2.point.value(), kHostPoint.value());
    CHECK_EQ(host2.session.value(), g2.value());
    CHECK(host2.install.value() > host1.install.value());

    auto hook_installed2 = InstallRaw(ingress, MakeRequest(kHookPoint, g2, hook_cap_span, &hook_handler));
    CHECK_OK(hook_installed2);
    if (!hook_installed2)
    {
        return;
    }
    const HookToken hook2 = *hook_installed2;
    CHECK_EQ(hook2.point.value(), kHookPoint.value());
    CHECK_EQ(hook2.session.value(), g2.value());
    CHECK(hook2.install.value() > hook1.install.value());
    CHECK(ingress.IsActive(host2));
    CHECK(ingress.IsActive(hook2));
    CHECK(!ingress.IsActive(host1));
    CHECK(!ingress.IsActive(hook1));
    CHECK_EQ(ingress.SubscriberCount(kHostPoint), 5u);
    CHECK_EQ(ingress.SubscriberCount(kHookPoint), 1u);

    // --- 10. The environment-safe event queued under the old host token is
    // dropped as stale at the next safe point (it never reaches the handler);
    // inline GameFrame under the new token is delivered. New-session host
    // events and hook writes then commit normally.
    const std::uint64_t put_before_stale_drain = host_handler.put_in_server;
    auto stale_report = ingress.DrainSafePoint();
    CHECK_OK(stale_report);
    if (stale_report)
    {
        CHECK_EQ(stale_report->processed, 1u);
        CHECK_EQ(stale_report->dispatched, 0u);
        CHECK_EQ(stale_report->dropped_stale, 1u);
        CHECK_EQ(stale_report->dropped_invalid, 0u);
        CHECK_EQ(stale_report->handler_failures, 0u);
    }
    CHECK_EQ(ingress.QueueDepth(), 0u);
    CHECK_EQ(host_handler.put_in_server, put_before_stale_drain); // stale event never dispatched
    CHECK_EQ(host_handler.rejected_stale_session, 1u);            // handler not even called
    CHECK_EQ(host_handler.submitted, 5u);
    CHECK_EQ(coordinator.memory(), 392u);

    const std::uint64_t frames_before_new_session = host_handler.frame_ticks;
    fake_state->FireGameFrame(false); // new host token, no pending job -> tick only
    CHECK_EQ(host_handler.frame_ticks, frames_before_new_session + 1u);
    CHECK_EQ(host_handler.rejected_stale_session, 1u);
    CHECK_EQ(coordinator.memory(), 392u);

    coordinator.QueuePayload(60);
    fake_state->FireClient(event_kinds::ClientPutInServer, 6);
    fake_state->FireGameFrame(true);
    CHECK_EQ(coordinator.memory(), 452u); // 392 + 60
    CHECK_EQ(host_handler.put_in_server, put_before_stale_drain + 1u);
    CHECK_EQ(host_handler.submitted, 6u);
    CHECK_EQ(host_handler.frame_ticks, frames_before_new_session + 2u);
    CHECK_EQ(host_handler.completions, 6u);
    CHECK_EQ(host_handler.commits, 5u);
    CHECK_EQ(host_handler.reclaims, 1u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(job_view->ticket->value(), 6u);
            CHECK(!job_view->owner_gen.has_value());
        }
        const Snapshot after_reload_commit = coordinator.snapshot();
        CHECK(after_reload_commit.last_commit.has_value());
        CHECK(after_reload_commit.last_commit->generation == g2);
        CHECK(after_reload_commit.last_commit->handle == reload_handle);
    }
    CHECK_OK(coordinator.kernel().check_invariants());

    // Hook under the new token/session: valid current handle writes (Supercede);
    // a handle from the previous session/generation/epoch through the NEW
    // valid token still hits the protocol handle gate and returns Ignore.
    const std::uint64_t calls_before_new_hook = g_target_calls;
    const std::uint64_t new_hook_result = TypedTarget<0>(packed_reload, 8);
    CHECK_EQ(new_hook_result, 460u); // 452 + 8
    CHECK_EQ(coordinator.memory(), 460u);
    CHECK_EQ(g_target_calls, calls_before_new_hook); // Supercede
    CHECK_EQ(hook_handler.events_received, 5u);
    CHECK_EQ(hook_handler.accepted, 3u);
    CHECK_EQ(hook_handler.rejected_by_kernel, 1u);

    const std::uint64_t packed_prev_session_handle = PackHandle(epoch2_handle);
    const Snapshot before_prev_handle = coordinator.snapshot();
    const std::uint64_t calls_before_prev_handle = g_target_calls;
    const std::uint64_t prev_handle_result = TypedTarget<0>(packed_prev_session_handle, 8);
    CHECK_EQ(prev_handle_result, OriginalResult<0>(packed_prev_session_handle, 8));
    CHECK_EQ(g_target_calls, calls_before_prev_handle + 1u); // Ignore -> original ran
    CHECK(coordinator.snapshot() == before_prev_handle);
    CHECK_EQ(coordinator.memory(), 460u);
    CHECK_EQ(hook_handler.events_received, 6u);
    CHECK_EQ(hook_handler.accepted, 3u);
    CHECK_EQ(hook_handler.rejected_by_kernel, 2u);
    CHECK_EQ(hook_handler.rejected_malformed, 0u);
    CHECK_EQ(hook_handler.unexpected, 0u);
    CHECK_EQ(coordinator.last_write_error(), std::string("protocol: handle is invalid"));
    CHECK_EQ(coordinator.writes(), 3u); // epoch1 write, epoch2 write, reload write

    // --- 11. Failure / uninstall regression for the new tokens. Uninstalling
    // the host install stops callback delivery immediately (a live callback and
    // a saved sink pointer both fail closed); uninstalling the hook install
    // restores the original target and stops interception.
    IHostCallbackSink *const saved_new_client_sink = fake_state->client_sink;
    CHECK(saved_new_client_sink != nullptr);
    auto uninstall_host2 = ingress.Uninstall(host2);
    CHECK_OK(uninstall_host2);
    CHECK_EQ(fake_state->client_sink, nullptr);
    CHECK_EQ(fake_state->frame_sink, nullptr);
    fake_state->FireClient(event_kinds::ClientPutInServer, 7);
    saved_new_client_sink->OnHostClientCallback(event_kinds::ClientPutInServer, 7);
    saved_new_client_sink->OnHostGameFrame(true);
    CHECK_EQ(ingress.QueueDepth(), 0u);
    CHECK_EQ(host_handler.put_in_server, 6u);
    CHECK_EQ(host_handler.frame_ticks, frames_before_new_session + 2u);

    auto uninstall_hook2 = ingress.Uninstall(hook2);
    CHECK_OK(uninstall_hook2);
    CHECK_EQ(ingress.HookStateOf(kHookPoint), HookPointState::Idle);
    CHECK_EQ(ingress.HookStateOf(kHostPoint), HookPointState::Idle);
    const std::uint64_t calls_before_final_restore = g_target_calls;
    const std::uint64_t final_restored_result = TypedTarget<0>(packed_reload, 9);
    CHECK_EQ(final_restored_result, OriginalResult<0>(packed_reload, 9));
    CHECK_EQ(g_target_calls, calls_before_final_restore + 1u);
    CHECK_EQ(coordinator.memory(), 460u);
    CHECK_EQ(hook_handler.events_received, 6u);
    // 8 non-frame deliveries (ClientConnected, 6x ClientPutInServer, ServerActivated)
    // + 7 inline GameFrame ticks + 1 direct stale-token call; the stale queued
    // event was dropped by the runtime and never reached the handler.
    CHECK_EQ(host_handler.events_received, 16u);

    // --- 12. Destruction cleanup without explicit uninstall: active installs
    // and providers are torn down by the runtime destructor; queued events are
    // never dispatched; the target is restored; host registrations are gone.
    auto host_installed3 = InstallRaw(ingress, MakeRequest(kHostPoint, g2, host_caps, &host_handler));
    CHECK_OK(host_installed3);
    if (!host_installed3)
    {
        return;
    }
    auto hook_installed3 = InstallRaw(ingress, MakeRequest(kHookPoint, g2, hook_cap_span, &hook_handler));
    CHECK_OK(hook_installed3);
    if (!hook_installed3)
    {
        return;
    }
    CHECK(ingress.IsActive(*host_installed3));
    CHECK(ingress.IsActive(*hook_installed3));
    CHECK_EQ(ingress.HookStateOf(kHostPoint), HookPointState::Installed);
    CHECK_EQ(ingress.HookStateOf(kHookPoint), HookPointState::Installed);
    CHECK(fake_state->client_sink != nullptr);
    CHECK(fake_state->frame_sink != nullptr);

    fake_state->FireClient(event_kinds::ClientPutInServer, 8);
    CHECK_EQ(ingress.QueueDepth(), 1u);
    const std::uint64_t put_before_destroy = host_handler.put_in_server;
    const std::uint64_t frames_before_destroy = host_handler.frame_ticks;
    const std::uint64_t hook_events_before_destroy = hook_handler.events_received;
    const std::uint64_t calls_before_destroy = g_target_calls;
    ingress_runtime.reset(); // destroys installs, providers and the runtime
    CHECK_EQ(fake_state->client_sink, nullptr);
    CHECK_EQ(fake_state->frame_sink, nullptr);
    CHECK_EQ(host_handler.put_in_server, put_before_destroy); // queued event dropped, never dispatched
    CHECK_EQ(host_handler.frame_ticks, frames_before_destroy);
    CHECK_EQ(hook_handler.events_received, hook_events_before_destroy);

    const std::uint64_t after_destroy_result = TypedTarget<0>(packed_reload, 11);
    CHECK_EQ(after_destroy_result, OriginalResult<0>(packed_reload, 11));
    CHECK_EQ(g_target_calls, calls_before_destroy + 1u); // hook restored, handler not called
    CHECK_EQ(hook_handler.events_received, hook_events_before_destroy);
    CHECK_EQ(coordinator.memory(), 460u);
}

// Zero-hook default: a runtime containing only HostCallbackProvider advertises
// exactly the five host capabilities, never claims Intercept, and rejects an
// Intercept install before touching the provider/port (nothing is registered).
void RunZeroHookOnlyRuntime()
{
    auto state = std::make_shared<FakeHostPortState>();
    auto provider = std::make_unique<HostCallbackProvider>(std::make_unique<FakeHostCallbackPort>(state));
    HostCallbackProvider *const provider_ref = provider.get();

    ingress_detail::IngressRuntimeDependencies deps;
    deps.providers.push_back(std::move(provider));
    std::unique_ptr<IngressRuntime> runtime = ingress_detail::MakeIngressRuntime(std::move(deps));
    provider_ref->BindSafePoint(*runtime);

    const IngressStatus status = runtime->Status();
    CHECK(status.verified);
    CHECK(status.available);
    CHECK_EQ(runtime->Capabilities().size(), 5u);
    CHECK_EQ(runtime->Capabilities(), std::vector<IngressCapability>(HostCallbackCapabilities().begin(),
                                                                      HostCallbackCapabilities().end()));
    CHECK(runtime->Supports(IngressCapability{event_kinds::GameFrame, kObserve, true}));
    CHECK(!runtime->Supports(IngressCapability{kInterceptKind, kIntercept, true}));
    CHECK(!runtime->Supports(IngressCapability{event_kinds::GameFrame, kIntercept, true}));

    auto created = SliceCoordinator::Create();
    CHECK_OK(created);
    if (!created)
    {
        return;
    }
    SliceCoordinator &coordinator = *created;
    auto attached = coordinator.AttachSession();
    CHECK_OK(attached);
    if (!attached)
    {
        return;
    }
    HookSliceHandler hook_handler(coordinator);
    HostSliceHandler host_handler(coordinator);
    const std::array<IngressCapability, 1> intercept_caps{IngressCapability{kInterceptKind, kIntercept, true}};
    auto rejected = InstallRaw(*runtime, MakeRequest(kHookPoint, REQUIRE_VALUE(coordinator.session()), intercept_caps, &hook_handler));
    CHECK_ERR(rejected, ErrorKind::Permission);
    CHECK_EQ(runtime->HookStateOf(kHookPoint), HookPointState::Idle);
    CHECK_EQ(runtime->SubscriberCount(kHookPoint), 0u);
    CHECK_EQ(state->client_sink, nullptr);
    CHECK_EQ(state->frame_sink, nullptr);
    CHECK_EQ(state->register_client_calls, 0);
    CHECK_EQ(state->register_frame_calls, 0);

    // The host path still works in the zero-hook-only runtime.
    const std::span<const IngressCapability> host_caps = HostCallbackCapabilities();
    auto host_installed = InstallRaw(*runtime, MakeRequest(kHostPoint, REQUIRE_VALUE(coordinator.session()), host_caps, &host_handler));
    CHECK_OK(host_installed);
    if (!host_installed)
    {
        return;
    }
    coordinator.QueuePayload(7);
    state->FireClient(event_kinds::ClientConnected, 1);
    state->FireClient(event_kinds::ClientPutInServer, 1);
    state->FireGameFrame(true);
    CHECK_EQ(coordinator.memory(), 7u);
    CHECK_EQ(host_handler.commits, 1u);
    CHECK_EQ(runtime->QueueDepth(), 0u);

    auto uninstalled = runtime->Uninstall(*host_installed);
    CHECK_OK(uninstalled);
    CHECK_EQ(state->client_sink, nullptr);
    CHECK_EQ(state->frame_sink, nullptr);
}

} // namespace

int main()
{
    try
    {
        RunHostAndHookSlice();
        RunZeroHookOnlyRuntime();
        VERTICAL_MAIN_RESULT("ingress_vertical_slice_tests");
    }
    catch (const std::exception &error)
    {
        std::cout << "ingress_vertical_slice_tests: uncaught exception: " << error.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cout << "ingress_vertical_slice_tests: uncaught unknown exception\n";
        return 1;
    }
}
