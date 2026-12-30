// SDK-free ConVar lease/port lifecycle tests: move-only RAII leases, stale
// leases never unbinding newer watches, port destroyed before lease, callback
// exception isolation and the reentrancy contract enforced by the fake port.

#include "convar_test_support.h"
#include "fake_convar_port.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using template_ext::ConVarCapabilities;
using template_ext::ConVarChange;
using template_ext::ConVarChangeCallback;
using template_ext::ConVarInt;
using template_ext::ConVarLease;
using template_ext::ConVarType;
using template_ext::ConVarValue;
using template_ext::ErrorKind;

namespace
{

struct SeenChange
{
    std::string name;
    ConVarType type = ConVarType::Bool;
    ConVarValue value = false;
    std::string old_string;
    bool has_old_string = false;
};

struct Recorder
{
    std::vector<SeenChange> events;

    [[nodiscard]] std::size_t Count() const noexcept { return events.size(); }

    void operator()(const ConVarChange &change)
    {
        events.push_back(SeenChange{change.name, change.type, change.new_value,
                                    change.old_string, change.has_old_string});
    }
};

CONVAR_TEST(LeaseDefaultAndEmptyState)
{
    ConVarLease lease;
    CHECK(!lease.Active());
    CHECK(!static_cast<bool>(lease));
    CHECK_EQ(lease.Name(), std::string_view());
    CHECK_EQ(lease.Type(), ConVarType::Bool);
    const ConVarCapabilities caps = lease.Capabilities();
    CHECK(!caps.find);
    CHECK(!caps.read);
    CHECK(!caps.write);
    CHECK(!caps.watch);
    CHECK(!caps.create);

    // Idempotent operations on an empty lease are safe no-ops.
    lease.Unbind();
    lease.Release();
    CHECK(!lease.Active());

    ConVarLease moved(std::move(lease));
    CHECK(!moved.Active());
    CHECK_EQ(moved.Name(), std::string_view());
}

CONVAR_TEST(WatchReturnsArmedLeaseWithSnapshot)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 5, .string_value = "5"}));
    Recorder recorder;

    auto watched = port.Watch("sv_a", ConVarType::Int,
                              [&recorder](const ConVarChange &change) {
                                  recorder(change);
                              });
    CHECK_OK(watched);
    if (!watched)
        return;
    ConVarLease lease = std::move(*watched);

    CHECK(lease.Active());
    CHECK(static_cast<bool>(lease));
    CHECK_EQ(lease.Name(), std::string_view("sv_a"));
    CHECK_EQ(lease.Type(), ConVarType::Int);
    const ConVarCapabilities caps = lease.Capabilities();
    CHECK(caps.find);
    CHECK(caps.read);
    CHECK(caps.write);
    CHECK(caps.watch);
    CHECK(!caps.create);
    CHECK_EQ(port.WatchCount(), std::size_t{1});

    // The capabilities snapshot is taken at creation time and survives later
    // capability changes until the lease is disarmed.
    ConVarCapabilities no_caps;
    port.SetCapabilities(no_caps);
    CHECK_EQ(lease.Capabilities().watch, true);
    port.SetCapabilities(caps);

    port.SetVerified(true);
    const auto emit = port.EmitChange("sv_a", std::string("old"));
    CHECK_EQ(emit.delivered, 1);
    CHECK_EQ(emit.exceptions, 0);
    CHECK_EQ(recorder.Count(), std::size_t{1});
    if (recorder.Count() == 1)
    {
        CHECK_EQ(recorder.events[0].name, std::string("sv_a"));
        CHECK_EQ(recorder.events[0].type, ConVarType::Int);
        CHECK_EQ(std::get<std::int32_t>(recorder.events[0].value),
                 std::int32_t{5});
        CHECK_EQ(recorder.events[0].old_string, std::string("old"));
        CHECK(recorder.events[0].has_old_string);
    }

    lease.Unbind();
    CHECK(!lease.Active());
    CHECK_EQ(lease.Name(), std::string_view());
    CHECK_EQ(lease.Type(), ConVarType::Bool);
    CHECK_EQ(port.WatchCount(), std::size_t{0});
    // Idempotent second unbind.
    lease.Unbind();
    CHECK(!lease.Active());

    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 0);
    CHECK_EQ(recorder.Count(), std::size_t{1});
}

CONVAR_TEST(WatchValidation)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 3, .string_value = "3"}));
    convar_test::FakeConVarPort::FakeVar flag_only;
    flag_only.bool_value = true;
    flag_only.exposes_string = false;
    CHECK(port.AddVar("sv_flag_only", flag_only));

    const ConVarChangeCallback noop = [](const ConVarChange &) {};
    CHECK_ERR(port.Watch("", ConVarType::Int, noop),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Watch("bad name", ConVarType::Int, noop),
              ErrorKind::InvalidArgument);
    CHECK_ERR(
        port.Watch("sv_a", static_cast<ConVarType>(99), noop),
        ErrorKind::InvalidArgument);
    CHECK_ERR(port.Watch("sv_a", ConVarType::Int, ConVarChangeCallback{}),
              ErrorKind::InvalidArgument);
    CHECK_ERR(port.Watch("sv_missing", ConVarType::Int, noop),
              ErrorKind::NotFound);
    CHECK_ERR(port.Watch("sv_missing", ConVarType::Int, noop),
              ErrorKind::NotFound);
    CHECK_ERR(port.Watch("sv_flag_only", ConVarType::String, noop),
              ErrorKind::InvalidArgument);
    CHECK_EQ(port.WatchCount(), std::size_t{0});

    // A non-string view of a flag-only convar is still watchable.
    auto flag_watch = port.Watch("sv_flag_only", ConVarType::Bool, noop);
    CHECK_OK(flag_watch);
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    if (flag_watch)
        flag_watch->Unbind();
    CHECK_EQ(port.WatchCount(), std::size_t{0});

    // Capability false and unverified both fail closed with Permission.
    ConVarCapabilities no_watch;
    no_watch.find = true;
    no_watch.read = true;
    no_watch.write = true;
    port.SetCapabilities(no_watch);
    CHECK_ERR(port.Watch("sv_a", ConVarType::Int, noop),
              ErrorKind::Permission);
    CHECK_EQ(port.WatchCount(), std::size_t{0});

    port.SetCapabilities(ConVarCapabilities{});
    port.SetVerified(true);
    CHECK_ERR(port.Watch("sv_a", ConVarType::Int, noop),
              ErrorKind::Permission);

    port.SetVerified(false);
    CHECK_ERR(port.Watch("sv_a", ConVarType::Int, noop),
              ErrorKind::Permission);
    CHECK_EQ(port.WatchCount(), std::size_t{0});
}

CONVAR_TEST(LeaseMoveAndRelease)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
    CHECK(port.AddVar("sv_b", {.string_value = "b"}));
    Recorder record_a;
    Recorder record_b;

    auto watched_a = port.Watch("sv_a", ConVarType::Int,
                                [&record_a](const ConVarChange &change) {
                                    record_a(change);
                                });
    auto watched_b = port.Watch("sv_b", ConVarType::String,
                                [&record_b](const ConVarChange &change) {
                                    record_b(change);
                                });
    CHECK_OK(watched_a);
    CHECK_OK(watched_b);
    if (!watched_a || !watched_b)
        return;
    ConVarLease lease_a = std::move(*watched_a);
    ConVarLease lease_b = std::move(*watched_b);
    CHECK_EQ(port.WatchCount(), std::size_t{2});

    // Move construction transfers ownership; the source is left empty.
    ConVarLease moved(std::move(lease_a));
    CHECK(moved.Active());
    CHECK_EQ(moved.Name(), std::string_view("sv_a"));
    CHECK_EQ(moved.Type(), ConVarType::Int);
    CHECK_EQ(port.WatchCount(), std::size_t{2});

    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 1);
    CHECK_EQ(record_a.Count(), std::size_t{1});
    CHECK_EQ(record_b.Count(), std::size_t{0});

    moved.Unbind();
    CHECK(!moved.Active());
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 0);
    CHECK_EQ(record_a.Count(), std::size_t{1});

    // Release drops RAII ownership but leaves the watch active.
    lease_b.Release();
    CHECK(!lease_b.Active());
    CHECK_EQ(lease_b.Name(), std::string_view());
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    CHECK_EQ(port.EmitChange("sv_b", std::string("old")).delivered, 1);
    CHECK_EQ(record_b.Count(), std::size_t{1});
    CHECK_EQ(std::get<std::string>(record_b.events[0].value), std::string("b"));

    // The released watch is still owned by the port and cleared by UnwatchAll.
    port.UnwatchAll();
    CHECK_EQ(port.WatchCount(), std::size_t{0});
    port.UnwatchAll();
    CHECK_EQ(port.EmitChange("sv_b", std::string("old")).delivered, 0);
    CHECK_EQ(record_b.Count(), std::size_t{1});
}

CONVAR_TEST(MoveAssignmentUnbindsPreviousWatch)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
    CHECK(port.AddVar("sv_b", {.int_value = 2, .string_value = "2"}));
    Recorder record_a;
    Recorder record_b;

    auto watched_a = port.Watch("sv_a", ConVarType::Int,
                                [&record_a](const ConVarChange &change) {
                                    record_a(change);
                                });
    auto watched_b = port.Watch("sv_b", ConVarType::Int,
                                [&record_b](const ConVarChange &change) {
                                    record_b(change);
                                });
    CHECK_OK(watched_a);
    CHECK_OK(watched_b);
    if (!watched_a || !watched_b)
        return;
    ConVarLease lease = std::move(*watched_a);
    ConVarLease other = std::move(*watched_b);
    CHECK_EQ(port.WatchCount(), std::size_t{2});

    lease = std::move(other);
    CHECK(lease.Active());
    CHECK_EQ(lease.Name(), std::string_view("sv_b"));
    CHECK_EQ(port.WatchCount(), std::size_t{1});

    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 0);
    CHECK_EQ(record_a.Count(), std::size_t{0});
    CHECK_EQ(port.EmitChange("sv_b", std::string("old")).delivered, 1);
    CHECK_EQ(record_b.Count(), std::size_t{1});

    // Self-move keeps the lease armed and the watch registered.
    ConVarLease &alias = lease;
    lease = std::move(alias);
    CHECK(lease.Active());
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    CHECK_EQ(port.EmitChange("sv_b", std::string("old")).delivered, 1);
    CHECK_EQ(record_b.Count(), std::size_t{2});

    // Assigning an empty lease unbinds the current watch.
    lease = ConVarLease{};
    CHECK(!lease.Active());
    CHECK_EQ(port.WatchCount(), std::size_t{0});
    CHECK_EQ(port.EmitChange("sv_b", std::string("old")).delivered, 0);
}

CONVAR_TEST(OldLeaseCannotUnbindNewWatch)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
    Recorder old_record;
    Recorder new_record;

    auto first = port.Watch("sv_a", ConVarType::Int,
                            [&old_record](const ConVarChange &change) {
                                old_record(change);
                            });
    CHECK_OK(first);
    if (!first)
        return;
    ConVarLease old_lease = std::move(*first);
    CHECK_EQ(port.WatchCount(), std::size_t{1});

    // UnwatchAll removes the watch but leaves the lease armed (stale).
    port.UnwatchAll();
    CHECK_EQ(port.WatchCount(), std::size_t{0});
    CHECK(old_lease.Active());

    auto second = port.Watch("sv_a", ConVarType::Int,
                             [&new_record](const ConVarChange &change) {
                                 new_record(change);
                             });
    CHECK_OK(second);
    if (!second)
        return;
    ConVarLease new_lease = std::move(*second);
    CHECK_EQ(port.WatchCount(), std::size_t{1});

    // The stale lease's id no longer matches: Unbind must not remove the new
    // watch and must still disarm itself.
    old_lease.Unbind();
    CHECK(!old_lease.Active());
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 1);
    CHECK_EQ(old_record.Count(), std::size_t{0});
    CHECK_EQ(new_record.Count(), std::size_t{1});

    // Multiple active watches on the same name are independent.
    Recorder third_record;
    auto third = port.Watch("sv_a", ConVarType::Int,
                            [&third_record](const ConVarChange &change) {
                                third_record(change);
                            });
    CHECK_OK(third);
    if (!third)
        return;
    ConVarLease third_lease = std::move(*third);
    CHECK_EQ(port.WatchCount(), std::size_t{2});
    third_lease.Unbind();
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 1);
    CHECK_EQ(new_record.Count(), std::size_t{2});
    CHECK_EQ(third_record.Count(), std::size_t{0});
    new_lease.Unbind();
    CHECK_EQ(port.WatchCount(), std::size_t{0});
}

CONVAR_TEST(PortDestroyedBeforeLease)
{
    Recorder recorder;
    const ConVarChangeCallback callback = [&recorder](const ConVarChange &change) {
        recorder(change);
    };

    {
        auto port = std::make_unique<convar_test::FakeConVarPort>();
        CHECK(port->AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
        auto watched = port->Watch("sv_a", ConVarType::Int, callback);
        CHECK_OK(watched);
        if (!watched)
            return;
        ConVarLease lease = std::move(*watched);
        port.reset();
        // The lease's weak anchor outlives the port; owner is now null.
        CHECK(lease.Active());
        CHECK_EQ(lease.Name(), std::string_view("sv_a"));
        lease.Unbind();
        CHECK(!lease.Active());
    }

    {
        // Destroying the port before an armed lease and letting the lease's
        // destructor run later must be a safe no-op.
        ConVarLease lease;
        {
            auto port = std::make_unique<convar_test::FakeConVarPort>();
            CHECK(port->AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
            auto watched = port->Watch("sv_a", ConVarType::Int, callback);
            CHECK_OK(watched);
            if (!watched)
                return;
            lease = std::move(*watched);
            CHECK(lease.Active());
        }
        CHECK(lease.Active());
        CHECK_EQ(lease.Name(), std::string_view("sv_a"));
        // No callback ran and no port memory was touched during teardown.
        CHECK_EQ(recorder.Count(), std::size_t{0});
    }

    {
        // Release after the port is gone is also safe.
        auto port = std::make_unique<convar_test::FakeConVarPort>();
        CHECK(port->AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
        auto watched = port->Watch("sv_a", ConVarType::Int, callback);
        CHECK_OK(watched);
        if (!watched)
            return;
        ConVarLease lease = std::move(*watched);
        port.reset();
        lease.Release();
        CHECK(!lease.Active());
    }

    // The only fake port still alive (if any) never saw the destroyed port's
    // watches; nothing leaked into the process-wide state.
    convar_test::FakeConVarPort fresh;
    CHECK_EQ(fresh.WatchCount(), std::size_t{0});
}

CONVAR_TEST(CallbackExceptionIsolation)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
    int throwing_calls = 0;
    int surviving_calls = 0;

    auto throwing = port.Watch(
        "sv_a", ConVarType::Int,
        [&throwing_calls](const ConVarChange &) {
            ++throwing_calls;
            throw std::runtime_error("callback failure");
        });
    auto surviving = port.Watch(
        "sv_a", ConVarType::Int,
        [&surviving_calls](const ConVarChange &) { ++surviving_calls; });
    CHECK_OK(throwing);
    CHECK_OK(surviving);
    if (!throwing || !surviving)
        return;

    const auto emit = port.EmitChange("sv_a", std::string("old"));
    CHECK_EQ(emit.delivered, 2);
    CHECK_EQ(emit.exceptions, 1);
    CHECK_EQ(throwing_calls, 1);
    CHECK_EQ(surviving_calls, 1);

    // A non-std exception is caught as well; the port stays usable.
    auto throwing_int = port.Watch("sv_a", ConVarType::Int,
                                   [](const ConVarChange &) { throw 7; });
    CHECK_OK(throwing_int);
    if (!throwing_int)
        return;
    const auto second = port.EmitChange("sv_a", std::string("old"));
    CHECK_EQ(second.delivered, 3);
    CHECK_EQ(second.exceptions, 2);
    CHECK_EQ(surviving_calls, 2);
    CHECK_EQ(port.WatchCount(), std::size_t{3});
}

CONVAR_TEST(ReentrancyGuardsInsideCallback)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
    int callback_calls = 0;
    ErrorKind write_kind = ErrorKind::Other;
    ErrorKind watch_kind = ErrorKind::Other;
    bool read_ok = false;
    std::int32_t read_value = 0;
    std::size_t watches_seen_inside = 0;
    bool lease_active_inside = false;
    ConVarLease lease;

    const auto callback = [&](const ConVarChange &change)
    {
        ++callback_calls;
        CHECK_EQ(change.name, std::string("sv_a"));
        // Read-only access inside the callback is allowed.
        const auto read = port.Read("sv_a", ConVarType::Int);
        read_ok = read.has_value();
        if (read)
            read_value = std::get<std::int32_t>(*read);

        const auto write = port.Write("sv_a", ConVarInt(99));
        write_kind = write ? ErrorKind::Other : write.error().kind;

        auto watch = port.Watch("sv_a", ConVarType::Int,
                                [](const ConVarChange &) {});
        watch_kind = watch ? ErrorKind::Other : watch.error().kind;

        // Both removal attempts are refused while the callback is on the
        // stack; the lease stays armed and the watch stays registered.
        port.UnwatchAll();
        watches_seen_inside = port.WatchCount();
        lease.Unbind();
        lease_active_inside = lease.Active();
    };

    auto watched = port.Watch("sv_a", ConVarType::Int, callback);
    CHECK_OK(watched);
    if (!watched)
        return;
    lease = std::move(*watched);

    const auto emit = port.EmitChange("sv_a", std::string("old"));
    CHECK_EQ(emit.delivered, 1);
    CHECK_EQ(emit.exceptions, 0);
    CHECK_EQ(callback_calls, 1);
    CHECK_EQ(write_kind, ErrorKind::Conflict);
    CHECK_EQ(watch_kind, ErrorKind::Conflict);
    CHECK(read_ok);
    CHECK_EQ(read_value, std::int32_t{1});
    CHECK_EQ(watches_seen_inside, std::size_t{1});
    CHECK(lease_active_inside);
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    CHECK(lease.Active());

    // The failed write did not mutate the value.
    const auto after = port.Read("sv_a", ConVarType::Int);
    CHECK_OK(after);
    CHECK_EQ(std::get<std::int32_t>(*after), std::int32_t{1});

    // After the callback returned, Unbind succeeds normally.
    lease.Unbind();
    CHECK(!lease.Active());
    CHECK_EQ(port.WatchCount(), std::size_t{0});
    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 0);
    CHECK_EQ(callback_calls, 1);
}

CONVAR_TEST(ReleaseFromCallbackKeepsWatchActive)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.int_value = 1, .string_value = "1"}));
    int calls = 0;
    ConVarLease lease;
    const auto callback = [&](const ConVarChange &)
    {
        ++calls;
        // Release() only drops ownership; it never destroys the callback.
        lease.Release();
    };
    auto watched = port.Watch("sv_a", ConVarType::Int, callback);
    CHECK_OK(watched);
    if (!watched)
        return;
    lease = std::move(*watched);

    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 1);
    CHECK_EQ(calls, 1);
    CHECK(!lease.Active());
    CHECK_EQ(port.WatchCount(), std::size_t{1});
    // The watch remains live until the port clears it.
    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 1);
    CHECK_EQ(calls, 2);
    port.UnwatchAll();
    CHECK_EQ(port.WatchCount(), std::size_t{0});
    CHECK_EQ(port.EmitChange("sv_a", std::string("old")).delivered, 0);
    CHECK_EQ(calls, 2);
}

CONVAR_TEST(TypedViewsAndOldValuePresence)
{
    convar_test::FakeConVarPort port;
    convar_test::FakeConVarPort::FakeVar var;
    var.bool_value = true;
    var.int_value = 5;
    var.float_value = 5.0F;
    var.string_value = "5";
    CHECK(port.AddVar("sv_multi", var));
    CHECK(port.AddVar("sv_other", {.int_value = 9, .string_value = "9"}));

    std::vector<SeenChange> seen;
    const auto record = [&seen](const ConVarChange &change) {
        seen.push_back(SeenChange{change.name, change.type, change.new_value,
                                  change.old_string, change.has_old_string});
    };
    auto bool_watch = port.Watch("sv_multi", ConVarType::Bool, record);
    auto int_watch = port.Watch("sv_multi", ConVarType::Int, record);
    auto float_watch = port.Watch("sv_multi", ConVarType::Float, record);
    auto string_watch = port.Watch("sv_multi", ConVarType::String, record);
    int other_calls = 0;
    auto other_watch = port.Watch(
        "sv_other", ConVarType::Int,
        [&other_calls](const ConVarChange &) { ++other_calls; });
    CHECK_OK(bool_watch);
    CHECK_OK(int_watch);
    CHECK_OK(float_watch);
    CHECK_OK(string_watch);
    CHECK_OK(other_watch);
    if (!bool_watch || !int_watch || !float_watch || !string_watch ||
        !other_watch)
        return;

    const auto emit = port.EmitChange("sv_multi", std::string("4"));
    CHECK_EQ(emit.delivered, 4);
    CHECK_EQ(emit.exceptions, 0);
    CHECK_EQ(other_calls, 0);
    CHECK_EQ(seen.size(), std::size_t{4});
    if (seen.size() == 4)
    {
        for (const SeenChange &change : seen)
        {
            CHECK_EQ(change.name, std::string("sv_multi"));
            CHECK_EQ(change.old_string, std::string("4"));
            CHECK(change.has_old_string);
        }
        CHECK_EQ(seen[0].type, ConVarType::Bool);
        CHECK(std::holds_alternative<bool>(seen[0].value));
        CHECK(std::get<bool>(seen[0].value));
        CHECK_EQ(seen[1].type, ConVarType::Int);
        CHECK(std::holds_alternative<std::int32_t>(seen[1].value));
        CHECK_EQ(std::get<std::int32_t>(seen[1].value), std::int32_t{5});
        CHECK_EQ(seen[2].type, ConVarType::Float);
        CHECK(std::holds_alternative<float>(seen[2].value));
        CHECK_EQ(std::get<float>(seen[2].value), 5.0F);
        CHECK_EQ(seen[3].type, ConVarType::String);
        CHECK(std::holds_alternative<std::string>(seen[3].value));
        CHECK_EQ(std::get<std::string>(seen[3].value), std::string("5"));
    }

    // A missing old string is reported as absent, never as a fabricated value.
    seen.clear();
    const auto emit_no_old = port.EmitChange("sv_multi");
    CHECK_EQ(emit_no_old.delivered, 4);
    CHECK_EQ(seen.size(), std::size_t{4});
    for (const SeenChange &change : seen)
    {
        CHECK_EQ(change.old_string, std::string());
        CHECK(!change.has_old_string);
    }
}

CONVAR_TEST(WriteThenEmitReflectsNewValue)
{
    convar_test::FakeConVarPort port;
    CHECK(port.AddVar("sv_a", {.bool_value = false,
                               .int_value = 0,
                               .float_value = 0.0F,
                               .string_value = "0"}));
    std::vector<SeenChange> seen;
    auto watched = port.Watch(
        "sv_a", ConVarType::Int,
        [&seen](const ConVarChange &change) {
            seen.push_back(SeenChange{change.name, change.type, change.new_value,
                                      change.old_string, change.has_old_string});
        });
    CHECK_OK(watched);
    if (!watched)
        return;

    CHECK_OK(port.Write("sv_a", ConVarInt(11)));
    CHECK_EQ(port.EmitChange("sv_a", std::string("0")).delivered, 1);
    CHECK_EQ(seen.size(), std::size_t{1});
    if (seen.size() == 1)
    {
        CHECK_EQ(std::get<std::int32_t>(seen[0].value), std::int32_t{11});
        CHECK_EQ(seen[0].old_string, std::string("0"));
        CHECK(seen[0].has_old_string);
    }
}

} // namespace
