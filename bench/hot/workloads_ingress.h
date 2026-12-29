#pragma once

#include <string>
#include <vector>

#include "hot_bench_stats.h"

namespace p4bench
{

// Runs all configurations of one ingress workload ("intercept_single",
// "intercept_multi" or "observe_event"). `observe_batch` is intentionally not
// implemented (no batch API; recorded as not_applicable in the run JSON).
void RunIngressWorkloads(const BenchContext& context, const std::string& workload,
                         std::vector<ConfigResult>& results);

// nanobench cross-check for the single-handler intercept shape.
void RunNanobenchIngressCrosscheck();

} // namespace p4bench
