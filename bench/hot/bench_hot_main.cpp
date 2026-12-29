#define ANKERL_NANOBENCH_IMPLEMENT
#include <nanobench.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "alloc_counter.h"
#include "hot_bench_stats.h"
#include "layout_manifest.h"
#include "workloads_ingress.h"
#include "workloads_protocol.h"
#include "workloads_tick_world.h"

namespace
{

using namespace p4bench;

constexpr const char* kUsage = R"(template_hot_bench - hot-path benchmark harness (bench-only)

Usage:
  template_hot_bench [options]

Options:
  --help, -h             Print this help and exit
  --list                 List the workload names and exit
  --smoke                Small-iteration build/link/validation smoke run (not performance data)
  --filter <names>       Comma-separated workload names (default: all):
                         intercept_single, intercept_multi, observe_event,
                         protocol_write, tick_world, or "all"
  --full-matrix          Use the complete tick_world P in {0,4,8,32} x
                         E in {0,1000,4000} x H in {1,8,32} matrix (36 points)
  --protocol-kernel <k>  protocol_write kernel: legacy (default, copy-commit
                         BasicProtocolKernel matrix and config ids), inplace
                         (InPlaceProtocolKernel Validate->Apply, ids prefixed
                         inplace_), or both (same-process A/B with legacy_ and
                         inplace_ prefixed ids)
  --run-id <n>           Independent process run id recorded in CSV/JSON (default 1)
  --samples <n>          Samples per configuration (default 101; --smoke default 5)
  --seed-base <n>        Seed base, decimal or 0x... (default 0x50483400)
  --csv-out <path>       Write raw per-sample rows (ns, tsc per unit) to this CSV
  --json-out <path>      Write this process run's structured JSON to this path
  --layout-json <path>   Write the sizeof/alignof/offsetof manifest JSON and exit
  --layout-text          Print the layout manifest as text (with --layout-json: both)
  --nanobench            Run the nanobench median/MdAPE cross-check and exit

Fixed matrix summary:
  intercept_single       H=1 (inc+emit, emit_only, provider_shape) + H=0 controls;
                         1024 events/sample, 4096 warmup, 101 samples, R=5 processes
  intercept_multi        H in {1,8,32} x {all_ignore, tail_override,
                         head_supercede, mixed}; same block/warmup/samples
  observe_event          H in {1,8,32} x {inline, deferred cap=64};
                         1024 events/sample (deferred = 16 x post 64 + drain 64)
  protocol_write         State N in {8,64,256,1024,16384,131072}B x
                         {write, commit (submit/complete/try_commit)} plus
                         N=131072 write_reject; block 1024/1024/1024/1024/128/16
                         (--protocol-kernel inplace|both selects the
                         in-place kernel; default legacy is the copy-commit matrix)
  tick_world             10 default (P,E,H) anchors x {reference_floor, legacy_shape,
                         world_hot, world_hot_timer32}; 100 warmup ticks +
                         101 sample ticks (world_hot adds 2 unmeasured seed ticks)
  not applicable         observe_batch (no batch API; not simulated)

All timings are steady_clock wall-clock ns plus x86 TSC ticks (TSC ticks are not
core cycles). perf/valgrind/cachegrind may be unavailable and perf events may be
restricted on the host; PMU/cachegrind fields are recorded as unavailable with
their reason, never estimated. Exit code is non-zero on argument errors or any
validation/allocator/self-test failure.
)";

enum class ParseStatus
{
    Ok,
    Help,
    Error,
};

struct ParsedArgs
{
    BenchOptions options;
    bool samples_explicit = false;
    std::string csv_out;
    std::string json_out;
    std::string layout_json;
    bool layout_text = false;
    bool list = false;
    bool help = false;
    bool nanobench = false;
};

[[nodiscard]] bool StartsWith(const std::string& text, const char* prefix)
{
    return text.rfind(prefix, 0) == 0;
}

[[nodiscard]] bool ParseInt(const std::string& text, int& value)
{
    try
    {
        std::size_t consumed = 0;
        const int parsed = std::stoi(text, &consumed, 10);
        if (consumed != text.size())
        {
            return false;
        }
        value = parsed;
        return true;
    }
    catch (...)
    {
        return false;
    }
}

[[nodiscard]] bool ParseU64(const std::string& text, std::uint64_t& value)
{
    try
    {
        std::size_t consumed = 0;
        const unsigned long long parsed = std::stoull(text, &consumed, 0);
        if (consumed != text.size())
        {
            return false;
        }
        value = static_cast<std::uint64_t>(parsed);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

[[nodiscard]] ParseStatus ParseArgs(int argc, char** argv, ParsedArgs& parsed,
                                    std::string& error)
{
    for (int index = 1; index < argc; ++index)
    {
        std::string argument = argv[index];
        std::string value;
        bool has_inline_value = false;
        if (StartsWith(argument, "--"))
        {
            const std::size_t equals = argument.find('=');
            if (equals != std::string::npos)
            {
                value = argument.substr(equals + 1);
                argument = argument.substr(0, equals);
                has_inline_value = true;
            }
        }
        auto take_value = [&](std::string& out) -> bool {
            if (has_inline_value)
            {
                out = value;
                return true;
            }
            if (index + 1 >= argc)
            {
                error = "missing value for " + argument;
                return false;
            }
            out = argv[++index];
            return true;
        };

        if (argument == "--help" || argument == "-h")
        {
            parsed.help = true;
            return ParseStatus::Help;
        }
        if (argument == "--list")
        {
            parsed.list = true;
            continue;
        }
        if (argument == "--smoke")
        {
            parsed.options.smoke = true;
            continue;
        }
        if (argument == "--full-matrix")
        {
            parsed.options.full_matrix = true;
            continue;
        }
        if (argument == "--protocol-kernel")
        {
            if (!take_value(parsed.options.protocol_kernel))
            {
                return ParseStatus::Error;
            }
            if (parsed.options.protocol_kernel != "legacy" &&
                parsed.options.protocol_kernel != "inplace" &&
                parsed.options.protocol_kernel != "both")
            {
                error = "--protocol-kernel needs one of: legacy, inplace, both";
                return ParseStatus::Error;
            }
            continue;
        }
        if (argument == "--layout-text")
        {
            parsed.layout_text = true;
            continue;
        }
        if (argument == "--nanobench")
        {
            parsed.nanobench = true;
            parsed.options.nanobench = true;
            continue;
        }
        if (argument == "--filter")
        {
            if (!take_value(parsed.options.filter))
            {
                return ParseStatus::Error;
            }
            continue;
        }
        if (argument == "--samples")
        {
            std::string text;
            int samples = 0;
            if (!take_value(text) || !ParseInt(text, samples) || samples < 2 || samples > 100000)
            {
                error = "--samples needs an integer in [2, 100000]";
                return ParseStatus::Error;
            }
            parsed.options.samples = samples;
            parsed.samples_explicit = true;
            continue;
        }
        if (argument == "--run-id")
        {
            std::string text;
            int run_id = 0;
            if (!take_value(text) || !ParseInt(text, run_id) || run_id < 1)
            {
                error = "--run-id needs an integer >= 1";
                return ParseStatus::Error;
            }
            parsed.options.run_id = run_id;
            continue;
        }
        if (argument == "--seed-base")
        {
            std::string text;
            std::uint64_t seed = 0;
            if (!take_value(text) || !ParseU64(text, seed))
            {
                error = "--seed-base needs a decimal or 0x... integer";
                return ParseStatus::Error;
            }
            parsed.options.seed_base = seed;
            continue;
        }
        if (argument == "--csv-out")
        {
            if (!take_value(parsed.csv_out))
            {
                return ParseStatus::Error;
            }
            continue;
        }
        if (argument == "--json-out")
        {
            if (!take_value(parsed.json_out))
            {
                return ParseStatus::Error;
            }
            continue;
        }
        if (argument == "--layout-json")
        {
            if (!take_value(parsed.layout_json))
            {
                return ParseStatus::Error;
            }
            continue;
        }
        error = "unknown argument: " + argument;
        return ParseStatus::Error;
    }
    if (parsed.options.smoke && !parsed.samples_explicit)
    {
        parsed.options.samples = 5;
    }
    return ParseStatus::Ok;
}

[[nodiscard]] std::vector<std::string> ParseFilter(const std::string& filter)
{
    static constexpr const char* kAll[] = {"intercept_single", "intercept_multi",
                                           "observe_event", "protocol_write", "tick_world"};
    if (filter.empty() || filter == "all")
    {
        return std::vector<std::string>(std::begin(kAll), std::end(kAll));
    }
    std::vector<std::string> selected;
    std::size_t start = 0;
    while (start <= filter.size())
    {
        const std::size_t comma = filter.find(',', start);
        const std::size_t end = comma == std::string::npos ? filter.size() : comma;
        const std::string name = filter.substr(start, end - start);
        if (name == "all")
        {
            return std::vector<std::string>(std::begin(kAll), std::end(kAll));
        }
        if (name.empty())
        {
            return {};
        }
        bool known = false;
        for (const char* candidate : kAll)
        {
            if (name == candidate)
            {
                known = true;
                break;
            }
        }
        if (!known)
        {
            return {};
        }
        bool duplicate = false;
        for (const std::string& existing : selected)
        {
            if (existing == name)
            {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
        {
            selected.push_back(name);
        }
        if (comma == std::string::npos)
        {
            break;
        }
        start = comma + 1;
    }
    return selected;
}

[[nodiscard]] bool WriteTextFile(const std::string& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
    {
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    return static_cast<bool>(file);
}

void PrintResults(const std::vector<ConfigResult>& results)
{
    for (const ConfigResult& result : results)
    {
        std::printf("workload=%s config=%s unit=%s samples=%llu warmup=%llu block=%llu "
                    "median=%.6f p50=%.6f p99=%.6f min=%.6f max=%.6f tsc_p50=%.3f "
                    "alloc=%llu/%llu validation=%s\n",
                    result.workload.c_str(), result.config_id.c_str(), result.unit.c_str(),
                    static_cast<unsigned long long>(result.sample_count),
                    static_cast<unsigned long long>(result.warmup_units),
                    static_cast<unsigned long long>(result.block_units),
                    result.stats.ns_per_unit.median, result.stats.ns_per_unit.p50,
                    result.stats.ns_per_unit.p99, result.stats.ns_per_unit.min,
                    result.stats.ns_per_unit.max, result.stats.tsc_per_unit.p50,
                    static_cast<unsigned long long>(result.alloc_count_total),
                    static_cast<unsigned long long>(result.alloc_bytes_total),
                    result.validation_ok ? "ok" : "FAIL");
        if (!result.validation_ok)
        {
            std::printf("validation_detail=%s\n", result.validation_detail.c_str());
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    ParsedArgs parsed;
    std::string parse_error;
    const ParseStatus status = ParseArgs(argc, argv, parsed, parse_error);
    if (status == ParseStatus::Help)
    {
        std::fputs(kUsage, stdout);
        return 0;
    }
    if (status == ParseStatus::Error)
    {
        std::fprintf(stderr, "template_hot_bench: %s\n\n", parse_error.c_str());
        std::fputs(kUsage, stderr);
        return 2;
    }
    if (parsed.list)
    {
        std::printf("intercept_single\nintercept_multi\nobserve_event\nprotocol_write\n"
                    "tick_world\ntick_world.modes:reference_floor,legacy_shape,"
                    "world_hot,world_hot_timer32\n"
                    "not_applicable:observe_batch (no batch API)\n");
        return 0;
    }

    if (!parsed.layout_json.empty() || parsed.layout_text)
    {
        std::string detail;
        const LayoutManifest manifest = BuildLayoutManifest();
        const bool ok = LayoutSelfTest(detail);
        if (parsed.layout_text)
        {
            const std::string text = LayoutManifestToText(manifest);
            std::fwrite(text.data(), 1, text.size(), stdout);
        }
        if (!parsed.layout_json.empty())
        {
            const std::string json = LayoutManifestToJson(manifest);
            if (!WriteTextFile(parsed.layout_json, json))
            {
                std::fprintf(stderr, "template_hot_bench: cannot write layout JSON: %s\n",
                             parsed.layout_json.c_str());
                return 2;
            }
            std::printf("layout manifest written: %s\n", parsed.layout_json.c_str());
        }
        if (!ok)
        {
            std::fprintf(stderr, "template_hot_bench: layout self-test failed: %s\n",
                         detail.c_str());
            return 1;
        }
        return 0;
    }

    if (parsed.nanobench)
    {
        RunNanobenchIngressCrosscheck();
        RunNanobenchProtocolCrosscheck();
        if (parsed.options.protocol_kernel != "legacy")
        {
            RunNanobenchProtocolInPlaceCrosscheck();
        }
        return 0;
    }

    const std::vector<std::string> workloads = ParseFilter(parsed.options.filter);
    if (workloads.empty())
    {
        std::fprintf(stderr,
                     "template_hot_bench: unknown or empty --filter '%s' (valid: "
                     "intercept_single, intercept_multi, observe_event, protocol_write, "
                     "tick_world, all)\n",
                     parsed.options.filter.c_str());
        return 2;
    }

    std::string alloc_detail;
    const bool alloc_selftest_ok = p4test::AllocCounterSelfTest(alloc_detail);
    std::printf("alloc_counter_selftest: %s %s\n", alloc_selftest_ok ? "PASS" : "FAIL",
                alloc_detail.c_str());
    std::string layout_detail;
    const bool layout_selftest_ok = LayoutSelfTest(layout_detail);
    std::printf("layout_selftest: %s %s\n", layout_selftest_ok ? "PASS" : "FAIL",
                layout_detail.c_str());
    if (!alloc_selftest_ok || !layout_selftest_ok)
    {
        return 1;
    }

    const TscCalibration calibration = CalibrateTsc();
    BenchContext context;
    context.options = parsed.options;
    context.tsc_available = calibration.available;
    context.tsc_per_sec = calibration.tsc_per_sec;
    std::printf("bench build=%zu-bit tsc_available=%s tsc_per_sec=%.3f smoke=%s samples=%d "
                "run_id=%d seed_base=%llu full_matrix=%s protocol_kernel=%s filter=%s\n",
                sizeof(void*) * 8U, calibration.available ? "true" : "false",
                calibration.tsc_per_sec, parsed.options.smoke ? "true" : "false",
                parsed.options.samples, parsed.options.run_id,
                static_cast<unsigned long long>(parsed.options.seed_base),
                parsed.options.full_matrix ? "true" : "false",
                parsed.options.protocol_kernel.c_str(),
                parsed.options.filter.empty() ? "all" : parsed.options.filter.c_str());

    std::vector<ConfigResult> results;
    for (const std::string& workload : workloads)
    {
        if (workload == "intercept_single" || workload == "intercept_multi" ||
            workload == "observe_event")
        {
            RunIngressWorkloads(context, workload, results);
        }
        else if (workload == "protocol_write")
        {
            RunProtocolWorkloads(context, results);
        }
        else if (workload == "tick_world")
        {
            RunTickWorldWorkloads(context, results);
        }
    }
    PrintResults(results);

    bool all_ok = true;
    for (const ConfigResult& result : results)
    {
        if (!result.validation_ok)
        {
            all_ok = false;
        }
    }
    if (!parsed.csv_out.empty())
    {
        const JsonOutcome outcome = WriteSamplesCsv(parsed.csv_out, parsed.options.run_id, results);
        if (!outcome.ok)
        {
            std::fprintf(stderr, "template_hot_bench: %s\n", outcome.error.c_str());
            return 2;
        }
    }
    if (!parsed.json_out.empty())
    {
        const JsonOutcome outcome = WriteRunJson(parsed.json_out, context, parsed.csv_out, results,
                                                 alloc_selftest_ok, alloc_detail);
        if (!outcome.ok)
        {
            std::fprintf(stderr, "template_hot_bench: %s\n", outcome.error.c_str());
            return 2;
        }
    }
    if (!all_ok)
    {
        std::fprintf(stderr, "template_hot_bench: one or more workload validations failed\n");
        return 1;
    }
    return 0;
}
