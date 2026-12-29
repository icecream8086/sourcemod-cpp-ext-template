// Commit gate tests: TryCommit (captured payload + double gate + owner) and
// TryWrite (direct write flag + double gate), ghost updates and exception
// containment (U5/U6).

#include "protocol_test_support.h"

#include "alloc_counter.h"

#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace protocol_test;

namespace
{

// Commit functor that can be switched to throw, used to prove that exceptions
// from domain code are converted to Error(Internal) with the whole protocol
// state unchanged.
struct ThrowingCommit
{
    bool *should_throw = nullptr;
    int *calls = nullptr;

    TestMemory operator()(const TestOp &op, const TestMemory &mem) const
    {
        if (calls != nullptr)
        {
            ++*calls;
        }
        if (should_throw != nullptr && *should_throw)
        {
            throw std::runtime_error("domain failure");
        }
        return TestMemory{mem.value + op.delta};
    }
};

} // namespace

PROTOCOL_TEST(try_commit_gate_matrix_and_no_side_effects)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true), &calls,
                            StandardLayout());
    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h1 = HandleOf(kernel, S1);

    // Idle job: not done. Unknown identifiers are validated first.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.try_commit(P1, g1, J1));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                kernel.try_commit(P_UNKNOWN, g1, J1));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown job id",
                kernel.try_commit(P1, g1, J_UNKNOWN));
    PT_CHECK(!kernel.has_plugin(P_UNKNOWN));
    PT_CHECK(!kernel.has_job(J_UNKNOWN));

    // Pending job: not done.
    const auto ticket = PT_VALUE(kernel.submit(P1, g1, h1, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.try_commit(P1, g1, J1));

    // Done job: TryCommit still verifies the current session.
    PT_OK(kernel.complete(J1, ticket, TestOp{7}));
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_commit(P1, G(2), J1));

    // Another plugin with its own active session: the session gate passes but
    // the static jobPlugin binding rejects the commit as an owner mismatch.
    const auto p2g = PT_VALUE(kernel.attach(P2));
    PT_CHECK(p2g.value() == 1);
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.try_commit(P2, p2g, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_commit(P2, G(2), J1));

    // Every rejection above left the complete state untouched and never called
    // commit; the accepted payload is still sealed in the done job.
    PT_CHECK(calls == 0);
    PT_CHECK(kernel.memory() == TestMemory{0});
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
    const auto done_job = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(done_job.payload.has_value());
    PT_CHECK(done_job.payload->delta == 7);
    PT_INVARIANTS(kernel);

    // All gates now pass: the captured payload is committed once.
    PT_OK(kernel.try_commit(P1, g1, J1));
    PT_CHECK(calls == 1);
    PT_CHECK(kernel.memory().value == 7);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(try_commit_rejects_dead_handle_and_old_epoch_without_commit)
{
    // (a) The captured handle was detached while the job was pending/done.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(), &calls, SingleLayout());
        const auto ready = PreparePending(kernel);
        PT_OK(kernel.complete(J1, ready.ticket, TestOp{5}));
        PT_OK(kernel.detach_handle(S1, ready.handle.generation));
        const Snapshot done_state = kernel.snapshot();

        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_commit(P1, ready.generation, J1));
        PT_CHECK(kernel.snapshot() == done_state);
        PT_CHECK(kernel.memory() == TestMemory{0});
        PT_CHECK(calls == 0);
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
        const auto done_job = PT_VALUE(kernel.job(J1));
        PT_REQUIRE(done_job.payload.has_value());
        PT_CHECK(done_job.payload->delta == 5);
        PT_INVARIANTS(kernel);

        // The done job is still reclaimable (ReclaimDone needs no valid handle).
        PT_OK(kernel.reclaim_done(P1, ready.generation, J1));
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    }

    // (b) The epoch advanced: the captured handle's epoch no longer matches.
    // Rebinding the slot in the new epoch does not repair the captured token.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(), &calls, SingleLayout());
        const auto ready = PreparePending(kernel);
        PT_OK(kernel.complete(J1, ready.ticket, TestOp{5}));
        PT_OK(kernel.new_epoch());
        const Snapshot done_state = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: handle is invalid",
                    kernel.try_commit(P1, ready.generation, J1));
        PT_CHECK(kernel.snapshot() == done_state);
        PT_CHECK(kernel.memory() == TestMemory{0});
        PT_CHECK(calls == 0);
        PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);

        PT_OK(kernel.detach_handle(S1, EG(1)));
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

PROTOCOL_TEST(try_commit_rejects_wrong_owner_generation_after_reload)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, SingleLayout());
    const auto ready = PreparePending(kernel); // owner generation 1, ticket 1
    PT_OK(kernel.complete(J1, ready.ticket, TestOp{9}));

    // Reload: detach generation 1, finish draining, attach generation 2. The
    // captured handle itself is still valid (handles outlive sessions here).
    PT_OK(kernel.detach_session(P1, ready.generation));
    PT_OK(kernel.finish_drain(P1, ready.generation));
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    PT_CHECK(kernel.valid_handle(ready.handle));

    // Current session is g2, job was submitted under g1 -> owner mismatch.
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: job owner mismatch",
                kernel.try_commit(P1, g2, J1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_commit(P1, ready.generation, J1));
    PT_CHECK(kernel.memory() == TestMemory{0});
    PT_CHECK(calls == 0);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
    const auto done_job = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(done_job.payload.has_value());
    PT_CHECK(done_job.payload->delta == 9);

    // The old owner may reclaim without an active session. The new generation
    // then submits a new task (ticket 2); old ticket 1 cannot complete it.
    PT_OK(kernel.reclaim_done(P1, ready.generation, J1));
    const auto ticket2 = PT_VALUE(kernel.submit(P1, g2, ready.handle, J1));
    PT_CHECK(ticket2.value() == 2);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: ticket is stale",
                kernel.complete(J1, T(1), TestOp{4}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: job is not done",
                kernel.try_commit(P1, g2, J1));
    PT_CHECK(kernel.memory() == TestMemory{0});
    PT_CHECK(calls == 0);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Pending);

    // Only the current ticket (2) with its own payload is committed.
    PT_OK(kernel.complete(J1, ticket2, TestOp{4}));
    PT_OK(kernel.try_commit(P1, g2, J1));
    PT_CHECK(kernel.memory().value == 4);
    PT_CHECK(calls == 1);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == T(2));
    const Snapshot committed = kernel.snapshot();
    PT_REQUIRE(committed.last_commit.has_value());
    PT_CHECK(committed.last_commit->generation == g2);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(try_write_requires_enable_flag)
{
    int calls = 0;
    auto kernel = NewKernel(Config(false, /*enable_direct_write=*/false),
                            &calls, SingleLayout());
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);
    PT_CHECK(kernel.valid_handle(h));
    const Snapshot armed = kernel.snapshot();

    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: direct write is disabled",
                kernel.try_write(P1, g, h, TestOp{5}));
    // Disabled is checked after key validation but before either gate.
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: direct write is disabled",
                kernel.try_write(P1, g, H(1, 9, 0), TestOp{5}));
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: direct write is disabled",
                kernel.try_write(P1, G(9), h, TestOp{5}));
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());
    PT_CHECK(!EntitySlotId::TryFromValue(0).has_value());
    PT_CHECK(!EntityGeneration::TryFromValue(0).has_value());
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                kernel.try_write(P_UNKNOWN, g, h, TestOp{5}));

    PT_CHECK(kernel.snapshot() == armed);
    PT_CHECK(kernel.memory() == TestMemory{0});
    PT_CHECK(calls == 0);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(try_write_double_gate_matrix)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, StandardLayout());
    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);

    // A pending job in the same kernel must never be touched by direct writes.
    const auto ticket = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_OK(kernel.try_write(P1, g, h, TestOp{5}));
    PT_CHECK(kernel.memory().value == 5);
    PT_CHECK(calls == 1);
    const Snapshot after_first = kernel.snapshot();

    // Session gate: never-issued (zero cannot be represented by the typed
    // API), inactive other plugin and unknown plugin are rejected without
    // side effects.
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_write(P1, G(2), h, TestOp{9}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.try_write(P2, G(1), h, TestOp{9}));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                kernel.try_write(P_UNKNOWN, g, h, TestOp{9}));
    PT_CHECK(kernel.snapshot() == after_first);

    // Handle gate: wrong generation, unknown/unbound slot and wrong epoch are
    // all invalid handles. Zero identifiers cannot be constructed (the raw
    // boundary funnel returns nullopt for them).
    PT_CHECK(!EntitySlotId::TryFromValue(0).has_value());
    PT_CHECK(!EntityGeneration::TryFromValue(0).has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, H(1, 2, 0), TestOp{9}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, H(99, 1, 0), TestOp{9}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, H(2, 1, 0), TestOp{9}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, H(1, 1, 1), TestOp{9}));
    PT_CHECK(kernel.snapshot() == after_first);
    PT_CHECK(calls == 1);

    // Dead handle: detaching the slot invalidates the current token too.
    PT_OK(kernel.detach_handle(S1, EG(1)));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, h, TestOp{9}));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, H(1, 1, 0), TestOp{9}));
    PT_CHECK(calls == 1);

    // Rebind: old generation stays invalid, the new token is accepted.
    PT_OK(kernel.bind_handle(S1));
    const auto h2 = HandleOf(kernel, S1);
    PT_CHECK(h2 == H(1, 2, 0));
    PT_CHECK(kernel.valid_handle(h2));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, h, TestOp{9}));
    PT_OK(kernel.try_write(P1, g, h2, TestOp{7}));
    PT_CHECK(kernel.memory().value == 12);
    PT_CHECK(calls == 2);

    // Old-epoch handle is invalid after NewEpoch even though its slot is live.
    PT_OK(kernel.new_epoch());
    const auto h3 = HandleOf(kernel, S1);
    PT_CHECK(h3 == H(1, 2, 1));
    PT_CHECK(kernel.valid_handle(h3));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: handle is invalid",
                kernel.try_write(P1, g, h2, TestOp{9}));
    PT_CHECK(kernel.memory().value == 12);
    PT_CHECK(calls == 2);
    PT_OK(kernel.try_write(P1, g, h3, TestOp{3}));
    PT_CHECK(kernel.memory().value == 15);
    PT_CHECK(calls == 3);

    // The pending job was never touched by any rejected or accepted write.
    const auto job = PT_VALUE(kernel.job(J1));
    PT_CHECK(job.state == JobState::Pending);
    PT_CHECK(job.ticket == ticket);
    PT_CHECK(job.owner_gen == g);
    PT_CHECK(job.owner_handle == h);
    PT_CHECK(!job.payload.has_value());
    PT_CHECK(!job.confirmed_ticket.has_value());
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(try_write_success_only_updates_memory_and_ghosts)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, StandardLayout());
    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.register_resource(P1, g1, R1));
    PT_OK(kernel.bind_handle(S1));
    const auto h1 = HandleOf(kernel, S1);
    const auto ticket = PT_VALUE(kernel.submit(P1, g1, h1, J1));

    const auto g2 = PT_VALUE(kernel.attach(P2));
    PT_CHECK(g2.value() == 1);
    PT_OK(kernel.register_resource(P2, g2, R1));
    PT_OK(kernel.bind_handle(S2));
    const auto h2 = HandleOf(kernel, S2);
    const Snapshot before = kernel.snapshot();

    // First direct write (P1): only mem, lastCommit, lastWriter[P1] and
    // handleLastWrite change.
    PT_OK(kernel.try_write(P1, g1, h1, TestOp{11}));
    PT_CHECK(kernel.memory().value == 11);
    PT_CHECK(calls == 1);
    auto after = kernel.snapshot();
    PT_CHECK(after.sessions.at(0).active == before.sessions.at(0).active);
    PT_CHECK(after.sessions.at(0).sess_gen == before.sessions.at(0).sess_gen);
    PT_CHECK(after.sessions.at(0).draining == before.sessions.at(0).draining);
    PT_CHECK(after.sessions.at(0).dead == before.sessions.at(0).dead);
    PT_CHECK(after.sessions.at(0).resources == before.sessions.at(0).resources);
    PT_CHECK(after.sessions.at(0).last_writer == g1);
    PT_CHECK(after.sessions.at(1) == before.sessions.at(1));
    PT_CHECK(after.handles == before.handles);
    PT_CHECK(after.epoch == before.epoch);
    PT_CHECK(after.jobs == before.jobs);
    PT_REQUIRE(after.last_commit.has_value());
    PT_CHECK(after.last_commit->plugin == P1);
    PT_CHECK(after.last_commit->generation == g1);
    PT_CHECK(after.last_commit->handle == h1);
    PT_REQUIRE(after.handle_last_write.has_value());
    PT_CHECK(*after.handle_last_write == h1);
    PT_INVARIANTS(kernel);

    // A second plugin's direct write moves the shared commit ghosts and
    // lastWriter[P2]; lastWriter[P1] remains its still-active generation.
    PT_OK(kernel.try_write(P2, g2, h2, TestOp{3}));
    PT_CHECK(kernel.memory().value == 14);
    PT_CHECK(calls == 2);
    after = kernel.snapshot();
    PT_CHECK(after.sessions.at(0).last_writer == g1);
    PT_CHECK(after.sessions.at(1).last_writer == g2);
    PT_REQUIRE(after.last_commit.has_value());
    PT_CHECK(after.last_commit->plugin == P2);
    PT_CHECK(after.last_commit->generation == g2);
    PT_CHECK(after.last_commit->handle == h2);
    PT_REQUIRE(after.handle_last_write.has_value());
    PT_CHECK(*after.handle_last_write == h2);
    PT_CHECK(after.jobs == before.jobs);
    PT_INVARIANTS(kernel);

    // try_write neither consumes nor alters a Done job; its accepted payload is
    // still committed later on top of the direct writes.
    PT_OK(kernel.complete(J1, ticket, TestOp{10}));
    const Snapshot done_state = kernel.snapshot();
    PT_OK(kernel.try_write(P1, g1, h1, TestOp{1}));
    PT_CHECK(kernel.memory().value == 15);
    PT_CHECK(calls == 3);
    after = kernel.snapshot();
    PT_CHECK(after.jobs == done_state.jobs);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
    const auto committed_job = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(committed_job.payload.has_value());
    PT_CHECK(committed_job.payload->delta == 10);
    PT_OK(kernel.try_commit(P1, g1, J1));
    PT_CHECK(kernel.memory().value == 25);
    PT_CHECK(calls == 4);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_CHECK(PT_VALUE(kernel.job(J1)).ticket == ticket);
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(commit_exception_is_contained_and_state_is_unchanged)
{
    bool should_throw = false;
    int calls = 0;
    auto made = template_ext::MakeProtocolKernel<TestMemory, TestOp>(
        Config(/*allow_overlap=*/true, /*enable_direct_write=*/true),
        SingleLayout(), TestMemory{0}, ThrowingCommit{&should_throw, &calls});
    PT_REQUIRE(made.has_value());
    auto &kernel = *made;

    const auto g = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.bind_handle(S1));
    const auto h = HandleOf(kernel, S1);
    const auto ticket = PT_VALUE(kernel.submit(P1, g, h, J1));
    PT_OK(kernel.complete(J1, ticket, TestOp{5}));

    // Throwing commit during TryCommit: Internal error, no state change, the
    // done job and its sealed payload are still present for a later retry.
    should_throw = true;
    const Snapshot before_commit = kernel.snapshot();
    const int calls_before_commit = calls;
    auto commit_result = kernel.try_commit(P1, g, J1);
    PT_ERROR(commit_result, ErrorKind::Internal,
             "protocol: domain commit threw");
    PT_CHECK(calls == calls_before_commit + 1); // commit was attempted and threw
    PT_CHECK(kernel.snapshot() == before_commit);
    PT_CHECK(kernel.memory() == TestMemory{0});
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
    PT_INVARIANTS(kernel);

    // Throwing commit during TryWrite behaves the same.
    const Snapshot before_write = kernel.snapshot();
    const int calls_before_write = calls;
    auto write_result = kernel.try_write(P1, g, h, TestOp{9});
    PT_ERROR(write_result, ErrorKind::Internal,
             "protocol: domain commit threw");
    PT_CHECK(calls == calls_before_write + 1);
    PT_CHECK(kernel.snapshot() == before_write);
    PT_CHECK(kernel.memory() == TestMemory{0});
    PT_INVARIANTS(kernel);

    // Once commit stops throwing, the same gates succeed; the earlier failed
    // TryCommit did not consume the job.
    should_throw = false;
    PT_OK(kernel.try_commit(P1, g, J1));
    PT_CHECK(kernel.memory().value == 5);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Idle);
    PT_OK(kernel.try_write(P1, g, h, TestOp{9}));
    PT_CHECK(kernel.memory().value == 14);
    PT_INVARIANTS(kernel);
}

// ===========================================================================
// InPlaceProtocolKernel (Validate -> Apply) tests
// ===========================================================================

namespace
{

using template_ext::Error;
using template_ext::InPlaceProtocolKernel;
using template_ext::ProtocolOutcome;
using template_ext::ProtocolStatus;
using template_ext::SlotMeta;
using template_ext::ToError;

// Domain with the same semantics as TestCommit (mem.value += op.delta) plus a
// bounds check. BoundedCommit throws on the same out-of-range results, so the
// pair witnesses the DomainSpec obligations of formal/apply-bridge on the
// tested inputs: Validate == 0 iff legacy commit has a result, and Apply's
// result equals the legacy commit result whenever it succeeds.
inline constexpr std::int64_t kBoundedMin = -1000;
inline constexpr std::int64_t kBoundedMax = 1000;
inline constexpr std::uint8_t kBoundedRejectCode = 7;

struct BoundedDomain
{
    int* validate_calls = nullptr;
    int* apply_calls = nullptr;

    [[nodiscard]] std::uint8_t Validate(const TestOp& op,
                                        const TestMemory& mem) const noexcept
    {
        if (validate_calls != nullptr)
        {
            ++*validate_calls;
        }
        const std::int64_t next = mem.value + op.delta;
        if (next < kBoundedMin || next > kBoundedMax)
        {
            return kBoundedRejectCode;
        }
        return 0;
    }

    void Apply(const TestOp& op, TestMemory& mem) const noexcept
    {
        if (apply_calls != nullptr)
        {
            ++*apply_calls;
        }
        mem.value += op.delta;
    }
};

struct BoundedCommit
{
    int* calls = nullptr;

    [[nodiscard]] TestMemory operator()(const TestOp& op,
                                        const TestMemory& mem) const
    {
        if (calls != nullptr)
        {
            ++*calls;
        }
        const std::int64_t next = mem.value + op.delta;
        if (next < kBoundedMin || next > kBoundedMax)
        {
            throw std::runtime_error("domain bound exceeded");
        }
        return TestMemory{next};
    }
};

struct NoValidateDomain
{
    int* apply_calls = nullptr;

    void Apply(const TestOp& op, TestMemory& mem) const noexcept
    {
        if (apply_calls != nullptr)
        {
            ++*apply_calls;
        }
        mem.value += op.delta;
    }
};

static_assert(template_ext::protocol_detail::ProtocolDomainApply<
                  BoundedDomain, TestOp, TestMemory>);
static_assert(template_ext::protocol_detail::ProtocolDomainValidate<
                  BoundedDomain, TestOp, TestMemory>);
static_assert(template_ext::protocol_detail::ProtocolDomainApply<
                  NoValidateDomain, TestOp, TestMemory>);
static_assert(!template_ext::protocol_detail::ProtocolDomainValidate<
                  NoValidateDomain, TestOp, TestMemory>);

using LegacyBoundedKernel =
    template_ext::BasicProtocolKernel<TestMemory, TestOp, BoundedCommit>;
using InPlaceBoundedKernel =
    InPlaceProtocolKernel<TestMemory, TestOp, BoundedDomain>;
using InPlaceNoValidateKernel =
    InPlaceProtocolKernel<TestMemory, TestOp, NoValidateDomain>;

void ExpectOutcome(const ProtocolOutcome& outcome, ProtocolStatus expected,
                   const char* expr, const char* file, int line)
{
    if (outcome.status != expected)
    {
        Fail(file, line,
             std::string(expr) + ": outcome status " +
                 std::to_string(static_cast<unsigned>(outcome.status)) +
                 " expected " + std::to_string(static_cast<unsigned>(expected)));
    }
}

#define PT_OUTCOME(call, expected)                                             \
    ::ExpectOutcome((call), ProtocolStatus::expected, #call, __FILE__,         \
                    __LINE__)

// Cold-formats a non-Ok outcome with the differential test's Domain formatter,
// which maps the bounded-domain rejection code to the legacy commit failure.
[[nodiscard]] inline Error FormatBoundedDomain(std::uint8_t code)
{
    return Error{code == kBoundedRejectCode ? ErrorKind::Internal
                                            : ErrorKind::Other,
                 code == kBoundedRejectCode
                     ? "protocol: domain commit threw"
                     : "protocol: unexpected domain code " +
                           std::to_string(static_cast<unsigned>(code))};
}

template <typename T>
void CompareDiffResult(const Result<T>& legacy_result, ProtocolOutcome outcome,
                       const char* label, const char* file, int line)
{
    if (legacy_result.has_value() != outcome.ok())
    {
        Fail(file, line,
             std::string(label) + ": legacy/new success mismatch (legacy ok=" +
                 (legacy_result.has_value() ? "1" : "0") + ", new status=" +
                 std::to_string(static_cast<unsigned>(outcome.status)) +
                 ", domain=" +
                 std::to_string(static_cast<unsigned>(outcome.domain)) + ")");
        return;
    }
    if (outcome.ok())
    {
        if (outcome.domain != 0)
        {
            Fail(file, line,
                 std::string(label) + ": Ok outcome must carry domain code 0");
        }
        return;
    }
    const Error new_error = ToError(outcome, FormatBoundedDomain);
    if (legacy_result.error().kind != new_error.kind ||
        legacy_result.error().message != new_error.message)
    {
        Fail(file, line,
             std::string(label) + ": error mismatch: legacy kind=" +
                 ErrorKindName(legacy_result.error().kind) + " msg=\"" +
                 legacy_result.error().message + "\" new kind=" +
                 ErrorKindName(new_error.kind) + " msg=\"" +
                 new_error.message + "\" status=" +
                 std::to_string(static_cast<unsigned>(outcome.status)) +
                 " domain=" +
                 std::to_string(static_cast<unsigned>(outcome.domain)));
    }
}

enum class DiffCmdKind : std::uint8_t
{
    Attach,
    Detach,
    FinishDrain,
    Register,
    Unregister,
    Bind,
    DetachHandle,
    NewEpoch,
    Submit,
    Complete,
    Reclaim,
    TryWrite,
    TryCommit,
};

struct DiffCmd
{
    DiffCmdKind kind = DiffCmdKind::Attach;
    std::uint32_t plugin = 1;
    std::uint64_t generation = 1;
    std::uint32_t resource = 1;
    std::uint32_t slot = 1;
    std::uint64_t entity_gen = 1;
    std::uint32_t job = 1;
    std::uint64_t ticket = 1;
    std::uint32_t handle_slot = 1;
    std::uint64_t handle_gen = 1;
    std::uint64_t handle_epoch = 0;
    std::int64_t delta = 0;
};

struct DiffKernels
{
    LegacyBoundedKernel legacy;
    InPlaceBoundedKernel inplace;
    std::array<std::uint32_t, 29> status_counts{};
};

template <typename LegacyResult>
void FinishDiffStep(DiffKernels& diff, const LegacyResult& legacy_result,
                    ProtocolOutcome outcome, const char* label,
                    const char* file, int line)
{
    CompareDiffResult(legacy_result, outcome, label, file, line);
    ++diff.status_counts[static_cast<std::size_t>(outcome.status)];
    if (!(diff.legacy.snapshot() == diff.inplace.snapshot()))
    {
        Fail(file, line,
             std::string(label) + ": snapshots differ after command");
    }
}

void ApplyDiffCommand(DiffKernels& diff, const DiffCmd& cmd, const char* file,
                      int line)
{
    const PluginId plugin = PluginId::Valid(cmd.plugin);
    const SessionGeneration generation = G(cmd.generation);
    const ResourceSlotId resource = R(cmd.resource);
    const EntitySlotId slot = S(cmd.slot);
    const EntityGeneration entity_generation = EG(cmd.entity_gen);
    const JobId job = J(cmd.job);
    const JobTicket ticket = T(cmd.ticket);
    const EntityHandle handle =
        H(cmd.handle_slot, cmd.handle_gen, cmd.handle_epoch);
    const TestOp op{cmd.delta};

    switch (cmd.kind)
    {
    case DiffCmdKind::Attach: {
        auto legacy_result = diff.legacy.attach(plugin);
        const ProtocolOutcome outcome = diff.inplace.attach(plugin);
        FinishDiffStep(diff, legacy_result, outcome, "attach", file, line);
        if (legacy_result.has_value() && outcome.ok())
        {
            const auto active = diff.inplace.active_session(plugin);
            bool generation_matches = false;
            if (active)
            {
                const std::optional<SessionGeneration> &active_value = *active;
                if (active_value.has_value())
                {
                    generation_matches = (active_value.value() == *legacy_result);
                }
            }
            if (!generation_matches)
            {
                Fail(file, line,
                     "attach: in-place active_session differs from legacy "
                     "generation");
            }
        }
        break;
    }
    case DiffCmdKind::Detach: {
        auto legacy_result =
            diff.legacy.detach_session(plugin, generation);
        const ProtocolOutcome outcome =
            diff.inplace.detach_session(plugin, generation);
        FinishDiffStep(diff, legacy_result, outcome, "detach_session", file,
                       line);
        break;
    }
    case DiffCmdKind::FinishDrain: {
        auto legacy_result =
            diff.legacy.finish_drain(plugin, generation);
        const ProtocolOutcome outcome =
            diff.inplace.finish_drain(plugin, generation);
        FinishDiffStep(diff, legacy_result, outcome, "finish_drain", file, line);
        break;
    }
    case DiffCmdKind::Register: {
        auto legacy_result =
            diff.legacy.register_resource(plugin, generation, resource);
        const ProtocolOutcome outcome =
            diff.inplace.register_resource(plugin, generation, resource);
        FinishDiffStep(diff, legacy_result, outcome, "register_resource", file,
                       line);
        break;
    }
    case DiffCmdKind::Unregister: {
        auto legacy_result =
            diff.legacy.unregister_resource(plugin, generation, resource);
        const ProtocolOutcome outcome =
            diff.inplace.unregister_resource(plugin, generation, resource);
        FinishDiffStep(diff, legacy_result, outcome, "unregister_resource",
                       file, line);
        break;
    }
    case DiffCmdKind::Bind: {
        auto legacy_result = diff.legacy.bind_handle(slot);
        const ProtocolOutcome outcome = diff.inplace.bind_handle(slot);
        FinishDiffStep(diff, legacy_result, outcome, "bind_handle", file, line);
        break;
    }
    case DiffCmdKind::DetachHandle: {
        auto legacy_result =
            diff.legacy.detach_handle(slot, entity_generation);
        const ProtocolOutcome outcome =
            diff.inplace.detach_handle(slot, entity_generation);
        FinishDiffStep(diff, legacy_result, outcome, "detach_handle", file,
                       line);
        break;
    }
    case DiffCmdKind::NewEpoch: {
        auto legacy_result = diff.legacy.new_epoch();
        const ProtocolOutcome outcome = diff.inplace.new_epoch();
        FinishDiffStep(diff, legacy_result, outcome, "new_epoch", file, line);
        break;
    }
    case DiffCmdKind::Submit: {
        auto legacy_result =
            diff.legacy.submit(plugin, generation, handle, job);
        const ProtocolOutcome outcome =
            diff.inplace.submit(plugin, generation, handle, job);
        FinishDiffStep(diff, legacy_result, outcome, "submit", file, line);
        if (legacy_result.has_value() && outcome.ok())
        {
            const auto view = diff.inplace.job(job);
            if (!view || !view->ticket.has_value() ||
                *view->ticket != *legacy_result)
            {
                Fail(file, line,
                     "submit: in-place job view ticket differs from legacy");
            }
        }
        break;
    }
    case DiffCmdKind::Complete: {
        auto legacy_result =
            diff.legacy.complete(job, ticket, TestOp{cmd.delta});
        const ProtocolOutcome outcome =
            diff.inplace.complete(job, ticket, TestOp{cmd.delta});
        FinishDiffStep(diff, legacy_result, outcome, "complete", file, line);
        break;
    }
    case DiffCmdKind::Reclaim: {
        auto legacy_result =
            diff.legacy.reclaim_done(plugin, generation, job);
        const ProtocolOutcome outcome =
            diff.inplace.reclaim_done(plugin, generation, job);
        FinishDiffStep(diff, legacy_result, outcome, "reclaim_done", file, line);
        break;
    }
    case DiffCmdKind::TryWrite: {
        auto legacy_result =
            diff.legacy.try_write(plugin, generation, handle, op);
        const ProtocolOutcome outcome =
            diff.inplace.try_write(plugin, generation, handle, op);
        FinishDiffStep(diff, legacy_result, outcome, "try_write", file, line);
        break;
    }
    case DiffCmdKind::TryCommit: {
        auto legacy_result =
            diff.legacy.try_commit(plugin, generation, job);
        const ProtocolOutcome outcome =
            diff.inplace.try_commit(plugin, generation, job);
        FinishDiffStep(diff, legacy_result, outcome, "try_commit", file, line);
        break;
    }
    }
}

[[nodiscard]] DiffCmd RandomDiffCmd(std::uint64_t& state)
{
    const auto next = [&state]() noexcept {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        return state;
    };

    static constexpr std::array<std::uint32_t, 4> kPlugins{1, 2, 3, 99};
    static constexpr std::array<std::uint32_t, 4> kResources{1, 2, 3, 77};
    static constexpr std::array<std::uint32_t, 4> kSlots{1, 2, 3, 66};
    static constexpr std::array<std::uint32_t, 5> kJobs{1, 2, 3, 4, 55};
    static constexpr std::array<std::int64_t, 8> kDeltas{-500, -7, -1, 0, 1, 2, 7, 500};

    DiffCmd cmd;
    const std::uint64_t kind_draw = next() % 20ULL;
    if (kind_draw == 0)
    {
        cmd.kind = DiffCmdKind::Attach;
    }
    else if (kind_draw == 1)
    {
        cmd.kind = DiffCmdKind::Detach;
    }
    else if (kind_draw == 2)
    {
        cmd.kind = DiffCmdKind::FinishDrain;
    }
    else if (kind_draw == 3)
    {
        cmd.kind = DiffCmdKind::Register;
    }
    else if (kind_draw == 4)
    {
        cmd.kind = DiffCmdKind::Unregister;
    }
    else if (kind_draw <= 6)
    {
        cmd.kind = DiffCmdKind::Bind;
    }
    else if (kind_draw == 7)
    {
        cmd.kind = DiffCmdKind::DetachHandle;
    }
    else if (kind_draw == 8)
    {
        cmd.kind = DiffCmdKind::NewEpoch;
    }
    else if (kind_draw <= 10)
    {
        cmd.kind = DiffCmdKind::Submit;
    }
    else if (kind_draw <= 12)
    {
        cmd.kind = DiffCmdKind::Complete;
    }
    else if (kind_draw == 13)
    {
        cmd.kind = DiffCmdKind::Reclaim;
    }
    else if (kind_draw <= 16)
    {
        cmd.kind = DiffCmdKind::TryWrite;
    }
    else
    {
        cmd.kind = DiffCmdKind::TryCommit;
    }

    cmd.plugin = kPlugins[next() % 4U];
    cmd.generation = 1U + next() % 6U;
    cmd.resource = kResources[next() % 4U];
    cmd.slot = kSlots[next() % 4U];
    cmd.entity_gen = 1U + next() % 6U;
    cmd.job = kJobs[next() % 5U];
    cmd.ticket = 1U + next() % 6U;
    cmd.handle_slot = kSlots[next() % 4U];
    cmd.handle_gen = 1U + next() % 6U;
    cmd.handle_epoch = next() % 3U;
    cmd.delta = kDeltas[next() % 8U];

    // Bias towards reachable commands so successful paths are exercised too;
    // the remaining draws still hit unknown/stale/out-of-order inputs.
    if ((next() & 3U) != 0U)
    {
        cmd.plugin = 1;
    }
    if ((next() & 1U) != 0U)
    {
        cmd.generation = 1U + next() % 2U;
    }
    if ((next() & 1U) != 0U)
    {
        cmd.job = 1U + next() % 3U;
    }
    if ((next() & 1U) != 0U)
    {
        cmd.handle_slot = 1U + next() % 3U;
        cmd.handle_gen = 1U + next() % 3U;
        cmd.handle_epoch = next() % 2U;
    }
    return cmd;
}

[[nodiscard]] DiffKernels MakeDiffKernels(ProtocolConfig config, int& legacy_calls,
                                          int& validate_calls,
                                          int& apply_calls)
{
    auto legacy_made = LegacyBoundedKernel::Create(
        config, StandardLayout(), TestMemory{}, BoundedCommit{&legacy_calls});
    auto inplace_made = InPlaceBoundedKernel::Create(
        config, StandardLayout(), TestMemory{},
        BoundedDomain{&validate_calls, &apply_calls});
    if (!legacy_made || !inplace_made)
    {
        Fail(__FILE__, __LINE__, "MakeDiffKernels: Create failed");
        throw TestAborted{};
    }
    return DiffKernels{std::move(*legacy_made), std::move(*inplace_made), {}};
}

} // namespace

PROTOCOL_TEST(protocol_outcome_layout_and_error_mapping_table)
{
    static_assert(sizeof(ProtocolStatus) == 1);
    static_assert(sizeof(ProtocolOutcome) == 2);
    static_assert(std::is_trivially_copyable_v<ProtocolOutcome>);
    static_assert(std::is_nothrow_destructible_v<ProtocolOutcome>);
    static_assert(std::is_trivially_copyable_v<SlotMeta>);
    static_assert(sizeof(SlotMeta) == 16);
    static_assert(alignof(SlotMeta) == alignof(std::uint64_t));
    static_assert(sizeof(template_ext::protocol_detail::SessionRow) == 24);
    static_assert(std::is_trivially_copyable_v<
                  template_ext::protocol_detail::SessionRow>);
    static_assert(sizeof(template_ext::protocol_detail::JobRow) <= 64);
    static_assert(std::is_nothrow_move_constructible_v<
                  template_ext::protocol_detail::JobRow>);
    static_assert(sizeof(template_ext::protocol_detail::FlatIdIndex::Entry) == 8);
    static_assert(std::is_nothrow_move_constructible_v<
                  template_ext::protocol_detail::FlatIdIndex>);

    static_assert(ProtocolOutcome{}.ok());
    static_assert(ProtocolOutcome{ProtocolStatus::InvalidHandle, 0}.status ==
                  ProtocolStatus::InvalidHandle);
    static_assert(ProtocolOutcome{ProtocolStatus::DomainRejected, 9}.domain == 9);
    static_assert(!ProtocolOutcome{ProtocolStatus::DomainRejected, 0}.ok());

    struct Mapping
    {
        ProtocolStatus status;
        ErrorKind kind;
        const char* message;
    };
    static constexpr Mapping kMappings[] = {
        {ProtocolStatus::Ok, ErrorKind::Other,
         "protocol: outcome is not an error"},
        {ProtocolStatus::UnknownPlugin, ErrorKind::InvalidArgument,
         "protocol: unknown plugin id"},
        {ProtocolStatus::UnknownResource, ErrorKind::InvalidArgument,
         "protocol: unknown resource slot"},
        {ProtocolStatus::UnknownEntitySlot, ErrorKind::InvalidArgument,
         "protocol: unknown entity slot"},
        {ProtocolStatus::UnknownJob, ErrorKind::InvalidArgument,
         "protocol: unknown job id"},
        {ProtocolStatus::SessionAlreadyActive, ErrorKind::Conflict,
         "protocol: session already active"},
        {ProtocolStatus::SessionGenerationExhausted, ErrorKind::Conflict,
         "protocol: session generation bound exhausted"},
        {ProtocolStatus::SessionMustDrain, ErrorKind::Conflict,
         "protocol: session must drain before attach"},
        {ProtocolStatus::SessionInactive, ErrorKind::Conflict,
         "protocol: session is not active"},
        {ProtocolStatus::ResourceBusy, ErrorKind::Conflict,
         "protocol: resource slot already owned"},
        {ProtocolStatus::ResourceOwnerMismatch, ErrorKind::Permission,
         "protocol: resource owner mismatch"},
        {ProtocolStatus::JobOwnerMismatch, ErrorKind::Permission,
         "protocol: job owner mismatch"},
        {ProtocolStatus::NotDraining, ErrorKind::NotFound,
         "protocol: session generation is not draining"},
        {ProtocolStatus::SlotLive, ErrorKind::Conflict,
         "protocol: entity slot already live"},
        {ProtocolStatus::StaleHandle, ErrorKind::Conflict,
         "protocol: handle is stale"},
        {ProtocolStatus::JobBusy, ErrorKind::Conflict,
         "protocol: job is busy"},
        {ProtocolStatus::InvalidHandle, ErrorKind::Conflict,
         "protocol: handle is invalid"},
        {ProtocolStatus::JobNotPending, ErrorKind::Conflict,
         "protocol: job is not pending"},
        {ProtocolStatus::StaleTicket, ErrorKind::Conflict,
         "protocol: ticket is stale"},
        {ProtocolStatus::JobNotDone, ErrorKind::Conflict,
         "protocol: job is not done"},
        {ProtocolStatus::MissingPayload, ErrorKind::NotFound,
         "protocol: accepted payload missing"},
        {ProtocolStatus::DirectWriteDisabled, ErrorKind::Permission,
         "protocol: direct write is disabled"},
        {ProtocolStatus::EntityGenerationExhausted, ErrorKind::Conflict,
         "protocol: entity generation bound exhausted"},
        {ProtocolStatus::EpochExhausted, ErrorKind::Conflict,
         "protocol: epoch bound exhausted"},
        {ProtocolStatus::JobTicketExhausted, ErrorKind::Conflict,
         "protocol: job ticket bound exhausted"},
        {ProtocolStatus::DomainRejected, ErrorKind::Internal,
         "protocol: domain rejected"},
        {ProtocolStatus::DomainCommitThrew, ErrorKind::Internal,
         "protocol: domain commit threw"},
        {ProtocolStatus::AllocationFailed, ErrorKind::Internal,
         "protocol: allocation failed"},
        {ProtocolStatus::InvariantViolation, ErrorKind::Internal,
         "protocol invariant: unspecified violation"},
    };
    for (const Mapping& mapping : kMappings)
    {
        const Error error = ToError(ProtocolOutcome{mapping.status, 0});
        if (error.kind != mapping.kind)
        {
            Fail(__FILE__, __LINE__,
                 "ToError kind mismatch for status " +
                     std::to_string(static_cast<unsigned>(mapping.status)));
        }
        if (error.message != mapping.message)
        {
            Fail(__FILE__, __LINE__,
                 "ToError message mismatch for status " +
                     std::to_string(static_cast<unsigned>(mapping.status)) +
                     ": got \"" + error.message + "\" expected \"" +
                     mapping.message + "\"");
        }
    }

    // Domain formatter overload: invoked only for DomainRejected.
    int formatter_calls = 0;
    const auto formatter = [&formatter_calls](std::uint8_t code) {
        ++formatter_calls;
        return Error{ErrorKind::Conflict,
                     "domain rejected code " + std::to_string(code)};
    };
    const Error formatted =
        ToError(ProtocolOutcome{ProtocolStatus::DomainRejected, 42}, formatter);
    PT_CHECK(formatter_calls == 1);
    PT_CHECK(formatted.kind == ErrorKind::Conflict);
    PT_CHECK(formatted.message == "domain rejected code 42");

    const Error mapped =
        ToError(ProtocolOutcome{ProtocolStatus::InvalidHandle, 7}, formatter);
    PT_CHECK(formatter_calls == 1);
    PT_CHECK(mapped.kind == ErrorKind::Conflict);
    PT_CHECK(mapped.message == "protocol: handle is invalid");
}

PROTOCOL_TEST(inplace_slot_metas_view_and_noexcept_contracts)
{
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().try_write(
        P1, G(1), std::declval<const EntityHandle&>(),
        std::declval<const TestOp&>())));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().try_commit(
        P1, G(1), J1)));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().attach(P1)));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().detach_session(
        P1, G(1))));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().finish_drain(
        P1, G(1))));
    static_assert(noexcept(
        std::declval<InPlaceBoundedKernel&>().register_resource(P1, G(1), R1)));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>()
                               .unregister_resource(P1, G(1), R1)));
    static_assert(noexcept(
        std::declval<InPlaceBoundedKernel&>().bind_handle(S1)));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().detach_handle(
        S1, EG(1))));
    static_assert(noexcept(
        std::declval<InPlaceBoundedKernel&>().new_epoch()));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().submit(
        P1, G(1), std::declval<const EntityHandle&>(), J1)));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().complete(
        J1, T(1), std::declval<TestOp>())));
    static_assert(noexcept(std::declval<InPlaceBoundedKernel&>().reclaim_done(
        P1, G(1), J1)));
    static_assert(noexcept(std::declval<const BoundedDomain&>().Apply(
        std::declval<const TestOp&>(), std::declval<TestMemory&>())));
    static_assert(noexcept(std::declval<const BoundedDomain&>().Validate(
        std::declval<const TestOp&>(), std::declval<const TestMemory&>())));
    static_assert(std::is_nothrow_destructible_v<TestOp>);

    int legacy_calls = 0;
    int validate_calls = 0;
    int apply_calls = 0;
    auto legacy_made = LegacyBoundedKernel::Create(
        Config(), StandardLayout(), TestMemory{}, BoundedCommit{&legacy_calls});
    PT_REQUIRE(legacy_made.has_value());
    auto made = InPlaceBoundedKernel::Create(
        Config(), StandardLayout(), TestMemory{},
        BoundedDomain{&validate_calls, &apply_calls});
    PT_REQUIRE(made.has_value());
    auto& kernel = *made;

    const auto metas = kernel.slot_metas();
    PT_CHECK(metas.size() == 3);
    const SlotMeta* const data = metas.data();
    for (const SlotMeta& meta : metas)
    {
        PT_CHECK(meta.gen == 0);
        PT_CHECK(meta.live == 0);
        for (const std::uint8_t byte : meta.reserved)
        {
            PT_CHECK(byte == 0);
        }
    }
    PT_CHECK(legacy_made->slot_metas().size() == 3);
    PT_CHECK(legacy_made->slot_metas()[0].gen == 0);

    PT_CHECK(kernel.attach(P1).ok());
    const auto active = PT_VALUE(kernel.active_session(P1));
    PT_REQUIRE(active.has_value());
    const SessionGeneration generation = *active;
    PT_OUTCOME(kernel.bind_handle(S1), Ok);
    PT_OUTCOME(kernel.bind_handle(S2), Ok);
    const auto fresh = kernel.slot_metas();
    PT_CHECK(fresh.data() == data); // stable, contiguous view
    PT_CHECK(fresh[0].gen == 1);
    PT_CHECK(fresh[0].live == 1);
    PT_CHECK(fresh[1].gen == 1);
    PT_CHECK(fresh[1].live == 1);
    PT_CHECK(fresh[2].gen == 0);
    PT_CHECK(fresh[2].live == 0);
    for (const SlotMeta& meta : fresh)
    {
        for (const std::uint8_t byte : meta.reserved)
        {
            PT_CHECK(byte == 0);
        }
    }
    PT_OUTCOME(kernel.detach_handle(S1, EG(1)), Ok);
    const auto after_detach = kernel.slot_metas();
    PT_CHECK(after_detach.data() == data);
    PT_CHECK(after_detach[0].gen == 1);
    PT_CHECK(after_detach[0].live == 0);
    PT_CHECK(after_detach[1].gen == 1);
    PT_CHECK(after_detach[1].live == 1);

    // Snapshot handle views agree with the metadata view for every slot.
    const auto snapshot = kernel.snapshot();
    PT_CHECK(snapshot.handles.size() == after_detach.size());
    for (std::size_t i = 0; i < after_detach.size(); ++i)
    {
        PT_CHECK(snapshot.handles[i].live == (after_detach[i].live != 0));
        PT_CHECK(snapshot.handles[i].generation ==
                 EntityGeneration::TryFromValue(after_detach[i].gen));
    }
    PT_CHECK(kernel.has_plugin(P1));
    PT_CHECK(kernel.has_resource(R1));
    PT_CHECK(kernel.has_entity_slot(S1));
    PT_CHECK(kernel.has_job(J1));
    PT_CHECK(kernel.valid_handle(HandleOf(kernel, S2)));
    PT_CHECK(!kernel.valid_handle(H(1, 1, 0))); // detached slot
    PT_CHECK(!kernel.valid_handle(H(9, 1, 0))); // unknown slot
    PT_CHECK(kernel.self_check());
    PT_INVARIANTS(kernel);
    (void)generation;
}

PROTOCOL_TEST(inplace_matches_legacy_on_scripted_sequence)
{
    int legacy_calls = 0;
    int validate_calls = 0;
    int apply_calls = 0;
    DiffKernels diff =
        MakeDiffKernels(Config(false, true, 8, 8, 8, 8), legacy_calls,
                        validate_calls, apply_calls);

    std::vector<DiffCmd> script;
    const auto add = [&script](DiffCmdKind kind, auto&& configure) {
        script.push_back(DiffCmd{});
        script.back().kind = kind;
        configure(script.back());
    };

    add(DiffCmdKind::Attach, [](DiffCmd&) {});                       // g=1
    add(DiffCmdKind::Attach, [](DiffCmd&) {});                       // already active
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) { c.plugin = 99; });   // unknown plugin
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) { c.generation = 9; }); // inactive session
    add(DiffCmdKind::TryWrite, [](DiffCmd&) {});                     // handle not bound
    add(DiffCmdKind::Bind, [](DiffCmd&) {});                         // S1 bound
    add(DiffCmdKind::Bind, [](DiffCmd&) {});                         // slot live
    add(DiffCmdKind::Bind, [](DiffCmd& c) { c.slot = 66; });         // unknown slot
    add(DiffCmdKind::Register, [](DiffCmd& c) { c.resource = 77; }); // unknown resource
    add(DiffCmdKind::Register, [](DiffCmd&) {});                     // R1 owned
    add(DiffCmdKind::Register, [](DiffCmd&) {});                     // resource busy
    add(DiffCmdKind::Unregister, [](DiffCmd& c) { c.resource = 2; }); // owner mismatch
    add(DiffCmdKind::Unregister, [](DiffCmd& c) { c.plugin = 99; }); // unknown plugin
    add(DiffCmdKind::Register, [](DiffCmd& c) { c.plugin = 2; });    // P2 inactive
    add(DiffCmdKind::Attach, [](DiffCmd& c) { c.plugin = 2; });      // P2 g=1
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) {
        c.delta = 5;
    });                                                              // mem=5
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) {
        c.delta = 5000;
    });                                                              // domain reject
    add(DiffCmdKind::NewEpoch, [](DiffCmd&) {});                     // epoch=1
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) {
        c.handle_epoch = 0;
        c.delta = 5;
    });                                                              // old epoch
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) { c.handle_epoch = 1; }); // detached handle
    add(DiffCmdKind::Submit, [](DiffCmd& c) {
        c.plugin = 99;
        c.handle_epoch = 1;
    });                                                              // unknown plugin
    add(DiffCmdKind::Submit, [](DiffCmd& c) {
        c.job = 55;
        c.handle_epoch = 1;
    });                                                              // unknown job
    add(DiffCmdKind::Submit, [](DiffCmd& c) { c.handle_epoch = 1; }); // invalid handle
    add(DiffCmdKind::Submit, [](DiffCmd& c) {
        c.job = 3;
        c.handle_epoch = 1;
    });                                                              // owner mismatch
    add(DiffCmdKind::Bind, [](DiffCmd& c) { c.slot = 2; });          // S2 epoch1
    add(DiffCmdKind::Submit, [](DiffCmd& c) {
        c.handle_slot = 2;
        c.handle_epoch = 1;
    });                                                              // J1 pending ticket1
    add(DiffCmdKind::Submit, [](DiffCmd& c) {
        c.handle_slot = 2;
        c.handle_epoch = 1;
    });                                                              // job busy
    add(DiffCmdKind::TryCommit, [](DiffCmd&) {});                    // not done
    add(DiffCmdKind::Complete, [](DiffCmd& c) { c.ticket = 9; });    // stale ticket
    add(DiffCmdKind::Complete, [](DiffCmd& c) {
        c.ticket = 1;
        c.delta = 3;
    });                                                              // done payload 3
    add(DiffCmdKind::Complete, [](DiffCmd& c) { c.ticket = 1; });    // not pending
    add(DiffCmdKind::TryCommit, [](DiffCmd& c) { c.generation = 9; }); // inactive
    add(DiffCmdKind::TryCommit, [](DiffCmd& c) { c.plugin = 2; });   // wrong owner
    add(DiffCmdKind::TryCommit, [](DiffCmd& c) { c.plugin = 99; });  // unknown plugin
    add(DiffCmdKind::TryCommit, [](DiffCmd& c) { c.job = 55; });     // unknown job
    add(DiffCmdKind::TryCommit, [](DiffCmd&) {});                    // mem=8, J1 reset
    add(DiffCmdKind::TryCommit, [](DiffCmd&) {});                    // not done
    add(DiffCmdKind::Reclaim, [](DiffCmd&) {});                      // not done
    add(DiffCmdKind::Submit, [](DiffCmd& c) { c.job = 2; });         // J2 pending
    add(DiffCmdKind::Complete, [](DiffCmd& c) {
        c.job = 2;
        c.ticket = 1;
        c.delta = 2;
    });                                                              // J2 done payload 2
    add(DiffCmdKind::DetachHandle, [](DiffCmd& c) {
        c.slot = 2;
        c.entity_gen = 1;
    });                                                              // captured handle invalid
    add(DiffCmdKind::TryCommit, [](DiffCmd& c) { c.job = 2; });      // invalid handle
    add(DiffCmdKind::Reclaim, [](DiffCmd& c) { c.job = 2; });        // reset J2
    add(DiffCmdKind::Reclaim, [](DiffCmd& c) { c.job = 2; });        // not done
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) { c.handle_epoch = 1; }); // S1 detached
    add(DiffCmdKind::Bind, [](DiffCmd& c) { c.slot = 3; });          // S3 gen1 epoch1
    add(DiffCmdKind::Submit, [](DiffCmd& c) {
        c.plugin = 2;
        c.job = 3;
        c.handle_slot = 3;
        c.handle_epoch = 1;
    });                                                              // P2 J3 pending
    add(DiffCmdKind::Complete, [](DiffCmd& c) {
        c.job = 3;
        c.ticket = 1;
        c.delta = 4;
    });                                                              // J3 done
    add(DiffCmdKind::Reclaim, [](DiffCmd& c) {
        c.plugin = 1;
        c.job = 3;
    });                                                              // owner mismatch
    add(DiffCmdKind::Reclaim, [](DiffCmd& c) {
        c.plugin = 2;
        c.job = 3;
    });                                                              // reset J3
    add(DiffCmdKind::DetachHandle, [](DiffCmd& c) {
        c.slot = 3;
        c.entity_gen = 1;
    });                                                              // S3 detached
    add(DiffCmdKind::DetachHandle, [](DiffCmd& c) {
        c.slot = 3;
        c.entity_gen = 1;
    });                                                              // stale handle
    add(DiffCmdKind::Detach, [](DiffCmd& c) { c.generation = 9; }); // inactive
    add(DiffCmdKind::Detach, [](DiffCmd&) {});                // P1 draining
    add(DiffCmdKind::Attach, [](DiffCmd&) {});                       // must drain
    add(DiffCmdKind::FinishDrain, [](DiffCmd& c) { c.generation = 9; }); // not draining
    add(DiffCmdKind::FinishDrain, [](DiffCmd&) {});                  // dead
    add(DiffCmdKind::FinishDrain, [](DiffCmd&) {});                  // not draining
    add(DiffCmdKind::Attach, [](DiffCmd&) {});                       // P1 g=2
    add(DiffCmdKind::TryWrite, [](DiffCmd& c) { c.generation = 1; }); // stale session
    add(DiffCmdKind::TryCommit, [](DiffCmd& c) { c.job = 2; });      // not done
    add(DiffCmdKind::Detach, [](DiffCmd& c) { c.plugin = 2; }); // P2 g=1 draining
    add(DiffCmdKind::Attach, [](DiffCmd& c) { c.plugin = 2; });      // must drain
    add(DiffCmdKind::FinishDrain, [](DiffCmd& c) { c.plugin = 2; }); // dead
    add(DiffCmdKind::Attach, [](DiffCmd& c) { c.plugin = 2; });      // P2 g=2

    for (const DiffCmd& cmd : script)
    {
        ApplyDiffCommand(diff, cmd, __FILE__, __LINE__);
    }
    PT_CHECK(diff.legacy.self_check());
    PT_CHECK(diff.inplace.self_check());
    PT_INVARIANTS(diff.legacy);
    PT_INVARIANTS(diff.inplace);

    // Every reachable status family was exercised by this script and produced
    // identical results/errors on the legacy and in-place kernels.
    const auto seen = [&diff](ProtocolStatus status) {
        return diff.status_counts[static_cast<std::size_t>(status)] != 0;
    };
    PT_CHECK(seen(ProtocolStatus::Ok));
    PT_CHECK(seen(ProtocolStatus::UnknownPlugin));
    PT_CHECK(seen(ProtocolStatus::UnknownResource));
    PT_CHECK(seen(ProtocolStatus::UnknownEntitySlot));
    PT_CHECK(seen(ProtocolStatus::UnknownJob));
    PT_CHECK(seen(ProtocolStatus::SessionAlreadyActive));
    PT_CHECK(seen(ProtocolStatus::SessionMustDrain));
    PT_CHECK(seen(ProtocolStatus::SessionInactive));
    PT_CHECK(seen(ProtocolStatus::ResourceBusy));
    PT_CHECK(seen(ProtocolStatus::ResourceOwnerMismatch));
    PT_CHECK(seen(ProtocolStatus::JobOwnerMismatch));
    PT_CHECK(seen(ProtocolStatus::NotDraining));
    PT_CHECK(seen(ProtocolStatus::SlotLive));
    PT_CHECK(seen(ProtocolStatus::StaleHandle));
    PT_CHECK(seen(ProtocolStatus::JobBusy));
    PT_CHECK(seen(ProtocolStatus::InvalidHandle));
    PT_CHECK(seen(ProtocolStatus::JobNotPending));
    PT_CHECK(seen(ProtocolStatus::StaleTicket));
    PT_CHECK(seen(ProtocolStatus::JobNotDone));
    PT_CHECK(seen(ProtocolStatus::DomainRejected));
    PT_CHECK(!seen(ProtocolStatus::MissingPayload)); // unreachable via public API
    PT_CHECK(validate_calls > 0);
    PT_CHECK(apply_calls > 0);
    // Snapshot equality already proves the bounded mem value advanced (writes
    // and one commit succeeded).
    PT_CHECK(diff.inplace.memory().value != 0);
}

PROTOCOL_TEST(inplace_matches_legacy_on_bounds_and_disabled_direct_write)
{
    // Small bounds: exhaust session generation, slot generation, epoch and job
    // ticket on both kernels and compare every step.
    {
        int legacy_calls = 0;
        int validate_calls = 0;
        int apply_calls = 0;
        DiffKernels diff =
            MakeDiffKernels(Config(false, true, 2, 2, 1, 1), legacy_calls,
                            validate_calls, apply_calls);
        const auto step = [&diff](DiffCmd cmd) {
            ApplyDiffCommand(diff, cmd, __FILE__, __LINE__);
        };

        step(DiffCmd{});
        step(DiffCmd{DiffCmdKind::Bind});
        step(DiffCmd{DiffCmdKind::NewEpoch}); // 0 -> 1 (max_epoch=1)
        step(DiffCmd{DiffCmdKind::NewEpoch}); // EpochExhausted
        step(DiffCmd{DiffCmdKind::Bind});     // SlotLive
        {
            DiffCmd detach = DiffCmd{};
            detach.kind = DiffCmdKind::DetachHandle;
            detach.entity_gen = 1;
            step(detach); // gen 1 -> detached
            step(DiffCmd{DiffCmdKind::Bind}); // gen 2
            detach.entity_gen = 2;
            step(detach); // gen 2 -> detached
        }
        step(DiffCmd{
            DiffCmdKind::Attach, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0}); // already active
        // Bind S2 at epoch 1 (S2 gen 1) for the job/ticket path.
        {
            DiffCmd bind_s2;
            bind_s2.kind = DiffCmdKind::Bind;
            bind_s2.slot = 2;
            step(bind_s2);
        }
        {
            DiffCmd bind_s1_again;
            bind_s1_again.kind = DiffCmdKind::Bind;
            bind_s1_again.slot = 1;
            step(bind_s1_again); // EntityGenerationExhausted (gen==max)
        }
        {
            DiffCmd submit;
            submit.kind = DiffCmdKind::Submit;
            submit.handle_slot = 2;
            submit.handle_epoch = 1;
            step(submit); // ticket 1
            DiffCmd submit_again = submit;
            step(submit_again); // JobBusy
            DiffCmd complete;
            complete.kind = DiffCmdKind::Complete;
            complete.ticket = 1;
            complete.delta = 3;
            step(complete);
            DiffCmd commit;
            commit.kind = DiffCmdKind::TryCommit;
            commit.job = 1;
            step(commit); // ok, ticket retained, job idle
            step(submit); // JobTicketExhausted
        }
        step(DiffCmd{DiffCmdKind::Detach}); // P1 g=1 -> draining
        step(DiffCmd{DiffCmdKind::FinishDrain}); // g=1 -> dead
        step(DiffCmd{DiffCmdKind::Attach}); // P1 g=2
        {
            DiffCmd detach = DiffCmd{};
            detach.kind = DiffCmdKind::Detach;
            detach.generation = 2;
            step(detach);
            detach.kind = DiffCmdKind::FinishDrain;
            step(detach);
            step(DiffCmd{DiffCmdKind::Attach}); // SessionGenerationExhausted
        }
        PT_CHECK(diff.legacy.self_check());
        PT_CHECK(diff.inplace.self_check());
        PT_CHECK(diff.status_counts[static_cast<std::size_t>(
                     ProtocolStatus::SessionGenerationExhausted)] != 0);
        PT_CHECK(diff.status_counts[static_cast<std::size_t>(
                     ProtocolStatus::EntityGenerationExhausted)] != 0);
        PT_CHECK(diff.status_counts[static_cast<std::size_t>(
                     ProtocolStatus::EpochExhausted)] != 0);
        PT_CHECK(diff.status_counts[static_cast<std::size_t>(
                     ProtocolStatus::JobTicketExhausted)] != 0);
    }

    // Direct write disabled: try_write rejects with DirectWriteDisabled while
    // try_commit still works (the switch only gates direct writes).
    {
        int legacy_calls = 0;
        int validate_calls = 0;
        int apply_calls = 0;
        DiffKernels diff =
            MakeDiffKernels(Config(false, false, 8, 8, 8, 8), legacy_calls,
                            validate_calls, apply_calls);
        ApplyDiffCommand(diff, DiffCmd{}, __FILE__, __LINE__); // attach
        ApplyDiffCommand(diff, DiffCmd{DiffCmdKind::Bind}, __FILE__, __LINE__);
        DiffCmd write;
        write.kind = DiffCmdKind::TryWrite;
        write.delta = 1;
        ApplyDiffCommand(diff, write, __FILE__, __LINE__);
        PT_CHECK(diff.status_counts[static_cast<std::size_t>(
                     ProtocolStatus::DirectWriteDisabled)] != 0);
        DiffCmd submit;
        submit.kind = DiffCmdKind::Submit;
        ApplyDiffCommand(diff, submit, __FILE__, __LINE__);
        DiffCmd complete;
        complete.kind = DiffCmdKind::Complete;
        complete.ticket = 1;
        complete.delta = 2;
        ApplyDiffCommand(diff, complete, __FILE__, __LINE__);
        DiffCmd commit;
        commit.kind = DiffCmdKind::TryCommit;
        ApplyDiffCommand(diff, commit, __FILE__, __LINE__);
        PT_CHECK(diff.inplace.memory().value == 2);
        PT_CHECK(diff.legacy.self_check());
        PT_CHECK(diff.inplace.self_check());
    }

    // Empty layout and duplicate layout ids: both kernels fail closed with the
    // exact same InvalidArgument messages as the baseline.
    {
        auto legacy_empty = LegacyBoundedKernel::Create(
            Config(), ProtocolLayout{}, TestMemory{}, BoundedCommit{});
        auto inplace_empty = InPlaceBoundedKernel::Create(
            Config(), ProtocolLayout{}, TestMemory{}, BoundedDomain{});
        PT_REQUIRE(legacy_empty.has_value());
        PT_REQUIRE(inplace_empty.has_value());
        const auto legacy_attach = legacy_empty->attach(P1);
        PT_REQUIRE(!legacy_attach.has_value());
        PT_OUTCOME(inplace_empty->attach(P1), UnknownPlugin);
        PT_CHECK(legacy_attach.error().kind ==
                 ToError(ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0}).kind);
        PT_CHECK(legacy_attach.error().message ==
                 ToError(ProtocolOutcome{ProtocolStatus::UnknownPlugin, 0})
                     .message);
        PT_CHECK(inplace_empty->new_epoch().ok());
        PT_CHECK(inplace_empty->epoch() == E(1));
        PT_CHECK(inplace_empty->self_check());

        const ProtocolLayout duplicate_layout{{P1, P1}, {}, {}, {}};
        auto legacy_dup = LegacyBoundedKernel::Create(
            Config(), duplicate_layout, TestMemory{}, BoundedCommit{});
        auto inplace_dup = InPlaceBoundedKernel::Create(
            Config(), ProtocolLayout{{P1, P1}, {}, {}, {}}, TestMemory{},
            BoundedDomain{});
        PT_REQUIRE(!legacy_dup.has_value());
        PT_REQUIRE(!inplace_dup.has_value());
        PT_CHECK(inplace_dup.error().kind == legacy_dup.error().kind);
        PT_CHECK(inplace_dup.error().message == legacy_dup.error().message);
        PT_CHECK(inplace_dup.error().message ==
                 "protocol: layout contains duplicate plugin id");
    }
}

PROTOCOL_TEST(inplace_matches_legacy_on_fixed_seed_random_commands)
{
    const auto run_random = [](ProtocolConfig config, std::uint64_t seed,
                               int steps) {
        int legacy_calls = 0;
        int validate_calls = 0;
        int apply_calls = 0;
        DiffKernels diff =
            MakeDiffKernels(config, legacy_calls, validate_calls, apply_calls);
        std::uint64_t rng = seed;
        for (int i = 0; i < steps; ++i)
        {
            if ((i % 64) == 0)
            {
                PT_CHECK(diff.legacy.self_check());
                PT_CHECK(diff.inplace.self_check());
            }
            ApplyDiffCommand(diff, RandomDiffCmd(rng), __FILE__, __LINE__);
        }
        PT_CHECK(diff.legacy.self_check());
        PT_CHECK(diff.inplace.self_check());
        PT_INVARIANTS(diff.legacy);
        PT_INVARIANTS(diff.inplace);
        PT_CHECK(diff.legacy.snapshot() == diff.inplace.snapshot());
    };

    run_random(Config(false, true, 8, 8, 8, 8), 0x123456789ABCDEF1ULL, 1200);
    run_random(Config(true, true, 16, 16, 16, 16), 0x0F0F0F0F0F0F0F0FULL, 1200);
    run_random(Config(false, false, 4, 4, 2, 4), 0xA5A5A5A5A5A5A5A5ULL, 800);
}

PROTOCOL_TEST(inplace_domain_validation_and_apply_gating)
{
    int validate_calls = 0;
    int apply_calls = 0;
    auto made = InPlaceBoundedKernel::Create(
        Config(/*allow_overlap=*/true, /*enable_direct_write=*/true),
        StandardLayout(), TestMemory{5},
        BoundedDomain{&validate_calls, &apply_calls});
    PT_REQUIRE(made.has_value());
    auto& kernel = *made;

    PT_OUTCOME(kernel.attach(P1), Ok);
    const auto active = PT_VALUE(kernel.active_session(P1));
    PT_REQUIRE(active.has_value());
    const SessionGeneration generation = *active;
    PT_OUTCOME(kernel.bind_handle(S1), Ok);
    const auto handle_result = PT_VALUE(kernel.handle_of(S1));
    PT_REQUIRE(handle_result.has_value());
    const EntityHandle handle = *handle_result;

    // Domain rejection: Validate ran once, Apply never ran, zero change.
    const auto before_reject = kernel.snapshot();
    const ProtocolOutcome rejected =
        kernel.try_write(P1, generation, handle, TestOp{5000});
    PT_CHECK(rejected.status == ProtocolStatus::DomainRejected);
    PT_CHECK(rejected.domain == kBoundedRejectCode);
    PT_CHECK(validate_calls == 1);
    PT_CHECK(apply_calls == 0);
    PT_CHECK(kernel.snapshot() == before_reject);
    PT_CHECK(kernel.memory() == TestMemory{5});
    PT_INVARIANTS(kernel);

    // Protocol gate failures never reach Validate or Apply.
    const ProtocolOutcome stale_session =
        kernel.try_write(P1, G(999), handle, TestOp{1});
    PT_CHECK(stale_session.status == ProtocolStatus::SessionInactive);
    const ProtocolOutcome unknown_plugin =
        kernel.try_write(P_UNKNOWN, generation, handle, TestOp{1});
    PT_CHECK(unknown_plugin.status == ProtocolStatus::UnknownPlugin);
    const ProtocolOutcome stale_handle =
        kernel.try_write(P1, generation, H(2, 1, 0), TestOp{1});
    PT_CHECK(stale_handle.status == ProtocolStatus::InvalidHandle);
    PT_CHECK(validate_calls == 1);
    PT_CHECK(apply_calls == 0);
    PT_CHECK(kernel.snapshot() == before_reject);

    // Accepted write: Validate then Apply then ghosts; jobs untouched.
    PT_OUTCOME(kernel.try_write(P1, generation, handle, TestOp{5}), Ok);
    PT_CHECK(validate_calls == 2);
    PT_CHECK(apply_calls == 1);
    PT_CHECK(kernel.memory() == TestMemory{10});
    const auto snapshot_after_write = kernel.snapshot();
    const auto &last_commit = snapshot_after_write.last_commit;
    if (!last_commit.has_value())
    {
        Fail(__FILE__, __LINE__, "accepted write did not set lastCommit");
    }
    else
    {
        PT_CHECK(last_commit->plugin == P1);
        PT_CHECK(last_commit->generation == generation);
        PT_CHECK(last_commit->handle == handle);
    }
    PT_CHECK(snapshot_after_write.handle_last_write == handle);
    PT_CHECK(snapshot_after_write.jobs[0].state == JobState::Idle);
    PT_INVARIANTS(kernel);

    // Commit path with a rejecting payload: gate passes, Validate rejects,
    // Apply does not run and the done job/payload/ghosts stay unchanged.
    PT_OUTCOME(kernel.submit(P1, generation, handle, J1), Ok);
    const auto job_after_submit = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(job_after_submit.ticket.has_value());
    const JobTicket ticket = *job_after_submit.ticket;
    PT_OUTCOME(kernel.complete(J1, ticket, TestOp{5000}), Ok);
    const auto before_commit_reject = kernel.snapshot();
    const ProtocolOutcome commit_rejected =
        kernel.try_commit(P1, generation, J1);
    PT_CHECK(commit_rejected.status == ProtocolStatus::DomainRejected);
    PT_CHECK(commit_rejected.domain == kBoundedRejectCode);
    PT_CHECK(validate_calls == 3);
    PT_CHECK(apply_calls == 1);
    PT_CHECK(kernel.snapshot() == before_commit_reject);
    PT_CHECK(PT_VALUE(kernel.job(J1)).state == JobState::Done);
    PT_INVARIANTS(kernel);

    // Commit protocol gates (inactive session, job not done) do not call
    // Validate/Apply.
    PT_OUTCOME(kernel.try_commit(P1, G(999), J1), SessionInactive);
    PT_OUTCOME(kernel.try_commit(P1, generation, J2), JobNotDone);
    PT_OUTCOME(kernel.try_commit(P_UNKNOWN, generation, J1), UnknownPlugin);
    PT_OUTCOME(kernel.try_commit(P1, generation, J_UNKNOWN), UnknownJob);
    PT_CHECK(validate_calls == 3);
    PT_CHECK(apply_calls == 1);
    PT_CHECK(kernel.snapshot() == before_commit_reject);

    // An accepted commit on another job succeeds, resets only J2, retains its
    // ticket and leaves the rejected J1 done job untouched.
    PT_OUTCOME(kernel.submit(P1, generation, handle, J2), Ok);
    const auto j2_submit = PT_VALUE(kernel.job(J2));
    PT_REQUIRE(j2_submit.ticket.has_value());
    PT_OUTCOME(kernel.complete(J2, *j2_submit.ticket, TestOp{2}), Ok);
    PT_OUTCOME(kernel.try_commit(P1, generation, J2), Ok);
    PT_CHECK(validate_calls == 4);
    PT_CHECK(apply_calls == 2);
    PT_CHECK(kernel.memory() == TestMemory{12});
    const auto j2_view = PT_VALUE(kernel.job(J2));
    PT_CHECK(j2_view.state == JobState::Idle);
    PT_CHECK(j2_view.ticket == *j2_submit.ticket);
    PT_CHECK(!j2_view.payload.has_value());
    PT_CHECK(!j2_view.owner_handle.has_value());
    const auto j1_view = PT_VALUE(kernel.job(J1));
    PT_CHECK(j1_view.state == JobState::Done);
    if (!j1_view.payload.has_value())
    {
        Fail(__FILE__, __LINE__, "rejected commit lost the done payload");
    }
    else
    {
        PT_CHECK(j1_view.payload->delta == 5000);
    }
    PT_INVARIANTS(kernel);
}

PROTOCOL_TEST(inplace_no_validate_domain_treats_validation_as_passing)
{
    int apply_calls = 0;
    auto made = InPlaceNoValidateKernel::Create(
        Config(), StandardLayout(), TestMemory{},
        NoValidateDomain{&apply_calls});
    PT_REQUIRE(made.has_value());
    auto& kernel = *made;
    PT_OUTCOME(kernel.attach(P1), Ok);
    const auto active = PT_VALUE(kernel.active_session(P1));
    PT_REQUIRE(active.has_value());
    const SessionGeneration generation = *active;
    PT_OUTCOME(kernel.bind_handle(S1), Ok);
    const auto handle = HandleOf(kernel, S1);

    // No Validate member: huge deltas are accepted; Apply determines the state.
    PT_OUTCOME(kernel.try_write(P1, generation, handle, TestOp{100000}), Ok);
    PT_CHECK(kernel.memory() == TestMemory{100000});
    PT_CHECK(apply_calls == 1);

    PT_OUTCOME(kernel.submit(P1, generation, handle, J1), Ok);
    const auto view = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(view.ticket.has_value());
    PT_OUTCOME(kernel.complete(J1, *view.ticket, TestOp{-7}), Ok);
    PT_OUTCOME(kernel.try_commit(P1, generation, J1), Ok);
    PT_CHECK(kernel.memory() == TestMemory{99993});
    PT_CHECK(apply_calls == 2);
    PT_CHECK(kernel.self_check());
}

PROTOCOL_TEST(inplace_bounded_domain_witnesses_domain_spec_samples)
{
    BoundedDomain domain;
    BoundedCommit commit;
    const std::int64_t bases[] = {0, 500, -500, 999, -999, 1000, -1000};
    const std::int64_t deltas[] = {-1500, -1000, -999, -1, 0, 1,
                                   999,   1000,  1500,  5000};
    for (const std::int64_t base : bases)
    {
        for (const std::int64_t delta : deltas)
        {
            const TestMemory before{base};
            const TestOp op{delta};
            const std::uint8_t code = domain.Validate(op, before);
            bool threw = false;
            TestMemory committed{};
            try
            {
                committed = commit(op, before);
            }
            catch (const std::runtime_error&)
            {
                threw = true;
            }
            // DomainSpec 1: validate == 0 iff legacy commit succeeds.
            PT_CHECK((code == 0) == !threw);
            if (!threw)
            {
                // DomainSpec 2: Apply result == legacy commit result.
                TestMemory applied = before;
                domain.Apply(op, applied);
                PT_CHECK(applied == committed);
            }
        }
    }
}

PROTOCOL_TEST(inplace_hot_paths_allocate_zero_on_success_and_rejections)
{
    {
        std::string alloc_detail;
        if (!p4test::AllocCounterSelfTest(alloc_detail))
        {
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
            // The ASan runtime intercepts the over-aligned global operator new
            // probe, so the test-only counter reports aligned=0/0 here. The
            // ordinary single/array probes and the hot-path scopes below still
            // count; the full self-test runs in the non-sanitized Release
            // protocol/bench executables.
            (void)alloc_detail;
#else
            Fail(__FILE__, __LINE__,
                 "alloc counter self-test failed: " + alloc_detail);
#endif
#else
            Fail(__FILE__, __LINE__,
                 "alloc counter self-test failed: " + alloc_detail);
#endif
        }
    }

    int validate_calls = 0;
    int apply_calls = 0;
    auto made = InPlaceBoundedKernel::Create(
        Config(/*allow_overlap=*/true, /*enable_direct_write=*/true),
        StandardLayout(), TestMemory{},
        BoundedDomain{&validate_calls, &apply_calls});
    PT_REQUIRE(made.has_value());
    auto& kernel = *made;

    PT_OUTCOME(kernel.attach(P1), Ok);
    const auto active = PT_VALUE(kernel.active_session(P1));
    PT_REQUIRE(active.has_value());
    const SessionGeneration generation = *active;
    PT_OUTCOME(kernel.bind_handle(S1), Ok);
    const auto handle = HandleOf(kernel, S1);

    const auto expect_zero_alloc = [](auto&& call) -> ProtocolOutcome {
        ProtocolOutcome outcome{};
        p4test::AllocStats stats{};
        {
            p4test::ScopedAllocCount scope;
            outcome = call();
            stats = scope.Stop();
        }
        if (stats.count != 0 || stats.bytes != 0)
        {
            Fail(__FILE__, __LINE__,
                 "hot protocol path allocated " +
                     std::to_string(stats.count) + " time(s), " +
                     std::to_string(stats.bytes) + " byte(s)");
        }
        return outcome;
    };

    // Success write.
    PT_CHECK(expect_zero_alloc([&kernel, &generation, handle]() {
                  return kernel.try_write(P1, generation, handle, TestOp{1});
              }).ok());
    // Gate rejections: unknown plugin, inactive session, invalid handle, and
    // domain rejection.
    PT_OUTCOME(expect_zero_alloc([&kernel, &generation, handle]() {
                   return kernel.try_write(P_UNKNOWN, generation, handle,
                                           TestOp{1});
               }),
               UnknownPlugin);
    PT_OUTCOME(expect_zero_alloc([&kernel, handle]() {
                   return kernel.try_write(P1, G(999), handle, TestOp{1});
               }),
               SessionInactive);
    PT_OUTCOME(expect_zero_alloc([&kernel, &generation]() {
                   return kernel.try_write(P1, generation, H(2, 1, 0),
                                           TestOp{1});
               }),
               InvalidHandle);
    {
        const ProtocolOutcome domain_rejected =
            expect_zero_alloc([&kernel, &generation, handle]() {
                return kernel.try_write(P1, generation, handle,
                                        TestOp{5000});
            });
        PT_CHECK(domain_rejected.status == ProtocolStatus::DomainRejected);
        PT_CHECK(domain_rejected.domain == kBoundedRejectCode);
    }

    // Success commit cycle: submit/complete happen outside the counted scope;
    // try_commit itself must not allocate.
    PT_OUTCOME(kernel.submit(P1, generation, handle, J1), Ok);
    const auto job = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(job.ticket.has_value());
    PT_OUTCOME(kernel.complete(J1, *job.ticket, TestOp{2}), Ok);
    PT_CHECK(expect_zero_alloc([&kernel, &generation]() {
                  return kernel.try_commit(P1, generation, J1);
              }).ok());
    PT_CHECK(kernel.memory() == TestMemory{3});

    // Commit gate rejections and domain rejection.
    PT_OUTCOME(expect_zero_alloc([&kernel, &generation]() {
                   return kernel.try_commit(P1, generation, J1);
               }),
               JobNotDone);
    PT_OUTCOME(expect_zero_alloc([&kernel]() {
                   return kernel.try_commit(P_UNKNOWN, G(1), J1);
               }),
               UnknownPlugin);
    PT_OUTCOME(expect_zero_alloc([&kernel, &generation]() {
                   return kernel.try_commit(P1, generation, J_UNKNOWN);
               }),
               UnknownJob);
    PT_OUTCOME(expect_zero_alloc([&kernel]() {
                   return kernel.try_commit(P1, G(999), J1);
               }),
               SessionInactive);

    // Invalid captured handle (detach after complete) and owner mismatch.
    PT_OUTCOME(kernel.submit(P1, generation, handle, J2), Ok);
    const auto j2 = PT_VALUE(kernel.job(J2));
    PT_REQUIRE(j2.ticket.has_value());
    PT_OUTCOME(kernel.complete(J2, *j2.ticket, TestOp{4}), Ok);
    PT_OUTCOME(kernel.detach_handle(S1, handle.generation), Ok);
    PT_OUTCOME(expect_zero_alloc([&kernel, &generation]() {
                   return kernel.try_commit(P1, generation, J2);
               }),
               InvalidHandle);
    PT_OUTCOME(kernel.reclaim_done(P1, generation, J2), Ok);

    PT_OUTCOME(kernel.bind_handle(S1), Ok);
    const auto rebound = HandleOf(kernel, S1);
    PT_OUTCOME(kernel.attach(P2), Ok);
    const auto p2_active = PT_VALUE(kernel.active_session(P2));
    PT_REQUIRE(p2_active.has_value());
    const SessionGeneration p2_generation = *p2_active;
    PT_OUTCOME(kernel.submit(P2, p2_generation, rebound, J3), Ok);
    const auto j3 = PT_VALUE(kernel.job(J3));
    PT_REQUIRE(j3.ticket.has_value());
    PT_OUTCOME(kernel.complete(J3, *j3.ticket, TestOp{1}), Ok);
    PT_OUTCOME(expect_zero_alloc([&kernel, &generation]() {
                   return kernel.try_commit(P1, generation, J3);
               }),
               JobOwnerMismatch);

    // Domain rejection on try_commit: zero alloc, zero change.
    const auto before_reject = kernel.snapshot();
    PT_OUTCOME(kernel.submit(P1, generation, rebound, J1), Ok);
    const auto j1 = PT_VALUE(kernel.job(J1));
    PT_REQUIRE(j1.ticket.has_value());
    PT_OUTCOME(kernel.complete(J1, *j1.ticket, TestOp{5000}), Ok);
    const auto before_commit = kernel.snapshot();
    const ProtocolOutcome rejected =
        expect_zero_alloc([&kernel, &generation]() {
            return kernel.try_commit(P1, generation, J1);
        });
    PT_CHECK(rejected.status == ProtocolStatus::DomainRejected);
    PT_CHECK(rejected.domain == kBoundedRejectCode);
    PT_CHECK(kernel.snapshot() == before_commit);
    (void)before_reject;

    // Direct-write-disabled kernel: rejection is also allocation-free.
    {
        int disabled_validate = 0;
        int disabled_apply = 0;
        auto disabled_made = InPlaceBoundedKernel::Create(
            Config(false, false, 8, 8, 8, 8), SingleLayout(), TestMemory{},
            BoundedDomain{&disabled_validate, &disabled_apply});
        PT_REQUIRE(disabled_made.has_value());
        auto& disabled = *disabled_made;
        PT_OUTCOME(disabled.attach(P1), Ok);
        PT_OUTCOME(disabled.bind_handle(S1), Ok);
        const auto disabled_handle = HandleOf(disabled, S1);
        ProtocolOutcome outcome{};
        p4test::AllocStats stats{};
        {
            p4test::ScopedAllocCount scope;
            outcome = disabled.try_write(P1, G(1), disabled_handle,
                                         TestOp{1});
            stats = scope.Stop();
        }
        PT_CHECK(outcome.status == ProtocolStatus::DirectWriteDisabled);
        PT_CHECK(stats.count == 0 && stats.bytes == 0);
        PT_CHECK(disabled.check_invariants().has_value());
    }

    PT_CHECK(kernel.self_check());
    PT_INVARIANTS(kernel);
    PT_INVARIANTS(kernel);
}
