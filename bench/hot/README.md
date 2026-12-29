# 热路径基准 harness（bench-only）

本目录提供可选的热路径基准目标 `template_hot_bench`。它仅在
`-DTEMPLATE_BUILD_HOT_BENCH=ON` 时构建（默认 OFF），链接 `template_protocol`、
`template_ingress`、`template_contracts` 与 `template_hot`，只用于测量/验证，
不产生 `.so`，不进入 `template_runtime`、`template_ext`、`template_binding`、
`template_l4d2_reference`、发布包或默认 CTest，也不在默认 clang-tidy 范围内。

所有参数、种子、预热、样本数、运行数、统计口径与不可得指标状态都写入输出
JSON；任何数据都不构成性能阈值或验收门槛。

## 文件

| 文件 | 职责 |
|---|---|
| `bench_hot_main.cpp` | 参数解析、`--smoke`/`--layout-json`/`--nanobench`/`--filter`，调用工作负载并写 CSV/JSON |
| `hot_bench_stats.{h,cpp}` | `steady_clock` ns 采样、x86 TSC 校准、p50/p99/min/max/mean、CSV/JSON 写出、不可得指标列表 |
| `layout_manifest.{h,cpp}` | 公共契约/草案类型与真实 `HotCommand`/`HotTickContext`/`HotTickReport`/`HotWorldConfig`/`TimerHandle`/`HotTimerAddResult` 的 `sizeof`/`alignof`/`offsetof` 清单、`static_assert`、文本/JSON 输出 |
| `workloads_ingress.{h,cpp}` | `intercept_single`、`intercept_multi`、`observe_event`（inline/deferred）；`observe_batch` 标为不适用 |
| `workloads_protocol.{h,cpp}` | `protocol_write`：多档状态大小 × `write`/`commit`，以及大状态 `write_reject` |
| `workloads_tick_world.{h,cpp}` | `tick_world`：10 个锚点（或 `--full-matrix` 的 36 组）× `reference_floor`/`legacy_shape`/`world_hot`/`world_hot_timer32` |

`tests/support/alloc_counter.{h,cpp}` 是 test/bench-only 的全局 `operator new/delete`
计数 hook 与 `ScopedAllocCount`；同样的分配计数也用于默认 host 协议测试。它不进入
任何生产 target/发布包。

## 构建与运行

```bash
cmake -S . -B build-bench -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DCMAKE_BUILD_TYPE=Release -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DBUILD_TESTING=ON -DTEMPLATE_BUILD_BENCH=OFF \
  -DTEMPLATE_BUILD_HOT_BENCH=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build-bench --target template_hot_bench -j
./build-bench/template_hot_bench --help
./build-bench/template_hot_bench --smoke
./build-bench/template_hot_bench --layout-json manifest-64.json
```

开启 `TEMPLATE_BUILD_HOT_BENCH` 且 `BUILD_TESTING=ON` 时还会注册
`hot_bench_smoke`（`template_hot_bench --smoke`）。`--smoke` 使用极小迭代数，
只验证构建/链接、布局自检、分配计数和基本语义，**不得当作性能数据**。
`--nanobench` 仅做两项 nanobench 中位数/MdAPE 交叉核对，不混入主统计。

常用选项（以 `--help` 为准）：

- `--filter <substring>`：只运行匹配的工作负载/配置；
- `--json-out <path>`、`--csv-out <path>`：写出运行 JSON 与逐样本 CSV；
- `--layout-json <path>`：写出布局清单；
- `--protocol-kernel <legacy|inplace|both>`：选择 `protocol_write` 使用的
  copy-commit 或原地 `Validate→Apply` kernel；`both` 在同一进程内背靠背运行；
- `--full-matrix`：`tick_world` 展开为完整 36 组矩阵。

## 工作负载

### `intercept_single` / `intercept_multi`

- 1 个 hook point、`(EventKind=101, Intercept, synchronous=true)`；用私有 provider
  seam 的 fake provider 驱动，不改生产 API。
- `intercept_single` 比较 handler 开销、仅 Emit、以及经 provider shape 的路径；
- `intercept_multi` 遍历 H∈{1,8,32} × `all_ignore`、`tail_override`、
  `head_supercede`、`mixed` 四种 verdict 配置，校验短路行为、调用次数与 0 分配。
- 事件为内联标量，参数/数据字节固定；每样本事件块、预热和采样次数写入 JSON。

### `observe_event`

- H∈{1,8,32} × inline/deferred 两类配置。
- inline 使用同步 Observe 逐事件 `EmitEvent`；deferred 使用有界队列
  (`queue_capacity=64`) 的 `PostEvent → DrainSafePoint` 批次，校验队列深度/处理数
  与 0 分配。
- `observe_batch` 仅标记为不适用（`not_applicable`），不模拟或伪造批量 Observe
  收益；当前没有批量事件 API。

### `protocol_write`

- 基线 kernel 为 `BasicProtocolKernel<BenchState<N>, BenchOp, BenchCommit<N>>`：
  `write` 调 `try_write`，`commit` 跑完整的 `submit → complete → try_commit` 周期；
  状态大小覆盖 8 B 到 131072 B 的多档。
- `write_reject` 在 `detach_handle` 后用陈旧 handle 调用 `try_write`，校验返回
  Conflict 且状态不变。基线 kernel 的拒绝路径会构造带字符串的 `Error`（可能产生
  一次堆分配）；harness 如实记录，不把它当成 0 分配门禁。
- `--protocol-kernel inplace` 使用 `InPlaceProtocolKernel<..., BenchDomain<N>>`，
  其成功与拒绝路径均要求计时区 0 分配；`both` 同时运行两者以便同环境对照。
  `inplace` 的 `commit` 周期包含一次冷查询 ticket 的成本，比纯 `try_commit` 更保守。
- 拷贝字节与工作集按 `2*N` 估算并写入 JSON，不是硬件访存计数器。

### `tick_world`

- 默认 10 个 `(P,E,H)` 锚点，`--full-matrix` 为
  `P∈{0,4,8,32} × E∈{0,1000,4000} × H∈{1,8,32}` 的 36 组笛卡尔积。
- 每个 tick：P 个同步 Observe 事件经 H 个 handler 分派；每个 live 行（P 玩家 +
  E 实体）收集一条 `AddDamageTaken` 命令并应用；遍历 live 行读取列并累加 checksum；
  记录 64 B arena 使用并推进 `game_time`。

模式：

- `reference_floor`：bench 内手写稠密数组直接实现同样的逻辑，作为理想下界参考，
  不是生产基线；
- `legacy_shape`：事件用 `IngressRuntime::EmitEvent`，每行命令用
  `BasicProtocolKernel::try_write` 在 4096 B 代理状态上 copy-commit，遍历读参考
  数组；它是代理基线，不是端到端生产路径；
- `world_hot`：运行真实 `template_hot` 管线（`HotWorld`/`HotView`/
  `HotCommandSink`/`HotTickArena`），协议 `SlotMeta` 提供行身份，冷 setup 写入
  种子列，热 tick 依次 `EmitEvent`、`BeginTick → ApplyCommands → RunObservers →
  EndTick`；
- `world_hot_timer32`：在 `world_hot` 基础上注册 32 个自续一次性 timer，校验
  timer 触发与固定池容量。

所有模式都校验 tick/game_time、handler 调用次数、列值或 checksum、报告计数、
timer 状态与计时区 0 分配（参考/legacy 按要求记录其冷分配语义）。`world_hot`
是模板自身的生产语义实现，不是基准参考下界；不设阈值、不调优，也不宣称比参考
更快或零开销。

## 统计与指标口径

- 样本：每配置每进程默认 S=101（smoke 5），每个样本是整块 B 个事件/操作/周期
  或整 tick 的 `steady_clock` 差值，归一化为 `ns/event|op|cycle|tick`；原始
  `ns_total`/`ns_per_unit`/`tsc_total`/`tsc_per_unit` 全部写入 CSV。
- 统计：报告 p50/median、p99、min/max/mean；跨多次独立进程的中位数、离散度等
  可由输出 JSON/CSV 自行汇总。本目录不附带固定阈值或外部驱动脚本。
- 计时：x86 上使用前后 `rdtsc` 校准，TSC ticks 不是核心 cycles。没有硬件 PMU
  数据；`cycles/instructions/L1/LLC/branch/dTLB/cachegrind` 等字段在 JSON 中显式
  标 `unavailable` 并说明原因，不做估算。
- 分配计数：`ScopedAllocCount` 只包住样本计时区；覆盖 C++ 全局
  `operator new/delete`（含数组/对齐/nothrow），不覆盖直接 malloc/动态库/多线程。
  每次 `--smoke` 都运行计数器自测。
- 工作集/stream 字节是 harness 按公式计算的估算值，不是硬件缓存测量；
  `minor_page_faults` 等未采集指标不伪造。

## 输出

- `--json-out`：单次进程运行 JSON（`schema=1`、`kind="p4-hot-bench-run"`），包含
  `build`、`tool_availability`、`unavailable`、`not_applicable`、
  `alloc_counter_selftest` 与 `workloads[]`；每个配置含 `params`、`seed`、
  `warmup_units`、`block_units`、`samples_count`、`working_set_bytes`、
  `alloc`、`metrics`、`validation`、`samples_csv`、`runs[]`。
- `--csv-out` 列：`workload,config_id,run_id,sample_index,unit,block_units,
  ns_total,ns_per_unit,tsc_total,tsc_per_unit`。
- `--layout-json`：`{"schema":1,"kind":"p4-layout-manifest",...}`，列出公共/草案
  类型的 `sizeof`/`alignof`/字段偏移与自检结果，并给出工作集公式。
- 32/64 位、指针宽度与对齐差异都记录在布局清单中；`SlotMetaDraft` 等草案类型
  只存在于 bench 头，不污染生产头。

## 限制

- 绝对时间依赖宿主/频率/并发负载；只适合同环境对照，不跨环境比较绝对数。
- 没有硬件 PMU/cachegrind 数据；不宣称 L1/LLC/分支/dTLB 命中率或指令数。
- 32 位 bench 二进制是 bench-only/test-only，GLIBC 符号可能高于生产上限，不能
  当作生产兼容证据，也不运行 `check_glibc`。
- 合成 handler/固定场景与真实插件/服务器负载不同，不宣称真实服务器 FPS 或
  生产性能。
- `legacy_shape` 的参考列在协议代理模式下不被更新（写落在 4096 B WorldState
  代理上）；`reference_floor` 与 `legacy_shape` 都不能当作端到端生产基线。
- 全局 new hook 不覆盖直接 malloc/动态库/多线程，热路径按契约不使用这些行为。
- 当前没有批量 Observe API；`observe_batch` 保持 `not_applicable`，不提供虚假的
  批量收益数据。
