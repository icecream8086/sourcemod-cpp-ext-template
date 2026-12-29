#include "workloads_protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>

#include <nanobench.h>

#include "template_ext/protocol.h"
#include "template_ext/protocol_types.h"

namespace p4bench
{
namespace
{

using template_ext::BasicProtocolKernel;
using template_ext::EntityGeneration;
using template_ext::EntityHandle;
using template_ext::EntitySlotId;
using template_ext::ErrorKind;
using template_ext::InPlaceProtocolKernel;
using template_ext::JobBinding;
using template_ext::JobId;
using template_ext::PluginId;
using template_ext::ProtocolConfig;
using template_ext::ProtocolLayout;
using template_ext::ProtocolOutcome;
using template_ext::ProtocolStatus;
using template_ext::ResourceSlotId;
using template_ext::Result;
using template_ext::SessionGeneration;
using template_ext::ToError;

#if defined(__clang__) || defined(__GNUC__)
#define P4_BENCH_NOINLINE __attribute__((noinline))
#else
#define P4_BENCH_NOINLINE
#endif

template <std::size_t N>
struct BenchState
{
    static_assert(N >= 8 && (N % 8U) == 0U, "BenchState size must be a positive multiple of 8");
    std::array<std::uint64_t, N / 8U> words{};
};

struct BenchOp
{
    std::uint64_t add = 0;
};

template <std::size_t N>
struct BenchCommit
{
    // noinline keeps the copy-commit semantics observable to the optimizer:
    // inlining would let it prove that only words[0] changes and elide the
    // full-State copy this workload is meant to measure.
    [[nodiscard]] P4_BENCH_NOINLINE BenchState<N>
    operator()(const BenchOp& op, const BenchState<N>& state) const noexcept
    {
        BenchState<N> next = state;
        next.words[0] += op.add;
        return next;
    }
};

// In-place domain for the kernel comparison. Apply is the exact result of the
// legacy BenchCommit (DomainSpec second condition); there is no Validate
// member, so validation is treated as always passing (the legacy commit is
// noexcept and never rejects, DomainSpec first condition). Only words[0] is
// touched in place; the full-State copy disappears.
template <std::size_t N>
struct BenchDomain
{
    void Apply(const BenchOp& op, BenchState<N>& state) const noexcept
    {
        state.words[0] += op.add;
    }
};

static_assert(template_ext::protocol_detail::ProtocolDomainApply<
              BenchDomain<64>, BenchOp, BenchState<64>>);
static_assert(!template_ext::protocol_detail::ProtocolDomainValidate<
              BenchDomain<64>, BenchOp, BenchState<64>>);

[[nodiscard]] ProtocolConfig MakeProtocolConfig()
{
    ProtocolConfig config{};
    config.allow_overlap = false;
    config.enable_direct_write = true;
    config.max_sess_gen = 1'000'000;
    config.max_slot_gen = 1'000'000;
    config.max_epoch = 1'000;
    config.max_ticket = 1'000'000;
    return config;
}

[[nodiscard]] ProtocolLayout MakeLargeLayout()
{
    ProtocolLayout layout;
    layout.plugins.push_back(PluginId::Valid(1));
    layout.resources.reserve(32);
    for (std::uint32_t id = 1; id <= 32; ++id)
    {
        layout.resources.push_back(ResourceSlotId::Valid(id));
    }
    layout.entity_slots.reserve(4096);
    for (std::uint32_t id = 1; id <= 4096; ++id)
    {
        layout.entity_slots.push_back(EntitySlotId::Valid(id));
    }
    layout.jobs.push_back(JobBinding{JobId::Valid(1), PluginId::Valid(1)});
    return layout;
}

enum class ProtocolMode
{
    Write,
    Commit,
    WriteReject,
};

[[nodiscard]] const char* ProtocolModeName(ProtocolMode mode) noexcept
{
    switch (mode)
    {
    case ProtocolMode::Write:
        return "write";
    case ProtocolMode::Commit:
        return "commit";
    case ProtocolMode::WriteReject:
        return "write_reject";
    }
    return "unknown";
}

template <std::size_t N>
[[nodiscard]] constexpr std::uint64_t FullBlock() noexcept
{
    if constexpr (N <= 1024U)
    {
        return 1024ULL;
    }
    else if constexpr (N <= 16384U)
    {
        return 128ULL;
    }
    else
    {
        return 16ULL;
    }
}

template <std::size_t N>
[[nodiscard]] constexpr std::uint64_t SmokeBlock() noexcept
{
    if constexpr (N <= 1024U)
    {
        return 8ULL;
    }
    else if constexpr (N <= 16384U)
    {
        return 2ULL;
    }
    else
    {
        return 1ULL;
    }
}

// Kernel adapter used by the shared protocol_write driver. Both kernels expose
// the same protocol semantics; only the return types (Result vs compact
// ProtocolOutcome) and the commit step differ.
template <typename Kernel> struct BenchKernelOps;

template <std::size_t N>
struct BenchKernelOps<BasicProtocolKernel<BenchState<N>, BenchOp, BenchCommit<N>>>
{
    using State = BenchState<N>;
    using KernelType = BasicProtocolKernel<State, BenchOp, BenchCommit<N>>;
    static constexpr bool kInPlace = false;
    static constexpr const char* kCommitPath = "copy-commit BasicProtocolKernel";

    [[nodiscard]] static Result<KernelType> Create()
    {
        return KernelType::Create(MakeProtocolConfig(), MakeLargeLayout(), State{},
                                  BenchCommit<N>{});
    }

    [[nodiscard]] static bool Attach(KernelType& kernel, PluginId plugin,
                                     std::optional<SessionGeneration>& generation)
    {
        const auto result = kernel.attach(plugin);
        if (!result)
        {
            return false;
        }
        generation = *result;
        return true;
    }

    [[nodiscard]] static bool Bind(KernelType& kernel, EntitySlotId slot,
                                   std::optional<EntityHandle>& handle)
    {
        if (!kernel.bind_handle(slot))
        {
            return false;
        }
        const auto result = kernel.handle_of(slot);
        if (!result || !*result)
        {
            return false;
        }
        handle = **result;
        return true;
    }

    [[nodiscard]] static bool DetachHandle(KernelType& kernel, EntitySlotId slot,
                                           EntityGeneration generation)
    {
        return kernel.detach_handle(slot, generation).has_value();
    }

    [[nodiscard]] static bool Write(KernelType& kernel, PluginId plugin,
                                    SessionGeneration generation, EntityHandle handle,
                                    const BenchOp& op)
    {
        return kernel.try_write(plugin, generation, handle, op).has_value();
    }

    [[nodiscard]] static bool CommitCycle(KernelType& kernel, PluginId plugin,
                                          SessionGeneration generation, EntityHandle handle,
                                          JobId job, const BenchOp& op)
    {
        const auto ticket = kernel.submit(plugin, generation, handle, job);
        if (!ticket)
        {
            return false;
        }
        if (!kernel.complete(job, *ticket, op))
        {
            return false;
        }
        return kernel.try_commit(plugin, generation, job).has_value();
    }

    // Returns true when the write was rejected; kind_ok reports whether the
    // legacy ErrorKind/message was the expected Conflict / invalid handle.
    [[nodiscard]] static bool RejectWrite(KernelType& kernel, PluginId plugin,
                                          SessionGeneration generation, EntityHandle handle,
                                          const BenchOp& op, bool& kind_ok)
    {
        const auto result = kernel.try_write(plugin, generation, handle, op);
        if (result.has_value())
        {
            kind_ok = false;
            return false;
        }
        kind_ok = result.error().kind == ErrorKind::Conflict &&
                  result.error().message == "protocol: handle is invalid";
        return true;
    }

    [[nodiscard]] static const char* HotStatusName() noexcept { return "Conflict"; }
};

template <std::size_t N>
struct BenchKernelOps<InPlaceProtocolKernel<BenchState<N>, BenchOp, BenchDomain<N>>>
{
    using State = BenchState<N>;
    using KernelType = InPlaceProtocolKernel<State, BenchOp, BenchDomain<N>>;
    static constexpr bool kInPlace = true;
    static constexpr const char* kCommitPath = "validate-apply InPlaceProtocolKernel";

    [[nodiscard]] static Result<KernelType> Create()
    {
        return KernelType::Create(MakeProtocolConfig(), MakeLargeLayout(), State{},
                                  BenchDomain<N>{});
    }

    [[nodiscard]] static bool Attach(KernelType& kernel, PluginId plugin,
                                     std::optional<SessionGeneration>& generation)
    {
        if (!kernel.attach(plugin).ok())
        {
            return false;
        }
        const auto active = kernel.active_session(plugin);
        if (!active || !active->has_value())
        {
            return false;
        }
        generation = **active;
        return true;
    }

    [[nodiscard]] static bool Bind(KernelType& kernel, EntitySlotId slot,
                                   std::optional<EntityHandle>& handle)
    {
        if (!kernel.bind_handle(slot).ok())
        {
            return false;
        }
        const auto result = kernel.handle_of(slot);
        if (!result || !*result)
        {
            return false;
        }
        handle = **result;
        return true;
    }

    [[nodiscard]] static bool DetachHandle(KernelType& kernel, EntitySlotId slot,
                                           EntityGeneration generation)
    {
        return kernel.detach_handle(slot, generation).ok();
    }

    [[nodiscard]] static bool Write(KernelType& kernel, PluginId plugin,
                                    SessionGeneration generation, EntityHandle handle,
                                    const BenchOp& op)
    {
        return kernel.try_write(plugin, generation, handle, op).ok();
    }

    [[nodiscard]] static bool CommitCycle(KernelType& kernel, PluginId plugin,
                                          SessionGeneration generation, EntityHandle handle,
                                          JobId job, const BenchOp& op)
    {
        if (!kernel.submit(plugin, generation, handle, job).ok())
        {
            return false;
        }
        const auto view = kernel.job(job);
        if (!view || !view->ticket.has_value())
        {
            return false;
        }
        if (!kernel.complete(job, *view->ticket, op).ok())
        {
            return false;
        }
        return kernel.try_commit(plugin, generation, job).ok();
    }

    [[nodiscard]] static bool RejectWrite(KernelType& kernel, PluginId plugin,
                                          SessionGeneration generation, EntityHandle handle,
                                          const BenchOp& op, bool& kind_ok)
    {
        const ProtocolOutcome outcome =
            kernel.try_write(plugin, generation, handle, op);
        if (outcome.ok())
        {
            kind_ok = false;
            return false;
        }
        // Cold formatting only after the timed block; the rejection path
        // itself returned the compact outcome without allocating.
        const template_ext::Error error = ToError(outcome);
        kind_ok = outcome.status == ProtocolStatus::InvalidHandle &&
                  error.kind == ErrorKind::Conflict &&
                  error.message == "protocol: handle is invalid";
        return true;
    }

    [[nodiscard]] static const char* HotStatusName() noexcept { return "InvalidHandle"; }
};

template <std::size_t N, typename Ops>
[[nodiscard]] ConfigResult RunProtocolConfig(const BenchContext& context, ProtocolMode mode,
                                             const char* config_prefix)
{
    using State = BenchState<N>;
    using Kernel = typename Ops::KernelType;

    ConfigResult result;
    result.workload = "protocol_write";
    const std::string base_id =
        "N" + std::to_string(N) + "_" + ProtocolModeName(mode);
    result.config_id =
        (config_prefix != nullptr && config_prefix[0] != '\0')
            ? std::string(config_prefix) + "_" + base_id
            : base_id;
    result.unit = mode == ProtocolMode::Commit ? "cycle" : "op";
    result.workload_id = static_cast<std::uint32_t>(WorkloadId::ProtocolWrite);
    result.seed = context.options.seed_base + result.workload_id;

    const std::uint64_t block =
        mode == ProtocolMode::WriteReject
            ? (context.options.smoke ? 8ULL : 1024ULL)
            : (context.options.smoke ? SmokeBlock<N>() : FullBlock<N>());
    const std::uint64_t warmup_blocks = context.options.smoke ? 1ULL : 3ULL;

    auto kernel_result = Ops::Create();
    if (!kernel_result)
    {
        result.validation_ok = false;
        result.validation_detail =
            "kernel Create failed: " + kernel_result.error().message;
        return result;
    }
    Kernel kernel = std::move(*kernel_result);

    const PluginId plugin = PluginId::Valid(1);
    const JobId job = JobId::Valid(1);
    const EntitySlotId slot = EntitySlotId::Valid(1);
    const BenchOp op{1};

    std::optional<SessionGeneration> session;
    if (!Ops::Attach(kernel, plugin, session))
    {
        result.validation_ok = false;
        result.validation_detail = "attach failed";
        return result;
    }
    std::optional<EntityHandle> handle;
    if (!Ops::Bind(kernel, slot, handle))
    {
        result.validation_ok = false;
        result.validation_detail = "bind_handle/handle_of failed";
        return result;
    }
    const SessionGeneration session_value = *session;
    const EntityHandle handle_value = *handle;

    if (mode == ProtocolMode::WriteReject)
    {
        if (!Ops::DetachHandle(kernel, slot, handle_value.generation))
        {
            result.validation_ok = false;
            result.validation_detail = "detach_handle failed";
            return result;
        }
    }

    auto body = [&]() {
        if (mode == ProtocolMode::Write || mode == ProtocolMode::WriteReject)
        {
            for (std::uint64_t index = 0; index < block; ++index)
            {
                (void)Ops::Write(kernel, plugin, session_value, handle_value, op);
            }
            return;
        }
        for (std::uint64_t index = 0; index < block; ++index)
        {
            (void)Ops::CommitCycle(kernel, plugin, session_value, handle_value, job, op);
        }
    };
    MeasureSamples(context, warmup_blocks, block, result, body);

    const std::uint64_t total_blocks =
        static_cast<std::uint64_t>(context.options.samples) + warmup_blocks;
    const std::uint64_t expected_commits =
        mode == ProtocolMode::WriteReject ? 0ULL : total_blocks * block;
    bool ok = true;
    std::string detail;
    if (kernel.memory().words[0] != expected_commits)
    {
        ok = false;
        detail += "state_words0=" + std::to_string(kernel.memory().words[0]) +
                  " expected=" + std::to_string(expected_commits) + "; ";
    }
    for (std::size_t word = 1; word < kernel.memory().words.size(); ++word)
    {
        if (kernel.memory().words[word] != 0)
        {
            ok = false;
            detail += "unexpected non-zero State word; ";
            break;
        }
    }
    // Both kernels must commit without allocating. On the rejection path the
    // legacy kernel formats a cold Error string (observed and reported), while the
    // in-place kernel must reject with zero allocations.
    if ((mode != ProtocolMode::WriteReject || Ops::kInPlace) &&
        (result.alloc_count_total != 0 || result.alloc_bytes_total != 0))
    {
        ok = false;
        detail += "nonzero allocation in timed region: " +
                  std::to_string(result.alloc_count_total) + "/" +
                  std::to_string(result.alloc_bytes_total) + "; ";
    }

    if (mode == ProtocolMode::WriteReject)
    {
        bool kind_ok = false;
        if (!Ops::RejectWrite(kernel, plugin, session_value, handle_value, op, kind_ok))
        {
            ok = false;
            detail += "stale-handle try_write unexpectedly succeeded; ";
        }
        else if (!kind_ok)
        {
            ok = false;
            detail += "stale-handle try_write returned unexpected error; ";
        }
        if (kernel.memory().words[0] != 0)
        {
            ok = false;
            detail += "reject path changed State; ";
        }
    }
    else if (mode == ProtocolMode::Write)
    {
        const auto validation_write =
            Ops::Write(kernel, plugin, session_value, handle_value, op);
        if (!validation_write)
        {
            ok = false;
            detail += "validation try_write failed; ";
        }
        if (kernel.memory().words[0] != expected_commits + 1)
        {
            ok = false;
            detail += "validation write did not update State; ";
        }
    }
    else
    {
        const auto validation_cycle =
            Ops::CommitCycle(kernel, plugin, session_value, handle_value, job, op);
        if (!validation_cycle)
        {
            ok = false;
            detail += "validation submit/complete/try_commit cycle failed; ";
        }
        if (kernel.memory().words[0] != expected_commits + 1)
        {
            ok = false;
            detail += "validation cycle did not update State; ";
        }
    }
    const auto invariants = kernel.check_invariants();
    if (!invariants)
    {
        ok = false;
        detail += "check_invariants failed: " + invariants.error().message + "; ";
    }
    if (ok)
    {
        detail = "state_words0=" + std::to_string(expected_commits) + " state_bytes=" +
                 std::to_string(N) + " invariants=ok";
        if (mode == ProtocolMode::WriteReject)
        {
            if (Ops::kInPlace)
            {
                detail += " stale_handle_rejected=" +
                          std::string(Ops::HotStatusName()) +
                          " reject_alloc_observed=" +
                          std::to_string(result.alloc_count_total) + "/" +
                          std::to_string(result.alloc_bytes_total) + " alloc=0";
            }
            else
            {
                // The copy-commit BasicProtocolKernel formats a cold Error string on
                // the rejection path; it is measured and reported, not hidden.
                detail += " stale_handle_rejected=Conflict reject_alloc_observed=" +
                          std::to_string(result.alloc_count_total) + "/" +
                          std::to_string(result.alloc_bytes_total);
            }
        }
        else
        {
            detail += " alloc=0";
        }
    }
    result.validation_ok = ok;
    result.validation_detail = detail;

    std::string params = "{\"state_bytes\":";
    params += std::to_string(N);
    params += ",\"mode\":\"";
    params += ProtocolModeName(mode);
    params += "\",\"block_ops\":";
    params += std::to_string(block);
    params += ",\"warmup_ops\":";
    params += std::to_string(warmup_blocks * block);
    params += ",\"samples\":";
    params += std::to_string(context.options.samples);
    params += ",\"seed\":";
    params += std::to_string(result.seed);
    params += ",\"op_add\":1,\"layout\":{\"plugins\":1,\"resources\":32,"
              "\"entity_slots\":4096,\"jobs\":1},\"enable_direct_write\":true,"
              "\"commit_path\":\"";
    params += Ops::kCommitPath;
    params += "\"}";
    result.params_json = params;

    const std::uint64_t copy_bytes_per_unit =
        (mode == ProtocolMode::WriteReject || Ops::kInPlace)
            ? 0ULL
            : 2ULL * static_cast<std::uint64_t>(N);
    result.working_set_bytes =
        (Ops::kInPlace ? 1ULL : 2ULL) * static_cast<std::uint64_t>(N);
    result.stream_bytes_per_unit = copy_bytes_per_unit;
    result.extra_metrics.emplace_back("state_bytes", std::to_string(N));
    result.extra_metrics.emplace_back("copy_bytes_per_unit_estimate",
                                      std::to_string(copy_bytes_per_unit));
    result.extra_metrics.emplace_back(
        "copy_bytes_formula",
        Ops::kInPlace
            ? "\"0 * sizeof(State): in-place Apply touches words[0] in place (no full-State copy); harness estimate, not a hardware counter\""
            : "\"2 * sizeof(State): 1 copy in Commit functor + 1 assignment into mem_ (copy-commit); harness estimate, not a hardware counter\"");
    result.extra_metrics.emplace_back("validation_expected_commits",
                                      std::to_string(expected_commits));
    if (mode == ProtocolMode::WriteReject)
    {
        result.note =
            Ops::kInPlace
                ? "Stale-handle rejection path on InPlaceProtocolKernel: protocol gate fails before "
                  "Validate/Apply and returns a compact ProtocolOutcome with zero allocations."
                : "Stale-handle rejection path; guards fail before Commit/State copy. "
                  "Cold Error message formatting in the copy-commit BasicProtocolKernel "
                  "allocates a std::string on rejection; observed allocations are reported, "
                  "not asserted to zero.";
    }
    else
    {
        result.note =
            Ops::kInPlace
                ? "InPlaceProtocolKernel Validate->Apply (no Validate member: always "
                  "accept): in-place Apply touches words[0] without copying the State."
                : "BasicProtocolKernel copy-commit baseline; use --protocol-kernel inplace "
                  "to compare InPlaceProtocolKernel.";
    }
    return result;
}

template <std::size_t N>
struct LegacyBenchOps
    : BenchKernelOps<BasicProtocolKernel<BenchState<N>, BenchOp, BenchCommit<N>>>
{
};

template <std::size_t N>
struct InPlaceBenchOps
    : BenchKernelOps<InPlaceProtocolKernel<BenchState<N>, BenchOp, BenchDomain<N>>>
{
};

template <template <std::size_t> class Ops>
void RunProtocolMatrix(const BenchContext& context, const char* config_prefix,
                       std::vector<ConfigResult>& results)
{
    results.push_back(RunProtocolConfig<8, Ops<8>>(context, ProtocolMode::Write, config_prefix));
    results.push_back(RunProtocolConfig<8, Ops<8>>(context, ProtocolMode::Commit, config_prefix));
    results.push_back(RunProtocolConfig<64, Ops<64>>(context, ProtocolMode::Write, config_prefix));
    results.push_back(RunProtocolConfig<64, Ops<64>>(context, ProtocolMode::Commit, config_prefix));
    results.push_back(RunProtocolConfig<256, Ops<256>>(context, ProtocolMode::Write, config_prefix));
    results.push_back(RunProtocolConfig<256, Ops<256>>(context, ProtocolMode::Commit, config_prefix));
    results.push_back(
        RunProtocolConfig<1024, Ops<1024>>(context, ProtocolMode::Write, config_prefix));
    results.push_back(
        RunProtocolConfig<1024, Ops<1024>>(context, ProtocolMode::Commit, config_prefix));
    results.push_back(
        RunProtocolConfig<16384, Ops<16384>>(context, ProtocolMode::Write, config_prefix));
    results.push_back(
        RunProtocolConfig<16384, Ops<16384>>(context, ProtocolMode::Commit, config_prefix));
    results.push_back(
        RunProtocolConfig<131072, Ops<131072>>(context, ProtocolMode::Write, config_prefix));
    results.push_back(
        RunProtocolConfig<131072, Ops<131072>>(context, ProtocolMode::Commit, config_prefix));
    results.push_back(RunProtocolConfig<131072, Ops<131072>>(
        context, ProtocolMode::WriteReject, config_prefix));
}

} // namespace

void RunProtocolWorkloads(const BenchContext& context, std::vector<ConfigResult>& results)
{
    const std::string& kernel = context.options.protocol_kernel;
    if (kernel == "inplace")
    {
        RunProtocolMatrix<InPlaceBenchOps>(context, "inplace", results);
        return;
    }
    if (kernel == "both")
    {
        RunProtocolMatrix<LegacyBenchOps>(context, "legacy", results);
        RunProtocolMatrix<InPlaceBenchOps>(context, "inplace", results);
        return;
    }
    // Default: legacy matrix and config ids.
    RunProtocolMatrix<LegacyBenchOps>(context, "", results);
}

void RunNanobenchProtocolCrosscheck()
{
    using State = BenchState<64>;
    auto kernel_result = template_ext::MakeProtocolKernel<State, BenchOp>(
        MakeProtocolConfig(), MakeLargeLayout(), State{}, BenchCommit<64>{});
    if (!kernel_result)
    {
        std::printf("nanobench.protocol=create_failed:%s\n", kernel_result.error().message.c_str());
        return;
    }
    auto kernel = std::move(*kernel_result);
    const PluginId plugin = PluginId::Valid(1);
    const EntitySlotId slot = EntitySlotId::Valid(1);
    const auto session_result = kernel.attach(plugin);
    const auto bind_result = kernel.bind_handle(slot);
    const auto handle_result = kernel.handle_of(slot);
    if (!session_result || !bind_result || !handle_result || !*handle_result)
    {
        std::printf("nanobench.protocol=setup_failed\n");
        return;
    }
    const SessionGeneration session = *session_result;
    const EntityHandle handle = **handle_result;
    const BenchOp op{1};

    ankerl::nanobench::Bench bench;
    bench.title("protocol copy-commit nanobench cross-check")
        .unit("op")
        .warmup(2)
        .minEpochIterations(32)
        .epochs(5);
    bench.run("protocol_write_N64_write", [&] {
        (void)kernel.try_write(plugin, session, handle, op);
    });
    for (const auto& bench_result : bench.results())
    {
        // nanobench Measure::elapsed is in seconds internally; report ns/unit.
        std::printf("nanobench.protocol name=%s unit=%s median_ns=%.6f mdape_pct=%.3f\n",
                    bench_result.config().mBenchmarkName.c_str(),
                    bench_result.config().mUnit.c_str(),
                    bench_result.median(ankerl::nanobench::Result::Measure::elapsed) * 1e9,
                    bench_result.medianAbsolutePercentError(
                        ankerl::nanobench::Result::Measure::elapsed) *
                        100.0);
    }
    const auto invariants = kernel.check_invariants();
    std::printf("nanobench.protocol invariants=%s\n",
                invariants ? "ok" : invariants.error().message.c_str());
}

void RunNanobenchProtocolInPlaceCrosscheck()
{
    using State = BenchState<64>;
    using Kernel = InPlaceProtocolKernel<State, BenchOp, BenchDomain<64>>;
    auto kernel_result = Kernel::Create(MakeProtocolConfig(), MakeLargeLayout(), State{},
                                       BenchDomain<64>{});
    if (!kernel_result)
    {
        std::printf("nanobench.protocol_inplace=create_failed:%s\n",
                    kernel_result.error().message.c_str());
        return;
    }
    auto kernel = std::move(*kernel_result);
    const PluginId plugin = PluginId::Valid(1);
    const EntitySlotId slot = EntitySlotId::Valid(1);
    const auto session_result = kernel.attach(plugin);
    const auto bind_result = kernel.bind_handle(slot);
    const auto handle_result = kernel.handle_of(slot);
    const auto active_result = kernel.active_session(plugin);
    if (!session_result.ok() || !bind_result.ok() || !handle_result || !*handle_result ||
        !active_result || !active_result->has_value())
    {
        std::printf("nanobench.protocol_inplace=setup_failed\n");
        return;
    }
    const SessionGeneration session = **active_result;
    const EntityHandle handle = **handle_result;
    const BenchOp op{1};

    ankerl::nanobench::Bench bench;
    bench.title("protocol in-place nanobench cross-check")
        .unit("op")
        .warmup(2)
        .minEpochIterations(32)
        .epochs(5);
    bench.run("protocol_write_N64_write_inplace", [&] {
        (void)kernel.try_write(plugin, session, handle, op);
    });
    for (const auto& bench_result : bench.results())
    {
        std::printf("nanobench.protocol_inplace name=%s unit=%s median_ns=%.6f mdape_pct=%.3f\n",
                    bench_result.config().mBenchmarkName.c_str(),
                    bench_result.config().mUnit.c_str(),
                    bench_result.median(ankerl::nanobench::Result::Measure::elapsed) * 1e9,
                    bench_result.medianAbsolutePercentError(
                        ankerl::nanobench::Result::Measure::elapsed) *
                        100.0);
    }
    const auto invariants = kernel.check_invariants();
    std::printf("nanobench.protocol_inplace invariants=%s\n",
                invariants ? "ok" : invariants.error().message.c_str());
}

} // namespace p4bench
