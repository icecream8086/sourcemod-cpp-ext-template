// Host-side tests for the SDK-free thin-shell session primitives and the
// SDK-free lifecycle core of the SourceMod plugin bridge.
//
// No SourceMod/HL2SDK/hook header is compiled here. The SourceMod adapter
// (src/binding/sourcemod_plugin_bridge.cpp) is compile-checked separately;
// this test drives the same ShellPluginBridgeCore it delegates to, using
// snapshots that mirror IPlugin getters.

#include "alloc_counter.h"
#include "sourcemod_plugin_bridge.h"
#include "template_ext/shell_session.h"

#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

using namespace template_ext;
using namespace template_ext::binding;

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

#define CHECK_OK(expr)                                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        const auto& result_ = (expr);                                                                                  \
        if (!result_)                                                                                                  \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " failed: " + result_.error().message);             \
        }                                                                                                              \
    } while (false)

#define CHECK_ERR(expr, expected_kind)                                                                                 \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        const auto& result_ = (expr);                                                                                  \
        if (result_)                                                                                                   \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " unexpectedly succeeded");                         \
        }                                                                                                              \
        else if (result_.error().kind != (expected_kind))                                                              \
        {                                                                                                              \
            ReportFailure(__FILE__, __LINE__, std::string(#expr) + " wrong error kind: " + result_.error().message);   \
        }                                                                                                              \
    } while (false)

// ---- Compile-time contract checks -----------------------------------------

static_assert(noexcept(std::declval<const ShellGate&>().Phase()));
static_assert(noexcept(std::declval<const ShellGate&>().Active()));
static_assert(noexcept(std::declval<const ShellGate&>().Silent()));
static_assert(noexcept(std::declval<const ShellGate&>().Token()));
static_assert(noexcept(std::declval<const ShellGate&>().IsCurrent(ShellToken{})));
static_assert(noexcept(std::declval<const ShellGate&>().LastIssuedGeneration()));
static_assert(noexcept(std::declval<const ShellSession&>().Phase()));
static_assert(noexcept(std::declval<const ShellSession&>().Active()));
static_assert(noexcept(std::declval<const ShellSession&>().Silent()));
static_assert(noexcept(std::declval<const ShellSession&>().Token()));
static_assert(noexcept(std::declval<const ShellSession&>().IsCurrent(ShellToken{})));
static_assert(noexcept(std::declval<const ShellSession&>().LastIssuedGeneration()));
static_assert(noexcept(std::declval<const ShellSession&>().ObserverCount()));
static_assert(noexcept(std::declval<const ShellLease&>().Valid()));
static_assert(std::is_trivially_copyable_v<ShellToken>);
static_assert(!std::is_copy_constructible_v<ShellSubscription>);
static_assert(std::is_nothrow_move_constructible_v<ShellSubscription>);
static_assert(!std::is_copy_constructible_v<ShellLease>);
static_assert(std::is_nothrow_move_constructible_v<ShellLease>);
static_assert(!std::is_copy_constructible_v<ShellSession>);
static_assert(!std::is_copy_constructible_v<ShellPluginBridgeCore>);

// ---- Test doubles ---------------------------------------------------------

struct LogObserver final : ShellObserver
{
    std::string name;
    std::vector<std::string>* log = nullptr;
    ShellSession* session = nullptr;
    bool throw_on_engage = false;
    bool throw_on_disengage = false;
    int token_current_during_engage = 0;
    int token_live_during_disengage = 0;
    int engages = 0;
    int disengages = 0;

    void OnShellEngage(ShellToken token) override
    {
        ++engages;
        if (session != nullptr)
        {
            token_current_during_engage = session->IsCurrent(token) ? 1 : 0;
        }
        if (log != nullptr)
        {
            log->push_back(name + ":engage:" + std::to_string(token.generation));
        }
        if (throw_on_engage)
        {
            throw 1;
        }
    }

    void OnShellDisengage(ShellToken token) override
    {
        ++disengages;
        if (session != nullptr)
        {
            token_live_during_disengage = session->IsCurrent(token) ? 1 : 0;
        }
        if (log != nullptr)
        {
            log->push_back(name + ":disengage:" + std::to_string(token.generation));
        }
        if (throw_on_disengage)
        {
            throw 2;
        }
    }
};

void CheckLog(const std::vector<std::string>& actual,
              std::initializer_list<std::string_view> expected, const char* what)
{
    std::vector<std::string> wanted;
    wanted.reserve(expected.size());
    for (const std::string_view item : expected)
    {
        wanted.emplace_back(item);
    }
    ++g_checks;
    if (actual != wanted)
    {
        ++g_failures;
        std::cerr << "FAIL: " << what << " log mismatch; actual = [";
        for (const std::string& item : actual)
        {
            std::cerr << item << ", ";
        }
        std::cerr << "]\n";
    }
}

struct RecordingListener final : ShellPluginListener
{
    std::vector<ShellPluginEvent> events;
    bool throw_on_event = false;

    void OnShellPluginEvent(ShellPluginEvent event) override
    {
        events.push_back(event);
        if (throw_on_event)
        {
            throw 3;
        }
    }
};

ShellPluginSnapshot Snap(std::uint32_t serial, std::string_view filename,
                         std::string_view name = {}, bool has_public_info = true)
{
    ShellPluginSnapshot snapshot;
    snapshot.serial = serial;
    snapshot.filename = filename;
    snapshot.name = name;
    snapshot.has_public_info = has_public_info;
    return snapshot;
}

bool HasEvent(const RecordingListener& listener, ShellPluginEvent event)
{
    for (const ShellPluginEvent item : listener.events)
    {
        if (item == event)
        {
            return true;
        }
    }
    return false;
}

int EventCount(const RecordingListener& listener, ShellPluginEvent event)
{
    int count = 0;
    for (const ShellPluginEvent item : listener.events)
    {
        if (item == event)
        {
            ++count;
        }
    }
    return count;
}

// ---- ShellGate ------------------------------------------------------------

void TestGateInitialSilent()
{
    ShellGate gate;
    CHECK(gate.Phase() == ShellPhase::Detached);
    CHECK(!gate.Active());
    CHECK(gate.Silent());
    CHECK(!gate.Token().Valid());
    CHECK(gate.Token() == ShellToken{});
    CHECK(!gate.IsCurrent(ShellToken{}));
    CHECK(!gate.IsCurrent(ShellToken{1}));
    CHECK(gate.LastIssuedGeneration() == 0);
}

void TestGateAttachDetachPauseResume()
{
    ShellGate gate;
    const auto first = gate.Attach();
    CHECK_OK(first);
    CHECK(first->Valid());
    CHECK(first->generation == 1);
    CHECK(gate.Phase() == ShellPhase::Attached);
    CHECK(gate.Active());
    CHECK(!gate.Silent());
    CHECK(gate.Token() == *first);
    CHECK(gate.IsCurrent(*first));
    CHECK(gate.LastIssuedGeneration() == 1);

    // Repeated attach is idempotent and consumes no generation.
    const auto repeated = gate.Attach();
    CHECK_OK(repeated);
    CHECK(*repeated == *first);
    CHECK(gate.LastIssuedGeneration() == 1);

    gate.Detach();
    CHECK(gate.Phase() == ShellPhase::Detached);
    CHECK(gate.Silent());
    CHECK(!gate.IsCurrent(*first));
    CHECK(!gate.Token().Valid());
    CHECK(gate.LastIssuedGeneration() == 1);
    gate.Detach(); // idempotent
    CHECK(gate.Phase() == ShellPhase::Detached);

    // Detach never rewinds the generation counter: old tokens stay dead.
    const auto second = gate.Attach();
    CHECK_OK(second);
    CHECK(second->generation == 2);
    CHECK(*second != *first);
    CHECK(!gate.IsCurrent(*first));
    CHECK(gate.IsCurrent(*second));

    // Pause is silent and invalidates the token; Attach is rejected while paused.
    gate.Pause();
    CHECK(gate.Phase() == ShellPhase::Paused);
    CHECK(gate.Silent());
    CHECK(!gate.IsCurrent(*second));
    CHECK(!gate.Token().Valid());
    CHECK(gate.LastIssuedGeneration() == 2);
    gate.Pause(); // idempotent
    CHECK_ERR(gate.Attach(), ErrorKind::Conflict);
    CHECK(gate.Phase() == ShellPhase::Paused);
    CHECK(gate.LastIssuedGeneration() == 2);

    // Resume issues a new generation and resynchronises.
    const auto third = gate.Resume();
    CHECK_OK(third);
    CHECK(third->generation == 3);
    CHECK(gate.Active());
    CHECK(gate.IsCurrent(*third));
    CHECK(!gate.IsCurrent(*first));
    CHECK(!gate.IsCurrent(*second));
    const auto repeated_resume = gate.Resume();
    CHECK_OK(repeated_resume);
    CHECK(*repeated_resume == *third);
    CHECK(gate.LastIssuedGeneration() == 3);

    // Pause followed by Detach stays detached; the next Attach is a new generation.
    gate.Pause();
    CHECK(gate.Phase() == ShellPhase::Paused);
    gate.Detach();
    CHECK(gate.Phase() == ShellPhase::Detached);
    CHECK_ERR(gate.Resume(), ErrorKind::Conflict);
    const auto fourth = gate.Attach();
    CHECK_OK(fourth);
    CHECK(fourth->generation == 4);
    CHECK(!gate.IsCurrent(*third));

    // Shutdown is terminal and idempotent.
    gate.Shutdown();
    CHECK(gate.Phase() == ShellPhase::Shutdown);
    CHECK(gate.Silent());
    CHECK(!gate.Token().Valid());
    CHECK(!gate.IsCurrent(*fourth));
    gate.Shutdown();
    CHECK(gate.Phase() == ShellPhase::Shutdown);
    gate.Detach(); // does not resurrect the gate
    CHECK(gate.Phase() == ShellPhase::Shutdown);
    gate.Pause();
    CHECK(gate.Phase() == ShellPhase::Shutdown);
    CHECK_ERR(gate.Attach(), ErrorKind::Conflict);
    CHECK_ERR(gate.Resume(), ErrorKind::Conflict);
    CHECK(gate.LastIssuedGeneration() == 4);
}

void TestGateGenerationExhaustionFailsClosed()
{
    ShellGateConfig zero_config;
    zero_config.max_generation = 0;
    ShellGate zero_gate(zero_config);
    CHECK_ERR(zero_gate.Attach(), ErrorKind::Conflict);
    CHECK(zero_gate.Phase() == ShellPhase::Detached);
    CHECK(zero_gate.LastIssuedGeneration() == 0);

    ShellGateConfig config;
    config.max_generation = 2;
    ShellGate gate(config);
    const auto one = gate.Attach();
    CHECK_OK(one);
    CHECK(one->generation == 1);
    gate.Detach();
    const auto two = gate.Attach();
    CHECK_OK(two);
    CHECK(two->generation == 2);
    gate.Detach();
    CHECK_ERR(gate.Attach(), ErrorKind::Conflict);
    CHECK(gate.Phase() == ShellPhase::Detached);
    CHECK(gate.LastIssuedGeneration() == 2);
    CHECK(!gate.IsCurrent(*two));

    // Exhaustion while paused leaves the gate paused and never wraps to 1.
    ShellGateConfig pause_config;
    pause_config.max_generation = 1;
    ShellGate paused_gate(pause_config);
    CHECK_OK(paused_gate.Attach());
    paused_gate.Pause();
    CHECK_ERR(paused_gate.Resume(), ErrorKind::Conflict);
    CHECK(paused_gate.Phase() == ShellPhase::Paused);
    CHECK(paused_gate.LastIssuedGeneration() == 1);
}

// ---- ShellSession ---------------------------------------------------------

void TestSessionInitialSilentAndObserverOrder()
{
    ShellSession session;
    CHECK(session.Phase() == ShellPhase::Detached);
    CHECK(!session.Active());
    CHECK(session.Silent());
    CHECK(!session.Token().Valid());
    CHECK(session.ObserverCount() == 0);
    CHECK_ERR(session.Acquire(), ErrorKind::Conflict);

    std::vector<std::string> log;
    LogObserver a;
    LogObserver b;
    LogObserver c;
    a.name = "a";
    b.name = "b";
    c.name = "c";
    a.log = &log;
    b.log = &log;
    c.log = &log;
    a.session = &session;
    b.session = &session;
    c.session = &session;
    {
        const auto sub_a = session.Subscribe(&a);
        CHECK_OK(sub_a);
        const auto sub_b = session.Subscribe(&b);
        CHECK_OK(sub_b);
        const auto sub_c = session.Subscribe(&c);
        CHECK_OK(sub_c);
        CHECK(session.ObserverCount() == 3);
        CHECK(log.empty()); // silent: subscribing while detached engages nothing

        const auto first = session.Attach();
        CHECK_OK(first);
        CHECK(first->generation == 1);
        CheckLog(log, {"a:engage:1", "b:engage:1", "c:engage:1"}, "engage registration order");
        CHECK(a.token_current_during_engage == 1);
        CHECK(b.token_current_during_engage == 1);
        CHECK(c.token_current_during_engage == 1);

        // Repeated attach: same token, no observer churn.
        log.clear();
        const auto repeated = session.Attach();
        CHECK_OK(repeated);
        CHECK(*repeated == *first);
        CHECK(log.empty());

        // Pause: silent, reverse disengage order, token already stale in callbacks.
        log.clear();
        CHECK_OK(session.Pause());
        CHECK(session.Phase() == ShellPhase::Paused);
        CHECK(!session.Active());
        CHECK(!session.IsCurrent(*first));
        CheckLog(log, {"c:disengage:1", "b:disengage:1", "a:disengage:1"}, "disengage reverse order");
        CHECK(a.token_live_during_disengage == 0);
        CHECK(b.token_live_during_disengage == 0);
        CHECK(c.token_live_during_disengage == 0);

        // A subscription added while paused waits for the next engage.
        log.clear();
        LogObserver d;
        d.name = "d";
        d.log = &log;
        d.session = &session;
        const auto sub_d = session.Subscribe(&d);
        CHECK_OK(sub_d);
        CHECK(log.empty());
        CHECK(session.ObserverCount() == 4);

        // Resume: new generation, registration order including d.
        const auto resumed = session.Resume();
        CHECK_OK(resumed);
        CHECK(resumed->generation == 2);
        CHECK(session.Active());
        CHECK(session.IsCurrent(*resumed));
        CHECK(!session.IsCurrent(*first));
        CheckLog(log, {"a:engage:2", "b:engage:2", "c:engage:2", "d:engage:2"}, "resume re-engages all");

        // Explicit detach: token invalid before callbacks; reverse order.
        log.clear();
        CHECK_OK(session.Detach());
        CHECK(session.Phase() == ShellPhase::Detached);
        CHECK(!session.IsCurrent(*resumed));
        CheckLog(log, {"d:disengage:2", "c:disengage:2", "b:disengage:2", "a:disengage:2"}, "detach order");
        CHECK_OK(session.Detach()); // idempotent
        CHECK(log.size() == 4);

        // Subscribe while attached engages immediately with the current token.
        const auto third = session.Attach();
        CHECK_OK(third);
        log.clear();
        LogObserver e;
        e.name = "e";
        e.log = &log;
        e.session = &session;
        const auto sub_e = session.Subscribe(&e);
        CHECK_OK(sub_e);
        CheckLog(log, {"e:engage:3"}, "subscribe while attached engages immediately");
        CHECK(session.ObserverCount() == 5);
    }
    // At scope exit the subscriptions unbind in reverse order (e, d, c, b, a).
    CHECK(log.size() == 6);
    CHECK(a.engages == 3);
    CHECK(a.disengages == 3);
}

void TestSessionLeaseAndStaleRejection()
{
    ShellSession session;
    std::vector<std::string> log;
    LogObserver service;
    service.name = "svc";
    service.log = &log;
    service.session = &session;
    const auto sub = session.Subscribe(&service);
    CHECK_OK(sub);
    CHECK_ERR(session.Acquire(), ErrorKind::Conflict);

    const auto first = session.Attach();
    CHECK_OK(first);
    auto first_lease = session.Acquire();
    CHECK_OK(first_lease);
    CHECK(first_lease->Valid());
    CHECK(first_lease->Token() == *first);
    CHECK(static_cast<bool>(*first_lease));
    CHECK(session.IsCurrent(*first));

    // A late callback capturing the old token/lease is rejected after resume.
    const ShellToken old_token = *first;
    CHECK_OK(session.Pause());
    CHECK(!first_lease->Valid());
    CHECK(!session.IsCurrent(old_token));
    const auto second = session.Resume();
    CHECK_OK(second);
    CHECK(second->generation == 2);
    CHECK(!first_lease->Valid()); // old lease is permanently dead
    CHECK(!session.IsCurrent(old_token));
    CHECK(session.IsCurrent(*second));
    auto second_lease = session.Acquire();
    CHECK_OK(second_lease);
    CHECK(second_lease->Valid());
    CHECK(second_lease->Token() == *second);

    // Detach also kills the lease; a later attach is a fresh generation.
    CHECK_OK(session.Detach());
    CHECK(!second_lease->Valid());
    const auto third = session.Attach();
    CHECK_OK(third);
    CHECK(third->generation == 3);
    CHECK(!first_lease->Valid());
    CHECK(!second_lease->Valid());
    CHECK(session.IsCurrent(*third));

    // A lease may outlive its session: it becomes invalid instead of dangling.
    auto live = session.Acquire();
    CHECK_OK(live);
    ShellLease surviving_lease = std::move(*live);
    CHECK(surviving_lease.Valid());
}

void TestSessionOldGenerationDataWritesRejected()
{
    struct SessionData final : ShellObserver
    {
        ShellSession* session = nullptr;
        std::string payload;
        bool engaged = false;

        void OnShellEngage(ShellToken token) override
        {
            engaged = true;
            payload = "engaged:" + std::to_string(token.generation);
        }
        void OnShellDisengage(ShellToken) override
        {
            engaged = false;
            payload.clear();
        }
        bool Write(ShellToken token, const std::string& value)
        {
            if (session == nullptr || !session->IsCurrent(token))
            {
                return false;
            }
            payload = value;
            return true;
        }
        bool Write(const ShellLease& lease, const std::string& value)
        {
            if (!lease.Valid())
            {
                return false;
            }
            payload = value;
            return true;
        }
    };

    ShellSession session;
    SessionData data;
    data.session = &session;
    {
        const auto sub = session.Subscribe(&data);
        CHECK_OK(sub);
        const auto first = session.Attach();
        CHECK_OK(first);
        auto lease1 = session.Acquire();
        CHECK_OK(lease1);
        const ShellToken token1 = *first;
        CHECK(data.engaged);
        CHECK(data.payload == "engaged:1");
        CHECK(data.Write(token1, "write-1"));
        CHECK(data.Write(*lease1, "write-1b"));
        CHECK(data.payload == "write-1b");

        // Pause tears session data down; late writes with the old token fail.
        CHECK_OK(session.Pause());
        CHECK(!data.engaged);
        CHECK(data.payload.empty());
        CHECK(!data.Write(token1, "late-pause-token"));
        CHECK(!data.Write(*lease1, "late-pause-lease"));
        CHECK(data.payload.empty());

        // Resume creates a new generation; the old token/lease never revive.
        const auto second = session.Resume();
        CHECK_OK(second);
        const ShellToken token2 = *second;
        auto lease2 = session.Acquire();
        CHECK_OK(lease2);
        CHECK(data.engaged);
        CHECK(!data.Write(token1, "late-resume-token"));
        CHECK(!data.Write(*lease1, "late-resume-lease"));
        CHECK(data.Write(token2, "write-2"));
        CHECK(data.Write(*lease2, "write-2b"));
        CHECK(data.payload == "write-2b");

        // A callback that arrives after detach is rejected by both checks.
        CHECK_OK(session.Detach());
        CHECK(!data.engaged);
        CHECK(!data.Write(token2, "late-detach-token"));
        CHECK(!data.Write(*lease2, "late-detach-lease"));
        CHECK(data.payload.empty());

        const auto third = session.Attach();
        CHECK_OK(third);
        CHECK(!data.Write(token2, "late-reattach-token"));
        CHECK(!data.Write(*lease2, "late-reattach-lease"));
        CHECK(data.engaged);
        CHECK(data.payload == "engaged:3");
    }
}

void TestSessionSubscriptionRulesAndUnsubscribe()
{
    ShellSession session;
    std::vector<std::string> log;
    LogObserver a;
    LogObserver b;
    a.name = "a";
    b.name = "b";
    a.log = &log;
    b.log = &log;

    CHECK_ERR(session.Subscribe(nullptr), ErrorKind::InvalidArgument);

    auto sub_a = session.Subscribe(&a);
    CHECK_OK(sub_a);
    CHECK_ERR(session.Subscribe(&a), ErrorKind::Conflict); // duplicate observer
    CHECK(session.ObserverCount() == 1);
    CHECK_OK(sub_a->Unbind());
    CHECK(!sub_a->Active());
    CHECK_OK(sub_a->Unbind()); // idempotent
    CHECK(session.ObserverCount() == 0);

    auto sub_b = session.Subscribe(&b);
    CHECK_OK(sub_b);
    const auto token = session.Attach();
    CHECK_OK(token);
    CheckLog(log, {"b:engage:1"}, "subscribe before attach");
    log.clear();
    CHECK_OK(sub_b->Unbind()); // unlinking an engaged observer disengages it once
    CHECK(!sub_b->Active());
    CheckLog(log, {"b:disengage:1"}, "unbind disengages engaged observer");
    CHECK(session.ObserverCount() == 0);
    CHECK_OK(sub_b->Unbind());
    CHECK(log.size() == 1);

    // Sibling subscriptions are independent; Unbind of a stale handle never
    // removes a newer subscription of the same observer.
    auto first_a = session.Subscribe(&a);
    CHECK_OK(first_a);
    CHECK_OK(first_a->Unbind());
    auto second_a = session.Subscribe(&a);
    CHECK_OK(second_a);
    CHECK_OK(first_a->Unbind()); // old entry id: no effect on the new entry
    CHECK(session.ObserverCount() == 1);
    CHECK_OK(second_a->Unbind());
    CHECK(session.ObserverCount() == 0);
}

void TestSessionReentrantMutationsRejected()
{
    struct ReentrantObserver final : ShellObserver
    {
        ShellSession* session = nullptr;
        ShellSubscription* subscription = nullptr;
        int conflicts = 0;
        int unexpected = 0;
        int engages = 0;
        int disengages = 0;
        bool try_shutdown = false;

        void ExpectConflict(const Result<void>& result)
        {
            if (!result && result.error().kind == ErrorKind::Conflict)
            {
                ++conflicts;
            }
            else
            {
                ++unexpected;
            }
        }
        void ExpectTokenConflict(const Result<ShellToken>& result)
        {
            if (!result && result.error().kind == ErrorKind::Conflict)
            {
                ++conflicts;
            }
            else
            {
                ++unexpected;
            }
        }
        void ExpectSubscriptionConflict(const Result<ShellSubscription>& result)
        {
            if (!result && result.error().kind == ErrorKind::Conflict)
            {
                ++conflicts;
            }
            else
            {
                ++unexpected;
            }
        }

        void OnShellEngage(ShellToken) override
        {
            ++engages;
            if (session == nullptr)
            {
                return;
            }
            ExpectConflict(session->Detach());
            ExpectConflict(session->Pause());
            ExpectTokenConflict(session->Attach());
            ExpectTokenConflict(session->Resume());
            ExpectSubscriptionConflict(session->Subscribe(this));
            if (try_shutdown)
            {
                session->Shutdown(); // ignored during dispatch, no error channel
            }
        }

        void OnShellDisengage(ShellToken) override
        {
            ++disengages;
            if (session == nullptr)
            {
                return;
            }
            ExpectConflict(session->Detach());
            ExpectConflict(session->Pause());
            ExpectTokenConflict(session->Resume());
            if (subscription != nullptr)
            {
                ExpectConflict(subscription->Unbind());
            }
        }
    };

    ShellSession session;
    ReentrantObserver observer;
    observer.session = &session;
    auto sub = session.Subscribe(&observer);
    CHECK_OK(sub);
    observer.subscription = &(*sub);

    const auto token = session.Attach();
    CHECK_OK(token);
    CHECK(observer.engages == 1);
    CHECK(observer.conflicts == 5);
    CHECK(observer.unexpected == 0);
    CHECK(session.Active()); // reentrant calls left the session unchanged
    CHECK(session.IsCurrent(*token));
    CHECK(sub->Active());

    // Unbind during disengage dispatch is rejected (subscription stays armed).
    observer.try_shutdown = false;
    const int conflicts_before = observer.conflicts;
    CHECK_OK(session.Detach());
    CHECK(observer.disengages == 1);
    CHECK(observer.conflicts == conflicts_before + 4); // detach, pause, resume, unbind
    CHECK(observer.unexpected == 0);
    CHECK(!session.Active());
    CHECK(sub->Active());
    CHECK_OK(sub->Unbind()); // allowed outside dispatch
    CHECK(!sub->Active());

    // Shutdown() called from inside an observer callback is ignored; the
    // outer Attach still completes normally.
    ReentrantObserver shutdown_observer;
    shutdown_observer.session = &session;
    shutdown_observer.try_shutdown = true;
    auto sub2 = session.Subscribe(&shutdown_observer);
    CHECK_OK(sub2);
    shutdown_observer.subscription = &(*sub2);
    const auto second = session.Attach();
    CHECK_OK(second);
    CHECK(session.Active());
    CHECK(session.Phase() == ShellPhase::Attached);
    CHECK(shutdown_observer.unexpected == 0);
    CHECK_OK(session.Detach());
    CHECK_OK(sub2->Unbind());
}

void TestSessionObserverExceptionsContained()
{
    ShellSession session;
    LogObserver thrower;
    thrower.name = "thrower";
    thrower.session = &session;
    thrower.throw_on_engage = true;
    thrower.throw_on_disengage = true;
    LogObserver regular;
    regular.name = "regular";
    regular.session = &session;
    std::vector<std::string> log;
    regular.log = &log;

    const auto sub_thrower = session.Subscribe(&thrower);
    CHECK_OK(sub_thrower);
    const auto sub_regular = session.Subscribe(&regular);
    CHECK_OK(sub_regular);

    const auto token = session.Attach();
    CHECK_OK(token);
    CHECK(thrower.engages == 1);
    CHECK(regular.engages == 1); // a throwing observer does not stop dispatch
    CHECK(session.Active());
    CheckLog(log, {"regular:engage:1"}, "regular observer still engaged");

    CHECK_OK(session.Pause());
    CHECK(thrower.disengages == 1);
    CHECK(regular.disengages == 1);
    CHECK(session.Phase() == ShellPhase::Paused);
    const auto resumed = session.Resume();
    CHECK_OK(resumed);
    CHECK(resumed->generation == 2);
    CHECK(thrower.engages == 2);
    CHECK(regular.engages == 2);

    session.Shutdown(); // must not terminate even with throwing disengage
    CHECK(session.Phase() == ShellPhase::Shutdown);
    CHECK(thrower.disengages == 2);
    CHECK(regular.disengages == 2);
}

void TestSessionShutdownIdempotentAndDestruction()
{
    std::vector<std::string> log;
    LogObserver a;
    LogObserver b;
    a.name = "a";
    b.name = "b";
    a.log = &log;
    b.log = &log;
    {
        ShellSession session;
        const auto sub_a = session.Subscribe(&a);
        CHECK_OK(sub_a);
        const auto sub_b = session.Subscribe(&b);
        CHECK_OK(sub_b);
        const auto token = session.Attach();
        CHECK_OK(token);

        auto live = session.Acquire();
        CHECK_OK(live);
        ShellLease lease = std::move(*live);
        CHECK(lease.Valid());

        log.clear();
        session.Shutdown();
        CHECK(session.Phase() == ShellPhase::Shutdown);
        CHECK(!session.Active());
        CHECK(!session.IsCurrent(*token));
        CHECK(!lease.Valid());
        CHECK_ERR(session.Attach(), ErrorKind::Conflict);
        CHECK_ERR(session.Resume(), ErrorKind::Conflict);
        CHECK_ERR(session.Acquire(), ErrorKind::Conflict);
        CHECK_OK(session.Detach());
        CHECK_OK(session.Pause());
        CheckLog(log, {"b:disengage:1", "a:disengage:1"}, "shutdown disengages once");
        CHECK(b.token_live_during_disengage == 0);

        session.Shutdown(); // idempotent: no second disengage round
        session.Shutdown();
        CHECK(a.disengages == 1);
        CHECK(b.disengages == 1);
        CHECK(log.size() == 2); // only the shutdown disengage entries
    }
    // Session destructor runs Shutdown for a still-attached session exactly once.
    log.clear();
    a.engages = 0;
    a.disengages = 0;
    b.engages = 0;
    b.disengages = 0;
    {
        ShellSession session;
        const auto sub_a = session.Subscribe(&a);
        CHECK_OK(sub_a);
        const auto sub_b = session.Subscribe(&b);
        CHECK_OK(sub_b);
        const auto token = session.Attach();
        CHECK_OK(token);
        CheckLog(log, {"a:engage:1", "b:engage:1"}, "engages before destruction");
    }
    CheckLog(log, {"a:engage:1", "b:engage:1", "b:disengage:1", "a:disengage:1"},
             "session destructor disengages");
    CHECK(a.disengages == 1);
    CHECK(b.disengages == 1);
}

void TestSubscriptionAndLeaseOutliveSession()
{
    std::vector<std::string> log;
    LogObserver observer;
    observer.name = "survivor";
    observer.log = &log;
    ShellSubscription subscription;
    ShellLease lease;
    {
        ShellSession session;
        observer.session = &session;
        auto sub = session.Subscribe(&observer);
        CHECK_OK(sub);
        subscription = std::move(*sub);
        const auto token = session.Attach();
        CHECK_OK(token);
        auto held = session.Acquire();
        CHECK_OK(held);
        lease = std::move(*held);
        CHECK(lease.Valid());
        CHECK(subscription.Active());
    }
    CHECK(!lease.Valid()); // anchor owner is gone: invalid, not dangling
    CHECK(subscription.Active());
    CHECK_OK(subscription.Unbind()); // normalizes to ok after session is gone
    CHECK(!subscription.Active());
    CheckLog(log, {"survivor:engage:1", "survivor:disengage:1"}, "destructor cleanup");
}

void TestHotQueriesAreAllocationFree()
{
    ShellSession session;
    LogObserver observer;
    observer.name = "hot";
    auto sub = session.Subscribe(&observer);
    CHECK_OK(sub);
    const auto token = session.Attach();
    CHECK_OK(token);

    ShellGate gate;
    const auto gate_token = gate.Attach();
    CHECK_OK(gate_token);

    std::uint64_t sink = 0;
    {
        p4test::ScopedAllocCount counter;
        for (int i = 0; i < 1024; ++i)
        {
            sink += session.Active() ? 1u : 0u;
            sink += session.Silent() ? 1u : 0u;
            sink += static_cast<std::uint64_t>(session.Phase());
            sink += session.Token().generation;
            sink += session.IsCurrent(*token) ? 1u : 0u;
            sink += session.IsCurrent(ShellToken{}) ? 0u : 1u;
            sink += session.LastIssuedGeneration();
            sink += static_cast<std::uint64_t>(session.ObserverCount());
            sink += gate.Active() ? 1u : 0u;
            sink += static_cast<std::uint64_t>(gate.Phase());
            sink += gate.Token().generation;
            sink += gate.IsCurrent(*gate_token) ? 1u : 0u;
            sink += gate.LastIssuedGeneration();
        }
        const p4test::AllocStats stats = counter.Stop();
        CHECK(stats.count == 0);
        CHECK(stats.bytes == 0);
    }
    CHECK(sink > 0);
}

// ---- ShellPluginBridgeCore (SDK-free lifecycle core) -----------------------

void TestBridgeIdentityAndHandshake()
{
    ShellSession session;
    std::vector<std::string> log;
    LogObserver observer;
    observer.name = "svc";
    observer.log = &log;
    observer.session = &session;
    auto sub = session.Subscribe(&observer);
    CHECK_OK(sub);

    RecordingListener listener;
    ShellPluginIdentity identity;
    identity.filename = "thin_shell.smx";
    identity.name = "Thin Shell";
    ShellPluginBridgeCore core(identity, session, &listener);

    CHECK(core.Loaded() == false);
    CHECK(core.Tracked() == false);
    CHECK(core.HandshakeActive() == false);
    CHECK_ERR(core.Attach(), ErrorKind::Conflict);
    CHECK(session.Silent());

    // Non-matching snapshots are ignored: wrong filename, wrong public name,
    // missing public info when a name is configured, and wrong pinned serial.
    core.OnLoaded(Snap(1, "other.smx", "Other", true));
    core.OnLoaded(Snap(2, "thin_shell.smx", "Not The Shell", true));
    core.OnLoaded(Snap(3, "thin_shell.smx", "", false));
    CHECK(listener.events.empty());
    CHECK(!core.Loaded());
    CHECK_ERR(core.Attach(), ErrorKind::Conflict);

    // Matching OnPluginLoaded (before the shell's OnPluginStart): Loaded is
    // reported, but the session stays silent until the Attach handshake.
    core.OnLoaded(Snap(7, "thin_shell.smx", "Thin Shell", true));
    CHECK(core.Loaded());
    CHECK(core.Tracked());
    CHECK(core.TrackedSerial() == 7);
    CHECK(HasEvent(listener, ShellPluginEvent::Loaded));
    CHECK(EventCount(listener, ShellPluginEvent::Loaded) == 1);
    CHECK(session.Silent());
    CHECK(log.empty());
    CHECK(!core.HandshakeActive());

    // Handshake from the shell's OnPluginStart.
    const auto first = core.Attach();
    CHECK_OK(first);
    CHECK(first->generation == 1);
    CHECK(session.Active());
    CHECK(session.IsCurrent(*first));
    CHECK(core.HandshakeActive());
    CheckLog(log, {"svc:engage:1"}, "bridge attach engages observers");

    // Repeated handshake is idempotent: same token, no observer churn.
    log.clear();
    const auto again = core.Attach();
    CHECK_OK(again);
    CHECK(*again == *first);
    CHECK(log.empty());
    CHECK(EventCount(listener, ShellPluginEvent::Loaded) == 1);

    // Pause change for an unrelated plugin is ignored.
    core.OnPauseChanged(Snap(99, "other.smx", "Other", true), true);
    CHECK(session.Active());
    CHECK(!HasEvent(listener, ShellPluginEvent::Paused));

    // Pause of the tracked shell (late callback without public info): the
    // session goes silent, old token dies, observers are disengaged.
    log.clear();
    core.OnPauseChanged(Snap(7, "thin_shell.smx", "", false), true);
    CHECK(core.SourceModPaused());
    CHECK(session.Phase() == ShellPhase::Paused);
    CHECK(!session.Active());
    CHECK(!session.IsCurrent(*first));
    CHECK(core.HandshakeActive()); // handshake survives the pause
    CHECK(HasEvent(listener, ShellPluginEvent::Paused));
    CheckLog(log, {"svc:disengage:1"}, "bridge pause disengages observers");
    CHECK_ERR(core.Attach(), ErrorKind::Conflict); // paused shell cannot handshake
    CHECK(session.Phase() == ShellPhase::Paused);

    // Duplicate pause notification is idempotent.
    core.OnPauseChanged(Snap(7, "thin_shell.smx", "", false), true);
    CHECK(EventCount(listener, ShellPluginEvent::Paused) == 1);

    // Resume automatically issues a NEW generation; no new Pawn handshake.
    log.clear();
    core.OnPauseChanged(Snap(7, "thin_shell.smx", "", false), false);
    CHECK(!core.SourceModPaused());
    CHECK(session.Active());
    CHECK(session.Phase() == ShellPhase::Attached);
    const ShellToken second = session.Token();
    CHECK(second.generation == 2);
    CHECK(!session.IsCurrent(*first));
    CHECK(session.IsCurrent(second));
    CHECK(HasEvent(listener, ShellPluginEvent::Resumed));
    CheckLog(log, {"svc:engage:2"}, "bridge resume re-engages new generation");
    CHECK(core.HandshakeActive());

    // A late callback holding the pre-pause token is still rejected.
    CHECK(!session.IsCurrent(*first));

    // Explicit Detach handshake: session silent, plugin still loaded, a later
    // Attach consumes a fresh generation.
    log.clear();
    CHECK_OK(core.Detach());
    CHECK(session.Silent());
    CHECK(!session.IsCurrent(second));
    CHECK(core.Loaded());
    CHECK(!core.HandshakeActive());
    CHECK_OK(core.Detach()); // idempotent
    CheckLog(log, {"svc:disengage:2"}, "bridge detach disengages observers");
    const auto third = core.Attach();
    CHECK_OK(third);
    CHECK(third->generation == 3);
    CHECK(!session.IsCurrent(second));
    CHECK(session.IsCurrent(*third));
}

void TestBridgeUnloadDestroyAndReload()
{
    ShellSession session;
    std::vector<std::string> log;
    LogObserver observer;
    observer.name = "svc";
    observer.log = &log;
    observer.session = &session;
    auto sub = session.Subscribe(&observer);
    CHECK_OK(sub);

    RecordingListener listener;
    ShellPluginIdentity identity;
    identity.filename = "thin_shell.smx";
    identity.name = "Thin Shell";
    ShellPluginBridgeCore core(identity, session, &listener);

    core.OnLoaded(Snap(10, "thin_shell.smx", "Thin Shell", true));
    const auto first = core.Attach();
    CHECK_OK(first);
    CHECK(first->generation == 1);
    log.clear();

    // OnPluginWillUnload (API >= 8): detach before the shell's OnPluginEnd;
    // the late callback may have no public info and still matches by serial.
    core.OnWillUnload(Snap(10, "thin_shell.smx", "", false));
    CHECK(session.Phase() == ShellPhase::Detached);
    CHECK(!session.Active());
    CHECK(!session.IsCurrent(*first));
    CHECK(!core.Loaded());
    CHECK(core.Tracked()); // tracked until destroyed for later matching
    CHECK(HasEvent(listener, ShellPluginEvent::WillUnload));
    CheckLog(log, {"svc:disengage:1"}, "will-unload disengages");
    CHECK_ERR(core.Attach(), ErrorKind::Conflict);
    log.clear();

    // OnPluginUnloaded follows; the session is already silent and stays so.
    core.OnUnloaded(Snap(10, "thin_shell.smx", "", false));
    CHECK(session.Silent());
    CHECK(HasEvent(listener, ShellPluginEvent::Unloaded));
    CHECK(log.empty());
    CHECK_ERR(core.Attach(), ErrorKind::Conflict);

    // OnPluginDestroyed clears tracked state; a late pause is ignored.
    core.OnDestroyed(Snap(10, "thin_shell.smx", "", false));
    CHECK(HasEvent(listener, ShellPluginEvent::Destroyed));
    CHECK(!core.Tracked());
    CHECK(!core.Loaded());
    core.OnPauseChanged(Snap(10, "thin_shell.smx", "", false), true);
    CHECK(session.Silent());
    CHECK(!core.SourceModPaused());

    // Reload: a new plugin serial matches the same configured identity.
    core.OnLoaded(Snap(11, "thin_shell.smx", "Thin Shell", true));
    const auto reloaded = core.Attach();
    CHECK_OK(reloaded);
    CHECK(reloaded->generation == 2);
    CHECK(session.IsCurrent(*reloaded));

    // A stale Destroyed for the old serial cannot tear down the new handshake.
    core.OnDestroyed(Snap(10, "thin_shell.smx", "", false));
    CHECK(session.Active());
    CHECK(session.IsCurrent(*reloaded));
    CHECK(core.Tracked());
    CHECK(core.TrackedSerial() == 11);
    CHECK(EventCount(listener, ShellPluginEvent::Destroyed) == 1);

    // Unload without WillUnload (older API): OnPluginUnloaded still detaches.
    log.clear();
    core.OnUnloaded(Snap(11, "thin_shell.smx", "", false));
    CHECK(session.Silent());
    CHECK(!session.IsCurrent(*reloaded));
    CHECK(EventCount(listener, ShellPluginEvent::Unloaded) == 2);
    CheckLog(log, {"svc:disengage:2"}, "unloaded detaches without will-unload");
    core.OnDestroyed(Snap(11, "thin_shell.smx", "", false));
    CHECK(!core.Tracked());
    CHECK(EventCount(listener, ShellPluginEvent::Destroyed) == 2);

    // Failed load that did reach OnPluginLoaded: OnPluginUnloaded and
    // OnPluginDestroyed clean up the attached handshake.
    core.OnLoaded(Snap(12, "thin_shell.smx", "Thin Shell", true));
    const auto failed = core.Attach();
    CHECK_OK(failed);
    CHECK(failed->generation == 3);
    log.clear();
    core.OnUnloaded(Snap(12, "thin_shell.smx", "", false));
    CHECK(session.Silent());
    CHECK(!session.IsCurrent(*failed));
    core.OnDestroyed(Snap(12, "thin_shell.smx", "", false));
    CHECK(!core.Tracked());
    CheckLog(log, {"svc:disengage:3"}, "failed load cleans up");

    // Failed load before OnPluginLoaded (e.g. BadLoad): Destroyed is reported
    // when the snapshot is matchable (public info + configured name here); the
    // session is untouched because it was never attached.
    const std::size_t events_before = listener.events.size();
    core.OnDestroyed(Snap(13, "thin_shell.smx", "Thin Shell", true));
    CHECK(listener.events.size() == events_before + 1);
    CHECK(listener.events.back() == ShellPluginEvent::Destroyed);
    CHECK(session.Silent());
    CHECK(!core.Tracked());

    // Without public info a name-configured identity cannot match an untracked
    // snapshot, so that Destroyed stays unreported (fail-closed, no guessing).
    const std::size_t events_after = listener.events.size();
    core.OnDestroyed(Snap(16, "thin_shell.smx", "", false));
    CHECK(listener.events.size() == events_after);

    // Replacement without an intervening unload/destroy: the old handshake is
    // detached before the new instance is tracked.
    core.OnLoaded(Snap(14, "thin_shell.smx", "Thin Shell", true));
    const auto old_handshake = core.Attach();
    CHECK_OK(old_handshake);
    CHECK(old_handshake->generation == 4);
    log.clear();
    core.OnLoaded(Snap(15, "thin_shell.smx", "Thin Shell", true));
    CHECK(core.TrackedSerial() == 15);
    CHECK(session.Silent());
    CHECK(!session.IsCurrent(*old_handshake));
    CheckLog(log, {"svc:disengage:4"}, "replacement detaches old handshake");
    const auto replacement = core.Attach();
    CHECK_OK(replacement);
    CHECK(replacement->generation == 5);
    core.OnDestroyed(Snap(15, "thin_shell.smx", "", false));
    CHECK(!core.Tracked());
}

void TestBridgePauseBeforeHandshakeAndPinnedSerial()
{
    ShellSession session;
    std::vector<std::string> log;
    LogObserver observer;
    observer.name = "svc";
    observer.log = &log;
    observer.session = &session;
    auto sub = session.Subscribe(&observer);
    CHECK_OK(sub);

    RecordingListener listener;
    ShellPluginIdentity identity;
    identity.filename = "thin_shell.smx";
    identity.serial = 42; // pinned exact load serial
    ShellPluginBridgeCore core(identity, session, &listener);

    core.OnLoaded(Snap(41, "thin_shell.smx", "", false));
    CHECK(!core.Loaded());
    core.OnLoaded(Snap(42, "thin_shell.smx", "", false));
    CHECK(core.Loaded());
    CHECK(core.TrackedSerial() == 42);
    CHECK(session.Silent());

    // Paused before the shell could handshake: Attach is rejected.
    core.OnPauseChanged(Snap(42, "thin_shell.smx", "", false), true);
    CHECK(core.SourceModPaused());
    CHECK(HasEvent(listener, ShellPluginEvent::Paused));
    CHECK(session.Silent());
    CHECK(log.empty());
    CHECK_ERR(core.Attach(), ErrorKind::Conflict);
    CHECK_ERR(core.Attach(), ErrorKind::Conflict);

    // Resume without a live handshake does not auto-attach; explicit Attach
    // then starts generation 1.
    core.OnPauseChanged(Snap(42, "thin_shell.smx", "", false), false);
    CHECK(!core.SourceModPaused());
    CHECK(HasEvent(listener, ShellPluginEvent::Resumed));
    CHECK(session.Silent());
    const auto first = core.Attach();
    CHECK_OK(first);
    CHECK(first->generation == 1);

    // Pause, then explicit Detach while paused; resume does not resurrect the
    // handshake, a new Attach starts a new generation.
    CHECK_OK(session.Pause());
    CHECK(core.HandshakeActive());
    CHECK_OK(core.Detach());
    CHECK(session.Silent());
    CHECK(!core.HandshakeActive());
    core.OnPauseChanged(Snap(42, "thin_shell.smx", "", false), false);
    CHECK(session.Silent());
    const auto second = core.Attach();
    CHECK_OK(second);
    CHECK(second->generation == 2);

    // Pause then unload directly: session detaches from paused state.
    CHECK_OK(session.Pause());
    CHECK(session.Phase() == ShellPhase::Paused);
    log.clear();
    core.OnUnloaded(Snap(42, "thin_shell.smx", "", false));
    CHECK(session.Phase() == ShellPhase::Detached);
    CHECK(!session.IsCurrent(*second));
    CHECK(HasEvent(listener, ShellPluginEvent::Unloaded));
    CHECK(log.empty()); // already disengaged at pause, no second disengage

    // Session shut down externally: bridge attach fails closed, pause/resume
    // callbacks cannot reopen it, and unload/destroy still clear tracked state.
    core.OnLoaded(Snap(43, "thin_shell.smx", "", false));
    // The configured serial is pinned to 42, so 43 does not match.
    CHECK(!core.Loaded());
}

void TestBridgeSessionShutdownFailClosed()
{
    ShellSession session;
    std::vector<std::string> log;
    LogObserver observer;
    observer.name = "svc";
    observer.log = &log;
    observer.session = &session;
    auto sub = session.Subscribe(&observer);
    CHECK_OK(sub);

    RecordingListener listener;
    ShellPluginIdentity identity;
    identity.name = "Thin Shell";
    ShellPluginBridgeCore core(identity, session, &listener);

    // Name-only identity needs public info to match on load.
    core.OnLoaded(Snap(20, "thin_shell.smx", "", false));
    CHECK(!core.Loaded());
    core.OnLoaded(Snap(20, "thin_shell.smx", "Thin Shell", true));
    CHECK(core.Loaded());
    const auto token = core.Attach();
    CHECK_OK(token);
    log.clear();

    session.Shutdown();
    CHECK(session.Phase() == ShellPhase::Shutdown);
    CHECK(!session.IsCurrent(*token));
    CHECK(log == std::vector<std::string>{"svc:disengage:1"});
    CHECK(!core.HandshakeActive());

    core.OnPauseChanged(Snap(20, "thin_shell.smx", "", false), true);
    CHECK(session.Phase() == ShellPhase::Shutdown);
    core.OnPauseChanged(Snap(20, "thin_shell.smx", "", false), false);
    CHECK(session.Phase() == ShellPhase::Shutdown);
    CHECK_ERR(core.Attach(), ErrorKind::Conflict);
    CHECK_OK(core.Detach()); // shutdown is already silent

    core.OnUnloaded(Snap(20, "thin_shell.smx", "", false));
    CHECK(session.Phase() == ShellPhase::Shutdown);
    core.OnDestroyed(Snap(20, "thin_shell.smx", "", false));
    CHECK(!core.Tracked());
    CHECK(!core.Loaded());
}

void TestBridgeListenerExceptionsContained()
{
    ShellSession session;
    RecordingListener listener;
    listener.throw_on_event = true;
    ShellPluginIdentity identity;
    identity.filename = "throw_shell.smx";
    ShellPluginBridgeCore core(identity, session, &listener);

    core.OnLoaded(Snap(30, "throw_shell.smx", "", false));
    CHECK(core.Loaded());
    CHECK(listener.events.size() == 1);
    const auto token = core.Attach();
    CHECK_OK(token);
    CHECK(session.Active());
    core.OnPauseChanged(Snap(30, "throw_shell.smx", "", false), true);
    CHECK(session.Phase() == ShellPhase::Paused);
    CHECK(listener.events.size() == 2);
    core.OnPauseChanged(Snap(30, "throw_shell.smx", "", false), false);
    CHECK(session.Active());
    CHECK(listener.events.size() == 3);
    core.OnDestroyed(Snap(30, "throw_shell.smx", "", false));
    CHECK(session.Silent());
    CHECK(listener.events.size() == 4);
}

} // namespace

int main()
{
    TestGateInitialSilent();
    TestGateAttachDetachPauseResume();
    TestGateGenerationExhaustionFailsClosed();
    TestSessionInitialSilentAndObserverOrder();
    TestSessionLeaseAndStaleRejection();
    TestSessionOldGenerationDataWritesRejected();
    TestSessionSubscriptionRulesAndUnsubscribe();
    TestSessionReentrantMutationsRejected();
    TestSessionObserverExceptionsContained();
    TestSessionShutdownIdempotentAndDestruction();
    TestSubscriptionAndLeaseOutliveSession();
    TestHotQueriesAreAllocationFree();
    TestBridgeIdentityAndHandshake();
    TestBridgeUnloadDestroyAndReload();
    TestBridgePauseBeforeHandshakeAndPinnedSerial();
    TestBridgeSessionShutdownFailClosed();
    TestBridgeListenerExceptionsContained();

    if (g_failures != 0)
    {
        std::cout << g_failures << " failure(s), " << g_checks << " check(s)\n";
        return 1;
    }
    std::cout << "shell session tests passed (" << g_checks << " checks)\n";
    return 0;
}
