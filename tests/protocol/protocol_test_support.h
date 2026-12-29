#pragma once

// Lightweight host-test support for the SDK-free protocol kernel.
//
// No gtest, no generated files and no external dependencies: every test
// translation unit includes this header, registers PROTOCOL_TEST functions in
// an inline registry, and test_protocol_main.cpp runs them. Compile all
// tests/protocol/*.cpp into one executable with the include paths for
// `include`, `third_party/tl_expected/include` and `tests/protocol`.
//
// The supported configuration uses Clang 23 strict mode. A GCC host compile is
// only a local development aid and is not a supported release configuration.

#include "template_ext/protocol.h"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace protocol_test
{

using template_ext::EntityGeneration;
using template_ext::EntityHandle;
using template_ext::EntitySlotId;
using template_ext::Epoch;
using template_ext::ErrorKind;
using template_ext::HandleSlotView;
using template_ext::JobBinding;
using template_ext::JobId;
using template_ext::JobState;
using template_ext::JobTicket;
using template_ext::JobView;
using template_ext::PluginId;
using template_ext::ProtocolConfig;
using template_ext::ProtocolLayout;
using template_ext::ResourceSlotId;
using template_ext::Result;
using template_ext::SessionGeneration;

// ---------------------------------------------------------------------------
// Tiny deterministic domain used to observe commit gating.
// ---------------------------------------------------------------------------

struct TestMemory
{
    std::int64_t value = 0;

    friend constexpr bool operator==(TestMemory, TestMemory) noexcept = default;
};

struct TestOp
{
    std::int64_t delta = 0;

    friend constexpr bool operator==(TestOp, TestOp) noexcept = default;
};

// Pure domain commit: `mem.value += op.delta`. When `calls` is non-null it
// counts invocations (test-only side effect of an otherwise pure operation).
struct TestCommit
{
    int *calls = nullptr;

    [[nodiscard]] TestMemory operator()(const TestOp &op,
                                        const TestMemory &mem) const noexcept
    {
        if (calls != nullptr)
        {
            ++*calls;
        }
        return TestMemory{mem.value + op.delta};
    }
};

using Kernel = template_ext::ProtocolKernel<TestMemory, TestOp, TestCommit>;
using Snapshot = template_ext::ProtocolSnapshot<TestMemory, TestOp>;

// ---------------------------------------------------------------------------
// Identifier constants and value builders
// ---------------------------------------------------------------------------

inline constexpr PluginId P1 = PluginId::Valid(1);
inline constexpr PluginId P2 = PluginId::Valid(2);
inline constexpr PluginId P3 = PluginId::Valid(3);
inline constexpr PluginId P_UNKNOWN = PluginId::Valid(99);

inline constexpr ResourceSlotId R1 = ResourceSlotId::Valid(1);
inline constexpr ResourceSlotId R2 = ResourceSlotId::Valid(2);
inline constexpr ResourceSlotId R3 = ResourceSlotId::Valid(3);
inline constexpr ResourceSlotId R_UNKNOWN = ResourceSlotId::Valid(77);

inline constexpr EntitySlotId S1 = EntitySlotId::Valid(1);
inline constexpr EntitySlotId S2 = EntitySlotId::Valid(2);
inline constexpr EntitySlotId S3 = EntitySlotId::Valid(3);
inline constexpr EntitySlotId S_UNKNOWN = EntitySlotId::Valid(66);

inline constexpr JobId J1 = JobId::Valid(1);
inline constexpr JobId J2 = JobId::Valid(2);
inline constexpr JobId J3 = JobId::Valid(3);
inline constexpr JobId J4 = JobId::Valid(4);
inline constexpr JobId J_UNKNOWN = JobId::Valid(55);

[[nodiscard]] constexpr PluginId P(std::uint32_t value) noexcept
{
    return PluginId::Valid(value);
}

[[nodiscard]] constexpr ResourceSlotId R(std::uint32_t value) noexcept
{
    return ResourceSlotId::Valid(value);
}

[[nodiscard]] constexpr EntitySlotId S(std::uint32_t value) noexcept
{
    return EntitySlotId::Valid(value);
}

[[nodiscard]] constexpr JobId J(std::uint32_t value) noexcept
{
    return JobId::Valid(value);
}

[[nodiscard]] constexpr SessionGeneration G(std::uint64_t value) noexcept
{
    return SessionGeneration::Valid(value);
}

[[nodiscard]] constexpr EntityGeneration EG(std::uint64_t value) noexcept
{
    return EntityGeneration::Valid(value);
}

[[nodiscard]] constexpr Epoch E(std::uint64_t value) noexcept
{
    return Epoch::FromValue(value);
}

[[nodiscard]] constexpr JobTicket T(std::uint64_t value) noexcept
{
    return JobTicket::Valid(value);
}

[[nodiscard]] constexpr EntityHandle H(std::uint32_t slot, std::uint64_t gen,
                                       std::uint64_t epoch) noexcept
{
    return EntityHandle{S(slot), EG(gen), E(epoch)};
}

// ---------------------------------------------------------------------------
// Layouts and kernels
// ---------------------------------------------------------------------------

// P1 and P2; resources R1/R2; entity slots S1/S2/S3; jobs J1/J2 owned by P1 and
// J3 owned by P2.
[[nodiscard]] inline ProtocolLayout StandardLayout()
{
    return ProtocolLayout{{P1, P2},
                          {R1, R2},
                          {S1, S2, S3},
                          {JobBinding{J1, P1},
                           JobBinding{J2, P1},
                           JobBinding{J3, P2}}};
}

// P1; resource R1; entity slot S1; job J1 owned by P1.
[[nodiscard]] inline ProtocolLayout SingleLayout()
{
    return ProtocolLayout{{P1}, {R1}, {S1}, {JobBinding{J1, P1}}};
}

// All maxima default to 8, direct write enabled, overlap disabled unless
// overridden by the caller at the call site.
[[nodiscard]] inline ProtocolConfig
Config(bool allow_overlap = false, bool enable_direct_write = true,
       std::uint64_t max_sess_gen = 8, std::uint64_t max_slot_gen = 8,
       std::uint64_t max_epoch = 8, std::uint64_t max_ticket = 8)
{
    ProtocolConfig cfg;
    cfg.allow_overlap = allow_overlap;
    cfg.enable_direct_write = enable_direct_write;
    cfg.max_sess_gen = max_sess_gen;
    cfg.max_slot_gen = max_slot_gen;
    cfg.max_epoch = max_epoch;
    cfg.max_ticket = max_ticket;
    return cfg;
}

[[nodiscard]] inline Result<Kernel> MakeKernel(ProtocolConfig cfg,
                                               ProtocolLayout layout,
                                               int *commit_calls,
                                               TestMemory initial = TestMemory{})
{
    return template_ext::MakeProtocolKernel<TestMemory, TestOp>(
        cfg, std::move(layout), initial, TestCommit{commit_calls});
}

// ---------------------------------------------------------------------------
// Harness
// ---------------------------------------------------------------------------

struct TestAborted
{
};

inline std::size_t &FailureCount()
{
    static std::size_t count = 0;
    return count;
}

inline void Fail(const char *file, int line, const std::string &message)
{
    ++FailureCount();
    std::cerr << "    " << file << ':' << line << ": FAIL: " << message << '\n';
}

using TestFn = void (*)();
struct TestCase
{
    const char *name;
    TestFn fn;
};

inline std::vector<TestCase> &Registry()
{
    static std::vector<TestCase> registry;
    return registry;
}

struct Registrar
{
    Registrar(const char *name, TestFn fn)
    {
        Registry().push_back(TestCase{name, fn});
    }
};

inline int RunAll()
{
    std::size_t failed_tests = 0;
    for (const TestCase &test : Registry())
    {
        FailureCount() = 0;
        std::cout << "[ RUN      ] " << test.name << '\n';
        try
        {
            test.fn();
        }
        catch (const TestAborted &)
        {
            // Failure already recorded.
        }
        catch (const std::exception &error)
        {
            Fail("<exception>", 0,
                 std::string("uncaught std::exception: ") + error.what());
        }
        catch (...)
        {
            Fail("<exception>", 0, "uncaught non-std exception");
        }
        if (FailureCount() == 0)
        {
            std::cout << "[       OK ] " << test.name << '\n';
        }
        else
        {
            ++failed_tests;
            std::cout << "[  FAILED  ] " << test.name << " ("
                      << FailureCount() << " failure(s))\n";
        }
    }
    std::cout << "========================================"
                 "========================================\n";
    std::cout << Registry().size() << " test case(s), " << failed_tests
              << " failed\n";
    return failed_tests == 0 ? 0 : 1;
}

[[nodiscard]] inline const char *ErrorKindName(ErrorKind kind) noexcept
{
    switch (kind)
    {
    case ErrorKind::Other:
        return "Other";
    case ErrorKind::InvalidArgument:
        return "InvalidArgument";
    case ErrorKind::NotFound:
        return "NotFound";
    case ErrorKind::Conflict:
        return "Conflict";
    case ErrorKind::Permission:
        return "Permission";
    case ErrorKind::Timeout:
        return "Timeout";
    case ErrorKind::Cancelled:
        return "Cancelled";
    case ErrorKind::Io:
        return "Io";
    case ErrorKind::Internal:
        return "Internal";
    }
    return "Unknown";
}

template <typename T>
[[nodiscard]] T Unwrap(Result<T> result, const char *what, const char *file,
                       int line)
{
    if (!result)
    {
        Fail(file, line, std::string(what) + " failed: " + result.error().message);
        throw TestAborted{};
    }
    return std::move(*result);
}

inline Kernel NewKernel(ProtocolConfig cfg, int *commit_calls,
                        ProtocolLayout layout = StandardLayout(),
                        TestMemory initial = TestMemory{})
{
    auto made = MakeKernel(cfg, std::move(layout), commit_calls, initial);
    if (!made)
    {
        Fail(__FILE__, __LINE__,
             "kernel creation failed: " + made.error().message);
        throw TestAborted{};
    }
    return std::move(*made);
}

// Unwraps handle_of() where the test expects a token to exist for a slot that
// has been bound at least once. Records a failure and aborts the test if the
// call fails or the slot was never bound (ok(nullopt)).
template <typename KernelT>
[[nodiscard]] EntityHandle HandleOf(const KernelT &kernel, EntitySlotId slot)
{
    auto result = kernel.handle_of(slot);
    if (!result)
    {
        Fail(__FILE__, __LINE__, "handle_of failed: " + result.error().message);
        throw TestAborted{};
    }
    if (!result->has_value())
    {
        Fail(__FILE__, __LINE__, "handle_of returned no token for a never-bound slot");
        throw TestAborted{};
    }
    return **result;
}

template <typename ResultLike>
void ExpectError(const ResultLike &result, ErrorKind kind,
                 std::string_view message, const char *expr, const char *file,
                 int line)
{
    if (result.has_value())
    {
        Fail(file, line,
             std::string(expr) + ": expected error \"" + std::string(message) +
                 "\" but the operation succeeded");
        return;
    }
    const template_ext::Error &error = result.error();
    if (error.kind != kind)
    {
        Fail(file, line,
             std::string(expr) + ": error kind mismatch: got " +
                 ErrorKindName(error.kind) + ", expected " +
                 ErrorKindName(kind) + " (message: " + error.message + ")");
        return;
    }
    if (error.message != message)
    {
        Fail(file, line,
             std::string(expr) + ": error message mismatch: got \"" +
                 error.message + "\", expected \"" + std::string(message) +
                 "\"");
    }
}

template <typename KernelT>
void ExpectInvariants(const KernelT &kernel, const char *file, int line)
{
    const auto result = kernel.check_invariants();
    if (!result)
    {
        Fail(file, line,
             "invariant violated: " + result.error().message);
    }
}

// Rejected-operation hygiene: exact ErrorKind + message, whole snapshot equal
// to the state before the call, commit not invoked, and U1..U5 still hold.
template <typename KernelT, typename Fn>
void ExpectRejected(KernelT &kernel, int &commit_calls, ErrorKind kind,
                    std::string_view message, const char *expr, Fn &&fn,
                    const char *file, int line)
{
    const auto before = kernel.snapshot();
    const int calls_before = commit_calls;
    auto result = fn();
    ExpectError(result, kind, message, expr, file, line);
    if (!(kernel.snapshot() == before))
    {
        Fail(file, line,
             std::string(expr) +
                 ": rejected operation changed the protocol state");
    }
    if (commit_calls != calls_before)
    {
        Fail(file, line,
             std::string(expr) + ": rejected operation invoked commit");
    }
    ExpectInvariants(kernel, file, line);
}

// Ready state for the straight asynchronous path on SingleLayout:
// attach(P1) -> bind(S1) -> submit(P1, g, h, J1).
struct ReadyAsync
{
    SessionGeneration generation;
    EntityHandle handle;
    JobTicket ticket;
};

[[nodiscard]] inline ReadyAsync PreparePending(Kernel &kernel)
{
    auto generation = kernel.attach(P1);
    if (!generation)
    {
        Fail(__FILE__, __LINE__,
             "PreparePending: attach failed: " + generation.error().message);
        throw TestAborted{};
    }
    auto bound = kernel.bind_handle(S1);
    if (!bound)
    {
        Fail(__FILE__, __LINE__,
             "PreparePending: bind_handle failed: " + bound.error().message);
        throw TestAborted{};
    }
    auto handle = kernel.handle_of(S1);
    if (!handle)
    {
        Fail(__FILE__, __LINE__,
             "PreparePending: handle_of failed: " + handle.error().message);
        throw TestAborted{};
    }
    if (!handle->has_value())
    {
        Fail(__FILE__, __LINE__,
             "PreparePending: handle_of returned no token after bind_handle");
        throw TestAborted{};
    }
    auto ticket = kernel.submit(P1, *generation, **handle, J1);
    if (!ticket)
    {
        Fail(__FILE__, __LINE__,
             "PreparePending: submit failed: " + ticket.error().message);
        throw TestAborted{};
    }
    return ReadyAsync{*generation, **handle, *ticket};
}

} // namespace protocol_test

#define PROTOCOL_TEST(name)                                                    \
    static void name();                                                        \
    static const ::protocol_test::Registrar name##_registrar{#name, &name};    \
    static void name()

#define PT_CHECK(cond)                                                         \
    do                                                                         \
    {                                                                          \
        if (!(cond))                                                           \
        {                                                                      \
            ::protocol_test::Fail(__FILE__, __LINE__, #cond);                  \
        }                                                                      \
    } while (false)

#define PT_REQUIRE(cond)                                                       \
    do                                                                         \
    {                                                                          \
        if (!(cond))                                                           \
        {                                                                      \
            ::protocol_test::Fail(__FILE__, __LINE__, #cond);                  \
            throw ::protocol_test::TestAborted{};                              \
        }                                                                      \
    } while (false)

// Expect a call to succeed. Works for Result<void> and value-returning
// Results; use PT_VALUE when the value is needed.
#define PT_OK(call)                                                            \
    do                                                                         \
    {                                                                          \
        auto pt_result_ = (call);                                              \
        if (!pt_result_)                                                       \
        {                                                                      \
            ::protocol_test::Fail(__FILE__, __LINE__,                          \
                                  std::string(#call) + " failed: " +           \
                                      pt_result_.error().message);             \
            throw ::protocol_test::TestAborted{};                              \
        }                                                                      \
    } while (false)

// Unwrap a value-returning Result or throw TestAborted after recording the
// failure.
#define PT_VALUE(call)                                                         \
    ::protocol_test::Unwrap((call), #call, __FILE__, __LINE__)

#define PT_ERROR(result, kind, message)                                        \
    ::protocol_test::ExpectError((result), (kind), (message), #result,         \
                                 __FILE__, __LINE__)

#define PT_INVARIANTS(kernel)                                                  \
    ::protocol_test::ExpectInvariants((kernel), __FILE__, __LINE__)

#define PT_REJECTED(kernel, commit_calls, kind, message, call)                 \
    ::protocol_test::ExpectRejected(                                           \
        (kernel), (commit_calls), (kind), (message), #call,                    \
        [&]() { return (call); }, __FILE__, __LINE__)
