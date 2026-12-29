# 租约 / 条目级细化模型（第十组）— SPEC

本文件是 [`formal/leases/lean/`](lean/) 的规格、C++ 手工对应与边界说明。它把
`IngressInstallLease`/`IngressSubscription` 生命周期与 `EngineBinding` watch 的
可观察行为抽象成一个**独立的**观察状态机；不替代旧的 `formal/ingress` 模型，也不
作为生产实现的替代验证。

> **这不是 C++ refinement。** 模型与
> [`engine_ingress.h`](../../include/template_ext/engine_ingress.h)、
> [`ingress_runtime.cpp`](../../src/runtime/ingress/ingress_runtime.cpp)、
> [`engine_binding.h`](../../include/template_ext/engine_binding.h)、
> [`sourcemod_engine_binding.cpp`](../../src/binding/sourcemod_engine_binding.cpp)
> 之间只有人工抽象对应与可观察状态论证；没有 simulation/refinement 机器检查，不证明这些
> C++ 实现满足模型。内存、`weak_ptr`、引用计数、真实析构顺序、线程/锁、回调重入（L2）、
> ABI、机器整数、性能与业务均不在模型内；不声称无 UAF/零悬垂/无数据竞争。

## 1. 范围与 C++ 手工对应

只建模租约层次的可观察生命周期：当前 install / 订阅条目 / binding watch 是否存在、租约是否
仍持有所有权、单调分配的 id、runtime/binding 代号，以及谁能使哪个注册失效。模型只保留
**一个 ingress 当前 install**（单 hook point 投影）和**一个 binding 当前 watch**；不保留
多 hook point、队列、provider、能力解析器、事件派发与业务回调。

行号基于基线 `3800fe3`（只读参考；本任务不改 C++）：

| 模型 | C++ 对应 | 手工抽象 / 边界 |
|---|---|---|
| `RuntimeState.alive/gen` | `EngineIngress::lease_link_` 的 anchor owner 存活；`IngressRuntime::Impl` 生命周期（`engine_ingress.h:637-654,933-941`） | 抽象成 `alive : Bool` + 递增 `gen : Nat`；`DisarmLeases()` 对应 `alive := false`；不建模 anchor 的 `shared_ptr` 控制块或 `weak_ptr::lock()` |
| `RuntimeState.installed`、`lastToken` | `Impl::hooks_`、`last_generation_`（`ingress_runtime.cpp:399-566,922,926`） | 单 hook point 当前记录，`active` 在存在时恒为 `true`；`lastToken` 是**本代**已分配的最大 install generation，新 token 为 `+1`；不建模 `HookPointId`/`SessionGeneration`/`HookToken` 字段、多 hook、provider 事务/回滚、quarantine、能力解析、generation 耗尽 fail-closed |
| `RuntimeState.entries`、`lastEntry` | `Installed::subscriptions` 与 `next_entry_id_`（`ingress_runtime.cpp:548-565,608-662,922,926-927`） | 每条 `Entry{entryId, token, cap, handler}`；`entryId` 本代单调不复用；同 `handler`/`cap` 可有多条 sibling；不建模 `handler` 指针/shim、capability 强类型、排序/去重、`Install` 时由 handler 隐式创建的订阅条目（C++ 有 lease 无单独 `IngressSubscription` 的部分） |
| `subscribeState`、`rawUnsubscribeEntry`、`rawUnsubscribeAgg` | `Subscribe` / private `UnsubscribeEntry` / `Unsubscribe`（`ingress_runtime.cpp:608-689`） | `Subscribe` 要求当前 active token 且 `cap ∈ installed.caps`；精确删除只匹配 `(entryId, token)` 的单条；旧聚合 `Unsubscribe(token, handler)` 保留并删除当前 token 下所有匹配 handler 的条目；不建模 `in_dispatch_` 重入 `Conflict`、空 handler/畸形 capability 的 `InvalidArgument`、错误文本与 `Result` 负载 |
| `InstallLease`、`installState`、`installUnbindState`、`installReleaseState` | `IngressInstallLease`（`engine_ingress.h:416-452,777-891`）、`IngressRuntime::Install`（`ingress_runtime.cpp:953-961`） | `armed/token/ownerGen` 对应 `armed_/token_` 与 anchor 所属代；析构与 `Unbind` 在模型都走 `installUnbindState`（无重入 `Conflict`、provider 失败、异常）；`Unbind` 的 `NotFound` 归一为安全 no-op；`Release` 清所有权并返回 token（model 用 `.okToken`，空租约用 `.ok` 表示无 token） |
| `SubscriptionLease`、`subscribeState`、`subUnbindState`、`subReleaseState` | `IngressSubscription`（`engine_ingress.h:373-414,656-775`） | `armed/token/entryId/ownerGen`；析构=`Unbind`；仅删除该 lease 的 `(token, entryId)`；`NotFound` 归一 ok 并 disarm；模型无 `Conflict` 保持 armed 的分支 |
| `BindingState`、`WatchLease`、`watchState`、`watchUnbindState`、`watchReleaseState` | `EngineEventLease`（`engine_binding.h:69-111,194-274`）、`SourceModEngineBinding::WatchEvents/UnwatchEvents/UnwatchEventsIfCurrent/NextWatchId`（`sourcemod_engine_binding.cpp:91-151`） | 单 binding 当前 watch；`alive/gen` 对应 anchor owner 存活/代；`current : Option Watch{watchId, callback}`；已有 watch 时 `Conflict` 且原 watch/callback 不变；`UnwatchEvents` 是无条件 raw 清除；lease `Unbind` 仅 `watchId == current.watchId` 且 owner 活时清除；`Release` 保留 watch；不建模空回调 `InvalidArgument`、`Permission`、注册异常回滚 `Internal`、`EngineEventCapabilities`、真实 listener/hook、`NextWatchId` 的 `uint64` 回绕到 1 |
| `teardownRuntimeState`、`teardownBindingState`、`newRuntimeState`、`newBindingState` | `IngressRuntime::~`（`ingress_runtime.cpp:933-941`）、`EngineBinding::~`/`DisarmLeases`（`engine_binding.h:175-186`）、`SourceModEngineBinding::~`（`sourcemod_engine_binding.cpp:77-84`） | 析构/disarm 抽象为清 `alive` 与当前 install/entries/watch，**不主动改写调用方 lease**（与 C++ anchor owner 置空一致）；重建增加 owner 代号并重置本代计数器（与 C++ 每实例计数器一致）；不建模 C++ 成员真实析构顺序、provider teardown、异常/嵌套析构或地址复用 |
| `Slot a/b/c`、lease 表 | 调用方持有的 C++ 局部 lease 对象 | 每个家族三个抽象变量槽；不是 C++ 容器/引用计数。动作 `install/subscribe/watch` 要求目标槽为空（模型放置前提，不是 C++ 的 `Install/Subscribe/WatchEvents` 错误分支）；move 动作显式建模源→目标转移与目标旧值先 unbind；`Release` 后可再 move/destroy |

本组为 `IngressInstallLease`/`IngressSubscription` 生命周期 wrapper、条目级
`UnsubscribeEntry` 与 `EngineBinding`/`EngineEventLease` 提供抽象状态模型与证明；但
“真实 C++ wrapper/弱引用/析构时序未证”的边界仍然成立。旧 `formal/ingress` 的
Install/Uninstall/聚合 Unsubscribe 模型（355 theorem/lemma）不被本组替代、不重证；
本组不 import 任何旧模型，旧模型也不 import 本组。

## 2. 抽象类型、状态与初态

Lean 文件：[`lean/Leases/Core.lean`](lean/Leases/Core.lean)（另见
[`Invariant.lean`](lean/Leases/Invariant.lean)、[`Safety.lean`](lean/Leases/Safety.lean)、
[`Examples.lean`](lean/Leases/Examples.lean)、[`Defects.lean`](lean/Leases/Defects.lean)）。

```text
Slot      = a | b | c                       -- 三个调用方抽象槽
Reply     = ok | okToken n | okEntry n | okWatch n
          | notFound | conflict | invalidArgument | unavailable
Install   = { token : Nat, caps : List Nat, active : Bool }
Entry     = { entryId, token, cap, handler : Nat }
Runtime   = { alive : Bool, gen : Nat, installed : Option Install,
              entries : List Entry, lastToken, lastEntry : Nat }
Watch     = { watchId, callback : Nat }
Binding   = { alive : Bool, gen : Nat, current : Option Watch, lastWatch : Nat }
InstallLease      = { armed : Bool, token, ownerGen : Nat }
SubscriptionLease = { armed : Bool, token, entryId, ownerGen : Nat }
WatchLease        = { armed : Bool, watchId, ownerGen : Nat }
State     = { rt : Runtime, bd : Binding,
              installLeases, subLeases, watchLeases : Slot → 对应 lease }
```

初态 `init`：runtime 与 binding 都 `alive = true`、`gen = 1`，无 install/entries/watch，
`lastToken = lastEntry = lastWatch = 0`，所有 lease 槽为空（`armed=false` 且字段 0）。
`Entry` 的 `cap`/`handler` 仅作不透明标识用于 membership 与同 handler sibling 见证，不比较
指针或强类型值。

模型不另存“旧 token/旧 watch 历史列表”：历史身份由本代单调递增的 `lastToken`/
`lastWatch`/`lastEntry`、当前 install/watch 记录以及 lease 内保存的旧 token/entryId/
watchId/ownerGen 共同编码；这足以证明新分配 id 严格大于本代全部旧 id、旧 lease 不等于
当前注册，以及跨代 ownerGen 隔离。跨代后计数器按 C++ 每实例语义重置，故数值可碰撞，
但旧 `ownerGen` 与新一代 `gen` 必然不等。

`newRuntime`/`newBinding` 只在对应 owner 已 dead 时成功，`gen+1` 并把本代计数器清零；
旧 lease 仍保留旧 `ownerGen`/旧 id，因此即使新实例的 id 从 1 重新开始，旧 lease 的
`ownerGen == owner.gen` 检查也失败。这与 C++ 每实例 `last_generation_`/`next_entry_id_`/
`last_watch_id_` 重置一致。代内的 id 严格按 `+1` 分配，不复用；代间数值可复用，安全由
owner 代号隔离（`Examples.wLate*` 与 `Defects.wGenCollision*` 专门使用数值碰撞见证）。

## 3. 动作、分支顺序与返回值

[`Core.lean`](lean/Leases/Core.lean) 的 `Action`/`step` 共 23 个动作，`run` 执行有限动作表。
所有动作只产生观察状态与 `Reply`；错误/无效果分支保持状态（除寄主自身 armed 状态按 lease
语义清除外）。

| 动作 | 语义（主分支） | 失败/边界分支 |
|---|---|---|
| `install slot caps` | runtime 活、当前无 install、目标槽空、`caps ≠ []`：分配 `tok=lastToken+1`，写 `installed={tok,caps,active=true}`、清空 entries、`lastToken=tok`，槽 lease armed(tok, gen)，返回 `okToken tok` | dead→`unavailable`；空 caps→`invalidArgument`；已有 install→`conflict` 保持原状态；槽非空→`invalidArgument`（模型放置前提） |
| `uninstall tok` | raw：当前 active install 的 token 精确等于 `tok` 时清除 install 与所有 entries，返回 `ok` | 其它→`notFound` 恒等 |
| `subscribe slot tok cap handler` | runtime 活、当前 active install token=`tok` 且 `cap ∈ caps`、目标槽空：分配 `eid=lastEntry+1`，追加 `Entry{eid,tok,cap,handler}`，写槽 lease armed(tok,eid,gen)，返回 `okEntry eid` | dead→`unavailable`；token/cap 不匹配→`notFound` 恒等；槽非空→`invalidArgument` |
| `unsubscribeEntry tok eid` | raw：当前 active token=`tok` 且存在 `entryId=eid∧token=tok` 时只删这一条，返回 `ok` | 其它→`notFound` 恒等 |
| `unsubscribeAgg tok handler` | raw：当前 active token=`tok` 且有匹配 handler 条目时删除当前 token 下全部匹配 handler 的条目，返回 `ok` | 其它→`notFound` 恒等 |
| `subUnbind slot` / `subDestroy slot` | armed 且 `rt.alive ∧ ownerGen=rt.gen`：调用 `rawUnsubscribeEntry(token,entryId)`，清除槽 lease，返回 `ok`（`NotFound` 归一） | 未 armed→恒等；owner dead/旧代→只清槽 lease，不碰 runtime/entries，返回 `ok` |
| `subRelease slot` | armed 时只清槽 lease，entries 与其余状态不变，返回 `ok`；之后调用方负责 raw 清理 | 未 armed→恒等 `ok` |
| `installUnbind slot` / `installDestroy slot` | armed 且 owner 活且代匹配：调用 `rawUninstall(token)`，清槽 lease，返回 `ok`（`NotFound` 归一） | 未 armed→恒等；owner dead/旧代→只清槽 lease；token 已非当前→raw `notFound`，不拆新装 |
| `installRelease slot` | armed 时清槽 lease，保留 install/entries，成功返回 `okToken token` | 未 armed→`ok`（无 token） |
| `watch slot callback` | binding 活、当前无 watch、目标槽空：分配 `wid=lastWatch+1`，设 `current={wid,callback}`、`lastWatch=wid`，槽 lease armed(wid,binding.gen)，返回 `okWatch wid` | dead→`unavailable`；已有 watch→`conflict` 恒等（原 watch/callback 不变）；槽非空→`invalidArgument` |
| `unwatch` | raw：binding 活且有 current 时清除 current，返回 `ok`；无 watch 时也为 `ok` | dead→`ok` 恒等（invariant 下 current 已 none） |
| `watchUnbind slot` / `watchDestroy slot` | armed 且 `bd.alive ∧ ownerGen=bd.gen`：若 `current.watchId=lease.watchId` 清 current，清槽 lease，返回 `ok` | 未 armed→恒等；owner dead/旧代→只清槽 lease；watchId 非当前→只清槽 lease，不拆新 watch |
| `watchRelease slot` | armed 时只清槽 lease，保留 current，返回 `ok` | 未 armed→恒等 |
| `moveInstall/moveSub/moveWatch src dst` | `src=dst` 恒等；否则先对 `dst` 旧 lease 执行对应 unbind（C++ move-assignment 先释放旧值），再把 `src` lease 移到 `dst`、清空 `src` | 目标旧 lease 若 armed/有效会先撤销其注册；move 动作自身返回 `ok` |
| `teardownRuntime` | alive 时置 `rt.alive=false`、`installed=none`、`entries=[]`；lease 不改写 | 已 dead→恒等 `ok` |
| `newRuntime` | dead 时置 alive、`gen+1`、计数清零、无 install/entries；lease 不改写 | 已 alive→`conflict` 恒等 |
| `teardownBinding` | alive 时置 `bd.alive=false`、`current=none`；lease 不改写 | 已 dead→恒等 `ok` |
| `newBinding` | dead 时置 alive、`gen+1`、`lastWatch=0`、无 current；lease 不改写 | 已 alive→`conflict` 恒等 |

模型不包含 C++ 的 `in_dispatch_`/重入 `Conflict`（lease `Unbind` 会保持 armed 的分支）、
provider/异常/分配失败、`quarantine`/`FaultedToken`、注册回滚、`InvalidArgument` 指针校验、
`Permission` 等；`Install` 失败/`Quarantine`、`Conflict` 保持 armed 都不是本抽象迁移。C++
中 `UnsubscribeEntry` 是 private 原语，本模型把它同时作为 raw `Action` 暴露以便单独证明
条目精确性；`subUnbindState` 只在 owner/代匹配时调用它。

## 4. 不变量、迁移保持与证明义务映射

[`Invariant.lean`](lean/Leases/Invariant.lean) 定义并证明：

- `RuntimeInv`：`gen>0`；当前 install（若有）`active=true`、`token>0`、`token≤lastToken`、
  `caps≠[]`；无 install 时 entries 为空；每条 entry 属于当前 active install token；
  entry id 列表 `Nodup`；每条 `0<entryId≤lastEntry`；`alive=false` 时 install/entries 已清空。
- `BindingInv`：`gen>0`；当前 watch（若有）`0<watchId≤lastWatch`；`alive=false` 时
  `current=none`。
- `LeaseInv`：每个 install/sub/watch 槽的 armed 形状（armed 当前提/空闲清零）；不变量不含
  C++ 的引用计数、控制块或物理析构。
- `init_inv`、`inv_step`（对任意 23 个动作）、`run_inv`（任意有限动作表）、`reachable_inv`
  （所有 `Reachable` 状态满足 `Inv`）。覆盖全部动作的逐动作保持，**不依赖可达性**的一般
  迁移保持 `inv_step` 与任意有限执行的 `run_inv`。

义务 → 主要定理（全部在 `Safety.lean` / `Examples.lean` / `Defects.lean`）：

| 义务 | 代表性定理 |
|---|---|
| 1. 订阅条目精确性 / sibling / 重复 / 聚合保留 | `rawUnsubscribeEntry_success_only_target`、`rawUnsubscribeEntry_success_preserves_sibling`、`subUnbind_sibling_preserved`、`subUnbindState_entries_of_armed_valid`、`rawUnsubscribeEntry_notFound_identity`、`rawUnsubscribeEntry_repeat_notFound`、`subUnbind_repeat`、`rawUnsubscribeAgg_success_preserves_other`、`rawUnsubscribeAgg_success_entries` |
| 2. Install token 新鲜性 / 旧 lease 隔离 / 当前撤销 | `installState_success_eq`、`installState_success_fresh`、`installUnbindState_ownerGen_ne_no_effect`、`installUnbindState_stale_token_rt`、`installUnbindState_armed_false`、`installUnbind_repeat` |
| 3. Watch id 新鲜性 / 冲突保持 / 旧 lease 隔离 | `watchState_success_eq`、`watchState_success_fresh`、`watchState_conflict`、`watchUnbindState_ownerGen_ne_no_effect`、`watchUnbindState_stale_watch_bd`、`watchUnbind_repeat`、`rawUnwatch_idempotent` |
| 4. Release vs Unbind / 析构 / move | `installReleaseState_okToken`、`installReleaseState_rt`、`installDestroy_after_release`、`subReleaseState_entries`、`subDestroy_after_release`、`watchReleaseState_bd`、`watchDestroy_after_release`、`moveInstallState_effect`、`moveInstall_then_source_destroy`、`moveSubState_effect`、`moveSub_then_source_destroy`、`moveWatchState_effect`、`moveWatch_then_source_destroy` |
| 5. teardown/disarm 与 late lease、新实例隔离 | `teardownRuntime_clears`、`newRuntime_generation_inc`、`teardownBinding_clears`、`newBinding_generation_inc`、上述三个 ownerGen 隔离定理，以及直接组合它们的 `old_installLease_after_newRuntime_no_effect`、`old_subLease_after_newRuntime_no_effect`、`old_watchLease_after_newBinding_no_effect`；具体跨代 id 碰撞正例 `wLate*` |
| 6. 不变量 / 单调性 / 逐动作与任意有限执行 | `init_inv`、`inv_step`、`run_inv`、`reachable_inv`、`subscribeState_success_fresh`（新 entryId = lastEntry+1 且大于全部旧 id）、`installState_success_fresh`、`watchState_success_fresh` |
| 7. 非空正例 | `Examples.lean` 的 6 组可达见证（下文 §5） |
| 8. 缺陷反例（可达） | `Defects.lean` 的 3 个缺陷变体（下文 §5） |

## 5. 非空正例与可达缺陷反例

全部 `w*_reachable` 用具体动作表 + `rfl` 从 `init` 可达；末态字段比较用内核 `decide`
（没有 `native_decide`）。

- **D1 `wSiblings`**：安装后订阅两个同 `handler=7/cap=1` 的 sibling（entry 1、2）；
  raw `unsubscribeEntry 1 1` 后只剩 `entry2`；再次 raw 删除返回 `notFound`（`wSiblings_entries_eq`、
  `wSiblings_sibling_kept`、`wSiblings_first_removed`、`wSiblings_repeat_notFound`）。
- **D2 `wReinstall`**：安装 token 1 → raw uninstall → 重装 token 2 → 新条目 entry 1(token 2)
  → `installDestroy` 旧槽 a；token 2 与新条目仍在（`wReinstall_install`、`wReinstall_new_entry`）。
- **D3 `wRewatch`**：watch id 1 → raw unwatch → watch id 2(callback 22) → `watchDestroy`
  旧槽 a；current 仍为 watch 2（`wRewatch_current`、`wRewatch_last`）。
- **D4 `wRelease`**：install/sub/watch 三个 lease 都 `Release` 后析构；token 1、entry1、
  watch id 1(callback 9) 全部保留且三个槽已 disarmed（`wRelease_*`）。
- **D5 `wLate`**：旧代安装/订阅/watch → runtime teardown/new（gen 1→2，token/entry id 都重新
  从 1 开始）→ 新代安装/订阅；binding teardown/new（gen 1→2，watch id 重新 1）→ 新 watch；
  再 `installDestroy`/`subDestroy`/`watchDestroy` 旧槽 a/b/c。**即使 id 数值全部碰撞**，新
  install(token 1)、新 entry(entry 1)、新 watch(watch 1,callback 99) 仍保留
  （`wLate_runtime_gen`、`wLate_install_stays`、`wLate_entry_stays`、`wLate_binding_gen`、
  `wLate_watch_stays`）。
- **D6 `wMove`**：分别把 install/sub/watch lease 从源槽 move 到空目标槽，再析构源槽；
  destination 仍 armed 且 token/entry/watch 保留，源槽为空（`wMove_*`）。

可达缺陷变体（每个都从 `init` 可达前态，且与主模型同前态结果不同）：

- **Defect A**（`defectSubUnbindState`）：subscription unbind 先查目标 entry 的 handler，再按
  `(token, handler)` 聚合删除。前态 `wTwoSubs` 有同 handler 两个 sibling；缺陷后 entries 为空，
  主模型保留 `entry2`（`defect_sub_aggregate_loses_sibling`、`main_sub_keeps_sibling`）。
- **Defect B**（`defectInstallUnbindState`）：install unbind 只查 `alive` 不查 `ownerGen`。
  前态 `wGenCollision` 为 gen 1 旧 lease 与 gen 2 新 install（token 数值都为 1）；缺陷后新
  install 被拆成 `none`，主模型保留 token 1（`defect_owner_ignored_removes_new_install`、
  `main_owner_check_keeps_new_install`）。
- **Defect C**（`defectWatchUnbindState`）：watch unbind 查 owner 代但不查 `watchId`。
  前态 `wOldWatch` 的旧 watch id 1 lease 仍 armed，而 current 已是 watch id 2；缺陷后 current
  被清空，主模型保留 `watch2cb22`（`defect_watch_id_ignored_removes_new_watch`、
  `main_watch_id_check_keeps_new_watch`）。

## 6. 未建模与不夸大边界

1. **不是 C++ refinement**：没有把 C++ 的每一步/内存状态映射到模型，不证明
   `IngressRuntime`/`SourceModEngineBinding`/provider 实现正确。
2. **内存/引用计数/真实析构**：不建模 `shared_ptr<LeaseLink>`/`weak_ptr` 控制块、锁、引用
   计数、物理析构顺序、异常/嵌套析构、对象地址复用、`DisarmLeases` 与成员析构的交互、
   UAF/悬垂/数据竞争。`ownerGen/alive` 只是可观察的安全守卫抽象；晚到 lease 的安全结论是
   模型内 no-op 定理，不是 C++ 内存安全证明。
3. **并发/重入**：不建模线程、锁、原子序、回调重入 L2 契约、handler dispatch 中的
   `Conflict`、`Release` 回调内允许/其它禁止规则；模型没有 `in_dispatch_`。
4. **C++ 边界分支**：不建模多 hook point、真实 `HookToken` 字段/能力解析/provider 事务与
   回滚、quarantine/`FaultedToken`、异常/分配失败、`Permission`/空回调/`Internal` 注册失败、
   空/畸形 handler/capability、错误消息、`Result` 负载、`uint64` 溢出/回绕、generation
   耗尽。`NextWatchId` 的 `0` 保留/回绕逻辑不在模型；`Slot` 是抽象调用方变量且返回动作要求
   空槽，不是 C++ 对象构造/赋值时序的完整模型（move-assignment 的目标旧值 unbind 另用
   `move*` 动作显式建模）。
5. **队列/派发/业务**：不建模有界事件队列、Emit/Post/Drain、verdict、provider hook 执行、
   `EngineEventCallback` 负载、`EngineSink`/日志或批量 Observe；不建模能力集合的
   `Nodup`/排序/去重（`caps` 仅 membership）。
6. **未重证/不替代**：不改、不 import 也不重新证明旧模型（含 `formal/ingress` 的 355
   theorem/lemma、`formal/tasks`、`formal/apply-bridge`）。旧模型对 Install/Uninstall/聚合
   Unsubscribe 的结论仍有效，但不是本组 C++ wrapper/条目细化定理的替代；本组也不声称
   热路径性能/缓存/布局。
7. **不声称**：无 UAF、零悬垂、无泄漏、无数据竞争、真实回调安全、ABI 兼容、无整数溢出、
   业务正确、C++ refinement 或生产就绪。

## 7. 结果与边界

- Lean 结果与公理审计：[`lean/RESULTS.md`](lean/RESULTS.md)；源码与模块说明：
  [`lean/README.md`](lean/README.md)、本目录 [`README.md`](README.md)。
- 模型规模：172 条 theorem/lemma（Core 4、Invariant 58、Safety 57、Examples 35、
  Defects 18）；`Axioms.lean` 全量 `#print axioms`，只使用 P/C/Q 标准公理的子集
  （P+C+Q 103、P 50、P+Q 19），无 `sorry`/自定义 `axiom`/`native_decide`。
- 旧 `formal/ingress` 保持其独立模型与结论，不被本组重新证明或替代；本组不改变
  C++ 实现、不引入额外的生产行为，也不提供无 UAF、零悬垂、无数据竞争或生产就绪的
  证明。
