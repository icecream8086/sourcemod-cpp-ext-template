#pragma once

// Hot-path measurement statistics, sampling and JSON/CSV output helpers.
// Bench-only: this header is compiled only into template_hot_bench.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "alloc_counter.h"

namespace p4bench
{

inline constexpr std::uint64_t kSeedBase = 0x50483400ULL;
inline constexpr int kDefaultSamples = 101;

// Stable workload ids; the per-workload seed is kSeedBase + workload_id.
enum class WorkloadId : std::uint32_t
{
    InterceptSingle = 1,
    InterceptMulti = 2,
    ObserveEvent = 3,
    ProtocolWrite = 4,
    TickWorld = 5,
};

struct BenchOptions
{
    bool smoke = false;
    bool full_matrix = false;
    bool nanobench = false;
    int samples = kDefaultSamples;
    int run_id = 1;
    std::uint64_t seed_base = kSeedBase;
    std::string filter;
    // protocol_write kernel selection:
    // "legacy" (default, copy-commit matrix), "inplace", or "both" (same-process
    // A/B with legacy_/inplace_ prefixed config ids). Validated by the CLI.
    std::string protocol_kernel = "legacy";
};

struct BenchContext
{
    BenchOptions options;
    bool tsc_available = false;
    double tsc_per_sec = 0.0;
};

struct SamplePoint
{
    std::uint64_t ns = 0;
    std::uint64_t tsc = 0;
};

struct UnitStats
{
    double p50 = 0.0;
    double p99 = 0.0;
    double median = 0.0;
    double min = 0.0;
    double max = 0.0;
    double mean = 0.0;
};

struct RunStats
{
    UnitStats ns_per_unit;
    UnitStats tsc_per_unit;
    UnitStats raw_ns;
    UnitStats raw_tsc;
};

struct ConfigResult
{
    std::string workload;
    std::string config_id;
    // Complete JSON object literal for the config parameters (including seed
    // and warmup/block metadata when useful for humans).
    std::string params_json = "{}";
    // "event" | "op" | "cycle" | "tick"
    std::string unit = "event";
    std::uint32_t workload_id = 0;
    std::uint64_t seed = 0;
    std::uint64_t warmup_units = 0;
    std::uint64_t block_units = 1;
    std::uint64_t sample_count = 0;
    std::uint64_t working_set_bytes = 0;
    std::uint64_t stream_bytes_per_unit = 0;
    std::uint64_t alloc_count_total = 0;
    std::uint64_t alloc_bytes_total = 0;
    double alloc_count_per_unit = 0.0;
    double alloc_bytes_per_unit = 0.0;
    // Extra metrics: key plus a raw JSON literal value (number or quoted
    // string produced by the caller).
    std::vector<std::pair<std::string, std::string>> extra_metrics;
    std::vector<SamplePoint> samples;
    RunStats stats;
    bool validation_ok = false;
    std::string validation_detail;
    std::string note;
};

struct TscCalibration
{
    bool available = false;
    double tsc_per_sec = 0.0;
};

struct JsonOutcome
{
    bool ok = false;
    std::string error;
};

[[nodiscard]] std::uint64_t SteadyNowNs() noexcept;
[[nodiscard]] std::uint64_t ReadTsc() noexcept;
[[nodiscard]] TscCalibration CalibrateTsc() noexcept;

// Nearest-rank p50/p99, min/max/mean and count over the 101 samples. `p50`
// and `median` are the same value; `p99` is the ceil(0.99*S)-th 1-based value.
[[nodiscard]] RunStats ComputeRunStats(const std::vector<SamplePoint>& samples,
                                       std::uint64_t block_units) noexcept;

[[nodiscard]] std::string JsonEscape(const std::string& text);
[[nodiscard]] std::string FormatDouble(double value, int precision = 6);
[[nodiscard]] std::string UtcTimestamp();

[[nodiscard]] JsonOutcome WriteSamplesCsv(const std::string& path, int run_id,
                                          const std::vector<ConfigResult>& results);
[[nodiscard]] JsonOutcome WriteRunJson(const std::string& path,
                                       const BenchContext& context,
                                       const std::string& samples_csv_path,
                                       const std::vector<ConfigResult>& results,
                                       bool alloc_self_test_ok,
                                       const std::string& alloc_self_test_detail);

// Warmup blocks are executed without allocation counting; the following
// `samples` blocks are timed with steady_clock + TSC (whole block, never per
// unit) and counted with p4test::ScopedAllocCount. `body` must perform
// `block_units` logical units and must not allocate on the hot path.
template <typename Fn>
void MeasureSamples(const BenchContext& context, std::uint64_t warmup_blocks,
                    std::uint64_t block_units, ConfigResult& result, Fn&& body)
{
    for (std::uint64_t i = 0; i < warmup_blocks; ++i)
    {
        body();
    }
    result.warmup_units = warmup_blocks * block_units;
    result.block_units = block_units;
    result.sample_count = static_cast<std::uint64_t>(context.options.samples);
    result.samples.clear();
    result.samples.reserve(static_cast<std::size_t>(context.options.samples));
    p4test::ScopedAllocCount counter;
    for (int i = 0; i < context.options.samples; ++i)
    {
        const std::uint64_t ns0 = SteadyNowNs();
        const std::uint64_t tsc0 = ReadTsc();
        body();
        const std::uint64_t tsc1 = ReadTsc();
        const std::uint64_t ns1 = SteadyNowNs();
        result.samples.push_back(SamplePoint{ns1 - ns0, tsc1 - tsc0});
    }
    const p4test::AllocStats alloc = counter.Stop();
    result.alloc_count_total = alloc.count;
    result.alloc_bytes_total = alloc.bytes;
    const double measured_units =
        static_cast<double>(result.sample_count) * static_cast<double>(block_units);
    if (measured_units > 0.0)
    {
        result.alloc_count_per_unit = static_cast<double>(alloc.count) / measured_units;
        result.alloc_bytes_per_unit = static_cast<double>(alloc.bytes) / measured_units;
    }
    result.stats = ComputeRunStats(result.samples, block_units);
}

} // namespace p4bench
