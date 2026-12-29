# 热入口 API 契约

`template_hot` 为高频 tick 数据提供固定容量的 SDK-free 热世界。本文档冻结其
公共热入口、能力/预算声明、借用规则与反例；实现位于 `src/hot/`，测试在
`tests/hot/`。

- `template_hot` 是独立静态目标，**默认不进入** `template_runtime`、
  `template_ext`、`template_binding`、`template_l4d2_reference` 或发布包；
  只有测试与可选基准按需消费。
- `template_hot` 不依赖 `template_ingress`；它只链接 `template_contracts` 与
  `template_protocol`。
- 不承诺 C++ refinement、零悬垂、零开销、固定延迟或缓存命中率；只声明接口
  表面、所有权/借用规则、静态与分配纪律及测试覆盖。

## 1. 宏内核边界

| 组件 | 归属 | 位置 / target | 职责 |
|---|---|---|---|
| 协议状态机、身份/世代/epoch、会话/资源/job/ticket、校验→提交 | 热核心 | `include/template_ext/protocol.h`、`include/template_ext/detail/protocol_*.h`；`template_protocol` | 唯一身份与协议权威；`BasicProtocolKernel` 与原地 `InPlaceProtocolKernel` |
| Ingress 安装/订阅/队列/verdict/租约与热派发表 | 热核心 | `src/runtime/ingress/**`；`template_ingress` | 控制面权威；热表只读查找，控制面变更时同步维护 |
| 热世界列数据、`HotView`、命令缓冲、tick 流水、arena、定时器 | 热核心 | `include/template_ext/hot_*.h`、`src/hot/**`；`template_hot` | 固定容量 SoA 热世界；热 tick 无堆分配、无锁、无原子、无虚调用、无异常逃逸 |
| ISA 原语/分发 | 内核原语 | `template_base`、`src/base/isa/**`、`src/isa/**`、`src/dispatch.cpp` | 与热世界独立 |
| SDK/engine/hook 适配、provider、`EngineBinding`、组合根 | 边界/驱动（冷） | `src/binding/**`、`src/extension/**` | 在边界把数据翻译成 `SlotMeta`/`EntityHandle`/`Epoch` 等内核值；不吸收内核逻辑 |
| L4D2 参考绑定/gamedata/BuildID/ELF 门禁 | 边界/驱动（冷） | `src/binding/l4d2/**`、`gamedata/**` | 可选参考/测试适配；游戏规则不进热核心 |
| RAII 租约/生命周期锚点 | 边界（冷） | `include/template_ext/engine_ingress.h`、`engine_binding.h` | 不进热表、不参与每事件路径 |
| `EventSink`/`AsyncLog`/日志格式化 | 边界/冷 | `event_sink.h`、`src/platform/async_log.cpp` | 只在冷桥接发布；不进入 tick/detour 循环 |
| `WorkerPool`/`TaskExecutor`/`Clock` | 适配器/冷 | `template_platform`、`template_contracts` | 不参与热 tick，不提供热执行器 |
| 错误格式化/诊断/快照/不变量检查 | 冷 | 协议/ingress/hot 的冷格式化函数 | 热路径只返回紧凑状态码，边界再格式化（可分配） |
| 插件/admin/menu/chat/vote 等业务 | 边界/业务 | `src/extension/**` 或下游 | 留在冷侧/Pawn，不进入热核心 |

准入原则：每 tick/每事件上需要具体技术、虚端口、`shared_ptr`、节点容器、堆分配
或字符串格式化的代码不属于热核心。内核子系统之间共享具体类型与固定布局；端口
只用于 syscall/驱动边界，不用于每事件 IPC。

## 2. 公共热入口

### 2.1 允许的表面

| 入口/类型 | 头文件 | 形状与用途 |
|---|---|---|
| `HotView` | `include/template_ext/hot_view.h` | 只读借用视图：`RowCount()`/`PlayerRowCount()`、`Column<T>(HotColumn)` 返回 `std::span<const T>`、`Generation(row)`/`Live(row)` 读协议 `SlotMeta`、`CurrentEpoch()`、`PlayerRows()`、`Context()`（`HotTickContext` 含 tick/game_time/phase）。不可默认构造，只由 `HotWorld` 构造 |
| `HotCommandSink` | `hot_view.h` | 受限命令写入口：`Push(const HotCommand&)`、`Dropped()`；固定容量，满则返回 `false` 并饱和 `overflow_count`，无驱逐/堆回退；只写下一 tick 生效的 `next` 缓冲 |
| `HotTickArena` | `hot_view.h` | 每 tick bump arena：`Alloc(bytes, alignment)` 返回 `std::span<std::byte>`，`Used()`/`Capacity()`；容量/对齐失败返回空 span 并计数，不分配、不抛异常 |
| 稠密行与身份校验 | `hot_view.h` + `protocol.h` | 行号为 `uint32_t [0, RowCount)`；`HotCommand{row, expected_generation, expected_epoch, opcode, a, ...}`；`EntityHandle`/`SlotMeta`/`Epoch` 仍由协议内核唯一签发，热世界只读 `SlotMeta` |
| 纯值命令/报告类型 | `hot_view.h` | `HotColumn`（6 列）、`HotOpcode`、`HotStatus`、`HotPhase`、`HotCommand`（32 B）、`HotTickReport`（48 B）、`TimerHandle`（16 B）、`HotTickContext`（24 B）；固定布局值类型 |
| 观察者/定时器回调 | `include/template_ext/hot_world.h` | `HotObserver`/`HotTimerCallback` 是 `noexcept` 纯函数指针 + `void* context`；无 `std::function`、堆回调对象或虚接口 |
| `HotWorldConfig` / 创建 | `hot_world.h` | `max_commands`、`arena_bytes`、`max_timers`、`timer_buckets`、`max_observers`、`column_mask`（当前保留且必须为 0）；`HotWorld::Create(config, span<const SlotMeta>, span<const uint32_t> player_rows)` 冷创建，返回 `Result<HotWorld>`；失败关闭 |
| 阶段 API | `hot_world.h` | `BeginTick(ctx, Epoch)` → `ApplyCommands()` → `RunObservers()` → `EndTick()`；全部 `noexcept`，非法阶段/重入返回 `HotStatus`，失败不产生部分状态变更。`RegisterObserver`/`AddTimer`/`CancelTimer` 是冷注册/控制接口，仍使用热世界拥有的固定表 |
| ingress 热派发（私有） | `src/runtime/ingress/hot_dispatch.h` | 派生只读热表（`HotPointIndex`/`HotGroupIndex`/`HotDispatch`）；控制面 `std::map` 仍是权威，成功变更同步维护热表；热查询无分配/无锁；逐事件 handler 使用 `IngressHandlerRef` + `void*` |
| 冷注册/租约 | `engine_ingress.h`、协议头 | `EngineIngress::Install/Subscribe`、协议 attach/bind/epoch 等在冷侧完成；热侧只读稳定 `SlotMeta` span 与显式 `Epoch` 值 |

### 2.2 不得暴露给热入口

热入口、热 handler/observer/timer 回调与公共热契约头不得接收、返回或存储：

- 引擎/SDK/hook 指针或类型（`ICvar`、`ISourceMod`、`CBaseEntity`、
  `safetyhook::*`、`Zydis*`、provider、`EngineBinding`、`IngressRuntime` 实现指针）；
- 可变裸对象、`HotWorld::Impl*`、引擎对象引用、可变全局状态；
- 节点/动态容器（`std::map`/`unordered_map`/`set`/`unordered_set`/`std::list`、
  可变长 `std::vector` 增长操作）；每事件 map 查找或堆回调对象；
- `EventSink`、`AsyncLog`、`WorkerPool`、`TaskExecutor`/`TaskHandle`/`TaskScope`、
  `Clock`/`SystemClock`；
- 字符串/格式化/日志/异常类型（`std::string`/`string_view`、`std::format`、
  `spdlog`、异常类、`throw`/`try`/`catch`）；热路径只返回紧凑状态码与报告计数；
- 虚函数/虚基类/运行期多态接口；`std::function`、`std::shared_ptr`/`weak_ptr`、
  泛型所有权端口；
- 批量事件 span；本批不存在批量 Observe API。

### 2.3 固定存储与 pimpl 例外

- `std::vector` 只作为**冷创建、热只读**的固定容量存储存在于私有
  `src/hot/world_hot_impl.h`（`HotWorld::Create` 在冷文件一次性
  `resize/assign`；热源只做 `size/data/begin/end/span/index` 读取，禁止增长/
  修改），以及 `src/runtime/ingress/hot_dispatch.h`（控制面冷方法维护，热查询
  为 const）。
- `HotWorld` 为 move-only，公共头持私有 `std::unique_ptr<Impl> impl_` 以稳定
  地址并隐藏实现；该指针不在热函数签名中出现。允许范围由
  `scripts/check_module_boundaries.py` 的 R9 规则精确限定。
- R9 例外是文件/方法级精确白名单，不是全局放开 `std::vector` 或智能指针；
  环境与内存纪律的其他禁项仍适用于这些文件。

## 3. 能力与预算声明

本层不提供通用 capability manifest、反射或注册表，也不预造 Storage/HTTP/FS/
Ownership 端口。实际能力与预算由固定配置和类型系统声明：

| 声明项 | 位置 | 语义 |
|---|---|---|
| 列集合与类型 | `HotColumn`（Flags/Health/LifeState/DamageTaken/DamageDealt/LastEventTick）、`HotColumnTypeOf`、`HotWorldConfig::column_mask` | 固定六列；类型不匹配或越界返回空 span；`column_mask` 保留且必须为 0；不存在的 Pos/Vel/OwnerRow/Accumulator/TickFlags 列没有 API |
| 阶段与事件 | `HotPhase`、`BeginTick`/`ApplyCommands`/`RunObservers`/`EndTick`；观察者/定时器注册到固定表 | 固定阶段顺序与每 tick 至多一次观察者；无通用事件 kind/反射系统 |
| 容量预算 | `HotWorldConfig{max_commands, arena_bytes, max_timers, timer_buckets, max_observers}`；`HotCommandSink::Push` 返回 bool；`HotTickArena::Alloc` 返回空 span | 固定容量、溢出 fail-closed（计数/状态码），无堆回退或驱逐；创建时校验并一次性冷分配 |
| 列/行预算 | `HotWorld::Create(..., slot_metas, player_rows)` 与 `RowCount`/`PlayerRowCount` | 行数/玩家行由稳定 `SlotMeta` span 决定；创建时校验严格递增、界内与 u32 范围，宽算防溢出 |
| 命令/错误预算 | `HotCommand` 固定宽度/opcode 枚举、`HotStatus`、`HotTickReport` 计数 | 参数/opcode/row/世代/epoch 校验失败按 stale/invalid/overflow 计数；热路径不格式化字符串 |
| 派发预算 | `template_ingress` 的 `queue_capacity`/能力表（冷配置）+ `HotDispatch` 派生表 | 队列/订阅在冷控制面配置；热派发只做预计算表查找、缓存校验与 handler 遍历，逐事件语义不变 |

失败关闭规则：缺列、类型不匹配、容量满、非法参数、阶段错误、陈旧命令、arena
越界均返回空 span、`HotStatus` 或报告计数；不分配、不静默改写、不抛异常。

## 4. 示例与测试覆盖

| 场景 | 位置 | 只使用的表面 | 覆盖重点 |
|---|---|---|---|
| 事件聚合 | `tests/hot/test_hot_scenarios.cpp`：`s1_event_aggregation_exact` | ingress handler 用 `HotWorld::View()` + `HotCommandSink::Push`；observer 用 `HotView` 读六列/世代并计算 checksum；timer 回调只读 view + Push | 多 tick 的伤害/状态聚合、陈旧/非法/溢出计数、行 detach/rebind 世代、epoch 失效、惰性清零、定时器；稳态 tick 在 `ScopedAllocCount` 下 0 分配 |
| ingress 派发等价 | 同文件 `s1_ingress_dispatch_equivalence` | `IngressRuntime::Install/Subscribe`（冷）→ `EmitEvent`（`IngressHandlerRef`）在 handler 内使用 `HotView`/`Sink` | 热派发与直接 handler 的等价性；`template_hot` 本身不依赖 ingress（仅测试 target 链接） |
| 玩家/实体遍历 | 同文件 `s2_tick_world_matrix_and_timer_variant` | observer 只读 `HotView` 的 Flags/Health/Damage 等列并 `Push(AddDamageTaken)`；timer 变体自续 `AddTimer`；固定 arena `Alloc` | P/E/H 矩阵与 timer 变体；稳态 tick 0 分配 |
| 热 tick 失败/溢出 | `tests/hot/test_hot_tick.cpp`：`zero_allocation_hot_tick_and_failure_paths` | 全阶段 API、`Sink::Push`、`AddTimer`/`CancelTimer`、`HotTickReport` | 命令溢出、arena 对齐/容量溢出、timer 池满/取消、重复阶段调用均 0 分配/0 字节 |
| ingress 热派发分配门禁 | `tests/ingress/test_ingress_runtime.cpp`：`TestHotDispatchZeroAllocation` | `IngressRuntime::EmitEvent/PostEvent/DrainSafePoint` + `IngressHandlerRef` | warm-up 后 Intercept inline + Observe inline/deferred 热派发 0 分配 |
| 原地 kernel 分配门禁 | `tests/protocol/test_protocol_commit.cpp`：`inplace_hot_paths_allocate_zero_on_success_and_rejections` | `InPlaceProtocolKernel::try_write/try_commit` | 成功、拒绝、陈旧与域拒绝路径 0 分配；旧 copy-commit kernel 兼容保留 |

共同模式：**冷注册/冷创建 → 热 tick/事件只读 `HotView` 与受限 `Sink`/arena →
边界冷格式化错误**。`HotWorld` 创建/销毁与测试准备在计数区外的一次性冷分配是
允许的；示例不承诺实际服务器缓存命中或每 tick 时间阈值。

## 5. 借用、所有权与生命周期

- `HotView`、`HotCommandSink`、`HotTickArena` 及其中的 `std::span`/指针都是借用
  句柄，只在当前调用/tick 内有效；不得缓存到下一 tick、回调返回后或 `HotWorld`
  销毁后。`HotView`/`Sink` 在 `HotWorld` 上以 `STRICT_LIFETIMEBOUND` 标注；
  `HotWorld::Create` 的 `SlotMeta` span 标 `STRICT_LIFETIMEBOUND`，调用方须保证
  协议内核的 `slot_metas()` 存储比 `HotWorld` 活得久。
- `HotWorld` 为 move-only；移动后底层 `Impl` 地址由 `unique_ptr` 转移保持稳定。
  调用方不得在 `HotWorld` 销毁后使用任何借用句柄或旧列指针。
- 身份/存活/epoch 的唯一权威是协议内核的 `SlotMeta`/`Epoch`；`HotWorld` 只读其
  span，在创建/绑定时复制/清理热列并按 `SlotMeta` 惰性重置，不构造第二套
  handle/generation 签发。`TimerHandle` 是热世界固定池的独立世代句柄。
- 回调 context 是裸 `void*`，生命周期由调用方拥有并覆盖注册期；
  `HotObserver`/`HotTimerCallback` 为 `noexcept` 函数指针，回调内异常会
  terminate（热核内无 try/catch）。
- 不承诺调用方违约时的零悬垂：提前销毁 kernel/context、缓存借用 span 或回调后
  继续使用 view 仍可造成悬垂；热世界不做运行时存活性守卫。
- 已知边界：对 moved-from `HotWorld` 调用 `View()` 时 `impl_ == nullptr` 返回
  全空 `HotView`，其 `CurrentEpoch()`/`Context()`/`Column<T>()` 未对空指针做保护；
  `Generation()`/`Live()`/`PlayerRows()` 因计数 0 安全，`HotWorld` 自身访问器有
  空 impl 保护。正常生命周期不触发，调用方不得在 moved-from 世界读列/epoch/
  context；`template_hot` 不进入生产链接线。

## 6. 反例与正确替代

| 反例 | 为什么不允许 | 正确替代 |
|---|---|---|
| handler 中构造 `std::map`/`unordered_map`、按事件查控制面表 | 节点分配、指针追逐、每事件不可控延迟，绕过控制面权威 | 冷侧注册进固定表/预计算数组；热路径用稠密 `row`/枚举或 `HotDispatch` 只读表 |
| 每事件 `std::string`/`string_view` 拼接、`std::format`、日志 | 堆分配/格式化/IO 锁 | 热路径返回紧凑 `HotStatus`/`HotTickReport` 计数，边界冷格式化 |
| 回调存 `std::function`/`shared_ptr`/捕获 lambda，或观察者对象图/虚接口 | 类型擦除/堆对象/引用计数/虚调用，生命周期不清 | `noexcept` 函数指针 + `void*` context，固定观察者表，注册顺序稳定 |
| 热 tick 内 `new/delete/malloc/free`、`std::vector` 增长、`reserve/resize/assign` | 堆分配/异常/不可控延迟 | 创建期固定容量，热路径 `std::span`/索引；溢出 `Push=false`/空 span + 计数 |
| `try/catch/throw` 放在热核心或跨回调传播异常 | 破坏无异常逃逸契约 | 热 API 全 `noexcept`；校验先于应用，错误用状态码；异常隔离仅在冷边界 |
| 热 handler/tick 内读 `std::chrono`/`gettimeofday`/`getenv`/文件/控制台 | 时钟/环境/IO 属于冷边界，可能 syscall/字符串/格式化 | `HotTickContext` 由组合根在边界采样传入，热路径只用值 |
| 暴露/保存引擎或 SDK 指针 | 把游戏 ABI/生命周期/线程假设带进内核 | 冷边界翻译成 `SlotMeta`/`EntityHandle`/`Epoch`/紧凑命令值 |
| 公共热头暴露 `HotWorld::Impl*`、可变列指针、`IngressRuntime*` | 绕过只读/容量/身份校验，破坏单一权威 | 只给 `HotView`（const span/只读 SlotMeta）、`Sink`、arena，实现私有 |
| 把 `HotView`/`std::span`/`HotCommandSink` 跨 tick 存进观察者/队列 | 借用对象在 tick/销毁后失效 | 当 tick 内使用；跨 tick 状态放调用方自有长期对象或正式固定池 API |
| 预造 Storage/HTTP/FS/Ownership 端口或通用插件/反射清单 | 非目标，增加虚调用/间接层且无真实业务 | 只用 `HotWorldConfig`/列枚举/容量与固定回调；新能力走设计评审 |
| 以 batch span/批量 Observe API 作为初期契约 | 会改变逐事件语义，当前无该 API | 保持逐事件 `IngressHandlerRef` 与命令缓冲 |

## 7. 验证与限制口径

- **职责**：提供固定容量、可预测的接口与静态/分配纪律，避免模板自身因每事件
  map、分配、虚调用、整拷贝或指针追逐引入停顿；下游装配与缓存局部性由下游负责。
  本层不做性能调优，不设性能阈值或硬性能门禁。
- **分配门禁**：上表测试覆盖成功/拒绝/stale 路径的 0 分配；冷创建与热表控制面
  维护在计数区外。可选基准 `template_hot_bench`（`TEMPLATE_BUILD_HOT_BENCH=ON`）
  只作结构性观察，见 `bench/hot/README.md`。
- **R9 静态门禁**：规则、精确例外与正反自测见 `scripts/check_module_boundaries.py`；
  R9 是剥注释/字符串后的文本 + include 规则，不是语义证明。已知残余包括冷方法
  例外按方法名匹配、跨行 token 与 `using namespace std;` 可漏报，以及
  `run_clang_tidy.py` 折叠重复 TU 时未比较 flags；当前 8 个热文件 0 违规，由
  分配计数、ASan、`noexcept`/`static_assert`、差分测试与审查补充。
- **未验证/不承诺**：无 PMU/L1/LLC/分支/dTLB 数据；benchmark 的 ns/tick 依赖宿主
  与空载短窗口，不构成阈值或验收线；no C++ refinement、零悬垂或零开销宣称；
  `template_hot` 默认不进生产链接线；不存在批量 Observe API。
