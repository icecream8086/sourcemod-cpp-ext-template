// SDK-free (zero-hook) portion of the EngineIngress vertical slice.
//
// Always built with the host tests; needs no hook SDK and no SourceMod SDK.
// It exercises the real SDK-free production components together:
//   * real template_protocol ProtocolKernel through slice_support.h;
//   * real IngressRuntime / EngineIngress;
//   * real HostCallbackProvider whose SourceMod seam (IHostCallbackPort) is
//     the test fake from tests/ingress_host/fake_host_callbacks.h, because a
//     host test has no game process / playerhelpers / g_pSM.
//
// The full slice with a real typed inline SafetyHookProvider and a real hook
// detour lives in test_vertical_slice.cpp (hook-sdk builds only). This file
// covers the same reload / epoch / ticket / uninstall semantics through the
// zero-hook host event path so the ordinary host strict build also compiles
// and runs a vertical slice. See README.md for scope and limits.

#include "binding/ingress/host_callback_provider.h"
#include "fake_host_callbacks.h"
#include "slice_support.h"
#include "template_ext/engine_ingress.h"
#include "vertical_checks.h"

#include <array>
#include <cstdint>
#include <exception>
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


void RunZeroHookVerticalSlice()
{
    // --- 1. Real protocol kernel behind the slice coordinator.
    auto created_coordinator = SliceCoordinator::Create();
    CHECK_OK(created_coordinator);
    if (!created_coordinator)
    {
        return;
    }
    SliceCoordinator &coordinator = *created_coordinator;
    auto attached = coordinator.AttachSession();
    CHECK_OK(attached);
    if (!attached)
    {
        return;
    }
    const SessionGeneration g1 = REQUIRE_VALUE(coordinator.session());
    CHECK_EQ(g1.value(), 1u);
    CHECK_EQ(coordinator.epoch(), 1u);
    CHECK_EQ(REQUIRE_VALUE(coordinator.handle()).generation.value(), 1u);
    CHECK_EQ(REQUIRE_VALUE(coordinator.handle()).epoch.value(), 1u);
    CHECK(coordinator.session_live(g1));
    CHECK_OK(coordinator.kernel().check_invariants());

    // --- 2. Real host provider core in a real IngressRuntime, fake host port.
    auto fake_state = std::make_shared<FakeHostPortState>();
    auto host_provider = std::make_unique<HostCallbackProvider>(
        std::make_unique<FakeHostCallbackPort>(fake_state));
    HostCallbackProvider *const host_provider_ref = host_provider.get();

    ingress_detail::IngressRuntimeDependencies deps;
    deps.config.queue_capacity = 8;
    deps.providers.push_back(std::move(host_provider));
    std::unique_ptr<IngressRuntime> ingress_runtime = ingress_detail::MakeIngressRuntime(std::move(deps));
    CHECK(ingress_runtime != nullptr);
    if (ingress_runtime == nullptr)
    {
        return;
    }
    EngineIngress &ingress = *ingress_runtime;

    const IngressStatus before_bind = ingress.Status();
    CHECK(!before_bind.verified);
    CHECK(!before_bind.available);
    CHECK(ingress.Capabilities().empty());

    host_provider_ref->BindSafePoint(ingress); // required BEFORE Status()/Install()
    const IngressStatus ready = ingress.Status();
    CHECK(ready.verified);
    CHECK(ready.available);
    const std::vector<IngressCapability> caps = ingress.Capabilities();
    CHECK_EQ(caps.size(), 5u);
    const std::span<const IngressCapability> host_caps = HostCallbackCapabilities();
    CHECK_EQ(host_caps.size(), 5u);
    CHECK_EQ(caps, std::vector<IngressCapability>(host_caps.begin(), host_caps.end()));
    CHECK(ingress.Supports(IngressCapability{event_kinds::GameFrame, kObserve, true}));
    CHECK(!ingress.Supports(IngressCapability{kInterceptKind, kIntercept, true}));
    CHECK(!ingress.Supports(IngressCapability{event_kinds::GameFrame, kIntercept, true}));

    HostSliceHandler host_handler(coordinator);
    HookSliceHandler hook_handler(coordinator);

    // Zero-hook runtime never accepts an Intercept install, and the rejection
    // happens before any host registration.
    const std::array<IngressCapability, 1> intercept_caps{IngressCapability{kInterceptKind, kIntercept, true}};
    auto intercept_rejected = InstallRaw(ingress, MakeRequest(kHookPoint, g1, intercept_caps, &hook_handler));
    CHECK_ERR(intercept_rejected, ErrorKind::Permission);
    CHECK_EQ(ingress.HookStateOf(kHookPoint), HookPointState::Idle);
    CHECK_EQ(fake_state->register_client_calls, 0);
    CHECK_EQ(fake_state->register_frame_calls, 0);
    CHECK_EQ(fake_state->client_sink, nullptr);
    CHECK_EQ(fake_state->frame_sink, nullptr);

    auto host_installed = InstallRaw(ingress, MakeRequest(kHostPoint, g1, host_caps, &host_handler));
    CHECK_OK(host_installed);
    if (!host_installed)
    {
        return;
    }
    const HookToken host1 = *host_installed;
    CHECK_EQ(host1.point.value(), kHostPoint.value());
    CHECK_EQ(host1.session.value(), g1.value());
    CHECK(ingress.IsActive(host1));
    CHECK(ingress.ActiveToken(kHostPoint) == std::optional<HookToken>{host1});
    CHECK_EQ(ingress.SubscriberCount(kHostPoint), 5u);
    CHECK_EQ(ingress.HookStateOf(kHostPoint), HookPointState::Installed);
    CHECK(fake_state->client_sink != nullptr);
    CHECK(fake_state->frame_sink != nullptr);
    CHECK_EQ(fake_state->register_client_calls, 1);
    CHECK_EQ(fake_state->register_frame_calls, 1);

    // --- 3. Host client events are deferred; GameFrame drains then completes
    // and commits the pending ticket with the queued payload.
    fake_state->FireClient(event_kinds::ClientConnected, 2);
    fake_state->FireClient(event_kinds::ClientPutInServer, 2);
    CHECK_EQ(ingress.QueueDepth(), 2u);
    CHECK_EQ(host_handler.events_received, 0u);
    CHECK(!coordinator.has_pending_ticket());
    CHECK_EQ(coordinator.memory(), 0u);

    coordinator.QueuePayload(10);
    fake_state->FireGameFrame(true);
    CHECK_EQ(ingress.QueueDepth(), 0u);
    CHECK_EQ(host_handler.client_connected, 1u);
    CHECK_EQ(host_handler.put_in_server, 1u);
    CHECK_EQ(host_handler.submitted, 1u);
    CHECK_EQ(host_handler.frame_ticks, 1u);
    CHECK_EQ(host_handler.completions, 1u);
    CHECK_EQ(host_handler.commits, 1u);
    CHECK_EQ(coordinator.memory(), 10u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(REQUIRE_VALUE(job_view->ticket).value(), 1u);
            CHECK(!job_view->payload.has_value());
        }
        const Snapshot committed = coordinator.snapshot();
        CHECK(committed.last_commit.has_value());
        CHECK(REQUIRE_VALUE(committed.last_commit).generation == g1);
        CHECK(REQUIRE_VALUE(committed.last_commit).handle == coordinator.handle());
    }
    CHECK_OK(coordinator.kernel().check_invariants());

    coordinator.QueuePayload(20);
    fake_state->FireClient(event_kinds::ClientPutInServer, 2);
    fake_state->FireGameFrame(true);
    CHECK_EQ(coordinator.memory(), 30u);
    CHECK_EQ(host_handler.submitted, 2u);
    CHECK_EQ(host_handler.commits, 2u);

    // --- 4. Ticket regression: ticket 3 pending at the safe point; a late
    // ticket 1 completion is rejected without touching the pending job or its
    // future payload; ticket 3 commits its own payload; a duplicate completion
    // afterwards is rejected too.
    coordinator.QueuePayload(30);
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
    CHECK_EQ(REQUIRE_VALUE(coordinator.pending_ticket()).value(), 3u);
    CHECK_EQ(host_handler.frame_ticks, 2u);
    CHECK_EQ(coordinator.memory(), 30u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Pending);
            CHECK_EQ(REQUIRE_VALUE(job_view->ticket).value(), 3u);
            CHECK(!job_view->payload.has_value());
        }
    }
    const Snapshot before_stale_ticket = coordinator.snapshot();
    auto stale_complete = coordinator.kernel().complete(kJob, JobTicket::Valid(1), 999u);
    CHECK_ERR_MSG(stale_complete, ErrorKind::Conflict, "protocol: ticket is stale");
    CHECK(coordinator.snapshot() == before_stale_ticket);
    CHECK_EQ(coordinator.memory(), 30u);
    CHECK_OK(coordinator.kernel().check_invariants());

    fake_state->FireGameFrame(false);
    CHECK_EQ(coordinator.memory(), 60u); // 30 + 30
    CHECK_EQ(host_handler.frame_ticks, 3u);
    CHECK_EQ(host_handler.completions, 3u);
    CHECK_EQ(host_handler.commits, 3u);
    CHECK(!coordinator.has_pending_ticket());
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(REQUIRE_VALUE(job_view->ticket).value(), 3u);
            CHECK(!job_view->payload.has_value());
        }
    }
    const Snapshot before_duplicate = coordinator.snapshot();
    auto duplicate_complete = coordinator.kernel().complete(kJob, JobTicket::Valid(3), 777u);
    CHECK_ERR_MSG(duplicate_complete, ErrorKind::Conflict, "protocol: job is not pending");
    CHECK(coordinator.snapshot() == before_duplicate);
    CHECK_EQ(coordinator.memory(), 60u);

    // --- 5. Epoch regression: ticket 4 is submitted with the epoch-1 handle,
    // then ServerActivated advances the epoch in the same FIFO drain. The
    // completion is sealed but try_commit rejects the old-epoch handle, so the
    // payload is reclaimed and mem stays unchanged; ticket 5 with the refreshed
    // epoch-2 handle commits normally.
    coordinator.QueuePayload(400);
    fake_state->FireClient(event_kinds::ClientPutInServer, 4);
    fake_state->FireClient(event_kinds::ServerActivated, 32);
    const EntityHandle old_handle = REQUIRE_VALUE(coordinator.handle());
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
    CHECK_EQ(host_handler.commits, 3u);
    CHECK_EQ(host_handler.reclaims, 1u);
    CHECK_EQ(coordinator.commit_rejections(), 1u);
    CHECK_EQ(coordinator.memory(), 60u);
    CHECK_EQ(coordinator.last_commit_error(), std::string("protocol: handle is invalid"));
    CHECK(!coordinator.has_pending_ticket());
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(REQUIRE_VALUE(job_view->ticket).value(), 4u);
            CHECK(!job_view->payload.has_value());
        }
        CHECK(!coordinator.snapshot().last_commit.has_value());
    }
    const EntityHandle epoch2_handle = REQUIRE_VALUE(coordinator.handle());
    CHECK_EQ(epoch2_handle.slot.value(), kEntitySlot.value());
    CHECK_EQ(epoch2_handle.generation.value(), 1u);
    CHECK_EQ(epoch2_handle.epoch.value(), 2u);
    CHECK(!coordinator.valid_handle(old_handle));
    CHECK(coordinator.valid_handle(epoch2_handle));
    CHECK_OK(coordinator.kernel().check_invariants());

    coordinator.QueuePayload(5);
    fake_state->FireClient(event_kinds::ClientPutInServer, 5);
    fake_state->FireGameFrame(true);
    CHECK_EQ(coordinator.memory(), 65u); // 60 + 5
    CHECK_EQ(host_handler.frame_ticks, 5u);
    CHECK_EQ(host_handler.commits, 4u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(REQUIRE_VALUE(job_view->ticket).value(), 5u);
        }
    }

    // --- 6. Reload: queue an old-session event, then Detach -> FinishDrain ->
    // Attach generation 2 with a rotated handle generation and epoch. The old
    // token is still installed at this instant: the handler's session gate
    // rejects a direct stale-token call. Then uninstall the old token (target
    // /host delivery stops, saved sink pointer cannot enqueue), reinstall a new
    // token for session 2, and the runtime drops the old queued event as stale
    // at the next safe point.
    fake_state->FireClient(event_kinds::ClientPutInServer, 6);
    CHECK_EQ(ingress.QueueDepth(), 1u);
    const std::uint64_t put_before_reload = host_handler.put_in_server;

    auto reloaded = coordinator.ReloadSession();
    CHECK_OK(reloaded);
    if (!reloaded)
    {
        return;
    }
    const SessionGeneration g2 = REQUIRE_VALUE(coordinator.session());
    CHECK_EQ(g2.value(), 2u);
    CHECK(coordinator.session_live(g2));
    CHECK(!coordinator.session_live(g1));
    CHECK_EQ(coordinator.epoch(), 3u);
    const EntityHandle reload_handle = REQUIRE_VALUE(coordinator.handle());
    CHECK_EQ(reload_handle.generation.value(), 2u);
    CHECK_EQ(reload_handle.epoch.value(), 3u);
    CHECK(!coordinator.valid_handle(old_handle));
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
            CHECK(!session_view->last_writer.has_value());
        }
        CHECK(!coordinator.snapshot().last_commit.has_value());
    }
    CHECK_EQ(coordinator.memory(), 65u);
    CHECK_OK(coordinator.kernel().check_invariants());

    {
        IngressEvent stale_host{host1, event_kinds::ClientPutInServer, kObserve};
        stale_host.arg_count = 1;
        stale_host.args[0] = 6u;
        const Snapshot before_stale_host = coordinator.snapshot();
        const IngressVerdict verdict = host_handler.OnEvent(stale_host);
        CHECK(verdict.decision == IngressDecision::Ignore);
        CHECK_EQ(host_handler.rejected_stale_session, 1u);
        CHECK_EQ(host_handler.put_in_server, put_before_reload);
        CHECK(coordinator.snapshot() == before_stale_host);
        CHECK_EQ(ingress.QueueDepth(), 1u);
    }

    IHostCallbackSink *const saved_old_client_sink = fake_state->client_sink;
    CHECK(saved_old_client_sink != nullptr);
    auto uninstall_host1 = ingress.Uninstall(host1);
    CHECK_OK(uninstall_host1);
    CHECK(!ingress.IsActive(host1));
    CHECK_EQ(fake_state->client_sink, nullptr);
    CHECK_EQ(fake_state->frame_sink, nullptr);
    CHECK_EQ(ingress.HookStateOf(kHostPoint), HookPointState::Idle);
    auto repeat_host1 = ingress.Uninstall(host1);
    CHECK_ERR(repeat_host1, ErrorKind::NotFound);

    saved_old_client_sink->OnHostClientCallback(event_kinds::ClientConnected, 9);
    saved_old_client_sink->OnHostGameFrame(true);
    CHECK_EQ(ingress.QueueDepth(), 1u); // only the stale event queued before the reload
    CHECK_EQ(host_handler.client_connected, 1u);

    auto host_installed2 = InstallRaw(ingress, MakeRequest(kHostPoint, g2, host_caps, &host_handler));
    CHECK_OK(host_installed2);
    if (!host_installed2)
    {
        return;
    }
    const HookToken host2 = *host_installed2;
    CHECK_EQ(host2.session.value(), g2.value());
    CHECK(host2.install.value() > host1.install.value());
    CHECK(ingress.IsActive(host2));
    CHECK(!ingress.IsActive(host1));
    CHECK_EQ(ingress.SubscriberCount(kHostPoint), 5u);
    CHECK(fake_state->client_sink != nullptr);
    CHECK(fake_state->frame_sink != nullptr);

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
    CHECK_EQ(host_handler.put_in_server, put_before_stale_drain);
    CHECK_EQ(host_handler.rejected_stale_session, 1u);
    CHECK_EQ(host_handler.submitted, 5u);
    CHECK_EQ(coordinator.memory(), 65u);

    const std::uint64_t frames_before_new_session = host_handler.frame_ticks;
    fake_state->FireGameFrame(false);
    CHECK_EQ(host_handler.frame_ticks, frames_before_new_session + 1u);
    CHECK_EQ(coordinator.memory(), 65u);

    coordinator.QueuePayload(7);
    fake_state->FireClient(event_kinds::ClientPutInServer, 6);
    fake_state->FireGameFrame(true);
    CHECK_EQ(coordinator.memory(), 72u); // 65 + 7
    CHECK_EQ(host_handler.put_in_server, put_before_stale_drain + 1u);
    CHECK_EQ(host_handler.submitted, 6u);
    CHECK_EQ(host_handler.frame_ticks, frames_before_new_session + 2u);
    CHECK_EQ(host_handler.completions, 6u);
    CHECK_EQ(host_handler.commits, 5u);
    CHECK_EQ(host_handler.reclaims, 1u);
    CHECK_EQ(host_handler.submit_failures, 0u);
    CHECK_EQ(host_handler.frame_failures, 0u);
    CHECK_EQ(host_handler.epoch_failures, 0u);
    CHECK_EQ(host_handler.unexpected, 0u);
    {
        auto job_view = coordinator.job();
        CHECK_OK(job_view);
        if (job_view)
        {
            CHECK_EQ(job_view->state, JobState::Idle);
            CHECK_EQ(REQUIRE_VALUE(job_view->ticket).value(), 6u);
            CHECK(!job_view->owner_gen.has_value());
        }
        const Snapshot committed = coordinator.snapshot();
        CHECK(committed.last_commit.has_value());
        CHECK(REQUIRE_VALUE(committed.last_commit).generation == g2);
        CHECK(REQUIRE_VALUE(committed.last_commit).handle == reload_handle);
    }
    CHECK_OK(coordinator.kernel().check_invariants());

    // --- 7. Uninstall / destruction regression. After the new token is
    // uninstalled, host callbacks (both through the fake port and through a
    // saved sink pointer) no longer enqueue. Runtime destruction tears down an
    // active install without dispatching queued events.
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
    CHECK_EQ(host_handler.events_received, 16u);

    auto host_installed3 = InstallRaw(ingress, MakeRequest(kHostPoint, g2, host_caps, &host_handler));
    CHECK_OK(host_installed3);
    if (!host_installed3)
    {
        return;
    }
    CHECK(ingress.IsActive(*host_installed3));
    CHECK(fake_state->client_sink != nullptr);
    CHECK(fake_state->frame_sink != nullptr);
    fake_state->FireClient(event_kinds::ClientPutInServer, 8);
    CHECK_EQ(ingress.QueueDepth(), 1u);
    const std::uint64_t put_before_destroy = host_handler.put_in_server;
    const std::uint64_t frames_before_destroy = host_handler.frame_ticks;
    const std::uint64_t events_before_destroy = host_handler.events_received;
    ingress_runtime.reset();
    CHECK_EQ(fake_state->client_sink, nullptr);
    CHECK_EQ(fake_state->frame_sink, nullptr);
    CHECK_EQ(host_handler.put_in_server, put_before_destroy);
    CHECK_EQ(host_handler.frame_ticks, frames_before_destroy);
    CHECK_EQ(host_handler.events_received, events_before_destroy);
    CHECK_EQ(coordinator.memory(), 72u);
}

void RunNullPortFailClosed()
{
    // HostCallbackProvider with a null port is permanently unavailable; a
    // runtime built from it must fail closed and reject every Install.
    auto provider = std::make_unique<HostCallbackProvider>(std::unique_ptr<IHostCallbackPort>{});
    ingress_detail::IngressRuntimeDependencies deps;
    deps.providers.push_back(std::move(provider));
    std::unique_ptr<IngressRuntime> runtime = ingress_detail::MakeIngressRuntime(std::move(deps));
    CHECK(runtime != nullptr);
    if (runtime == nullptr)
    {
        return;
    }
    const IngressStatus status = runtime->Status();
    CHECK(!status.verified);
    CHECK(!status.available);
    CHECK(runtime->Capabilities().empty());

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
    HostSliceHandler host_handler(coordinator);
    const std::span<const IngressCapability> host_caps = HostCallbackCapabilities();
    auto rejected = InstallRaw(*runtime, MakeRequest(kHostPoint, REQUIRE_VALUE(coordinator.session()), host_caps, &host_handler));
    CHECK_ERR(rejected, ErrorKind::Permission);
    CHECK_EQ(runtime->HookStateOf(kHostPoint), HookPointState::Idle);
    CHECK_EQ(runtime->SubscriberCount(kHostPoint), 0u);
    CHECK_EQ(coordinator.memory(), 0u);
}

} // namespace

int main()
{
    try
    {
        RunZeroHookVerticalSlice();
        RunNullPortFailClosed();
        VERTICAL_MAIN_RESULT("ingress_vertical_host_tests");
    }
    catch (const std::exception &error)
    {
        std::cout << "ingress_vertical_host_tests: uncaught exception: " << error.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cout << "ingress_vertical_host_tests: uncaught unknown exception\n";
        return 1;
    }
}
