// Host-side tests for SourceModConVarBinding's lazy attach/retry state machine.
//
// These tests compile the real src/binding/sourcemod_convar_binding.cpp
// against the minimal fake classic Source 1 ICvar/ConVar header in
// tests/convar/fake_sdk (not against an engine SDK), so they can drive
// g_pCVar null -> live transitions, listener install failures, multiple
// binding instances and non-main-thread calls on a plain host. The same
// binding source is separately syntax-checked against the real engine SDK
// headers for both the classic Source 1 ICvar/ConVar and Source 2 ConVarRef
// ABIs.

#include "convar_test_support.h"
#include "fake_sdk/icvar.h"
#include "sourcemod_convar_binding.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

// Global engine pointer referenced by SourceModConVarBinding (in the real SDK
// this symbol comes from the game/tier1; the test owns it here).
ICvar *g_pCVar = nullptr;

// Include the real binding translation unit textually so this host test
// compiles it against the fake SDK while the compile database attributes the
// TU to this test target only (the same source is audited separately under
// the binding scope when the real extension target is built).
#include "../../src/binding/sourcemod_convar_binding.cpp"

namespace
{

using template_ext::ConVarCapabilities;
using template_ext::ConVarChange;
using template_ext::ConVarChangeCallback;
using template_ext::ConVarInt;
using template_ext::ConVarStatus;
using template_ext::ConVarType;
using template_ext::ErrorKind;

class FakeCVarSystem final : public ICvar
{
public:
    ConVar *Add(std::string name, std::string value, int flags = 0)
    {
        convars_.push_back(
            std::make_unique<ConVar>(std::move(name), std::move(value), flags));
        return convars_.back().get();
    }

    ConVar *FindVar(const char *name) override
    {
        if (name == nullptr)
            return nullptr;
        const std::string_view wanted(name);
        for (const auto &convar : convars_)
        {
            if (std::string_view(convar->GetName()) == wanted)
                return convar.get();
        }
        return nullptr;
    }

    void InstallGlobalChangeCallback(FnChangeCallback_t callback) override
    {
        ++install_attempts;
        if (fail_install_attempts > 0)
        {
            --fail_install_attempts;
            throw std::runtime_error("fake InstallGlobalChangeCallback failure");
        }
        callbacks_.push_back(callback);
        ++install_successes;
    }

    void RemoveGlobalChangeCallback(FnChangeCallback_t callback) override
    {
        ++remove_calls;
        for (auto it = callbacks_.begin(); it != callbacks_.end(); ++it)
        {
            if (*it == callback)
            {
                callbacks_.erase(it);
                return;
            }
        }
        ++remove_misses;
    }

    // Simulates the engine applying an integer change: stores the new value
    // first, then notifies the currently installed global callbacks with the
    // old textual/numeric value (matching the real callback contract).
    void ChangeInt(const char *name, int new_value)
    {
        ConVar *convar = FindVar(name);
        if (convar == nullptr)
            return;
        const std::string old_string = convar->GetString();
        const float old_float = convar->GetFloat();
        convar->SetValue(new_value);
        const std::vector<FnChangeCallback_t> snapshot = callbacks_;
        for (FnChangeCallback_t callback : snapshot)
        {
            if (callback != nullptr)
            {
                callback(static_cast<IConVar *>(convar), old_string.c_str(),
                         old_float);
            }
        }
    }

    [[nodiscard]] std::size_t CallbackCount() const noexcept
    {
        return callbacks_.size();
    }

    int install_attempts = 0;
    int install_successes = 0;
    int fail_install_attempts = 0;
    int remove_calls = 0;
    int remove_misses = 0;

private:
    std::vector<std::unique_ptr<ConVar>> convars_;
    std::vector<FnChangeCallback_t> callbacks_;
};

struct GlobalCVarGuard
{
    ICvar *saved = g_pCVar;
    ~GlobalCVarGuard() { g_pCVar = saved; }
};

[[nodiscard]] bool AllCapabilitiesFalse(const ConVarCapabilities &caps) noexcept
{
    return !caps.find && !caps.read && !caps.write && !caps.watch &&
           !caps.create;
}

CONVAR_TEST(LazyInitRetriesUntilGlobalAppears)
{
    GlobalCVarGuard guard;
    g_pCVar = nullptr;
    auto port = template_ext::binding::SourceModConVarBinding::Create();
    CHECK(port != nullptr);

    const ConVarStatus unavailable_status = port->Status();
    CHECK(!unavailable_status.verified);
    CHECK(unavailable_status.detail.find("g_pCVar") != std::string::npos);
    CHECK(AllCapabilitiesFalse(port->Capabilities()));

    // Unavailable operations fail closed and keep retrying; they never claim
    // a capability that was not attached.
    CHECK_ERR(port->Find("sv_lazy"), ErrorKind::Permission);
    CHECK_ERR(port->Read("sv_lazy", ConVarType::Int), ErrorKind::Permission);
    CHECK_ERR(port->Write("sv_lazy", ConVarInt(1)), ErrorKind::Permission);
    const ConVarChangeCallback noop = [](const ConVarChange &) {};
    CHECK_ERR(port->Watch("sv_lazy", ConVarType::Int, noop),
              ErrorKind::Permission);

    FakeCVarSystem system;
    CHECK(system.Add("sv_lazy", "42") != nullptr);
    g_pCVar = &system;

    // Status() retries on the main thread and attaches to the now-live global.
    const ConVarStatus ready_status = port->Status();
    CHECK(ready_status.verified);
    CHECK(ready_status.detail.find("ready") != std::string::npos);
    CHECK_EQ(system.install_attempts, 1);
    CHECK_EQ(system.install_successes, 1);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});
    const ConVarCapabilities ready_caps = port->Capabilities();
    CHECK(ready_caps.find);
    CHECK(ready_caps.read);
    CHECK(ready_caps.write);
    CHECK(ready_caps.watch);
    CHECK(!ready_caps.create);

    const auto found = port->Find("sv_lazy");
    CHECK_OK(found);
    if (found)
        CHECK(*found);
    const auto read = port->Read("sv_lazy", ConVarType::Int);
    CHECK_OK(read);
    if (read)
        CHECK_EQ(std::get<std::int32_t>(*read), std::int32_t{42});
    CHECK_OK(port->Write("sv_lazy", ConVarInt(7)));
    const auto reread = port->Read("sv_lazy", ConVarType::Int);
    CHECK_OK(reread);
    if (reread)
        CHECK_EQ(std::get<std::int32_t>(*reread), std::int32_t{7});

    // Idempotent fast path: repeated calls never install a second listener.
    CHECK(port->Status().verified);
    CHECK(port->Capabilities().watch);
    const auto second_find = port->Find("sv_lazy");
    CHECK_OK(second_find);
    if (second_find)
        CHECK(*second_find);
    CHECK_EQ(system.install_attempts, 1);
    CHECK_EQ(system.install_successes, 1);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});

    // The listener installed during the lazy retry delivers changes to a watch
    // created afterwards.
    std::vector<std::int32_t> seen;
    auto watch = port->Watch(
        "sv_lazy", ConVarType::Int,
        [&seen](const ConVarChange &change)
        {
            if (const auto *value =
                    std::get_if<std::int32_t>(&change.new_value))
            {
                seen.push_back(*value);
            }
        });
    CHECK_OK(watch);
    if (watch)
    {
        system.ChangeInt("sv_lazy", 13);
        CHECK_EQ(seen.size(), std::size_t{1});
        if (!seen.empty())
            CHECK_EQ(seen[0], std::int32_t{13});
        watch->Unbind();
    }

    port.reset();
    CHECK_EQ(system.remove_calls, 1);
    CHECK_EQ(system.remove_misses, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});

    // No stale listener survives destruction of the last binding.
    system.ChangeInt("sv_lazy", 21);
    CHECK_EQ(seen.size(), std::size_t{1});
    g_pCVar = nullptr;
}

CONVAR_TEST(RetryAfterListenerRegistrationFailure)
{
    GlobalCVarGuard guard;
    g_pCVar = nullptr;
    auto port = template_ext::binding::SourceModConVarBinding::Create();
    FakeCVarSystem system;
    CHECK(system.Add("sv_retry", "5") != nullptr);
    system.fail_install_attempts = 3;
    g_pCVar = &system;

    // First attempt: the engine throws while installing the listener. The
    // binding stays unverified and does not cache the failure.
    const ConVarStatus failed_once = port->Status();
    CHECK(!failed_once.verified);
    CHECK(failed_once.detail.find("failed") != std::string::npos);
    CHECK_EQ(system.install_attempts, 1);
    CHECK_EQ(system.install_successes, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});
    CHECK_EQ(system.remove_calls, 0);

    // Capabilities() retries too and fails again; still no listener and no
    // failed removal of an install that never succeeded.
    CHECK(AllCapabilitiesFalse(port->Capabilities()));
    CHECK_EQ(system.install_attempts, 2);
    CHECK_EQ(system.install_successes, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});
    CHECK_EQ(system.remove_calls, 0);
    CHECK_ERR(port->Read("sv_retry", ConVarType::Int), ErrorKind::Permission);
    CHECK_EQ(system.install_attempts, 3);
    CHECK_EQ(system.install_successes, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});
    CHECK_EQ(system.remove_calls, 0);

    // Fourth attempt succeeds; later calls take the fast path.
    CHECK(port->Status().verified);
    CHECK_EQ(system.install_attempts, 4);
    CHECK_EQ(system.install_successes, 1);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});
    CHECK_EQ(system.remove_calls, 0);
    const auto read = port->Read("sv_retry", ConVarType::Int);
    CHECK_OK(read);
    if (read)
        CHECK_EQ(std::get<std::int32_t>(*read), std::int32_t{5});
    CHECK_EQ(system.install_attempts, 4);

    port.reset();
    CHECK_EQ(system.remove_calls, 1);
    CHECK_EQ(system.remove_misses, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});
    g_pCVar = nullptr;
}

CONVAR_TEST(MultipleBindingsShareOneListener)
{
    GlobalCVarGuard guard;
    g_pCVar = nullptr;
    auto first = template_ext::binding::SourceModConVarBinding::Create();
    auto second = template_ext::binding::SourceModConVarBinding::Create();
    FakeCVarSystem system;
    CHECK(system.Add("sv_shared", "1") != nullptr);
    g_pCVar = &system;

    // first attaches through the Capabilities() retry and owns the listener.
    const ConVarCapabilities first_caps = first->Capabilities();
    CHECK(first_caps.read);
    CHECK_EQ(system.install_attempts, 1);
    CHECK_EQ(system.install_successes, 1);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});

    // second attaches through Status() and joins the existing registry entry
    // without installing a duplicate global callback.
    CHECK(second->Status().verified);
    CHECK_EQ(system.install_attempts, 1);
    CHECK_EQ(system.install_successes, 1);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});

    // Destroying the first binding keeps the listener alive for the second.
    first.reset();
    CHECK_EQ(system.remove_calls, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});
    const auto found = second->Find("sv_shared");
    CHECK_OK(found);
    if (found)
        CHECK(*found);

    // The last binding removes the listener exactly once.
    second.reset();
    CHECK_EQ(system.remove_calls, 1);
    CHECK_EQ(system.remove_misses, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});
    g_pCVar = nullptr;
}

CONVAR_TEST(AllEntryPointsTriggerRetry)
{
    GlobalCVarGuard guard;

    // Find()
    {
        g_pCVar = nullptr;
        auto port = template_ext::binding::SourceModConVarBinding::Create();
        FakeCVarSystem system;
        CHECK(system.Add("sv_entry", "3") != nullptr);
        g_pCVar = &system;
        const auto found = port->Find("sv_entry");
        CHECK_OK(found);
        if (found)
            CHECK(*found);
        CHECK_EQ(system.install_successes, 1);
        port.reset();
        CHECK_EQ(system.remove_calls, 1);
        CHECK_EQ(system.remove_misses, 0);
    }

    // Read()
    {
        g_pCVar = nullptr;
        auto port = template_ext::binding::SourceModConVarBinding::Create();
        FakeCVarSystem system;
        CHECK(system.Add("sv_entry", "3") != nullptr);
        g_pCVar = &system;
        const auto read = port->Read("sv_entry", ConVarType::Int);
        CHECK_OK(read);
        if (read)
            CHECK_EQ(std::get<std::int32_t>(*read), std::int32_t{3});
        CHECK_EQ(system.install_successes, 1);
        port.reset();
        CHECK_EQ(system.remove_calls, 1);
        CHECK_EQ(system.remove_misses, 0);
    }

    // Write()
    {
        g_pCVar = nullptr;
        auto port = template_ext::binding::SourceModConVarBinding::Create();
        FakeCVarSystem system;
        CHECK(system.Add("sv_entry", "3") != nullptr);
        g_pCVar = &system;
        CHECK_OK(port->Write("sv_entry", ConVarInt(8)));
        CHECK_EQ(system.install_successes, 1);
        const auto read = port->Read("sv_entry", ConVarType::Int);
        CHECK_OK(read);
        if (read)
            CHECK_EQ(std::get<std::int32_t>(*read), std::int32_t{8});
        port.reset();
        CHECK_EQ(system.remove_calls, 1);
        CHECK_EQ(system.remove_misses, 0);
    }

    // Watch()
    {
        g_pCVar = nullptr;
        auto port = template_ext::binding::SourceModConVarBinding::Create();
        FakeCVarSystem system;
        CHECK(system.Add("sv_entry", "3") != nullptr);
        g_pCVar = &system;
        auto watch = port->Watch("sv_entry", ConVarType::Int,
                                 [](const ConVarChange &) {});
        CHECK_OK(watch);
        CHECK_EQ(system.install_successes, 1);
        CHECK_EQ(system.CallbackCount(), std::size_t{1});
        if (watch)
            watch->Unbind();
        port.reset();
        CHECK_EQ(system.remove_calls, 1);
        CHECK_EQ(system.remove_misses, 0);
        CHECK_EQ(system.CallbackCount(), std::size_t{0});
    }

    g_pCVar = nullptr;
}

CONVAR_TEST(NonMainThreadDoesNotAttach)
{
    GlobalCVarGuard guard;
    g_pCVar = nullptr;
    auto port = template_ext::binding::SourceModConVarBinding::Create();
    FakeCVarSystem system;
    CHECK(system.Add("sv_thread", "1") != nullptr);
    g_pCVar = &system;

    // A worker thread must never touch the engine or mutate the attach state:
    // Status()/Capabilities() observe the fail-closed snapshot and operations
    // fail with Permission.
    bool worker_status_verified = true;
    bool worker_caps_find = true;
    ErrorKind worker_find_kind = ErrorKind::Other;
    ErrorKind worker_write_kind = ErrorKind::Other;
    std::thread worker(
        [&]()
        {
            worker_status_verified = port->Status().verified;
            worker_caps_find = port->Capabilities().find;
            const auto found = port->Find("sv_thread");
            worker_find_kind = found ? ErrorKind::Other : found.error().kind;
            const auto write = port->Write("sv_thread", ConVarInt(2));
            worker_write_kind = write ? ErrorKind::Other : write.error().kind;
        });
    worker.join();

    CHECK(!worker_status_verified);
    CHECK(!worker_caps_find);
    CHECK_EQ(worker_find_kind, ErrorKind::Permission);
    CHECK_EQ(worker_write_kind, ErrorKind::Permission);
    CHECK_EQ(system.install_attempts, 0);
    CHECK_EQ(system.install_successes, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});

    // The recorded main thread still attaches afterwards.
    CHECK(port->Status().verified);
    CHECK_EQ(system.install_attempts, 1);
    CHECK_EQ(system.install_successes, 1);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});
    const auto read = port->Read("sv_thread", ConVarType::Int);
    CHECK_OK(read);
    if (read)
        CHECK_EQ(std::get<std::int32_t>(*read), std::int32_t{1});

    port.reset();
    CHECK_EQ(system.remove_calls, 1);
    CHECK_EQ(system.remove_misses, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});
    g_pCVar = nullptr;
}

CONVAR_TEST(LateRetryAfterPreviousOwnerUnregisters)
{
    GlobalCVarGuard guard;
    g_pCVar = nullptr;
    auto early = template_ext::binding::SourceModConVarBinding::Create();
    auto registered = template_ext::binding::SourceModConVarBinding::Create();
    FakeCVarSystem system;
    CHECK(system.Add("sv_rebind", "1") != nullptr);
    g_pCVar = &system;

    CHECK(registered->Status().verified);
    CHECK_EQ(system.install_attempts, 1);
    CHECK_EQ(system.install_successes, 1);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});

    // early never attached; destroying the registered owner removes the
    // listener (registry becomes empty) and early must stay retryable.
    registered.reset();
    CHECK_EQ(system.remove_calls, 1);
    CHECK_EQ(system.remove_misses, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});

    CHECK(early->Status().verified);
    CHECK_EQ(system.install_attempts, 2);
    CHECK_EQ(system.install_successes, 2);
    CHECK_EQ(system.CallbackCount(), std::size_t{1});

    early.reset();
    CHECK_EQ(system.remove_calls, 2);
    CHECK_EQ(system.remove_misses, 0);
    CHECK_EQ(system.CallbackCount(), std::size_t{0});
    g_pCVar = nullptr;
}

CONVAR_TEST(UninitializedDestructionIsClean)
{
    GlobalCVarGuard guard;
    g_pCVar = nullptr;
    auto port = template_ext::binding::SourceModConVarBinding::Create();
    CHECK(!port->Status().verified);
    CHECK_ERR(port->Find("sv_missing"), ErrorKind::Permission);
    port.reset();
    CHECK(g_pCVar == nullptr);
}

} // namespace

int main()
{
    return convar_test::RunAll();
}
