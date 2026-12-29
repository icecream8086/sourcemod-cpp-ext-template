#include "workloads_ingress.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <nanobench.h>

#include "fake_provider.h"
#include "ingress/provider.h"
#include "template_ext/engine_ingress.h"

namespace p4bench
{
namespace
{

using template_ext::EngineIngress;
using template_ext::EventKind;
using template_ext::HookPointId;
using template_ext::HookToken;
using template_ext::IngressCapability;
using template_ext::IngressDecision;
using template_ext::IngressEvent;
using template_ext::IngressHandler;
using template_ext::IngressInstallLease;
using template_ext::IngressInstallRequest;
using template_ext::IngressMode;
using template_ext::IngressRuntime;
using template_ext::IngressSubscription;
using template_ext::IngressVerdict;
using template_ext::SessionGeneration;
using template_ext::ingress_detail::IngressRuntimeDependencies;
using template_ext::ingress_detail::MakeIngressRuntime;
using template_ext::test::FakeIngressProvider;
using template_ext::test::FakeProviderState;

constexpr std::uint32_t kBenchEventKind = 101;

enum class DispatchVariant : std::uint8_t
{
    AllIgnore = 0,
    TailOverride = 1,
    HeadSupercede = 2,
    Mixed = 3,
};

[[nodiscard]] const char* VariantName(DispatchVariant variant) noexcept
{
    switch (variant)
    {
    case DispatchVariant::AllIgnore:
        return "all_ignore";
    case DispatchVariant::TailOverride:
        return "tail_override";
    case DispatchVariant::HeadSupercede:
        return "head_supercede";
    case DispatchVariant::Mixed:
        return "mixed";
    }
    return "unknown";
}

class BenchIngressHandler final : public IngressHandler
{
public:
    BenchIngressHandler(std::uint32_t index, std::uint32_t handlers, DispatchVariant variant,
                        bool read_arg) noexcept
        : index_(index), handlers_(handlers), variant_(variant), read_arg_(read_arg)
    {
    }

    IngressVerdict OnEvent(const IngressEvent& event) override
    {
        ++calls_;
        if (read_arg_)
        {
            sink_ += event.args[0];
        }
        switch (variant_)
        {
        case DispatchVariant::AllIgnore:
            return IngressVerdict{IngressDecision::Ignore, 0};
        case DispatchVariant::TailOverride:
            if (handlers_ > 0 && index_ == handlers_ - 1)
            {
                return IngressVerdict{IngressDecision::Override, 0x55ULL};
            }
            return IngressVerdict{IngressDecision::Ignore, 0};
        case DispatchVariant::HeadSupercede:
            if (index_ == 0)
            {
                return IngressVerdict{IngressDecision::Supercede, 0x77ULL};
            }
            return IngressVerdict{IngressDecision::Ignore, 0};
        case DispatchVariant::Mixed:
            if ((index_ % 7U) == 6U)
            {
                return IngressVerdict{IngressDecision::Override,
                                      static_cast<std::uint64_t>(index_)};
            }
            return IngressVerdict{IngressDecision::Ignore, 0};
        }
        return IngressVerdict{IngressDecision::Ignore, 0};
    }

    [[nodiscard]] std::uint64_t calls() const noexcept { return calls_; }
    [[nodiscard]] std::uint64_t sink() const noexcept { return sink_; }

private:
    std::uint32_t index_ = 0;
    std::uint32_t handlers_ = 0;
    DispatchVariant variant_ = DispatchVariant::AllIgnore;
    bool read_arg_ = false;
    std::uint64_t calls_ = 0;
    std::uint64_t sink_ = 0;
};

struct IngressFixture
{
    std::shared_ptr<FakeProviderState> state;
    std::vector<std::unique_ptr<BenchIngressHandler>> handlers;
    FakeIngressProvider* provider = nullptr;
    std::unique_ptr<IngressRuntime> runtime;
    std::optional<IngressInstallLease> install_lease;
    std::vector<IngressSubscription> subscriptions;
    std::optional<HookToken> token;
    std::optional<IngressCapability> capability;

    ~IngressFixture()
    {
        // Leases first, then runtime, then handlers/state (reverse of setup).
        subscriptions.clear();
        install_lease.reset();
        runtime.reset();
        handlers.clear();
    }

    [[nodiscard]] std::uint64_t TotalHandlerCalls() const noexcept
    {
        std::uint64_t total = 0;
        for (const auto& handler : handlers)
        {
            total += handler->calls();
        }
        return total;
    }
};

[[nodiscard]] bool CreateIngressFixture(std::uint32_t handler_count, DispatchVariant variant,
                                        IngressMode mode, bool synchronous, bool read_arg,
                                        std::unique_ptr<IngressFixture>& fixture,
                                        std::string& error)
{
    fixture = std::make_unique<IngressFixture>();
    fixture->capability.emplace(IngressCapability{EventKind::Valid(kBenchEventKind), mode,
                                                  synchronous});
    fixture->state = std::make_shared<FakeProviderState>();
    fixture->state->status = template_ext::IngressStatus{true, true, "bench fake provider ready"};
    fixture->state->capabilities = {*fixture->capability};
    auto provider = std::make_unique<FakeIngressProvider>(fixture->state);
    fixture->provider = provider.get();
    IngressRuntimeDependencies dependencies;
    dependencies.config.queue_capacity = 64;
    dependencies.providers.push_back(std::move(provider));
    fixture->runtime = MakeIngressRuntime(std::move(dependencies));

    fixture->handlers.reserve(handler_count);
    for (std::uint32_t index = 0; index < handler_count; ++index)
    {
        fixture->handlers.push_back(std::make_unique<BenchIngressHandler>(
            index, handler_count, variant, read_arg));
    }

    const IngressCapability capability = *fixture->capability;
    IngressInstallRequest request{HookPointId::Valid(1), SessionGeneration::Valid(1),
                                  std::span<const IngressCapability>(&capability, 1), nullptr};
    auto install = fixture->runtime->Install(request);
    if (!install)
    {
        error = "Install failed: " + install.error().message;
        return false;
    }
    fixture->install_lease.emplace(std::move(*install));
    const std::optional<HookToken> token = fixture->install_lease->Token();
    if (!token)
    {
        error = "install lease has no token";
        return false;
    }
    fixture->token = *token;
    fixture->subscriptions.reserve(handler_count);
    for (auto& handler : fixture->handlers)
    {
        auto subscription =
            fixture->runtime->Subscribe(*token, *fixture->capability, handler.get());
        if (!subscription)
        {
            error = "Subscribe failed: " + subscription.error().message;
            return false;
        }
        fixture->subscriptions.push_back(std::move(*subscription));
    }
    if (fixture->runtime->SubscriberCount(HookPointId::Valid(1)) != handler_count)
    {
        error = "SubscriberCount mismatch after setup";
        return false;
    }
    return true;
}

[[nodiscard]] IngressEvent MakeBenchEvent(const HookToken& token, IngressMode mode)
{
    IngressEvent event{token, EventKind::Valid(kBenchEventKind), mode};
    event.arg_count = 2;
    event.args = {0x1111ULL, 0x2222ULL, 0ULL, 0ULL};
    event.data_size = 0;
    return event;
}

[[nodiscard]] std::uint32_t CallsPerEvent(DispatchVariant variant, std::uint32_t handlers) noexcept
{
    if (handlers == 0)
    {
        return 0;
    }
    if (variant == DispatchVariant::HeadSupercede)
    {
        return 1;
    }
    return handlers;
}

[[nodiscard]] IngressVerdict ExpectedVerdict(DispatchVariant variant,
                                             std::uint32_t handlers) noexcept
{
    if (handlers == 0)
    {
        return IngressVerdict{IngressDecision::Ignore, 0};
    }
    switch (variant)
    {
    case DispatchVariant::AllIgnore:
        return IngressVerdict{IngressDecision::Ignore, 0};
    case DispatchVariant::TailOverride:
        return IngressVerdict{IngressDecision::Override, 0x55ULL};
    case DispatchVariant::HeadSupercede:
        return IngressVerdict{IngressDecision::Supercede, 0x77ULL};
    case DispatchVariant::Mixed:
    {
        std::uint64_t result = 0;
        bool overridden = false;
        for (std::uint32_t index = 0; index < handlers; ++index)
        {
            if ((index % 7U) == 6U)
            {
                overridden = true;
                result = static_cast<std::uint64_t>(index);
            }
        }
        return overridden ? IngressVerdict{IngressDecision::Override, result}
                          : IngressVerdict{IngressDecision::Ignore, 0};
    }
    }
    return IngressVerdict{IngressDecision::Ignore, 0};
}

[[nodiscard]] std::string VariantParams(std::uint32_t handlers, DispatchVariant variant,
                                        const char* mode_name, bool increment_sequence,
                                        bool provider_shape, std::uint64_t warmup_events,
                                        std::uint64_t block_events, int samples,
                                        std::uint64_t seed)
{
    std::string out = "{\"H\":";
    out += std::to_string(handlers);
    out += ",\"variant\":\"";
    out += VariantName(variant);
    out += "\",\"mode\":\"";
    out += mode_name;
    out += "\",\"increment_sequence\":";
    out += increment_sequence ? "true" : "false";
    out += ",\"provider_shape\":";
    out += provider_shape ? "true" : "false";
    out += ",\"channel\":\"fake_provider_private_seam\"";
    out += ",\"event_kind\":";
    out += std::to_string(kBenchEventKind);
    out += ",\"warmup_events\":";
    out += std::to_string(warmup_events);
    out += ",\"block_events\":";
    out += std::to_string(block_events);
    out += ",\"samples\":";
    out += std::to_string(samples);
    out += ",\"seed\":";
    out += std::to_string(seed);
    out += '}';
    return out;
}

[[nodiscard]] ConfigResult RunInterceptConfig(const BenchContext& context, WorkloadId workload_id,
                                              const char* workload_name, const char* config_id,
                                              std::uint32_t handlers, DispatchVariant variant,
                                              bool increment_sequence, bool provider_shape)
{
    ConfigResult result;
    result.workload = workload_name;
    result.config_id = config_id;
    result.unit = "event";
    result.workload_id = static_cast<std::uint32_t>(workload_id);
    result.seed = context.options.seed_base + result.workload_id;

    const std::uint64_t block = context.options.smoke ? 64ULL : 1024ULL;
    const std::uint64_t warmup_blocks = context.options.smoke ? 1ULL : 4ULL;

    std::unique_ptr<IngressFixture> fixture;
    std::string error;
    if (!CreateIngressFixture(handlers, variant, IngressMode::Intercept, true, handlers > 0,
                              fixture, error))
    {
        result.validation_ok = false;
        result.validation_detail = "fixture setup failed: " + error;
        return result;
    }
    const HookToken token = *fixture->token;
    IngressEvent event = MakeBenchEvent(token, IngressMode::Intercept);
    event.sequence = 0;

    auto body = [&]() {
        for (std::uint64_t index = 0; index < block; ++index)
        {
            if (increment_sequence)
            {
                ++event.sequence;
            }
            if (provider_shape)
            {
                (void)fixture->provider->Emit(event);
            }
            else
            {
                (void)fixture->runtime->EmitEvent(event);
            }
        }
    };
    MeasureSamples(context, warmup_blocks, block, result, body);

    const std::uint64_t total_ticks =
        static_cast<std::uint64_t>(context.options.samples) + warmup_blocks;
    const std::uint64_t expected_calls_per_event = CallsPerEvent(variant, handlers);
    const std::uint64_t expected_calls = total_ticks * block * expected_calls_per_event;
    const std::uint64_t measured_calls = fixture->TotalHandlerCalls();
    bool ok = true;
    std::string detail;
    if (measured_calls != expected_calls)
    {
        ok = false;
        detail += "handler_calls_measured=" + std::to_string(measured_calls) +
                  " expected=" + std::to_string(expected_calls) + "; ";
    }
    if (fixture->runtime->QueueDepth() != 0 ||
        fixture->runtime->SubscriberCount(HookPointId::Valid(1)) != handlers)
    {
        ok = false;
        detail += "fixture state changed during timing; ";
    }
    if (result.alloc_count_total != 0 || result.alloc_bytes_total != 0)
    {
        ok = false;
        detail += "nonzero allocation in timed region: " +
                  std::to_string(result.alloc_count_total) + "/" +
                  std::to_string(result.alloc_bytes_total) + "; ";
    }

    if (increment_sequence)
    {
        ++event.sequence;
    }
    const auto verdict_result = fixture->runtime->EmitEvent(event);
    const IngressVerdict expected_verdict = ExpectedVerdict(variant, handlers);
    if (!verdict_result)
    {
        ok = false;
        detail += "validation EmitEvent failed: " + verdict_result.error().message + "; ";
    }
    else if (*verdict_result != expected_verdict)
    {
        ok = false;
        detail += "validation verdict mismatch; ";
    }
    if (fixture->TotalHandlerCalls() != measured_calls + expected_calls_per_event)
    {
        ok = false;
        detail += "validation handler-call delta mismatch; ";
    }
    if (ok)
    {
        detail = "verdict(decision=" +
                 std::to_string(static_cast<int>(expected_verdict.decision)) +
                 ",result=" + std::to_string(expected_verdict.result) +
                 ") handler_calls=" + std::to_string(measured_calls) +
                 " alloc=0";
    }
    result.validation_ok = ok;
    result.validation_detail = detail;

    result.params_json = VariantParams(handlers, variant, "intercept", increment_sequence,
                                       provider_shape, warmup_blocks * block, block,
                                       context.options.samples, result.seed);
    result.working_set_bytes = sizeof(IngressEvent);
    result.stream_bytes_per_unit = sizeof(IngressEvent);
    result.extra_metrics.emplace_back("event_bytes", std::to_string(sizeof(IngressEvent)));
    result.extra_metrics.emplace_back("handler_count", std::to_string(handlers));
    result.extra_metrics.emplace_back("expected_handler_calls_per_event",
                                      std::to_string(expected_calls_per_event));
    result.extra_metrics.emplace_back("working_set_formula",
                                      "\"sizeof(IngressEvent) envelope; runtime metadata excluded\"");
    result.note = "Fake provider via private ingress seam; public EngineIngress contract.";
    return result;
}

[[nodiscard]] ConfigResult RunObserveConfig(const BenchContext& context, std::uint32_t handlers,
                                            bool deferred)
{
    ConfigResult result;
    result.workload = "observe_event";
    result.config_id =
        "H" + std::to_string(handlers) + (deferred ? "_deferred_cap64" : "_inline");
    result.unit = "event";
    result.workload_id = static_cast<std::uint32_t>(WorkloadId::ObserveEvent);
    result.seed = context.options.seed_base + result.workload_id;

    const std::uint64_t block = context.options.smoke ? 64ULL : 1024ULL;
    const std::uint64_t warmup_blocks = context.options.smoke ? 1ULL : 4ULL;
    const std::uint64_t drain_batch = 64ULL;

    std::unique_ptr<IngressFixture> fixture;
    std::string error;
    if (!CreateIngressFixture(handlers, DispatchVariant::AllIgnore, IngressMode::Observe,
                              !deferred, true, fixture, error))
    {
        result.validation_ok = false;
        result.validation_detail = "fixture setup failed: " + error;
        return result;
    }
    const HookToken token = *fixture->token;
    IngressEvent event = MakeBenchEvent(token, IngressMode::Observe);
    event.sequence = 0;

    auto body = [&]() {
        if (!deferred)
        {
            for (std::uint64_t index = 0; index < block; ++index)
            {
                ++event.sequence;
                (void)fixture->runtime->EmitEvent(event);
            }
            return;
        }
        const std::uint64_t rounds = block / drain_batch;
        for (std::uint64_t round = 0; round < rounds; ++round)
        {
            for (std::uint64_t index = 0; index < drain_batch; ++index)
            {
                ++event.sequence;
                (void)fixture->runtime->PostEvent(event);
            }
            (void)fixture->runtime->DrainSafePoint(static_cast<std::size_t>(drain_batch));
        }
    };
    MeasureSamples(context, warmup_blocks, block, result, body);

    const std::uint64_t total_ticks =
        static_cast<std::uint64_t>(context.options.samples) + warmup_blocks;
    const std::uint64_t expected_calls = total_ticks * block * handlers;
    const std::uint64_t measured_calls = fixture->TotalHandlerCalls();
    bool ok = true;
    std::string detail;
    if (measured_calls != expected_calls)
    {
        ok = false;
        detail += "handler_calls_measured=" + std::to_string(measured_calls) +
                  " expected=" + std::to_string(expected_calls) + "; ";
    }
    if (fixture->runtime->QueueDepth() != 0 ||
        fixture->runtime->SubscriberCount(HookPointId::Valid(1)) != handlers)
    {
        ok = false;
        detail += "fixture state changed during timing; ";
    }
    if (result.alloc_count_total != 0 || result.alloc_bytes_total != 0)
    {
        ok = false;
        detail += "nonzero allocation in timed region: " +
                  std::to_string(result.alloc_count_total) + "/" +
                  std::to_string(result.alloc_bytes_total) + "; ";
    }

    ++event.sequence;
    if (!deferred)
    {
        const auto verdict = fixture->runtime->EmitEvent(event);
        if (!verdict)
        {
            ok = false;
            detail += "validation EmitEvent failed: " + verdict.error().message + "; ";
        }
        else if (verdict->decision != IngressDecision::Ignore || verdict->result != 0)
        {
            ok = false;
            detail += "inline Observe verdict must be Ignore/0; ";
        }
    }
    else
    {
        const auto posted = fixture->runtime->PostEvent(event);
        if (!posted)
        {
            ok = false;
            detail += "validation PostEvent failed: " + posted.error().message + "; ";
        }
        const auto drain = fixture->runtime->DrainSafePoint(static_cast<std::size_t>(drain_batch));
        if (!drain)
        {
            ok = false;
            detail += "validation DrainSafePoint failed: " + drain.error().message + "; ";
        }
        else if (drain->processed != 1 || drain->dispatched != 1 ||
                 drain->dropped_stale != 0 || drain->dropped_invalid != 0 ||
                 drain->handler_failures != 0)
        {
            ok = false;
            detail += "validation DrainSafePoint report mismatch; ";
        }
        if (fixture->runtime->QueueDepth() != 0)
        {
            ok = false;
            detail += "queue not empty after validation drain; ";
        }
    }
    if (fixture->TotalHandlerCalls() != measured_calls + handlers)
    {
        ok = false;
        detail += "validation handler-call delta mismatch; ";
    }
    if (ok)
    {
        detail = "observe " + std::string(deferred ? "deferred(cap=64,drain=64)" : "inline") +
                 " handler_calls=" + std::to_string(measured_calls) +
                 " drain_report=(processed=1,dispatched=1,dropped=0) alloc=0";
    }
    result.validation_ok = ok;
    result.validation_detail = detail;

    std::string params = "{\"H\":";
    params += std::to_string(handlers);
    params += ",\"mode\":\"";
    params += deferred ? "deferred" : "inline";
    params += "\",\"synchronous\":";
    params += deferred ? "false" : "true";
    params += ",\"queue_capacity\":";
    params += deferred ? "64" : "0";
    params += ",\"drain_batch\":";
    params += deferred ? "64" : "0";
    params += ",\"event_kind\":";
    params += std::to_string(kBenchEventKind);
    params += ",\"warmup_events\":";
    params += std::to_string(warmup_blocks * block);
    params += ",\"block_events\":";
    params += std::to_string(block);
    params += ",\"samples\":";
    params += std::to_string(context.options.samples);
    params += ",\"seed\":";
    params += std::to_string(result.seed);
    params += ",\"batch_observe\":\"not_applicable_no_batch_api\"}";
    result.params_json = params;

    if (deferred)
    {
        result.working_set_bytes = 64ULL * sizeof(IngressEvent);
        result.stream_bytes_per_unit = 2ULL * sizeof(IngressEvent);
        result.extra_metrics.emplace_back("queue_bytes", std::to_string(64ULL * sizeof(IngressEvent)));
    }
    else
    {
        result.working_set_bytes = sizeof(IngressEvent);
        result.stream_bytes_per_unit = sizeof(IngressEvent);
    }
    result.extra_metrics.emplace_back("event_bytes", std::to_string(sizeof(IngressEvent)));
    result.extra_metrics.emplace_back("handler_count", std::to_string(handlers));
    result.extra_metrics.emplace_back("working_set_formula",
                                      deferred
                                          ? "\"64 * sizeof(IngressEvent) bounded FIFO queue + envelope\""
                                          : "\"sizeof(IngressEvent) envelope; runtime metadata excluded\"");
    result.note = "observe_batch is not implemented (no batch API; not simulated).";
    return result;
}

} // namespace

void RunIngressWorkloads(const BenchContext& context, const std::string& workload,
                         std::vector<ConfigResult>& results)
{
    if (workload == "intercept_single")
    {
        results.push_back(RunInterceptConfig(context, WorkloadId::InterceptSingle,
                                             "intercept_single", "h1_inc_emit", 1,
                                             DispatchVariant::AllIgnore, true, false));
        results.push_back(RunInterceptConfig(context, WorkloadId::InterceptSingle,
                                             "intercept_single", "h1_emit_only", 1,
                                             DispatchVariant::AllIgnore, false, false));
        results.push_back(RunInterceptConfig(context, WorkloadId::InterceptSingle,
                                             "intercept_single", "h0_inc_emit", 0,
                                             DispatchVariant::AllIgnore, true, false));
        results.push_back(RunInterceptConfig(context, WorkloadId::InterceptSingle,
                                             "intercept_single", "h0_emit_only", 0,
                                             DispatchVariant::AllIgnore, false, false));
        results.push_back(RunInterceptConfig(context, WorkloadId::InterceptSingle,
                                             "intercept_single", "h1_provider_shape_inc_emit", 1,
                                             DispatchVariant::AllIgnore, true, true));
        return;
    }
    if (workload == "intercept_multi")
    {
        static constexpr std::uint32_t kHandlers[] = {1, 8, 32};
        static constexpr DispatchVariant kVariants[] = {
            DispatchVariant::AllIgnore, DispatchVariant::TailOverride,
            DispatchVariant::HeadSupercede, DispatchVariant::Mixed};
        for (const std::uint32_t handlers : kHandlers)
        {
            for (const DispatchVariant variant : kVariants)
            {
                const std::string config_id =
                    "H" + std::to_string(handlers) + "_" + VariantName(variant);
                results.push_back(RunInterceptConfig(
                    context, WorkloadId::InterceptMulti, "intercept_multi", config_id.c_str(),
                    handlers, variant, true, false));
            }
        }
        return;
    }
    if (workload == "observe_event")
    {
        static constexpr std::uint32_t kHandlers[] = {1, 8, 32};
        for (const std::uint32_t handlers : kHandlers)
        {
            results.push_back(RunObserveConfig(context, handlers, false));
            results.push_back(RunObserveConfig(context, handlers, true));
        }
    }
}

void RunNanobenchIngressCrosscheck()
{
    std::unique_ptr<IngressFixture> fixture;
    std::string error;
    if (!CreateIngressFixture(1, DispatchVariant::AllIgnore, IngressMode::Intercept, true, false,
                              fixture, error))
    {
        std::printf("nanobench.ingress=setup_failed:%s\n", error.c_str());
        return;
    }
    const HookToken token = *fixture->token;
    IngressEvent event = MakeBenchEvent(token, IngressMode::Intercept);
    event.sequence = 0;

    ankerl::nanobench::Bench bench;
    bench.title("ingress nanobench cross-check")
        .unit("event")
        .warmup(2)
        .minEpochIterations(32)
        .epochs(5);
    bench.run("intercept_single_h1_inc_emit", [&] {
        ++event.sequence;
        (void)fixture->runtime->EmitEvent(event);
    });
    for (const auto& bench_result : bench.results())
    {
        // nanobench Measure::elapsed is in seconds internally; report ns/unit.
        std::printf("nanobench.ingress name=%s unit=%s median_ns=%.6f mdape_pct=%.3f\n",
                    bench_result.config().mBenchmarkName.c_str(),
                    bench_result.config().mUnit.c_str(),
                    bench_result.median(ankerl::nanobench::Result::Measure::elapsed) * 1e9,
                    bench_result.medianAbsolutePercentError(
                        ankerl::nanobench::Result::Measure::elapsed) *
                        100.0);
    }
}

} // namespace p4bench
