// Session, draining/dead, resource-ownership and session-counter tests (U1).

#include "protocol_test_support.h"

using namespace protocol_test;

PROTOCOL_TEST(attach_issues_generation_and_sets_session_state)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, SingleLayout());
    const Snapshot initial = kernel.snapshot();
    PT_INVARIANTS(kernel);
    PT_CHECK(kernel.self_check());
    PT_CHECK(!PT_VALUE(kernel.active_session(P1)).has_value());
    PT_CHECK(kernel.epoch() == E(0));
    PT_CHECK(kernel.memory() == TestMemory{0});
    PT_CHECK(kernel.config() == Config());
    PT_CHECK(kernel.layout().plugins.size() == 1);

    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g1.value() == 1);
    PT_CHECK(PT_VALUE(kernel.active_session(P1)) ==
             std::optional<SessionGeneration>{G(1)});
    PT_CHECK(kernel.memory() == initial.memory);
    PT_CHECK(calls == 0);

    const auto view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.plugin == P1);
    PT_CHECK(view.active == G(1));
    PT_CHECK(view.sess_gen == G(1));
    PT_CHECK(view.draining.empty());
    PT_CHECK(view.dead.empty());
    PT_CHECK(view.resources.size() == 1);
    PT_CHECK(view.resources.at(0).resource == R1);
    PT_CHECK(!view.resources.at(0).generation.has_value());
    PT_CHECK(!view.last_writer.has_value());
    PT_CHECK(kernel.snapshot().sessions.at(0) == view);
    PT_CHECK(!kernel.snapshot().last_commit.has_value());
    PT_CHECK(!kernel.snapshot().handle_last_write.has_value());
    PT_INVARIANTS(kernel);

    // Attaching the same plugin again never overwrites the active generation.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session already active", kernel.attach(P1));
    PT_CHECK(kernel.snapshot().sessions.at(0) == view);
    PT_CHECK(calls == 0);
}

PROTOCOL_TEST(attach_requires_draining_without_overlap)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/false), &calls,
                            SingleLayout());
    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.detach_session(P1, g1));
    PT_INVARIANTS(kernel);

    auto view = PT_VALUE(kernel.session(P1));
    PT_CHECK(!view.active.has_value());
    PT_CHECK(view.draining == std::vector<SessionGeneration>{g1});
    PT_CHECK(view.dead.empty());
    PT_CHECK(!PT_VALUE(kernel.active_session(P1)).has_value());

    // Without allow_overlap a draining generation blocks a new attach.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session must drain before attach",
                kernel.attach(P1));

    // A zero generation is not representable: the raw boundary funnel
    // rejects it before any typed API call can be formed.
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());

    // Invalid/unrelated finish_drain calls fail closed.
    PT_REJECTED(kernel, calls, ErrorKind::NotFound,
                "protocol: session generation is not draining",
                kernel.finish_drain(P1, G(2)));
    PT_OK(kernel.finish_drain(P1, g1));
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.draining.empty());
    PT_CHECK(view.dead == std::vector<SessionGeneration>{G(1)});
    PT_CHECK(calls == 0);

    // Repeating finish_drain or detaching the old generation is a no-op error.
    PT_REJECTED(kernel, calls, ErrorKind::NotFound,
                "protocol: session generation is not draining",
                kernel.finish_drain(P1, G(1)));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.detach_session(P1, G(1)));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id", kernel.attach(P_UNKNOWN));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                kernel.detach_session(P_UNKNOWN, G(1)));

    // Once drained, the next attach issues generation 2; g1 stays dead.
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    PT_REQUIRE(PT_VALUE(kernel.active_session(P1)) ==
               std::optional<SessionGeneration>{g2});
    PT_CHECK(PT_VALUE(kernel.session(P1)).dead ==
             std::vector<SessionGeneration>{G(1)});
    PT_CHECK(PT_VALUE(kernel.session(P1)).sess_gen == G(2));
    PT_INVARIANTS(kernel);
    PT_CHECK(calls == 0);
}

PROTOCOL_TEST(overlap_allows_old_draining_and_new_active)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true), &calls,
                            SingleLayout());
    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.register_resource(P1, g1, R1));
    PT_CHECK(PT_VALUE(kernel.session(P1)).resources.at(0).generation == g1);
    PT_OK(kernel.detach_session(P1, g1));
    PT_CHECK(!PT_VALUE(kernel.session(P1)).resources.at(0).generation.has_value());

    // Overlap: attach succeeds while generation 1 is still draining.
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    auto view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.active == g2);
    PT_CHECK(view.draining == std::vector<SessionGeneration>{g1});
    PT_CHECK(view.dead.empty());
    PT_INVARIANTS(kernel);

    // The old generation cannot write resources or detach again.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session already active", kernel.attach(P1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.detach_session(P1, g1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.register_resource(P1, g1, R1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.unregister_resource(P1, g1, R1));

    // The new generation owns resources independently of the draining one.
    PT_OK(kernel.register_resource(P1, g2, R1));
    PT_CHECK(PT_VALUE(kernel.session(P1)).resources.at(0).generation == g2);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: resource slot already owned",
                kernel.register_resource(P1, g2, R1));
    PT_OK(kernel.unregister_resource(P1, g2, R1));
    PT_OK(kernel.register_resource(P1, g2, R1));

    // Draining of the old generation may finish while the new one is active.
    PT_OK(kernel.finish_drain(P1, g1));
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.active == g2);
    PT_CHECK(view.draining.empty());
    PT_CHECK(view.dead == std::vector<SessionGeneration>{g1});
    PT_REJECTED(kernel, calls, ErrorKind::NotFound,
                "protocol: session generation is not draining",
                kernel.finish_drain(P1, g1));

    // Detach of the active generation releases only its own resources.
    PT_OK(kernel.detach_session(P1, g2));
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK(!view.active.has_value());
    PT_CHECK(view.draining == std::vector<SessionGeneration>{g2});
    PT_CHECK(view.dead == std::vector<SessionGeneration>{g1});
    PT_CHECK(!view.resources.at(0).generation.has_value());
    PT_INVARIANTS(kernel);

    PT_OK(kernel.finish_drain(P1, g2));
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.draining.empty());
    PT_CHECK((view.dead == std::vector<SessionGeneration>{G(1), G(2)}));

    // Dead generations are retained and never become active again; a new
    // attach issues generation 3 and leaves the dead set alone.
    const auto g3 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g3.value() == 3);
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.active == g3);
    PT_CHECK((view.dead == std::vector<SessionGeneration>{G(1), G(2)}));
    PT_CHECK(view.sess_gen == g3);
    PT_INVARIANTS(kernel);
    PT_CHECK(calls == 0);
}

PROTOCOL_TEST(resource_ownership_rules_and_cleanup)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, SingleLayout());

    // No active session: resource commands fail without touching anything.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.register_resource(P1, G(1), R1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.unregister_resource(P1, G(1), R1));

    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.register_resource(P1, G(2), R1));
    PT_CHECK(!SessionGeneration::TryFromValue(0).has_value());
    // Free slot: unregister reports the owner mismatch, not success.
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: resource owner mismatch",
                kernel.unregister_resource(P1, g1, R1));

    PT_OK(kernel.register_resource(P1, g1, R1));
    PT_CHECK(PT_VALUE(kernel.session(P1)).resources.at(0).generation == g1);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: resource slot already owned",
                kernel.register_resource(P1, g1, R1));
    PT_OK(kernel.unregister_resource(P1, g1, R1));
    PT_CHECK(!PT_VALUE(kernel.session(P1)).resources.at(0).generation.has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Permission,
                "protocol: resource owner mismatch",
                kernel.unregister_resource(P1, g1, R1));

    // Registered resources of the active generation are released on detach.
    PT_OK(kernel.register_resource(P1, g1, R1));
    PT_OK(kernel.detach_session(P1, g1));
    PT_CHECK(!PT_VALUE(kernel.session(P1)).resources.at(0).generation.has_value());
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.register_resource(P1, g1, R1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.unregister_resource(P1, g1, R1));

    PT_OK(kernel.finish_drain(P1, g1));
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    PT_OK(kernel.register_resource(P1, g2, R1));
    PT_CHECK(PT_VALUE(kernel.session(P1)).resources.at(0).generation == g2);
    PT_INVARIANTS(kernel);

    // Unknown identifiers are rejected before any state guard and never
    // inserted into the tables.
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id",
                kernel.register_resource(P_UNKNOWN, g2, R1));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown resource slot",
                kernel.register_resource(P1, g2, R_UNKNOWN));
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown resource slot",
                kernel.unregister_resource(P1, g2, R_UNKNOWN));
    PT_CHECK(!kernel.has_plugin(P_UNKNOWN));
    PT_CHECK(!kernel.has_resource(R_UNKNOWN));
    PT_CHECK(kernel.snapshot().sessions.size() == 1);
    PT_CHECK(PT_VALUE(kernel.session(P1)).resources.at(0).generation == g2);
    PT_INVARIANTS(kernel);
    PT_CHECK(calls == 0);
}

PROTOCOL_TEST(session_generation_bound_is_fail_closed)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true, true,
                                   /*max_sess_gen=*/2),
                            &calls, SingleLayout());
    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_OK(kernel.detach_session(P1, g1));
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);

    // Active takes priority over counter exhaustion.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session already active", kernel.attach(P1));

    PT_OK(kernel.detach_session(P1, g2));
    PT_OK(kernel.finish_drain(P1, g1));
    PT_OK(kernel.finish_drain(P1, g2));
    const Snapshot at_bound = kernel.snapshot();

    // sessGen == max_sess_gen: attach is rejected and the whole state stays
    // identical (no wrap to 0, no generation 3).
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session generation bound exhausted",
                kernel.attach(P1));
    PT_CHECK(kernel.snapshot() == at_bound);
    PT_CHECK(PT_VALUE(kernel.session(P1)).sess_gen == G(2));
    PT_CHECK(!PT_VALUE(kernel.session(P1)).active.has_value());
    PT_CHECK((PT_VALUE(kernel.session(P1)).dead ==
              std::vector<SessionGeneration>{G(1), G(2)}));
    PT_INVARIANTS(kernel);

    // Counter exhaustion is reported before the must-drain policy.
    int other_calls = 0;
    auto other = NewKernel(Config(/*allow_overlap=*/false, true,
                                  /*max_sess_gen=*/1),
                           &other_calls, SingleLayout());
    const auto only = PT_VALUE(other.attach(P1));
    PT_OK(other.detach_session(P1, only));
    PT_REJECTED(other, other_calls, ErrorKind::Conflict,
                "protocol: session generation bound exhausted",
                other.attach(P1));
    PT_CHECK(PT_VALUE(other.session(P1)).sess_gen == G(1));
    PT_INVARIANTS(other);
    PT_CHECK(calls == 0);
    PT_CHECK(other_calls == 0);
}

PROTOCOL_TEST(zero_maxima_and_default_config_fail_closed)
{
    // Default-constructed configuration: all maxima 0, both flags false.
    {
        int calls = 0;
        auto kernel = NewKernel(ProtocolConfig{}, &calls, SingleLayout());
        const Snapshot initial = kernel.snapshot();
        PT_CHECK(kernel.config() == ProtocolConfig{});
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: session generation bound exhausted",
                    kernel.attach(P1));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: entity generation bound exhausted",
                    kernel.bind_handle(S1));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: epoch bound exhausted", kernel.new_epoch());
        PT_REJECTED(kernel, calls, ErrorKind::Permission,
                    "protocol: direct write is disabled",
                    kernel.try_write(P1, G(1), H(1, 1, 0), TestOp{1}));
        PT_CHECK(kernel.snapshot() == initial);
        PT_INVARIANTS(kernel);
    }

    // max_sess_gen = 0 while everything else is usable.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(false, true, /*max_sess_gen=*/0), &calls,
                                SingleLayout());
        const Snapshot initial = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: session generation bound exhausted",
                    kernel.attach(P1));
        PT_CHECK(kernel.snapshot() == initial);
        PT_OK(kernel.new_epoch());
        PT_CHECK(kernel.epoch() == E(1));
        PT_INVARIANTS(kernel);
    }

    // max_ticket = 0: the asynchronous path attaches and binds but Submit fails
    // closed, reaching no pending state and leaving the job row untouched.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(false, true, 4, 4, 4,
                                       /*max_ticket=*/0),
                                &calls, SingleLayout());
        const auto g = PT_VALUE(kernel.attach(P1));
        PT_OK(kernel.bind_handle(S1));
        const auto h = PT_VALUE(kernel.handle_of(S1));
        PT_REQUIRE(h.has_value());
        const Snapshot before_submit = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: job ticket bound exhausted",
                    kernel.submit(P1, g, *h, J1));
        PT_CHECK(kernel.snapshot() == before_submit);
        const auto job = PT_VALUE(kernel.job(J1));
        PT_CHECK(job.state == JobState::Idle);
        PT_CHECK(!job.ticket.has_value());
        PT_CHECK(!job.owner_gen.has_value());
        PT_CHECK(!job.payload.has_value());
        PT_INVARIANTS(kernel);
    }

    // max_slot_gen = 0 and max_epoch = 0 are covered in the handle tests too;
    // here we only assert that both reject without changing state.
    {
        int calls = 0;
        auto kernel = NewKernel(Config(false, true, 4, /*max_slot_gen=*/0, 0,
                                       4),
                                &calls, SingleLayout());
        const Snapshot initial = kernel.snapshot();
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: entity generation bound exhausted",
                    kernel.bind_handle(S1));
        PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                    "protocol: epoch bound exhausted", kernel.new_epoch());
        PT_CHECK(kernel.snapshot() == initial);
        PT_INVARIANTS(kernel);
    }
}

PROTOCOL_TEST(unknown_plugins_and_other_plugin_generations_are_rejected)
{
    int calls = 0;
    auto kernel = NewKernel(Config(), &calls, StandardLayout());

    // P3 is a valid-looking id that is not in the layout; nothing is inserted.
    PT_REJECTED(kernel, calls, ErrorKind::InvalidArgument,
                "protocol: unknown plugin id", kernel.attach(P3));
    PT_CHECK(!kernel.has_plugin(P3));
    PT_CHECK(!kernel.has_plugin(P_UNKNOWN));
    PT_CHECK(kernel.snapshot().sessions.size() == 2);

    const auto g1 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g1.value() == 1);

    // P2 has no active session; its own generation high-water mark is 0.
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.detach_session(P2, G(1)));
    PT_REJECTED(kernel, calls, ErrorKind::NotFound,
                "protocol: session generation is not draining",
                kernel.finish_drain(P2, G(1)));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.register_resource(P2, G(1), R1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.unregister_resource(P2, G(1), R1));

    // P2's first attach is generation 1 independently of P1's generation 1.
    const auto p2g1 = PT_VALUE(kernel.attach(P2));
    PT_CHECK(p2g1.value() == 1);
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.detach_session(P2, G(2)));
    PT_CHECK(PT_VALUE(kernel.session(P1)).active == g1);
    PT_CHECK(PT_VALUE(kernel.session(P2)).active == p2g1);

    // P1's draining/dead/resource state is independent of P2's active session.
    PT_OK(kernel.register_resource(P1, g1, R1));
    PT_OK(kernel.detach_session(P1, g1));
    PT_CHECK(PT_VALUE(kernel.session(P1)).draining ==
             std::vector<SessionGeneration>{g1});
    PT_CHECK(PT_VALUE(kernel.session(P2)).active == p2g1);
    PT_CHECK(PT_VALUE(kernel.session(P2)).draining.empty());
    PT_OK(kernel.finish_drain(P1, g1));
    const auto g2 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g2.value() == 2);
    PT_INVARIANTS(kernel);
    PT_CHECK(calls == 0);
}

PROTOCOL_TEST(draining_and_dead_sets_never_release_generations)
{
    int calls = 0;
    auto kernel = NewKernel(Config(/*allow_overlap=*/true), &calls,
                            SingleLayout());
    for (std::uint64_t expected = 1; expected <= 4; ++expected)
    {
        const auto g = PT_VALUE(kernel.attach(P1));
        PT_CHECK(g.value() == expected);
        PT_OK(kernel.detach_session(P1, g));
    }
    auto view = PT_VALUE(kernel.session(P1));
    PT_CHECK(!view.active.has_value());
    PT_CHECK((view.draining ==
              std::vector<SessionGeneration>{G(1), G(2), G(3), G(4)}));
    PT_CHECK(view.sess_gen == G(4));

    // Finish drains out of order: the dead set stays strictly increasing.
    PT_OK(kernel.finish_drain(P1, G(2)));
    PT_OK(kernel.finish_drain(P1, G(4)));
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK((view.draining == std::vector<SessionGeneration>{G(1), G(3)}));
    PT_CHECK((view.dead == std::vector<SessionGeneration>{G(2), G(4)}));
    PT_REJECTED(kernel, calls, ErrorKind::NotFound,
                "protocol: session generation is not draining",
                kernel.finish_drain(P1, G(2)));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.register_resource(P1, G(2), R1));
    PT_REJECTED(kernel, calls, ErrorKind::Conflict,
                "protocol: session is not active",
                kernel.detach_session(P1, G(4)));

    // Finishing the remaining drains moves them to dead in order.
    PT_OK(kernel.finish_drain(P1, G(1)));
    PT_OK(kernel.finish_drain(P1, G(3)));
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.draining.empty());
    PT_CHECK((view.dead ==
              std::vector<SessionGeneration>{G(1), G(2), G(3), G(4)}));

    // A new generation starts above the dead set; dead generations stay dead.
    const auto g5 = PT_VALUE(kernel.attach(P1));
    PT_CHECK(g5.value() == 5);
    view = PT_VALUE(kernel.session(P1));
    PT_CHECK(view.active == g5);
    PT_CHECK((view.dead ==
              std::vector<SessionGeneration>{G(1), G(2), G(3), G(4)}));
    PT_INVARIANTS(kernel);
    PT_CHECK(calls == 0);
}
