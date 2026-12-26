# Vendored wheels

Copied for convenience; update manually and keep the origin URL in this file.
Only header-only libraries are allowed, with one test-only exception:
`googletest/` is compiled into host tests only and never linked into the
extension.

| 目录 | 上游 | License | 用途 | 当前是否使用 |
|---|---|---|---|---|
| `radix-heap/` | https://github.com/iwiwi/radix-heap | MIT（Copyright 2015 Takuya Akiba） | 单调优先队列（Dijkstra） | 未接入，待 `anne_spawn_accel` 优化 |
| `ska_sort/` | https://github.com/skarupke/ska_sort | Boost Software License 1.0 | 通用 radix 排序参考 | 仅参考，未接入 |
| `robin_hood/` | https://github.com/martinus/robin-hood-hashing | MIT | 哈希表 | 未接入 |
| `nanobench/` | https://github.com/martinus/nanobench | MIT | 基准测试 | **已使用**：`bench/bench_distance.cpp` |
| `readerwriterqueue/` | https://github.com/cameron314/readerwriterqueue | Simplified BSD | 主线程↔后台线程无锁队列 | 已编译 smoke，未接入业务 |
| `spscqueue/` | https://github.com/rigtorp/SPSCQueue | MIT | SPSC 队列备选 | 已编译 smoke，未接入业务 |
| `tinyfsm/` | https://github.com/digint/tinyfsm | MIT | 轻量状态机 | 已编译 smoke，未接入业务 |
| `spdlog/` | https://github.com/gabime/spdlog | MIT | 异步/多 sink 日志 | **已接入** `template_ext::AsyncLog`（worker 线程写文件，队列满丢弃） |
| `tl_expected/` | https://github.com/TartanLlama/expected | CC0 | `Result<T>` 错误传播（C++20 下的 `std::expected` 回移） | **已接入** `template_ext/result.h`（仅头文件，经 `template_contracts` 的 SYSTEM include 暴露） |
| `googletest/` | https://github.com/google/googletest（Debian 1.12.1 source） | BSD-3-Clause | host-side 测试框架（gtest + gmock） | **仅测试**：`template_gtest_smoke`，不进扩展 |

机器可读的版本/来源/license/用途清单在 [`manifest.json`](manifest.json)；
`python scripts/check_third_party.py`（CTest `third_party_manifest`）会校验目录
集合、必需字段和 LICENSE/COPYING 文件。升级依赖时同步更新 manifest。

## 为什么是这几个

- **radix-heap**：Dijkstra 的单调优先队列，官方称常比 `std::priority_queue` 快约 2×；对应我们测到的 reachability 热点。
- **ska_sort**：通用 radix 混合排序，用来和自写 radix 做 A/B；只作为参考实现。
- **robin_hood**：构建期 `idToIndex` 哈希，非热路径，收益小但替换成本低。
- **nanobench**：header-only 基准，模板自带 benchmark 直接用。

AVX2/SSE 相关的 `highway`、`xsimd` **没有 vendor**：它们的运行时分发和模板自己的 dispatcher 有重叠，等算法层榨干后再评估。

## 引入规则

1. 只放 header（`.h`/`.hpp`）+ LICENSE/README；唯一例外是 test-only 的 `googletest/`（含源码，但不进扩展）；
2. 在 `third_party/README.md` 登记来源、License、用途、是否接入；
3. 不在业务代码里直接 `#include` 整库入口除非确实使用；
4. 升级时单独提交，跑一遍 `ctest`、`check_isa` 与 `verify`。
