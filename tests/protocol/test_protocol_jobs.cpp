// Asynchronous job path: submit / ticket / complete / reclaim / commit gates
// (U3/U4/U5/U6).

#include "protocol_test_support.h"

using namespace protocol_test;

PROTOCOL_TEST(five_step_async_commit_success_semantics)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, SingleLayout());
    const Snapshot initial = kernel.snapshot();
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);

    // Step 3: submit issues ticket 1 and captures (p, g, h).
    const auto ticket = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_CHECK(ticket.value() == 1);
    PT_CHECK(calls == 0);
    auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.job == J1);
    PT_CHECK(job.plugin == P1);
    PT_CHECK(job.state == JobState::Pending);
    PT_CHECK(job.ticket == ticket);
    PT_CHECK(job.owner_gen == g);
    PT_CHECK(job.owner_handle == h);
    PT_CHECK(!job.payload.has_value());
    PT_CHECK(!job.confirmed_ticket.has_value());
    PT_CHECK(kernel.memory() == initial.memory);
    auto snap = kernel.snapshot();
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.sessions.at(0).last_writer.has_value());
    PT_CHECK(!snap.handle_last_write.has_value());
    PT_INVARIANTS(kernel);

    // A pending job is busy: no second submit, no reclaim, no commit.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is busy", kernel.submit(P1, g, h, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done", kernel.reclaim_done(P1, g, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done", kernel.try_commit(P1, g, J1));

    // Step 4: complete accepts the current ticket exactly once.
    PT_OK(kernel.complete(J1, ticket, TestOp{7}));
    PT_CHECK(calls == 0);
    job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Done);
    PT_REQUIRE(job.payload.has_value());
    PT_CHECK(job.payload->delta == 7);
    PT_CHECK(job.confirmed_ticket == ticket);
    PT_CHECK(job.ticket == ticket);
    PT_CHECK(job.owner_gen == g);
    PT_CHECK(job.owner_handle == h);
    PT_CHECK(kernel.memory().value == 0);
    PT_INVARIANTS(kernel);

    // A done job is busy too; a pending-only complete rejects repeats.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is busy", kernel.submit(P1, g, h, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not pending",
                kernel.complete(J1, ticket, TestOp{500}));
    job = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(job.payload.has_value());
    PT_CHECK(job.payload->delta == 7);

    // Step 5: try_commit has no op parameter; it commits the accepted payload.
    PT_OK(kernel.try_commit(P1, g, J1));
    PT_CHECK(calls == 1);
    PT_CHECK(kernel.memory().value == 7);
    job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Idle);
    PT_CHECK(job.ticket == T(1));
    PT_CHECK(!job.payload.has_value());
    PT_CHECK(!job.confirmed_ticket.has_value());
    PT_CHECK(!job.owner_gen.has_value());
    PT_CHECK(!job.owner_handle.has_value());
    snap = kernel.snapshot();
    PT_REQUIRE(snap.last_commit.has_value());
    PT_CHECK(snap.last_commit->plugin == P1);
    PT_CHECK(snap.last_commit->generation == g);
    PT_CHECK(snap.last_commit->handle == h);
    PT_CHECK(snap.sessions.at(0).last_writer == g);
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(*snap.handle_last_write == h);
    PT_CHECK(snap.epoch == E(0));
    PT_CHECK(snap.sessions.at(0).active == g);
    PT_CHECK(snap.handles.at(0).live);
    PT_INVARIANTS(kernel);

    // The consumed job is idle again and cannot be committed a second time.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done", kernel.try_commit(P1, g, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not pending",
                kernel.complete(J1, ticket, TestOp{9}));
    PT_CHECK(calls == 1);
    PT_CHECK(kernel.memory().value == 7);

    // The ticket high-water mark is retained: the next submit issues 2.
    const auto next_ticket = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_CHECK(next_ticket.value() == 2);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(2));
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Pending);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(tickets_are_monotonic_and_stale_or_duplicate_completions_are_rejected)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, StandardLayout());

    // Ticket 0 is not representable: the raw boundary funnel rejects it.
    PT_CHECK(!JobTicket::TryFromValue(0).has_value());

    // A never-submitted job rejects every completion.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not pending",
                kernel.complete(J2, T(1), TestOp{1}));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown job id",
                kernel.complete(J_UNKNOWN, T(1), TestOp{1}));

    const auto ready = PreparePending(kernel);
    // Wrong tickets while pending: a future ticket and a far value are stale
    // and leave the pending job without a payload (zero is not representable).
    PT_CHECK(!JobTicket::TryFromValue(0).has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: ticket is stale",
                kernel.complete(J1, T(2), TestOp{1}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: ticket is stale",
                kernel.complete(J1, T(99), TestOp{1}));
    auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Pending);
    PT_CHECK(!job.payload.has_value());
    PT_CHECK(!job.confirmed_ticket.has_value());
    PT_CHECK(job.ticket == ready.ticket);
    PT_INVARIANTS(kernel);

    // The current ticket is accepted exactly once.
    PT_OK(kernel.complete(J1, T(1), TestOp{10}));
    job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Done);
    PT_REQUIRE(job.payload.has_value());
    PT_CHECK(job.payload->delta == 10);
    PT_CHECK(job.confirmed_ticket == T(1));
    PT_CHECK(job.owner_gen == ready.generation);
    PT_CHECK(job.owner_handle == ready.handle);
    PT_CHECK(kernel.memory().value == 0);

    // Repeating the same ticket (even with a different payload) must not
    // overwrite the sealed payload or rerun any transition.
    const Snapshot done = kernel.snapshot();
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not pending",
                kernel.complete(J1, T(1), TestOp{999}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not pending",
                kernel.complete(J1, T(1), TestOp{-999}));
    PT_CHECK(kernel.snapshot() == done);
    job = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(job.payload.has_value());
    PT_CHECK(job.payload->delta == 10);
    PT_CHECK(calls == 0);

    // Commit, then resubmit: the ticket strictly increases to 2.
    PT_OK(kernel.try_commit(P1, ready.generation, J1));
    PT_CHECK(kernel.memory().value == 10);
    PT_CHECK(calls == 1);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(1));
    const auto ticket2 = PT_VALUE(kernel.submit(P1, ready.generation,
                                                ready.handle, J1));
    PT_CHECK(ticket2.value() == 2);
    const Snapshot pending2 = kernel.snapshot();

    // A late completion carrying the old ticket must not complete the new task.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: ticket is stale",
                kernel.complete(J1, T(1), TestOp{-5}));
    // A far/future ticket is stale as well.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: ticket is stale",
                kernel.complete(J1, T(3), TestOp{-5}));
    // The new pending job cannot be committed and no state changed.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.try_commit(P1, ready.generation, J1));
    PT_CHECK(kernel.snapshot() == pending2);
    PT_CHECK(kernel.memory().value == 10);
    PT_CHECK(calls == 1);
    job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Pending);
    PT_CHECK(!job.payload.has_value());
    PT_CHECK(!job.confirmed_ticket.has_value());

    // Only ticket 2 completes the second task; its payload is the one committed.
    PT_OK(kernel.complete(J1, T(2), TestOp{5}));
    PT_OK(kernel.try_commit(P1, ready.generation, J1));
    PT_CHECK(kernel.memory().value == 15);
    PT_CHECK(calls == 2);
    const auto ticket3 = PT_VALUE(kernel.submit(P1, ready.generation,
                                                ready.handle, J1));
    PT_CHECK(ticket3.value() == 3);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(3));
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(complete_accepts_events_after_session_or_handle_invalidation)
{
    // (a) Handle detached while the job is pending: Complete still accepts the
    // event (it only checks pending + ticket), but TryCommit rejects the dead
    // captured handle without invoking commit.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(), &calls, SingleLayout());
        const auto ready = PreparePending(kernel);
        PT_OK(kernel.detach_handle(S1, ready.handle.generation));
        PT_OK(kernel.complete(J1, ready.ticket, TestOp{3}));
        const auto job = PT_VALUE(kernel.job(J1));
        PT_CHECK(job.state == JobState::Done);
        PT_REQUIRE(job.payload.has_value());
        PT_CHECK(job.payload->delta == 3);
        PT_CHECK(job.confirmed_ticket == ready.ticket);
        PT_CHECK(job.owner_handle == ready.handle);
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_commit(P1, ready.generation, J1));
        PT_CHECK(kernel.memory() == TestMemory{0});
        PT_CHECK(calls == 0);
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);

        // ReclaimDone does not require a valid handle or an active session.
        PT_OK(kernel.reclaim_done(P1, ready.generation, J1));
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
        PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == ready.ticket);
        PT_INVARIANTS(kernel);
    }

    // (b) Session detached while the job is pending: Complete still accepts it;
    // committing old work under the old generation or under a new generation
    // is rejected, and only the owner generation can reclaim the done job.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(), &calls, SingleLayout());
        const auto ready = PreparePending(kernel);
        PT_OK(kernel.detach_session(P1, ready.generation));
        PT_OK(kernel.complete(J1, ready.ticket, TestOp{4}));
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
        const auto done_job = PT_VALUE(kernel.job(J1));
        PT_REQUIRE(done_job.payload.has_value());
        PT_CHECK(done_job.payload->delta == 4);
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: session is not active",
                    kernel.try_commit(P1, ready.generation, J1));
        PT_CHECK(kernel.memory() == TestMemory{0});
        PT_CHECK(calls == 0);

        PT_OK(kernel.finish_drain(P1, ready.generation));
        const auto g2 = PT_VALUE(kernel.attach(P1));
        PT_CHECK(g2.value() == 2);
        PT_CHECK(kernel.valid_handle(ready.handle));
        PT_REJECTED(kernel, calls, ErrorKind::Permission,
                    "protocol: job owner mismatch",
                    kernel.try_commit(P1, g2, J1));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: session is not active",
                    kernel.try_commit(P1, ready.generation, J1));
        PT_CHECK(kernel.memory() == TestMemory{0});
        PT_CHECK(calls == 0);

        // The owner generation can still reclaim without an active session.
        PT_OK(kernel.reclaim_done(P1, ready.generation, J1));
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
        PT_INVARIANTS(kernel);
    }

    // (c) Epoch advanced while the job is pending: Complete accepts it, the
    // capture is not retroactively re-minted, and TryCommit rejects it even if
    // the handle slot has been rebound in the new epoch.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(), &calls, SingleLayout());
        const auto ready = PreparePending(kernel);
        PT_OK(kernel.new_epoch());
        PT_OK(kernel.complete(J1, ready.ticket, TestOp{8}));
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_commit(P1, ready.generation, J1));
        PT_OK(kernel.detach_handle(S1, ready.handle.generation));
        PT_OK(kernel.bind_handle(S1));
        const auto rebound = HandleOf(kernel, S1);
        PT_CHECK(rebound == H(1, 2, 1));
        PT_CHECK(kernel.valid_handle(rebound));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_commit(P1, ready.generation, J1));
        PT_CHECK(kernel.memory() == TestMemory{0});
        PT_CHECK(calls == 0);
        PT_CHECK(PT_VALUE(kernel.job(J1)).owner_handle == ready.handle);
        PT_INVARIANTS(kernel);
    }
}

PROTOCOL_TEST(reclaim_done_rules_and_old_generation_isolation)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true), &calls,
                            StandardLayout());
    const auto ready = PreparePending(kernel); // J1 owns P1/g1/h, ticket 1

    // Pending jobs cannot be reclaimed; zero generation is invalid.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.reclaim_done(P1, ready.generation, J1));
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.reclaim_done(P1, G(2), J1));

    PT_OK(kernel.complete(J1, ready.ticket, TestOp{6}));
    // A direct write sets commit ghosts while the job is Done; reclaim must
    // leave mem, lastCommit, lastWriter, handleLastWrite and the session alone.
    PT_OK(kernel.try_write(P1, ready.generation, ready.handle, TestOp{100}));
    PT_CHECK(kernel.memory().value == 100);
    PT_CHECK(calls == 1);
    const Snapshot before_reclaim = kernel.snapshot();

    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.reclaim_done(P2, ready.generation, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.reclaim_done(P1, G(2), J1));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                kernel.reclaim_done(P_UNKNOWN, ready.generation, J1));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown job id",
                kernel.reclaim_done(P1, ready.generation, J_UNKNOWN));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.reclaim_done(P1, ready.generation, J2));

    PT_OK(kernel.reclaim_done(P1, ready.generation, J1));
    auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Idle);
    PT_CHECK(job.ticket == T(1));
    PT_CHECK(!job.owner_gen.has_value());
    PT_CHECK(!job.owner_handle.has_value());
    PT_CHECK(!job.payload.has_value());
    PT_CHECK(!job.confirmed_ticket.has_value());
    auto after = kernel.snapshot();
    PT_CHECK(after.last_commit == before_reclaim.last_commit);
    PT_CHECK(after.handle_last_write == before_reclaim.handle_last_write);
    PT_CHECK(after.sessions == before_reclaim.sessions);
    PT_CHECK(after.handles == before_reclaim.handles);
    PT_CHECK(after.epoch == before_reclaim.epoch);
    PT_CHECK(after.memory == before_reclaim.memory);
    PT_CHECK(after.jobs.at(1) == before_reclaim.jobs.at(1));
    PT_CHECK(after.jobs.at(2) == before_reclaim.jobs.at(2));
    PT_INVARIANTS(kernel);

    // Repeated reclaim, the old completion and TryCommit are all rejected and
    // the idle row is unchanged.
    const Snapshot idle = kernel.snapshot();
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.reclaim_done(P1, ready.generation, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not pending",
                kernel.complete(J1, ready.ticket, TestOp{9}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.try_commit(P1, ready.generation, J1));
    PT_CHECK(kernel.snapshot() == idle);
    PT_CHECK(kernel.memory().value == 100);
    PT_CHECK(calls == 1);

    // New generation, new task: the old generation cannot submit or complete,
    // and cannot reclaim the new task once it is done.
    PT_OK(kernel.detach_session(P1, ready.generation));
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.submit(P1, ready.generation, ready.handle, J1));
    const auto ticket2 = PT_VALUE(kernel.submit(P1, g2, ready.handle, J1));
    PT_CHECK(ticket2.value() == 2);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.reclaim_done(P1, ready.generation, J1));
    PT_OK(kernel.complete(J1, ticket2, TestOp{7}));

    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.reclaim_done(P1, ready.generation, J1));
    job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Done);
    PT_CHECK(job.ticket == T(2));
    PT_CHECK(job.owner_gen == g2);
    PT_REQUIRE(job.payload.has_value());
    PT_CHECK(job.payload->delta == 7);

    // The new owner generation commits normally; old-generation TryCommit fails
    // its session gate and does not disturb the new generation.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_commit(P1, ready.generation, J1));
    PT_OK(kernel.try_commit(P1, g2, J1));
    PT_CHECK(kernel.memory().value == 107);
    PT_CHECK(calls == 2);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(2));
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(job_ticket_bound_is_fail_closed)
{
    int calls = 0;
    auto kernel = NewKernel(
        Config(false, true, 4, 4, 4, /*max_ticket=*/2), &calls,
        SingleLayout());
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);

    // Move through tickets 1 and 2, consuming each task.
    const auto t1 = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_CHECK(t1.value() == 1);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done", kernel.try_commit(P1, g, J1));
    PT_OK(kernel.complete(J1, t1, TestOp{1}));
    PT_OK(kernel.try_commit(P1, g, J1));
    const auto t2 = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_CHECK(t2.value() == 2);
    PT_OK(kernel.complete(J1, t2, TestOp{2}));
    PT_OK(kernel.try_commit(P1, g, J1));
    PT_CHECK(kernel.memory().value == 3);
    PT_CHECK(calls == 2);

    // At ticket == max_ticket the next Submit is rejected with no wrap and no
    // partial write.
    const Snapshot at_bound = kernel.snapshot();
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job ticket bound exhausted",
                kernel.submit(P1, g, h, J1));
    PT_CHECK(kernel.snapshot() == at_bound);
    const auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Idle);
    PT_CHECK(job.ticket == T(2));
    PT_CHECK(!job.owner_gen.has_value());
    PT_CHECK(!job.payload.has_value());
    PT_INVARIANTS(kernel);

    // max_ticket = 0 rejects the very first Submit and keeps the job idle.
    int zero_calls = 0;
    auto zero = NewKernel(Config(false, true, 4, 4, 4, /*max_ticket=*/0),
                          &zero_calls, SingleLayout());
    const auto zg = PT_VALUE(zero.attach(P1));
    PT_OK(zero.bind_handle(S1));
    const auto zh = HandleOf(zero, S1);
    PT_REJECTED(zero, zero_calls, ErrorKind::Conflict,
                "protocol: job ticket bound exhausted",
                zero.submit(P1, zg, zh, J1));
    PT_CHECK(PT_VALUE(zero.job(J1)).state == JobState::Idle);
    PT_CHECK(!PT_VALUE(zero.job(J1)).ticket.has_value());
    PT_INVARIANTS(zero);
    PT_CHECK(zero_calls == 0);
}

PROTOCOL_TEST(submit_guard_priority_and_failure_hygiene)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, StandardLayout());
    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h1 = HandleOf(kernel, S1);

    // Make P2 active with its own generation and handle first (attaching and
    // binding later would clear the commit ghosts observed below).
    const auto p2g = PT_VALUE(kernel.attach(P2));
    PT_CHECK(p2g.value() == 1);
    PT_OK(kernel.bind_handle(S2));
    const auto h2 = HandleOf(kernel, S2);

    // Direct write last so the commit ghosts are non-trivial before Submit.
    PT_OK(kernel.try_write(P1, g1, h1, TestOp{10}));
    PT_CHECK(calls == 1);
    const Snapshot ghosts = kernel.snapshot();
    PT_REQUIRE(ghosts.last_commit.has_value());
    PT_REQUIRE(ghosts.handle_last_write.has_value());
    PT_CHECK(ghosts.sessions.at(0).last_writer == g1);

    // Unknown identifiers are validated first and never inserted.
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                kernel.submit(P_UNKNOWN, g1, h1, J1));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown job id",
                kernel.submit(P1, g1, h1, J_UNKNOWN));
    PT_CHECK(!kernel.has_plugin(P_UNKNOWN));
    PT_CHECK(!kernel.has_job(J_UNKNOWN));
    PT_CHECK(kernel.snapshot() == ghosts);

    // The session generation must be currently active; zero is not
    // representable (TryFromValue(0) is nullopt).
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.submit(P1, G(2), h1, J1));
    PT_CHECK(kernel.snapshot() == ghosts);

    // P2 is active with its own generation and handle; J1/J2 belong to P1, so
    // the session gate passes and the static jobPlugin binding rejects.
    const Snapshot before_owner_checks = ghosts;
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.submit(P2, p2g, h2, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.submit(P2, p2g, h2, J2));

    // Invalid handle variants on P1's idle job.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.submit(P1, g1, H(1, 2, 0), J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.submit(P1, g1, H(3, 1, 0), J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.submit(P1, g1, H(99, 1, 0), J1));
    PT_CHECK(!EntitySlotId::TryFromValue(0).has_value());
    PT_CHECK(!EntityGeneration::TryFromValue(0).has_value());
    PT_CHECK(kernel.snapshot() == before_owner_checks);

    // Accepted Submit changes only the target job row.
    const auto t1 = PT_VALUE(kernel.submit(P1, g1, h1, J1));
    PT_CHECK(t1.value() == 1);
    const Snapshot after_submit = kernel.snapshot();
    PT_CHECK(after_submit.last_commit == before_owner_checks.last_commit);
    PT_CHECK(after_submit.handle_last_write ==
             before_owner_checks.handle_last_write);
    PT_CHECK(after_submit.sessions == before_owner_checks.sessions);
    PT_CHECK(after_submit.handles == before_owner_checks.handles);
    PT_CHECK(after_submit.epoch == before_owner_checks.epoch);
    PT_CHECK(after_submit.memory == before_owner_checks.memory);
    PT_CHECK(after_submit.jobs.at(1) == before_owner_checks.jobs.at(1));
    PT_CHECK(after_submit.jobs.at(2) == before_owner_checks.jobs.at(2));
    PT_CHECK(after_submit.sessions.at(0).last_writer == g1);
    const JobView<TestOp> &row = after_submit.jobs.at(0);
    PT_CHECK(row.state == JobState::Pending);
    PT_CHECK(row.ticket == T(1));
    PT_CHECK(row.owner_gen == g1);
    PT_CHECK(row.owner_handle == h1);
    PT_CHECK(!row.payload.has_value());
    PT_CHECK(!row.confirmed_ticket.has_value());
    PT_CHECK(calls == 1);
    PT_INVARIANTS(kernel);

    // Busy job (pending and done) rejects Submit without touching the row.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is busy", kernel.submit(P1, g1, h1, J1));
    PT_OK(kernel.complete(J1, t1, TestOp{1}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is busy", kernel.submit(P1, g1, h1, J1));
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
    PT_CHECK(kernel.memory() == before_owner_checks.memory);
    PT_INVARIANTS(kernel);
}
