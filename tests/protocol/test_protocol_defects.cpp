// Regression tests mirroring the formal defect counterexample traces
// (formal/callbacks + formal/unified Defects.lean), layout validation, mixed
// multi-plugin lifecycles and a deterministic random smoke test.

#include "protocol_test_support.h"

using namespace protocol_test;

PROTOCOL_TEST(formal_defect_ignore_ticket_trajectory_matches_correct_model)
{
    // Unified demoCfg: allowOverlap=true, enableDirectWrite=true, all bounds 2,
    // commit true = +1 / false = +2 (here delta 1 / delta 2 on initial mem 0).
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true, true, 2, 2, 2, 2),
                            &calls, SingleLayout());

    // firstCommitCmds: attach -> bind -> submit(1) -> complete(1, +1) ->
    // tryCommit; memory is 1 and the job is idle with ticket 1 retained.
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);
    PT_CHECK(h == H(1, 1, 0));
    const auto ticket1 = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_CHECK(ticket1.value() == 1);
    PT_OK(kernel.complete(J1, ticket1, TestOp{1}));
    PT_OK(kernel.try_commit(P1, g, J1));
    PT_CHECK(kernel.memory().value == 1);
    PT_CHECK(calls == 1);
    auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Idle);
    PT_CHECK(job.ticket == T(1));
    PT_CHECK(!job.owner_gen.has_value());
    PT_INVARIANTS(kernel);

    // ignorePrefix / traceIgnore: resubmit (ticket 2, pending) then deliver the
    // stale ticket-1 completion with payload +2, followed by tryCommit.
    // Correct model: the stale event is rejected; the job stays pending with
    // no payload, ticket 2, and TryCommit is rejected as not done.
    const auto ticket2 = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_CHECK(ticket2.value() == 2);
    PT_CHECK(calls == 1);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: ticket is stale",
                kernel.complete(J1, ticket1, TestOp{2}));
    const Snapshot pending_prefix = kernel.snapshot();
    job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Pending);
    PT_CHECK(job.ticket == T(2));
    PT_CHECK(!job.payload.has_value());
    PT_CHECK(!job.confirmed_ticket.has_value());
    PT_CHECK(job.owner_gen == g);
    PT_CHECK(job.owner_handle == h);
    PT_CHECK(kernel.memory().value == 1);

    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done", kernel.try_commit(P1, g, J1));
    PT_CHECK(kernel.snapshot() == pending_prefix);
    PT_CHECK(kernel.memory().value == 1);
    PT_CHECK(calls == 1);
    PT_INVARIANTS(kernel);

    // Only the current ticket 2 with its own payload can complete and commit.
    PT_OK(kernel.complete(J1, ticket2, TestOp{4}));
    PT_OK(kernel.try_commit(P1, g, J1));
    PT_CHECK(kernel.memory().value == 5); // 1 + 4, never the stale +2
    PT_CHECK(calls == 2);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(2));
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(formal_defect_overwrite_done_trajectory_matches_correct_model)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true, true, 2, 2, 2, 2),
                            &calls, SingleLayout());
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);
    const auto ticket = PT_VALUE(kernel.submit(P1, g, h, J1)); // ticket 1
    PT_OK(kernel.complete(J1, ticket, TestOp{1})); // done, sealed payload +1

    // overwritePrefix: a repeated same-ticket completion with payload +50 must
    // be rejected as job-not-pending and must not overwrite the sealed payload.
    const Snapshot done_state = kernel.snapshot();
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not pending",
                kernel.complete(J1, ticket, TestOp{50}));
    PT_CHECK(kernel.snapshot() == done_state);
    auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Done);
    PT_REQUIRE(job.payload.has_value());
    PT_CHECK(job.payload->delta == 1);
    PT_CHECK(job.confirmed_ticket == ticket);
    PT_CHECK(job.ticket == ticket);
    PT_INVARIANTS(kernel);

    // traceOverwrite adds TryCommit: the original payload (+1) is committed.
    PT_OK(kernel.try_commit(P1, g, J1));
    PT_CHECK(calls == 1);
    PT_CHECK(kernel.memory().value == 1);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == ticket);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(formal_defect_ignore_counter_bound_trajectory_matches_correct_model)
{
    // Callbacks demo configuration and boundPre/traceIgnoreBound traces:
    // two commits push the ticket high-water mark to its maximum 2.
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/false,
                                   /*enable_direct_write=*/false, 2, 2, 2,
                                   /*max_ticket=*/2),
                            &calls, SingleLayout());
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);

    const auto ticket1 = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_OK(kernel.complete(J1, ticket1, TestOp{1}));
    PT_OK(kernel.try_commit(P1, g, J1));
    const auto ticket2 = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_CHECK(ticket2.value() == 2);
    PT_OK(kernel.complete(J1, ticket2, TestOp{1}));
    PT_OK(kernel.try_commit(P1, g, J1));

    const Snapshot bound_pre = kernel.snapshot();
    const auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Idle);
    PT_CHECK(!job.owner_gen.has_value());
    PT_CHECK(job.ticket == T(2));
    PT_CHECK(kernel.memory().value == 2);
    PT_CHECK(calls == 2);

    // traceIgnoreBound: a third Submit at ticket == max_ticket must fail with
    // CounterExhausted and leave the state identical (no ticket 3, no wrap).
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job ticket bound exhausted",
                kernel.submit(P1, g, h, J1));
    PT_CHECK(kernel.snapshot() == bound_pre);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(2));
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_CHECK(kernel.memory().value == 2);
    PT_CHECK(calls == 2);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(all_four_counters_reject_increment_at_bound)
{
    // Session generation bound (max 2), overlap enabled so the sequence is
    // attach/detach x2 then a rejected third attach.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(/*allow_overlap=*/true, true,
                                       /*max_sess_gen=*/2, 8, 8, 8),
                                &calls, SingleLayout());
        const auto g1 = PT_VALUE(kernel.attach(P1));
        PT_OK(kernel.detach_session(P1, g1));
        const auto g2 = PT_VALUE(kernel.attach(P1));
        PT_OK(kernel.detach_session(P1, g2));
        const Snapshot at_bound = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: session generation bound exhausted",
                    kernel.attach(P1));
        PT_CHECK(kernel.snapshot() == at_bound);
        PT_CHECK(PT_VALUE(kernel.session(P1)).sess_gen == G(2));
        PT_INVARIANTS(kernel);
    }

    // Entity generation bound (max 2): bind/detach x2 then rejected bind.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(false, true, 8, /*max_slot_gen=*/2, 8,
                                       8),
                                &calls, SingleLayout());
        PT_OK(kernel.bind_handle(S1));
        PT_OK(kernel.detach_handle(S1, EG(1)));
        PT_OK(kernel.bind_handle(S1));
        PT_OK(kernel.detach_handle(S1, EG(2)));
        const Snapshot at_bound = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: entity generation bound exhausted",
                    kernel.bind_handle(S1));
        PT_CHECK(kernel.snapshot() == at_bound);
        PT_CHECK(HandleOf(kernel, S1).generation.value() == 2);
        PT_INVARIANTS(kernel);
    }

    // Epoch bound (max 2).
    {
        int calls = 0;
        auto kernel = NewKernel(Config(false, true, 8, 8, /*max_epoch=*/2, 8),
                                &calls, SingleLayout());
        PT_OK(kernel.new_epoch());
        PT_OK(kernel.new_epoch());
        const Snapshot at_bound = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: epoch bound exhausted", kernel.new_epoch());
        PT_CHECK(kernel.snapshot() == at_bound);
        PT_CHECK(kernel.epoch() == E(2));
        PT_INVARIANTS(kernel);
    }
}

PROTOCOL_TEST(formal_defect_direct_write_skip_handle_trajectories_match_correct_model)
{
    const ProtocolConfig demo =
        Config(/*allow_overlap=*/true, /*enable_direct_write=*/true, 2, 2, 2, 2);

    // traceSkipHandle: attach -> bind -> detachHandle(1) -> tryWrite(1, h, +1).
    // Correct model: InvalidHandle, memory and the commit ghosts stay untouched.
    {
        int calls = 0;
        auto kernel = NewKernel(demo, &calls, SingleLayout());
        const auto g = PT_VALUE(kernel.attach(P1));
        PT_OK(kernel.bind_handle(S1));
        const auto h = HandleOf(kernel, S1);
        PT_OK(kernel.detach_handle(S1, EG(1)));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_write(P1, g, h, TestOp{1}));
        const Snapshot snap = kernel.snapshot();
        PT_CHECK(snap.memory.value == 0);
        PT_CHECK(!snap.last_commit.has_value());
        PT_CHECK(!snap.handle_last_write.has_value());
        PT_CHECK(!snap.handles.at(0).live);
        PT_CHECK(!snap.sessions.at(0).last_writer.has_value());
        PT_CHECK(calls == 0);
        PT_INVARIANTS(kernel);
    }

    // traceSkipHandleEpoch: attach -> bind -> newEpoch -> tryWrite with the
    // old-epoch handle. Correct model: InvalidHandle, memory/ghosts untouched.
    {
        int calls = 0;
        auto kernel = NewKernel(demo, &calls, SingleLayout());
        const auto g = PT_VALUE(kernel.attach(P1));
        PT_OK(kernel.bind_handle(S1));
        const auto h = HandleOf(kernel, S1);
        PT_OK(kernel.new_epoch());
        PT_CHECK(!kernel.valid_handle(h));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_write(P1, g, h, TestOp{1}));
        const Snapshot snap = kernel.snapshot();
        PT_CHECK(snap.memory.value == 0);
        PT_CHECK(!snap.last_commit.has_value());
        PT_CHECK(!snap.handle_last_write.has_value());
        PT_CHECK(!snap.sessions.at(0).last_writer.has_value());
        PT_CHECK(snap.epoch == E(1));
        PT_CHECK(snap.handles.at(0).live);
        PT_CHECK(calls == 0);
        PT_INVARIANTS(kernel);
    }

    // A stale generation handle after rebinding is rejected as well.
    {
        int calls = 0;
        auto kernel = NewKernel(demo, &calls, SingleLayout());
        const auto g = PT_VALUE(kernel.attach(P1));
        PT_OK(kernel.bind_handle(S1));
        const auto h1 = HandleOf(kernel, S1);
        PT_OK(kernel.detach_handle(S1, EG(1)));
        PT_OK(kernel.bind_handle(S1));
        const auto h2 = HandleOf(kernel, S1);
        PT_CHECK(h2 == H(1, 2, 0));
        PT_CHECK(kernel.valid_handle(h2));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_write(P1, g, h1, TestOp{1}));
        PT_CHECK(kernel.memory().value == 0);
        PT_CHECK(calls == 0);
        PT_INVARIANTS(kernel);
    }
}

PROTOCOL_TEST(formal_defect_direct_write_skip_session_trajectory_matches_correct_model)
{
    // traceSkipSession: attach -> bind -> tryWrite(+1) [ok] -> detachSession(1)
    // -> tryWrite(1, h, +2). Correct model: the second write is rejected by the
    // session gate; memory stays 1 and the handle stays live.
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true, true, 2, 2, 2, 2),
                            &calls, SingleLayout());
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);
    PT_OK(kernel.try_write(P1, g, h, TestOp{1}));
    PT_CHECK(kernel.memory().value == 1);
    PT_CHECK(calls == 1);
    auto snap = kernel.snapshot();
    PT_REQUIRE(snap.last_commit.has_value());
    PT_CHECK(snap.last_commit->plugin == P1);
    PT_CHECK(snap.last_commit->generation == g);
    PT_CHECK(snap.last_commit->handle == h);

    PT_OK(kernel.detach_session(P1, g));
    snap = kernel.snapshot();
    PT_CHECK(kernel.valid_handle(h)); // handles are independent of sessions
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.sessions.at(0).last_writer.has_value());
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(*snap.handle_last_write == h);
    const Snapshot after_detach = snap;

    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_write(P1, g, h, TestOp{2}));
    PT_CHECK(kernel.snapshot() == after_detach);
    PT_CHECK(kernel.memory().value == 1);
    PT_CHECK(calls == 1);
    PT_INVARIANTS(kernel);

    // After draining and attaching generation 2, the old generation stays
    // rejected while the new generation with the still-valid handle succeeds.
    PT_OK(kernel.finish_drain(P1, g));
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_write(P1, g, h, TestOp{2}));
    PT_CHECK(kernel.memory().value == 1);
    PT_OK(kernel.try_write(P1, g2, h, TestOp{2}));
    PT_CHECK(kernel.memory().value == 3);
    PT_CHECK(calls == 2);
    snap = kernel.snapshot();
    PT_REQUIRE(snap.last_commit.has_value());
    PT_CHECK(snap.last_commit->generation == g2);
    PT_CHECK(snap.sessions.at(0).last_writer == g2);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(multi_plugin_job_and_resource_mixed_lifecycle)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true, true, 3, 3, 3, 3),
                            &calls, StandardLayout());

    // Two plugins are active concurrently; resource ownership is per plugin.
    const auto a1 = PT_VALUE(kernel.attach(P1));
    const auto b1 = PT_VALUE(kernel.attach(P2));
    PT_CHECK(a1.value() == 1);
    PT_CHECK(b1.value() == 1);
    PT_OK(kernel.register_resource(P1, a1, R1));
    PT_OK(kernel.register_resource(P2, b1, R1)); // independent owner table
    PT_OK(kernel.register_resource(P1, a1, R2));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: resource slot already owned",
                kernel.register_resource(P1, a1, R1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: resource slot already owned",
                kernel.register_resource(P2, b1, R1));

    PT_OK(kernel.bind_handle(S1));
    PT_OK(kernel.bind_handle(S2));
    PT_OK(kernel.bind_handle(S3));
    const auto h1 = HandleOf(kernel, S1);
    const auto h2 = HandleOf(kernel, S2);
    const auto h3 = HandleOf(kernel, S3);
    const auto j1t = PT_VALUE(kernel.submit(P1, a1, h1, J1)); // ticket 1
    const auto j2t = PT_VALUE(kernel.submit(P1, a1, h2, J2)); // ticket 1
    const auto j3t = PT_VALUE(kernel.submit(P2, b1, h3, J3)); // ticket 1
    PT_CHECK(j1t.value() == 1);
    PT_CHECK(j2t.value() == 1);
    PT_CHECK(j3t.value() == 1);

    // Jobs are statically bound to plugins: cross-plugin Submit/TryCommit fail.
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.submit(P2, b1, h3, J1));
    PT_OK(kernel.complete(J1, j1t, TestOp{5}));
    PT_OK(kernel.complete(J3, j3t, TestOp{7}));
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.try_commit(P2, b1, J1));

    // P1 commits J1 then P2 commits J3; J2 stays pending with its capture.
    PT_OK(kernel.try_commit(P1, a1, J1));
    PT_CHECK(kernel.memory().value == 5);
    auto snap = kernel.snapshot();
    PT_REQUIRE(snap.last_commit.has_value());
    PT_CHECK(snap.last_commit->plugin == P1);
    PT_OK(kernel.try_commit(P2, b1, J3));
    PT_CHECK(kernel.memory().value == 12);
    snap = kernel.snapshot();
    PT_REQUIRE(snap.last_commit.has_value());
    PT_CHECK(snap.last_commit->plugin == P2);
    PT_CHECK(snap.sessions.at(0).last_writer == a1);
    PT_CHECK(snap.sessions.at(1).last_writer == b1);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.try_commit(P1, a1, J2));
    PT_CHECK(PT_VALUE(kernel.job(J2)).state == JobState::Pending);

    // Mixed direct writes: ghosts follow the last writer, per-plugin lastWriter
    // values are retained independently.
    PT_OK(kernel.try_write(P1, a1, h1, TestOp{3}));
    PT_OK(kernel.try_write(P2, b1, h2, TestOp{4}));
    PT_CHECK(kernel.memory().value == 19);
    PT_CHECK(calls == 4);
    snap = kernel.snapshot();
    PT_CHECK(snap.sessions.at(0).last_writer == a1);
    PT_CHECK(snap.sessions.at(1).last_writer == b1);
    PT_REQUIRE(snap.last_commit.has_value());
    PT_CHECK(snap.last_commit->plugin == P2);
    PT_CHECK(snap.last_commit->generation == b1);
    PT_CHECK(snap.last_commit->handle == h2);
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(*snap.handle_last_write == h2);
    PT_CHECK(PT_VALUE(kernel.job(J2)).state == JobState::Pending);
    PT_INVARIANTS(kernel);

    // Rotate the epoch: all three handles become invalid and the commit ghosts
    // are cleared, while both plugins' per-session lastWriter values persist.
    PT_OK(kernel.new_epoch());
    PT_CHECK(kernel.epoch() == E(1));
    PT_CHECK(!kernel.valid_handle(h1));
    PT_CHECK(!kernel.valid_handle(h2));
    PT_CHECK(!kernel.valid_handle(h3));
    snap = kernel.snapshot();
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.handle_last_write.has_value());
    PT_CHECK(snap.sessions.at(0).last_writer == a1);
    PT_CHECK(snap.sessions.at(1).last_writer == b1);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, a1, h1, TestOp{1}));

    // Detach both sessions: resources are released, generations move to
    // draining, lastWriter/lastCommit are cleared.
    PT_OK(kernel.detach_session(P1, a1));
    PT_OK(kernel.detach_session(P2, b1));
    snap = kernel.snapshot();
    PT_CHECK(!snap.sessions.at(0).active.has_value());
    PT_CHECK(!snap.sessions.at(1).active.has_value());
    PT_CHECK(snap.sessions.at(0).draining ==
             std::vector<SessionGeneration>{a1});
    PT_CHECK(snap.sessions.at(1).draining ==
             std::vector<SessionGeneration>{b1});
    PT_CHECK(!snap.sessions.at(0).resources.at(0).generation.has_value());
    PT_CHECK(!snap.sessions.at(0).resources.at(1).generation.has_value());
    PT_CHECK(!snap.sessions.at(1).resources.at(0).generation.has_value());
    PT_CHECK(!snap.sessions.at(0).last_writer.has_value());
    PT_CHECK(!snap.sessions.at(1).last_writer.has_value());
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.handle_last_write.has_value());

    // Drain and reload both plugins at generation 2.
    PT_OK(kernel.finish_drain(P1, a1));
    PT_OK(kernel.finish_drain(P2, b1));
    const auto a2 = PT_VALUE(kernel.attach(P1));
    const auto b2 = PT_VALUE(kernel.attach(P2));
    PT_CHECK(a2.value() == 2);
    PT_CHECK(b2.value() == 2);
    PT_OK(kernel.register_resource(P1, a2, R1));
    PT_OK(kernel.register_resource(P2, b2, R1));
    PT_OK(kernel.register_resource(P2, b2, R2));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.register_resource(P1, a1, R2));

    // Rebind all slots in epoch 1: generation 2 is issued for each.
    PT_OK(kernel.detach_handle(S1, EG(1)));
    PT_OK(kernel.detach_handle(S2, EG(1)));
    PT_OK(kernel.detach_handle(S3, EG(1)));
    PT_OK(kernel.bind_handle(S1));
    PT_OK(kernel.bind_handle(S2));
    PT_OK(kernel.bind_handle(S3));
    const auto h1b = HandleOf(kernel, S1);
    const auto h3b = HandleOf(kernel, S3);
    PT_CHECK(h1b == H(1, 2, 1));
    PT_CHECK(HandleOf(kernel, S2) == H(2, 2, 1));
    PT_CHECK(h3b == H(3, 2, 1));
    PT_CHECK(kernel.valid_handle(h1b));
    PT_CHECK(kernel.valid_handle(h3b));

    // J2 is still pending from generation 1 and blocks a new Submit; its late
    // completion is accepted (pending + ticket only), but neither generation 1
    // (inactive) nor generation 2 (wrong owner) can commit it.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is busy",
                kernel.submit(P1, a2, h1b, J2));
    const auto j1b = PT_VALUE(kernel.submit(P1, a2, h1b, J1));
    const auto j3b = PT_VALUE(kernel.submit(P2, b2, h3b, J3));
    PT_CHECK(j1b.value() == 2);
    PT_CHECK(j3b.value() == 2);
    const auto j2ticket = PT_VALUE(kernel.job(J2)).ticket;
    PT_CHECK(j2ticket == j2t);
    PT_REQUIRE(j2ticket.has_value());
    PT_OK(kernel.complete(J2, *j2ticket, TestOp{6}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_commit(P1, a1, J2));
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.try_commit(P1, a2, J2));
    PT_CHECK(PT_VALUE(kernel.job(J2)).state == JobState::Done);
    PT_CHECK(kernel.memory().value == 19);

    // The old owner generation can reclaim J2 without being active; the ticket
    // is retained while owner/payload/confirmation are cleared.
    PT_OK(kernel.reclaim_done(P1, a1, J2));
    const auto j2view = PT_VALUE(kernel.job(J2));
    PT_CHECK(j2view.state == JobState::Idle);
    PT_CHECK(j2view.ticket == j2t);
    PT_CHECK(!j2view.owner_gen.has_value());
    PT_CHECK(!j2view.payload.has_value());
    PT_CHECK(!j2view.confirmed_ticket.has_value());

    // Complete and commit the two new-generation tasks; memory accumulates the
    // accepted payloads on top of the direct writes (19 + 8 - 3).
    PT_OK(kernel.complete(J1, j1b, TestOp{8}));
    PT_OK(kernel.complete(J3, j3b, TestOp{-3}));
    PT_OK(kernel.try_commit(P1, a2, J1));
    PT_CHECK(kernel.memory().value == 27);
    PT_OK(kernel.try_commit(P2, b2, J3));
    PT_CHECK(kernel.memory().value == 24);
    PT_CHECK(calls == 6);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(2));
    PT_CHECK(PT_VALUE(kernel.job(J3)).ticket == T(2));
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_CHECK(PT_VALUE(kernel.job(J3)).state == JobState::Idle);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(layout_validation_and_empty_layout_are_fail_closed)
{
    const auto expect_create_error = [](const ProtocolLayout &layout,
                                        const std::string &message) {
        auto made = MakeKernel(Config(), layout, nullptr);
        if (made.has_value())
        {
            Fail(__FILE__, __LINE__,
                 "layout was accepted but should have been rejected: " +
                     message);
            return;
        }
        PT_CHECK(made.error().kind == ErrorKind::InvalidArgument);
        if (made.error().message != message)
        {
            Fail(__FILE__, __LINE__,
                 "layout error message mismatch: got \"" +
                     made.error().message + "\", expected \"" + message +
                     "\"");
        }
    };

    // A zero identifier cannot be represented by the strong id types at all:
    // the raw boundary funnel rejects it before a layout can be built. The
    // kernel keeps its zero-id defensive check in BuildLookupTable for forged
    // or decoded input, which typed callers can no longer reach.
    PT_CHECK(!PluginId::TryFromValue(0).has_value());
    PT_CHECK(!ResourceSlotId::TryFromValue(0).has_value());
    PT_CHECK(!EntitySlotId::TryFromValue(0).has_value());
    PT_CHECK(!JobId::TryFromValue(0).has_value());
    expect_create_error(ProtocolLayout{{P1, P1}, {}, {}, {}},
                        "protocol: layout contains duplicate plugin id");
    expect_create_error(ProtocolLayout{{P1}, {R1, R1}, {}, {}},
                        "protocol: layout contains duplicate resource slot id");
    expect_create_error(ProtocolLayout{{P1}, {}, {S1, S1}, {}},
                        "protocol: layout contains duplicate entity slot id");
    expect_create_error(
        ProtocolLayout{{P1}, {}, {}, {JobBinding{J1, P1}, JobBinding{J1, P1}}},
        "protocol: layout contains duplicate job id");
    expect_create_error(ProtocolLayout{{P1}, {}, {}, {JobBinding{J1, P2}}},
                        "protocol: job layout references an unregistered "
                        "plugin id");

    // An empty layout is legal and every keyed command fails closed; the
    // global epoch is still usable.
    int calls = 0;
    auto empty = NewKernel(Config(/*allow_overlap=*/true), &calls,
                           ProtocolLayout{});
    PT_INVARIANTS(empty);
    PT_CHECK(empty.self_check());
    PT_CHECK(empty.snapshot().sessions.empty());
    PT_CHECK(empty.snapshot().handles.empty());
    PT_CHECK(empty.snapshot().jobs.empty());
    PT_REJECTED(empty, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id", empty.attach(P1));
    PT_REJECTED(empty, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                empty.detach_session(P1, G(1)));
    PT_REJECTED(empty, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                empty.finish_drain(P1, G(1)));
    PT_REJECTED(empty, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                empty.register_resource(P1, G(1), R1));
    PT_REJECTED(empty, calls, ErrorKind::InvalidArgument,
                "protocol: unknown entity slot", empty.bind_handle(S1));
    PT_REJECTED(empty, calls, ErrorKind::InvalidArgument,
                "protocol: unknown job id",
                empty.complete(J1, T(1), TestOp{1}));
    PT_REJECTED(empty, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                empty.try_write(P1, G(1), H(1, 1, 0), TestOp{1}));
    PT_CHECK(!empty.valid_handle(H(1, 1, 0)));
    const auto active = empty.active_session(P1);
    PT_ERROR(active, ErrorKind::InvalidArgument,
             "protocol: unknown plugin id");
    const auto view = empty.session(P1);
    PT_ERROR(view, ErrorKind::InvalidArgument,
             "protocol: unknown plugin id");
    const auto job = empty.job(J1);
    PT_ERROR(job, ErrorKind::InvalidArgument, "protocol: unknown job id");
    const auto handle = empty.handle_of(S1);
    PT_ERROR(handle, ErrorKind::InvalidArgument,
             "protocol: unknown entity slot");
    PT_CHECK(!empty.has_plugin(P1));
    PT_CHECK(!empty.has_job(J1));
    PT_CHECK(!empty.has_resource(R1));
    PT_CHECK(!empty.has_entity_slot(S1));

    // new_epoch() is global and does not depend on any table entry.
    PT_OK(empty.new_epoch());
    PT_CHECK(empty.epoch() == E(1));
    PT_INVARIANTS(empty);
    PT_CHECK(calls == 0);
}

PROTOCOL_TEST(deterministic_random_smoke_and_failure_hygiene)
{
    struct Lcg
    {
        std::uint64_t state;
        [[nodiscard]] std::uint64_t Next() noexcept
        {
            state = state * 6364136223846793005ULL + 1442695040888963407ULL;
            return state >> 33u;
        }
    };
    Lcg rng{0x9E3779B97F4A7C15ULL};
    int calls = 0;
    auto kernel = NewKernel(
        Config(/*allow_overlap=*/true, /*enable_direct_write=*/true,
               /*max_sess_gen=*/5000, /*max_slot_gen=*/5000,
               /*max_epoch=*/5000, /*max_ticket=*/5000),
        &calls, StandardLayout());

    const std::vector<PluginId> plugins = {P1, P2};
    const std::vector<ResourceSlotId> resources = {R1, R2};
    const std::vector<EntitySlotId> slots = {S1, S2, S3};
    const std::vector<JobId> jobs = {J1, J2, J3};

    const auto pick_plugin = [&]() -> PluginId {
        if (rng.Next() % 100 < 85)
        {
            const PluginId picked = plugins.at(static_cast<std::size_t>(
                rng.Next() % plugins.size()));
            return picked;
        }
        return P(static_cast<std::uint32_t>(rng.Next() % 4));
    };
    const auto pick_resource = [&]() -> ResourceSlotId {
        if (rng.Next() % 100 < 85)
        {
            const ResourceSlotId picked = resources.at(static_cast<std::size_t>(
                rng.Next() % resources.size()));
            return picked;
        }
        return R(static_cast<std::uint32_t>(rng.Next() % 4));
    };
    const auto pick_slot = [&]() -> EntitySlotId {
        if (rng.Next() % 100 < 85)
        {
            const EntitySlotId picked = slots.at(static_cast<std::size_t>(
                rng.Next() % slots.size()));
            return picked;
        }
        return S(static_cast<std::uint32_t>(rng.Next() % 5));
    };
    const auto pick_job = [&]() -> JobId {
        if (rng.Next() % 100 < 85)
        {
            const JobId picked = jobs.at(static_cast<std::size_t>(
                rng.Next() % jobs.size()));
            return picked;
        }
        return J(static_cast<std::uint32_t>(rng.Next() % 5));
    };
    const auto pick_generation = [&](PluginId plugin) -> SessionGeneration {
        // Bias toward generations that actually exist in the current state so
        // that success paths (detach/finish/register/submit/...) are exercised.
        if (rng.Next() % 100 < 80)
        {
            auto view = kernel.session(plugin);
            if (view)
            {
                const std::uint64_t roll = rng.Next() % 100;
                if (roll < 50 && view->active.has_value())
                {
                    return *view->active;
                }
                if (roll < 75 && !view->draining.empty())
                {
                    return view->draining.at(static_cast<std::size_t>(
                        rng.Next() % view->draining.size()));
                }
                if (roll < 90 && view->sess_gen.has_value())
                {
                    return *view->sess_gen;
                }
                if (!view->dead.empty())
                {
                    return view->dead.at(static_cast<std::size_t>(
                        rng.Next() % view->dead.size()));
                }
            }
        }
        return G(1 + rng.Next() % 6);
    };
    const auto pick_handle = [&]() -> EntityHandle {
        if (rng.Next() % 100 < 85)
        {
            // Prefer a genuinely valid handle when one exists, otherwise use
            // the current (possibly stale) token of a random slot.
            std::vector<EntityHandle> valid;
            valid.reserve(slots.size());
            for (const EntitySlotId candidate : slots)
            {
                auto current = kernel.handle_of(candidate);
                if (current && current->has_value() && kernel.valid_handle(**current))
                {
                    valid.push_back(**current);
                }
            }
            if (!valid.empty() && rng.Next() % 100 < 85)
            {
                return valid.at(static_cast<std::size_t>(
                    rng.Next() % valid.size()));
            }
            const EntitySlotId slot = slots.at(static_cast<std::size_t>(
                rng.Next() % slots.size()));
            auto current = kernel.handle_of(slot);
            if (current && current->has_value())
            {
                return **current;
            }
        }
        return H(static_cast<std::uint32_t>(1 + rng.Next() % 5),
                 static_cast<std::uint64_t>(1 + rng.Next() % 6),
                 rng.Next() % 3);
    };
    const auto pick_ticket = [&](JobId job) -> JobTicket {
        if (rng.Next() % 100 < 75)
        {
            auto view = kernel.job(job);
            if (view && view->ticket.has_value())
            {
                return *view->ticket;
            }
        }
        return T(1 + rng.Next() % 6);
    };
    const auto pick_delta = [&]() -> TestOp {
        return TestOp{static_cast<std::int64_t>(rng.Next() % 9) - 4};
    };
    // State-aware helpers: most job-path commands are aimed at a job that can
    // plausibly succeed, while a fixed share of calls stays fully random so
    // rejection handling is exercised continuously.
    const auto jobs_in_state = [&](JobState state) {
        std::vector<JobView<TestOp>> found;
        for (const JobId candidate : jobs)
        {
            auto view = kernel.job(candidate);
            if (view && view->state == state)
            {
                found.push_back(*view);
            }
        }
        return found;
    };
    const auto pick_active = [&]()
        -> std::optional<std::pair<PluginId, SessionGeneration>> {
        std::vector<std::pair<PluginId, SessionGeneration>> active;
        for (const PluginId candidate : plugins)
        {
            auto session = kernel.active_session(candidate);
            if (session && session->has_value())
            {
                active.emplace_back(candidate, **session);
            }
        }
        if (active.empty())
        {
            return std::nullopt;
        }
        return active.at(static_cast<std::size_t>(
            rng.Next() % active.size()));
    };

    constexpr int kIterations = 6000;
    int accepted = 0;
    int rejected = 0;
    int ok_attach = 0;
    int ok_submit = 0;
    int ok_complete = 0;
    int ok_reclaim = 0;
    int ok_commit = 0;
    int ok_write = 0;
    std::vector<int> attempts(13, 0);
    std::vector<int> successes(13, 0);

    for (int iteration = 0; iteration < kIterations; ++iteration)
    {
        const Snapshot before = kernel.snapshot();
        const int calls_before = calls;
        // Weighted command mix: plenty of valid-path traffic plus enough
        // invalid input, epoch rotations and direct writes to keep both
        // success and rejection hygiene under pressure.
        const std::uint64_t roll = rng.Next() % 100;
        std::uint64_t choice = 12;
        if (roll < 11)
        {
            choice = 0; // attach
        }
        else if (roll < 16)
        {
            choice = 1; // detach_session
        }
        else if (roll < 25)
        {
            choice = 2; // finish_drain
        }
        else if (roll < 31)
        {
            choice = 3; // register_resource
        }
        else if (roll < 37)
        {
            choice = 4; // unregister_resource
        }
        else if (roll < 55)
        {
            choice = 5; // bind_handle
        }
        else if (roll < 63)
        {
            choice = 6; // detach_handle
        }
        else if (roll < 65)
        {
            choice = 7; // new_epoch
        }
        else if (roll < 80)
        {
            choice = 8; // submit
        }
        else if (roll < 93)
        {
            choice = 9; // complete
        }
        else if (roll < 95)
        {
            choice = 10; // reclaim_done
        }
        else if (roll < 98)
        {
            choice = 11; // try_commit
        }
        const bool committing = (choice == 11 || choice == 12);
        bool ok = false;
        switch (choice)
        {
        case 0:
        {
            const PluginId p = pick_plugin();
            auto result = kernel.attach(p);
            ok = result.has_value();
            if (ok)
            {
                ++ok_attach;
            }
            break;
        }
        case 1:
        {
            const PluginId p = pick_plugin();
            ok = kernel.detach_session(p, pick_generation(p)).has_value();
            break;
        }
        case 2:
        {
            const PluginId p = pick_plugin();
            ok = kernel.finish_drain(p, pick_generation(p)).has_value();
            break;
        }
        case 3:
        {
            const PluginId p = pick_plugin();
            ok = kernel.register_resource(p, pick_generation(p),
                                          pick_resource())
                     .has_value();
            break;
        }
        case 4:
        {
            const PluginId p = pick_plugin();
            ok = kernel.unregister_resource(p, pick_generation(p),
                                            pick_resource())
                     .has_value();
            break;
        }
        case 5:
            ok = kernel.bind_handle(pick_slot()).has_value();
            break;
        case 6:
        {
            const EntitySlotId slot = pick_slot();
            auto current = kernel.handle_of(slot);
            EntityGeneration generation =
                (current && current->has_value())
                    ? (*current)->generation
                    : EG(1 + rng.Next() % 5);
            if (rng.Next() % 100 < 10)
            {
                generation = EG(1 + rng.Next() % 6);
            }
            ok = kernel.detach_handle(slot, generation).has_value();
            break;
        }
        case 7:
            ok = kernel.new_epoch().has_value();
            break;
        case 8:
        {
            PluginId p = pick_plugin();
            SessionGeneration g = pick_generation(p);
            const EntityHandle h = pick_handle();
            JobId job = pick_job();
            if (rng.Next() % 100 < 80)
            {
                const auto idle_jobs = jobs_in_state(JobState::Idle);
                if (!idle_jobs.empty())
                {
                    const auto &view =
                        idle_jobs.at(rng.Next() % idle_jobs.size());
                    job = view.job;
                    p = view.plugin;
                    auto active = kernel.active_session(p);
                    if (active && active->has_value())
                    {
                        g = **active;
                    }
                }
            }
            ok = kernel.submit(p, g, h, job).has_value();
            if (ok)
            {
                ++ok_submit;
            }
            break;
        }
        case 9:
        {
            JobId job = pick_job();
            JobTicket ticket = pick_ticket(job);
            if (rng.Next() % 100 < 85)
            {
                const auto pending = jobs_in_state(JobState::Pending);
                if (!pending.empty())
                {
                    const auto &view =
                        pending.at(rng.Next() % pending.size());
                    job = view.job;
                    ticket = view.ticket.value();
                }
            }
            ok = kernel.complete(job, ticket, pick_delta()).has_value();
            if (ok)
            {
                ++ok_complete;
            }
            break;
        }
        case 10:
        {
            PluginId p = pick_plugin();
            SessionGeneration g = pick_generation(p);
            JobId job = pick_job();
            if (rng.Next() % 100 < 85)
            {
                const auto done = jobs_in_state(JobState::Done);
                if (!done.empty())
                {
                    const auto &view = done.at(rng.Next() % done.size());
                    job = view.job;
                    p = view.plugin;
                    g = view.owner_gen.value();
                }
            }
            ok = kernel.reclaim_done(p, g, job).has_value();
            if (ok)
            {
                ++ok_reclaim;
            }
            break;
        }
        case 11:
        {
            PluginId p = pick_plugin();
            SessionGeneration g = pick_generation(p);
            JobId job = pick_job();
            if (rng.Next() % 100 < 85)
            {
                const auto done = jobs_in_state(JobState::Done);
                if (!done.empty())
                {
                    const auto &view = done.at(rng.Next() % done.size());
                    job = view.job;
                    p = view.plugin;
                    g = view.owner_gen.value();
                }
            }
            ok = kernel.try_commit(p, g, job).has_value();
            if (ok)
            {
                ++ok_commit;
            }
            break;
        }
        default: // 12: try_write
        {
            PluginId p = pick_plugin();
            SessionGeneration g = pick_generation(p);
            const EntityHandle h = pick_handle();
            if (rng.Next() % 100 < 80)
            {
                auto active = pick_active();
                if (active)
                {
                    p = active->first;
                    g = active->second;
                }
            }
            ok = kernel.try_write(p, g, h, pick_delta()).has_value();
            if (ok)
            {
                ++ok_write;
            }
            break;
        }
        }

        const std::string where = " (iteration " + std::to_string(iteration) +
                                  ", choice " + std::to_string(choice) + ")";
        if (ok)
        {
            ++accepted;
            if (committing)
            {
                if (calls != calls_before + 1)
                {
                    Fail(__FILE__, __LINE__,
                         "successful commit/write did not invoke commit exactly "
                         "once" +
                             where);
                }
            }
            else if (calls != calls_before)
            {
                Fail(__FILE__, __LINE__,
                     "non-committing success invoked commit" + where);
            }
        }
        else
        {
            ++rejected;
            if (calls != calls_before)
            {
                Fail(__FILE__, __LINE__,
                     "rejected operation invoked commit" + where);
            }
            if (!(kernel.snapshot() == before))
            {
                Fail(__FILE__, __LINE__,
                     "rejected operation changed the whole-state snapshot" +
                         where);
            }
        }
        ++attempts.at(static_cast<std::size_t>(choice));
        if (ok)
        {
            ++successes.at(static_cast<std::size_t>(choice));
        }

        const auto invariants = kernel.check_invariants();
        if (!invariants)
        {
            Fail(__FILE__, __LINE__,
                 "invariant broken" + where + ": " +
                     invariants.error().message);
            break;
        }

        // Counters are monotonic and move by at most one per command.
        const Snapshot after = kernel.snapshot();
        for (std::size_t i = 0; i < after.sessions.size(); ++i)
        {
            const std::optional<SessionGeneration> now = after.sessions.at(i).sess_gen;
            const std::optional<SessionGeneration> previous = before.sessions.at(i).sess_gen;
            const std::uint64_t now_raw = now.has_value() ? now->value() : 0u;
            const std::uint64_t previous_raw =
                previous.has_value() ? previous->value() : 0u;
            if (now_raw < previous_raw || now_raw > previous_raw + 1)
            {
                Fail(__FILE__, __LINE__,
                     "sessGen moved by more than one or decreased" + where);
            }
        }
        for (std::size_t i = 0; i < after.handles.size(); ++i)
        {
            const std::optional<EntityGeneration> now = after.handles.at(i).generation;
            const std::optional<EntityGeneration> previous =
                before.handles.at(i).generation;
            const std::uint64_t now_raw = now.has_value() ? now->value() : 0u;
            const std::uint64_t previous_raw =
                previous.has_value() ? previous->value() : 0u;
            if (now_raw < previous_raw || now_raw > previous_raw + 1)
            {
                Fail(__FILE__, __LINE__,
                     "handle generation moved by more than one or decreased" +
                         where);
            }
        }
        if (after.epoch.value() < before.epoch.value() ||
            after.epoch.value() > before.epoch.value() + 1)
        {
            Fail(__FILE__, __LINE__,
                 "epoch moved by more than one or decreased" + where);
        }
        for (std::size_t i = 0; i < after.jobs.size(); ++i)
        {
            const std::optional<JobTicket> now = after.jobs.at(i).ticket;
            const std::optional<JobTicket> previous = before.jobs.at(i).ticket;
            const std::uint64_t now_raw = now.has_value() ? now->value() : 0u;
            const std::uint64_t previous_raw =
                previous.has_value() ? previous->value() : 0u;
            if (now_raw < previous_raw || now_raw > previous_raw + 1)
            {
                Fail(__FILE__, __LINE__,
                     "job ticket moved by more than one or decreased" + where);
            }
        }
        if (FailureCount() != 0)
        {
            break; // keep the output focused on the first failing iteration
        }
    }

    std::cout << "    random smoke: " << accepted << " accepted, " << rejected
              << " rejected; commit=" << ok_commit << " write=" << ok_write
              << " attach=" << ok_attach << " submit=" << ok_submit
              << " complete=" << ok_complete << " reclaim=" << ok_reclaim
              << '\n';
    for (std::size_t op = 0; op < attempts.size(); ++op)
    {
        std::cout << "      op " << op << ": " << successes.at(op) << '/'
                  << attempts.at(op) << " succeeded\n";
    }
    PT_CHECK(accepted > 500);
    PT_CHECK(rejected > 500);
    PT_CHECK(ok_attach > 0);
    PT_CHECK(ok_submit > 0);
    PT_CHECK(ok_complete > 0);
    PT_CHECK(ok_reclaim > 0);
    PT_CHECK(ok_commit > 0);
    PT_CHECK(ok_write > 0);
    PT_INVARIANTS(kernel);
}
