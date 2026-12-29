#include "hot_bench_stats.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace p4bench
{
namespace
{

[[nodiscard]] const char* CompilerLabel() noexcept
{
#if defined(__clang__)
    return __clang_version__;
#elif defined(__VERSION__)
    return __VERSION__;
#else
    return "unknown";
#endif
}

[[nodiscard]] std::size_t NearestRankIndex(std::size_t count, double percentile) noexcept
{
    if (count == 0)
    {
        return 0;
    }
    const double raw = std::ceil(percentile * static_cast<double>(count));
    std::size_t index = raw <= 1.0 ? 0 : static_cast<std::size_t>(raw) - 1;
    if (index >= count)
    {
        index = count - 1;
    }
    return index;
}

[[nodiscard]] UnitStats ComputeUnitStats(std::vector<double> values) noexcept
{
    UnitStats stats{};
    if (values.empty())
    {
        return stats;
    }
    std::sort(values.begin(), values.end());
    double sum = 0.0;
    for (const double value : values)
    {
        sum += value;
    }
    stats.min = values.front();
    stats.max = values.back();
    stats.mean = sum / static_cast<double>(values.size());
    stats.p50 = values[NearestRankIndex(values.size(), 0.50)];
    stats.p99 = values[NearestRankIndex(values.size(), 0.99)];
    stats.median = stats.p50;
    return stats;
}

void WriteUnitStats(std::ostringstream& out, const UnitStats& stats)
{
    out << "{\"p50\":" << FormatDouble(stats.p50)
        << ",\"p99\":" << FormatDouble(stats.p99)
        << ",\"median\":" << FormatDouble(stats.median)
        << ",\"min\":" << FormatDouble(stats.min)
        << ",\"max\":" << FormatDouble(stats.max)
        << ",\"mean\":" << FormatDouble(stats.mean) << '}';
}

void WriteUnavailable(std::ostringstream& out)
{
    struct UnavailableMetric
    {
        const char* metric;
        const char* reason;
    };
    static constexpr UnavailableMetric kMetrics[] = {
        {"cycles_core", "no perf in image; perf_event_paranoid=2; no package install"},
        {"instructions", "no perf in image; perf_event_paranoid=2; no package install"},
        {"l1d_load_misses", "no perf in image; perf_event_paranoid=2; no package install"},
        {"llc_load_misses", "no perf in image; perf_event_paranoid=2; no package install"},
        {"branch_misses", "no perf in image; perf_event_paranoid=2; no package install"},
        {"dtlb_load_misses", "no perf in image; perf_event_paranoid=2; no package install"},
        {"cachegrind_ir", "no valgrind/cachegrind in image; no package install"},
        {"cachegrind_d1mr", "no valgrind/cachegrind in image; no package install"},
        {"cachegrind_dlmr", "no valgrind/cachegrind in image; no package install"},
        {"cachegrind_d1mw", "no valgrind/cachegrind in image; no package install"},
    };
    out << '[';
    bool first = true;
    for (const auto& metric : kMetrics)
    {
        if (!first)
        {
            out << ',';
        }
        first = false;
        out << "{\"metric\":\"" << metric.metric
            << "\",\"status\":\"unavailable\",\"reason\":\"" << metric.reason << "\"}";
    }
    out << ']';
}

void WriteNotApplicable(std::ostringstream& out)
{
    out << "["
           "{\"workload\":\"observe_batch\",\"status\":\"not_applicable_no_batch_api\","
           "\"reason\":\"No batch Observe API exists; batch dispatch is not simulated.\"},"
           "{\"workload\":\"protocol_write.commit_gate_only\","
           "\"status\":\"optional_not_run_default\","
           "\"reason\":\"The default matrix covers the full submit/complete/try_commit "
           "cycle; an isolated gate-only variant is not part of the default matrix.\"},"
           "{\"workload\":\"protocol_write.state_262144\","
           "\"status\":\"optional_not_run_default\","
           "\"reason\":\"Optional 256 KiB State tier is not in the default matrix (128 KiB "
           "already covers the large tier).\"},"
           "{\"workload\":\"tick_world.timer_fire\","
           "\"status\":\"optional_not_run_default\","
           "\"reason\":\"Optional timer_fire variant is not part of the default matrix; "
           "timers are covered by world_hot_timer32.\"}]";
}

} // namespace

std::uint64_t SteadyNowNs() noexcept
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

std::uint64_t ReadTsc() noexcept
{
#if defined(__x86_64__) || defined(__i386__)
    return static_cast<std::uint64_t>(__builtin_ia32_rdtsc());
#else
    return 0;
#endif
}

TscCalibration CalibrateTsc() noexcept
{
    TscCalibration calibration{};
#if defined(__x86_64__) || defined(__i386__)
    const auto start = std::chrono::steady_clock::now();
    const std::uint64_t tsc0 = ReadTsc();
    auto end = start;
    // Bounded 20 ms calibration spin; no allocation, no I/O.
    while (std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count() < 20)
    {
        end = std::chrono::steady_clock::now();
    }
    const std::uint64_t tsc1 = ReadTsc();
    const double seconds = std::chrono::duration<double>(end - start).count();
    if (tsc1 > tsc0 && seconds > 0.0)
    {
        calibration.available = true;
        calibration.tsc_per_sec = static_cast<double>(tsc1 - tsc0) / seconds;
    }
#endif
    return calibration;
}

RunStats ComputeRunStats(const std::vector<SamplePoint>& samples,
                         std::uint64_t block_units) noexcept
{
    RunStats stats{};
    if (samples.empty() || block_units == 0)
    {
        return stats;
    }
    const double divisor = static_cast<double>(block_units);
    std::vector<double> ns_per_unit;
    std::vector<double> tsc_per_unit;
    std::vector<double> raw_ns;
    std::vector<double> raw_tsc;
    ns_per_unit.reserve(samples.size());
    tsc_per_unit.reserve(samples.size());
    raw_ns.reserve(samples.size());
    raw_tsc.reserve(samples.size());
    for (const SamplePoint& sample : samples)
    {
        const double ns = static_cast<double>(sample.ns);
        const double tsc = static_cast<double>(sample.tsc);
        raw_ns.push_back(ns);
        raw_tsc.push_back(tsc);
        ns_per_unit.push_back(ns / divisor);
        tsc_per_unit.push_back(tsc / divisor);
    }
    stats.ns_per_unit = ComputeUnitStats(std::move(ns_per_unit));
    stats.tsc_per_unit = ComputeUnitStats(std::move(tsc_per_unit));
    stats.raw_ns = ComputeUnitStats(std::move(raw_ns));
    stats.raw_tsc = ComputeUnitStats(std::move(raw_tsc));
    return stats;
}

std::string JsonEscape(const std::string& text)
{
    std::string out;
    out.reserve(text.size() + 8);
    for (const char ch : text)
    {
        switch (ch)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(ch) < 0x20U)
            {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                              static_cast<unsigned int>(static_cast<unsigned char>(ch)));
                out += buffer;
            }
            else
            {
                out += ch;
            }
            break;
        }
    }
    return out;
}

std::string FormatDouble(double value, int precision)
{
    if (!std::isfinite(value))
    {
        return "0.0";
    }
    char buffer[64];
    const int written = std::snprintf(buffer, sizeof(buffer), "%.*f", precision, value);
    if (written <= 0)
    {
        return "0.0";
    }
    return std::string(buffer);
}

std::string UtcTimestamp()
{
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return std::string(buffer);
}

JsonOutcome WriteSamplesCsv(const std::string& path, int run_id,
                            const std::vector<ConfigResult>& results)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        return JsonOutcome{false, "cannot open CSV output: " + path};
    }
    out << "workload,config_id,run_id,sample_index,unit,block_units,ns_total,ns_per_unit,"
           "tsc_total,tsc_per_unit\n";
    for (const ConfigResult& result : results)
    {
        if (result.samples.size() != result.sample_count)
        {
            return JsonOutcome{false, "sample count mismatch for " + result.config_id};
        }
        const double divisor =
            result.block_units == 0 ? 1.0 : static_cast<double>(result.block_units);
        for (std::size_t i = 0; i < result.samples.size(); ++i)
        {
            const SamplePoint& sample = result.samples[i];
            out << result.workload << ',' << result.config_id << ',' << run_id << ',' << i
                << ',' << result.unit << ',' << result.block_units << ',' << sample.ns << ','
                << FormatDouble(static_cast<double>(sample.ns) / divisor, 6) << ','
                << sample.tsc << ','
                << FormatDouble(static_cast<double>(sample.tsc) / divisor, 6) << '\n';
        }
    }
    out.flush();
    if (!out)
    {
        return JsonOutcome{false, "failed writing CSV output: " + path};
    }
    return JsonOutcome{true, {}};
}

JsonOutcome WriteRunJson(const std::string& path, const BenchContext& context,
                         const std::string& samples_csv_path,
                         const std::vector<ConfigResult>& results,
                         bool alloc_self_test_ok, const std::string& alloc_self_test_detail)
{
    std::ostringstream out;
    out << "{\n";
    out << "  \"schema\": 1,\n";
    out << "  \"kind\": \"p4-hot-bench-run\",\n";
    out << "  \"generated_at\": \"" << UtcTimestamp() << "\",\n";
    out << "  \"run_id\": " << context.options.run_id << ",\n";
    out << "  \"samples_per_run\": " << context.options.samples << ",\n";
    out << "  \"workload_filter\": \"" << JsonEscape(context.options.filter) << "\",\n";
    out << "  \"protocol_kernel\": \""
        << JsonEscape(context.options.protocol_kernel) << "\",\n";
    out << "  \"full_matrix\": " << (context.options.full_matrix ? "true" : "false") << ",\n";
    out << "  \"smoke\": " << (context.options.smoke ? "true" : "false") << ",\n";
    out << "  \"build\": {\"pointer_bits\": " << (sizeof(void*) * 8U)
        << ", \"compiler\": \"" << JsonEscape(CompilerLabel())
        << "\", \"tsc_available\": " << (context.tsc_available ? "true" : "false")
        << ", \"tsc_per_sec\": " << FormatDouble(context.tsc_per_sec, 3) << "},\n";
    out << "  \"tool_availability\": {\"perf\": false, \"valgrind\": false, "
           "\"cachegrind\": false, \"readelf\": true, \"nm\": true, \"objdump\": true, "
           "\"nanobench\": true},\n";
    out << "  \"unavailable\": ";
    WriteUnavailable(out);
    out << ",\n";
    out << "  \"alloc_counter_selftest\": {\"ok\": "
        << (alloc_self_test_ok ? "true" : "false") << ", \"detail\": \""
        << JsonEscape(alloc_self_test_detail) << "\"},\n";
    out << "  \"not_applicable\": ";
    WriteNotApplicable(out);
    out << ",\n";
    out << "  \"samples_csv\": \"" << JsonEscape(samples_csv_path) << "\",\n";
    out << "  \"workloads\": [\n";
    for (std::size_t index = 0; index < results.size(); ++index)
    {
        const ConfigResult& result = results[index];
        out << "    {\n";
        out << "      \"name\": \"" << JsonEscape(result.workload) << "\",\n";
        out << "      \"config_id\": \"" << JsonEscape(result.config_id) << "\",\n";
        out << "      \"unit\": \"" << JsonEscape(result.unit) << "\",\n";
        out << "      \"params\": " << (result.params_json.empty() ? "{}" : result.params_json)
            << ",\n";
        out << "      \"seed\": " << result.seed << ",\n";
        out << "      \"warmup_units\": " << result.warmup_units << ",\n";
        out << "      \"block_units\": " << result.block_units << ",\n";
        out << "      \"samples_count\": " << result.sample_count << ",\n";
        out << "      \"working_set_bytes\": " << result.working_set_bytes << ",\n";
        out << "      \"stream_bytes_per_unit\": " << result.stream_bytes_per_unit << ",\n";
        out << "      \"alloc\": {\"count_total\": " << result.alloc_count_total
            << ", \"bytes_total\": " << result.alloc_bytes_total
            << ", \"count_per_unit\": " << FormatDouble(result.alloc_count_per_unit)
            << ", \"bytes_per_unit\": " << FormatDouble(result.alloc_bytes_per_unit)
            << "},\n";
        out << "      \"metrics\": {"
            << "\"alloc_count_total\": " << result.alloc_count_total
            << ", \"alloc_bytes_total\": " << result.alloc_bytes_total
            << ", \"alloc_count_per_unit\": " << FormatDouble(result.alloc_count_per_unit)
            << ", \"alloc_bytes_per_unit\": " << FormatDouble(result.alloc_bytes_per_unit)
            << ", \"working_set_bytes\": " << result.working_set_bytes
            << ", \"stream_bytes_per_unit\": " << result.stream_bytes_per_unit;
        for (const auto& metric : result.extra_metrics)
        {
            out << ", \"" << JsonEscape(metric.first) << "\": " << metric.second;
        }
        out << "},\n";
        out << "      \"validation\": {\"ok\": "
            << (result.validation_ok ? "true" : "false") << ", \"detail\": \""
            << JsonEscape(result.validation_detail) << "\"},\n";
        out << "      \"note\": \"" << JsonEscape(result.note) << "\",\n";
        out << "      \"samples_csv\": \"" << JsonEscape(samples_csv_path) << "\",\n";
        out << "      \"runs\": [\n";
        out << "        {\"run_id\": " << context.options.run_id
            << ", \"csv_path\": \"" << JsonEscape(samples_csv_path) << "\",\n";
        out << "         \"stats\": ";
        WriteUnitStats(out, result.stats.ns_per_unit);
        out << ", \"unit\": \"" << JsonEscape(result.unit) << "\", \"count\": "
            << result.sample_count << ",\n";
        out << "         \"raw_ns\": ";
        WriteUnitStats(out, result.stats.raw_ns);
        out << ",\n";
        out << "         \"tsc\": {\"available\": "
            << (context.tsc_available ? "true" : "false")
            << ", \"tsc_per_sec\": " << FormatDouble(context.tsc_per_sec, 3)
            << ", \"p50_per_unit\": " << FormatDouble(result.stats.tsc_per_unit.p50)
            << ", \"p99_per_unit\": " << FormatDouble(result.stats.tsc_per_unit.p99)
            << ", \"median_per_unit\": " << FormatDouble(result.stats.tsc_per_unit.median)
            << ", \"min_per_unit\": " << FormatDouble(result.stats.tsc_per_unit.min)
            << ", \"max_per_unit\": " << FormatDouble(result.stats.tsc_per_unit.max)
            << ", \"p50_raw\": " << FormatDouble(result.stats.raw_tsc.p50)
            << ", \"p99_raw\": " << FormatDouble(result.stats.raw_tsc.p99) << "}}\n";
        out << "      ]\n";
        out << "    }" << (index + 1 == results.size() ? "" : ",") << "\n";
    }
    out << "  ]\n";
    out << "}\n";

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
    {
        return JsonOutcome{false, "cannot open JSON output: " + path};
    }
    const std::string text = out.str();
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    if (!file)
    {
        return JsonOutcome{false, "failed writing JSON output: " + path};
    }
    return JsonOutcome{true, {}};
}

} // namespace p4bench
