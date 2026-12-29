// Handle generation, epoch and ghost-lifecycle tests (U2/U5).

#include "protocol_test_support.h"

using namespace protocol_test;

PROTOCOL_TEST(handle_bind_and_detach_lifecycle)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, StandardLayout());

    // Never-bound slots have no issued generation: handle_of returns ok(nullopt)
    // and the snapshot view maps the zero generation to nullopt. A zero
    // generation token is not representable by the strong types.
    const auto zero = PT_VALUE(kernel.handle_of(S1));
    PT_CHECK(!zero.has_value());
    PT_CHECK(!PT_VALUE(kernel.handle_of(S2)).has_value());
    PT_CHECK(kernel.epoch() == E(0));
    PT_CHECK(!kernel.snapshot().handles.at(0).generation.has_value());
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());
    PT_CHECK(!EntityGeneration::TryFromValue(0).has_value());
    PT_CHECK(!EntitySlotId::TryFromValue(0).has_value());

    PT_OK(kernel.bind_handle(S1));
    const auto h1 = HandleOf(kernel, S1);
    PT_CHECK(h1 == H(1, 1, 0));
    PT_CHECK(kernel.valid_handle(h1));
    PT_CHECK((kernel.snapshot().handles.at(0) == HandleSlotView{S1, true, EG(1)}));
    PT_CHECK((kernel.snapshot().handles.at(1) == HandleSlotView{S2, false, std::nullopt}));

    // valid_handle is the exact four-conjunct predicate. The zero-generation and
    // zero-slot inputs of the old runtime negatives cannot be constructed
    // anymore (TryFromValue(0) is nullopt); the remaining conjuncts are
    // exercised with representable tokens.
    PT_CHECK(!kernel.valid_handle(H(1, 2, 0)));
    PT_CHECK(!kernel.valid_handle(H(1, 1, 1)));
    PT_CHECK(!kernel.valid_handle(H(2, 1, 0)));
    PT_CHECK(!kernel.valid_handle(H(3, 1, 0)));
    PT_CHECK(!kernel.valid_handle(H(99, 1, 0)));

    // Binding a live slot or detaching with a wrong generation fails. A zero
    // generation cannot be passed to the typed API at all.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: entity slot already live",
                kernel.bind_handle(S1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is stale", kernel.detach_handle(S1, EG(2)));

    // Detach keeps the generation, makes the handle invalid forever and needs
    // the matching generation.
    PT_OK(kernel.detach_handle(S1, EG(1)));
    const auto dead = HandleOf(kernel, S1);
    PT_CHECK(dead == H(1, 1, 0));
    PT_CHECK(!kernel.valid_handle(dead));
    PT_CHECK(!kernel.snapshot().handles.at(0).live);
    PT_CHECK(kernel.snapshot().handles.at(0).generation == EG(1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is stale", kernel.detach_handle(S1, EG(1)));

    // Rebind issues generation 2; the old token never becomes valid again.
    PT_OK(kernel.bind_handle(S1));
    const auto h2 = HandleOf(kernel, S1);
    PT_CHECK(h2 == H(1, 2, 0));
    PT_CHECK(kernel.valid_handle(h2));
    PT_CHECK(!kernel.valid_handle(h1));

    // Unknown slots are rejected and never inserted.
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown entity slot", kernel.bind_handle(S_UNKNOWN));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown entity slot",
                kernel.detach_handle(S_UNKNOWN, EG(1)));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown entity slot", kernel.handle_of(S_UNKNOWN));
    PT_CHECK(!kernel.has_entity_slot(S_UNKNOWN));
    PT_CHECK(kernel.snapshot().handles.size() == 3);

    // Handles are independent of sessions: no attach happened in this test.
    PT_CHECK(!PT_VALUE(kernel.active_session(P1)).has_value());
    PT_INVARIANTS(kernel);
    PT_CHECK(calls == 0);
}

PROTOCOL_TEST(epoch_rotation_invalidates_old_epoch_handles)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, SingleLayout());
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto old_epoch_handle = HandleOf(kernel, S1);
    PT_CHECK(old_epoch_handle == H(1, 1, 0));
    PT_OK(kernel.try_write(P1, g, old_epoch_handle, TestOp{1}));
    PT_CHECK(kernel.memory().value == 1);
    PT_CHECK(kernel.snapshot().last_commit.has_value());
    PT_CHECK(kernel.snapshot().handle_last_write.has_value());

    // Advancing the epoch invalidates every handle minted in the old epoch and
    // clears lastCommit and handleLastWrite, while keeping live/gen intact.
    PT_OK(kernel.new_epoch());
    PT_CHECK(kernel.epoch() == E(1));
    PT_CHECK(!kernel.valid_handle(old_epoch_handle));
    const auto rotated = HandleOf(kernel, S1);
    PT_CHECK(rotated == H(1, 1, 1));
    PT_CHECK(rotated.generation == old_epoch_handle.generation);
    PT_CHECK(kernel.valid_handle(rotated));
    auto snap = kernel.snapshot();
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.handle_last_write.has_value());
    PT_CHECK(snap.sessions.at(0).last_writer == g); // NewEpoch does not clear it
    PT_CHECK(snap.handles.at(0).live);
    PT_CHECK(snap.handles.at(0).generation == EG(1));
    PT_INVARIANTS(kernel);

    // Old-epoch tokens are rejected by the completion path and direct writes.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.submit(P1, g, old_epoch_handle, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, old_epoch_handle, TestOp{2}));
    PT_CHECK(kernel.memory().value == 1);
    PT_CHECK(calls == 1);

    // The new-epoch token is accepted.
    const auto ticket = PT_VALUE(kernel.submit(P1, g, rotated, J1));
    PT_CHECK(ticket.value() == 1);
    PT_CHECK(PT_VALUE(kernel.job(J1)).owner_handle == rotated);
    PT_INVARIANTS(kernel);

    // DetachHandle is addressed by (slot, generation), so an old-epoch token's
    // slot can still be detached by its generation; the handle stays invalid.
    PT_OK(kernel.detach_handle(S1, EG(1)));
    PT_CHECK(!kernel.valid_handle(rotated));
    PT_CHECK(!kernel.valid_handle(old_epoch_handle));
    PT_CHECK(PT_VALUE(kernel.job(J1)).owner_handle == rotated);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(handle_generation_and_epoch_bounds_are_fail_closed)
{
    // max_slot_gen = 2.
    {
        int calls = 0;
        auto kernel = NewKernel(
            Config(false, true, 8, /*max_slot_gen=*/2, 8, 8), &calls,
            SingleLayout());
        PT_OK(kernel.bind_handle(S1));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: entity slot already live",
                    kernel.bind_handle(S1));
        PT_OK(kernel.detach_handle(S1, EG(1)));
        PT_OK(kernel.bind_handle(S1));

        // While live, slotLive is reported before counter exhaustion.
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: entity slot already live",
                    kernel.bind_handle(S1));
        const auto h_at_bound = HandleOf(kernel, S1);
        PT_CHECK(h_at_bound == H(1, 2, 0));
        PT_CHECK(kernel.valid_handle(h_at_bound));
        PT_OK(kernel.detach_handle(S1, EG(2)));

        const Snapshot at_bound = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: entity generation bound exhausted",
                    kernel.bind_handle(S1));
        PT_CHECK(kernel.snapshot() == at_bound);
        PT_CHECK(HandleOf(kernel, S1).generation.value() == 2);
        PT_CHECK(!kernel.valid_handle(H(1, 2, 0)));
        PT_INVARIANTS(kernel);
        PT_CHECK(calls == 0);
    }

    // max_slot_gen = 0: the first bind is already rejected.
    {
        int calls = 0;
        auto kernel = NewKernel(
            Config(false, true, 8, /*max_slot_gen=*/0, 8, 8), &calls,
            SingleLayout());
        const Snapshot initial = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: entity generation bound exhausted",
                    kernel.bind_handle(S1));
        PT_CHECK(kernel.snapshot() == initial);
        PT_CHECK(!PT_VALUE(kernel.handle_of(S1)).has_value());
        PT_CHECK(!EntityGeneration::TryFromValue(0).has_value());
        PT_INVARIANTS(kernel);
    }

    // max_epoch = 2.
    {
        int calls = 0;
        auto kernel = NewKernel(
            Config(false, true, 8, 8, /*max_epoch=*/2, 8), &calls,
            SingleLayout());
        PT_OK(kernel.new_epoch());
        PT_CHECK(kernel.epoch() == E(1));
        PT_OK(kernel.new_epoch());
        PT_CHECK(kernel.epoch() == E(2));
        const Snapshot at_bound = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: epoch bound exhausted", kernel.new_epoch());
        PT_CHECK(kernel.snapshot() == at_bound);
        PT_CHECK(kernel.epoch() == E(2));
        PT_INVARIANTS(kernel);
        PT_CHECK(calls == 0);
    }

    // max_epoch = 0: NewEpoch is always rejected and epoch stays 0.
    {
        int calls = 0;
        auto kernel = NewKernel(
            Config(false, true, 8, 8, /*max_epoch=*/0, 8), &calls,
            SingleLayout());
        const Snapshot initial = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: epoch bound exhausted", kernel.new_epoch());
        PT_CHECK(kernel.snapshot() == initial);
        PT_CHECK(kernel.epoch() == E(0));
        PT_INVARIANTS(kernel);
    }
}

PROTOCOL_TEST(lifecycle_actions_clear_diagnostic_ghosts_as_specified)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, StandardLayout());
    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h1 = HandleOf(kernel, S1);

    // First direct write: all three commit ghosts are recorded.
    PT_OK(kernel.try_write(P1, g1, h1, TestOp{5}));
    PT_CHECK(kernel.memory().value == 5);
    PT_CHECK(calls == 1);
    auto snap = kernel.snapshot();
    PT_REQUIRE(snap.last_commit.has_value());
    PT_CHECK(snap.last_commit->plugin == P1);
    PT_CHECK(snap.last_commit->generation == g1);
    PT_CHECK(snap.last_commit->handle == h1);
    PT_CHECK(snap.sessions.at(0).last_writer == g1);
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(*snap.handle_last_write == h1);
    PT_INVARIANTS(kernel);

    // Bind clears lastCommit and handleLastWrite but not lastWriter.
    PT_OK(kernel.bind_handle(S2));
    snap = kernel.snapshot();
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.handle_last_write.has_value());
    PT_CHECK(snap.sessions.at(0).last_writer == g1);
    PT_CHECK(snap.handles.at(1).live);
    PT_INVARIANTS(kernel);

    // DetachHandle clears the two handle/commit ghosts; lastWriter stays until
    // the session itself is detached.
    PT_OK(kernel.try_write(P1, g1, h1, TestOp{5}));
    PT_CHECK(kernel.memory().value == 10);
    PT_CHECK(kernel.snapshot().last_commit.has_value());
    PT_OK(kernel.detach_handle(S2, EG(1)));
    snap = kernel.snapshot();
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.handle_last_write.has_value());
    PT_CHECK(snap.sessions.at(0).last_writer == g1);
    PT_INVARIANTS(kernel);

    // NewEpoch clears lastCommit and handleLastWrite but not lastWriter.
    PT_OK(kernel.try_write(P1, g1, h1, TestOp{20}));
    PT_CHECK(kernel.memory().value == 30);
    PT_CHECK(calls == 3);
    PT_OK(kernel.new_epoch());
    snap = kernel.snapshot();
    PT_CHECK(snap.epoch.value() == 1);
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.handle_last_write.has_value());
    PT_CHECK(snap.sessions.at(0).last_writer == g1);
    PT_CHECK(!kernel.valid_handle(h1));
    PT_INVARIANTS(kernel);

    // detach_handle still uses (slot, generation); rebinding in epoch 1 yields
    // generation 2 / epoch 1.
    PT_OK(kernel.detach_handle(S1, EG(1)));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is stale",
                kernel.detach_handle(S1, EG(1)));
    PT_OK(kernel.bind_handle(S1));
    const auto h2 = HandleOf(kernel, S1);
    PT_CHECK(h2 == H(1, 2, 1));
    PT_CHECK(kernel.valid_handle(h2));

    // A direct write sets all ghosts; DetachSession clears lastCommit and
    // lastWriter only, leaving handleLastWrite on the still-live handle.
    PT_OK(kernel.try_write(P1, g1, h2, TestOp{20}));
    PT_CHECK(kernel.memory().value == 50);
    PT_CHECK(calls == 4);
    PT_OK(kernel.detach_session(P1, g1));
    snap = kernel.snapshot();
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.sessions.at(0).last_writer.has_value());
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(*snap.handle_last_write == h2);
    PT_CHECK(kernel.valid_handle(h2));
    PT_CHECK(snap.handles.at(0).live);
    PT_INVARIANTS(kernel);

    // FinishDrain does not touch ghosts, and Attach does not clear
    // handleLastWrite (only lastCommit and lastWriter[p], which are already
    // clear here).
    PT_OK(kernel.finish_drain(P1, g1));
    snap = kernel.snapshot();
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(*snap.handle_last_write == h2);
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    snap = kernel.snapshot();
    PT_CHECK(!snap.last_commit.has_value());
    PT_CHECK(!snap.sessions.at(0).last_writer.has_value());
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(*snap.handle_last_write == h2);
    PT_INVARIANTS(kernel);

    // Final direct write on the new generation records the new ghosts.
    PT_OK(kernel.try_write(P1, g2, h2, TestOp{5}));
    snap = kernel.snapshot();
    PT_REQUIRE(snap.last_commit.has_value());
    PT_REQUIRE(snap.handle_last_write.has_value());
    PT_CHECK(snap.last_commit->generation == g2);
    PT_CHECK(snap.last_commit->handle == h2);
    PT_CHECK(snap.sessions.at(0).last_writer == g2);
    PT_CHECK(*snap.handle_last_write == h2);
    PT_CHECK(kernel.memory().value == 55);
    PT_CHECK(calls == 5);
    PT_INVARIANTS(kernel);
}
