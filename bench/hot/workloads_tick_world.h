#pragma once

#include <vector>

#include "hot_bench_stats.h"

namespace p4bench
{

// Runs tick_world over the 10 default (P,E,H) anchors, or the complete
// Cartesian product P in {0,4,8,32} x E in {0,1000,4000} x H in {1,8,32}
// (36 configurations) when --full-matrix is given. reference_floor and
// legacy_shape are produced for every point; the production template_hot
// pipeline runs as world_hot and world_hot_timer32 (32 rearming one-shot timers
// per tick) for the same anchors. timer_fire as a separate workload remains
// unimplemented.
void RunTickWorldWorkloads(const BenchContext& context, std::vector<ConfigResult>& results);

} // namespace p4bench
