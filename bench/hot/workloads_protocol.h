#pragma once

#include <vector>

#include "hot_bench_stats.h"

namespace p4bench
{

// Runs protocol_write configurations according to
// context.options.protocol_kernel:
//   "legacy"  (default) -> BasicProtocolKernel (copy-commit) only, with the
//                          unchanged legacy config ids (N8_write, ...)
//   "inplace" -> InPlaceProtocolKernel (Validate -> Apply) only, config ids
//                prefixed with "inplace_"
//   "both"    -> same-process back-to-back A/B; legacy ids are prefixed
//                "legacy_", in-place ids "inplace_"
// State sizes are N in {8,64,256,1024,16384,131072} bytes in write and full
// submit/complete/try_commit cycle modes, plus the N=131072 stale-handle
// write_reject diagnostic. Optional N=262144 and commit_gate_only are not part
// of the default matrix.
void RunProtocolWorkloads(const BenchContext& context, std::vector<ConfigResult>& results);

// nanobench cross-checks (median/MdAPE) for protocol_write N=64B write mode.
void RunNanobenchProtocolCrosscheck();
void RunNanobenchProtocolInPlaceCrosscheck();

} // namespace p4bench
