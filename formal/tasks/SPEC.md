# TaskExecutor / 取消 / TaskScope 抽象模型 — 规格（SPEC）

本文件是 `formal/tasks/lean/` 的规格。它对 C++ `WorkerPool`（实现
`TaskExecutor`）、`TaskHandle`、`TaskScope`、`CancellationToken` 的可观察协议建立
**抽象状态机**，定义安全性质 T1–T7，并给出正例、缺陷反例与边界。

> **这不是 C++ refinement。** 本模型与 C++ 没有机器检查的 simulation/refinement 关系，
> 只是手工抽象对应。不建模线程/锁/`std::atomic` 内存序、条件变量、真实阻塞的 `Join`、
> callable 捕获与异常内容、`shared_ptr` 引用计数、空句柄/moved-from、C++ 析构顺序/UB、
> `TaskScope` 的 RAII 作用域生命周期、物理时间/调度器/吞吐，也不连接任何 C++ 代码。
> 整数上界为无界 `Nat`，不证机器位宽/回绕/耗尽。没有活性/公平性证明（未做设计 §10.3
> 的可选公平扩展）。不建模 `EventSink`/日志/业务语义。

## 1. 定位与范围

* 参数化于队列容量 `cap : Nat` 与任务 id `Nat`；任意有限执行。
* 抽象池状态、有界 FIFO 队列、每任务五态、取消请求、根取消、scope 成员、`nextId`。
* 只证明安全性质 T1–T7（任意有限执行）与具体正例/缺陷反例；不证明 C++ 实现正确。
* 新模型独立于既有协议内核模型与 `formal/ingress`，**不 import 它们**；不修改任何旧模型。
* 机器证明与公理审计见 `lean/RESULTS.md`；完整构建/公理清单在各模块与 `Axioms.lean` 中。

## 2. 与 C++ 的对应（手工抽象）

C++ 源文件（行号仅作定位；实现语义以源码为准）：

* [`include/template_ext/executor.h`](../../include/template_ext/executor.h)：
  `CancellationToken`（30-89）、`TaskStatus`（91-104）、`TaskHandle`（106-185）、
  `TaskExecutor`（206-216）、`TaskScope`（224-298）。
* [`include/template_ext/worker_pool.h`](../../include/template_ext/worker_pool.h)
  （21-68）、`src/platform/worker_pool.cpp`（39-128、155-220）。
* `tests/test_worker_pool.cpp`、`tests/test_contracts.cpp`。

| 模型 | C++ | 对应/限制 |
|---|---|---|
| `PoolState.running/stopping/stopped` | `WorkerPool` 运行/停止中/已停止 | 不建模 `stop_`、`wake_`、线程数 |
| `queue : List Nat`（有界、`Nodup`） | `queue_`（`Entry{Task,state}`，容量 `capacity_`） | 不建模队列元素里的 callable/共享状态 |
| `tasks : Nat → Option TaskState` | 每任务 `TaskHandle::State::status`（原子） | 不建模原子/内存序；`none` = 从未提交 |
| `cancelReq : Nat → Bool` | per-task 子 `CancellationToken::State.cancelled` | 不建模 `shared_ptr`/父链深度；`ObserveCancel = cancelReq \|\| rootCancel` |
| `rootCancel : Bool` | `WorkerPool::token_` 根令牌 | `RequestStop` 取消根令牌 |
| `scopes : Nat → List Nat` | 一个 `TaskScope` 持有的句柄集合 | 一个 scope id 抽象一个 `TaskScope` 实例；不建模实例生命周期/`Clear` |
| `nextId : Nat` | `next_id_`（只增不复用） | 模型允许 `Submit(tid)` 任取新 id，`nextId := max nextId (tid+1)` |
| `ObserveCancel(s,t)` | `TaskHandle::Token().IsCancelled()` / worker 观察子令牌 | 仅 `cancelReq t || rootCancel`；不含“父链多层”抽象 |
| `terminal` | `Succeeded/Failed/Cancelled` | 结果值/异常内容不在模型 |

**C++ `Submit` 错误契约 → 模型错误**（`worker_pool.cpp:39-79`）：

| C++ `Result<TaskHandle>` 错误 | 模型 |
|---|---|
| `InvalidArgument "task is empty"` | 不建模（callable 为空的前提在模型外） |
| `Internal "task allocation failed"` | 不建模（分配失败/异常在模型外） |
| `Cancelled "worker pool is stopping"` | `Error.stopped`（池非 `Running`，状态恒等） |
| `Conflict "worker queue is full"` | `Error.full`（`cap ≤ queue.length`，状态恒等） |
| id 已存在/重用（模型显式 id） | `Error.alreadyExists`（状态恒等；C++ 内部单调分配保证不复用） |
| `Begin` 非队首/队列空 | `Error.notQueued`（状态恒等） |
| `FinishOk/FinishFail` 非 `Running` | `Error.notRunning`（状态恒等） |
| `ScopeAdd` 未知任务 id | `Error.noSuchTask`（抽象 `TaskScope::Adopt` 的空句柄 `InvalidArgument`） |

C++ 的 worker `Run()` 在持锁时决定 `Queued → Running` 或 `Queued → Cancelled`（已观察到
取消时不执行 callable）；运行中取消不抢占，任务协作返回后仍置 `Succeeded`，异常置
`Failed`（`worker_pool.cpp:155-220`）。模型：`Begin` 见 `ObserveCancel` 直接
`Cancelled`；`FinishOk` 可在 `cancelReq = true` 的 `Running` 任务上成功（对应协作返回）；
`FinishFail` 对应异常路径，但异常内容/处理器不建模。`RequestStop` 在持锁时对队列条目
CAS `Queued → Cancelled` 并清空队列、根令牌取消（`81-121`）↔ 模型 `Stop`（清队列、队列
任务置 `Cancelled`、`rootCancel := true`；`Running` 任务不动）。`Join` 真实阻塞等待 ↔ 模型
只记录“池非 `Running` 且无 `Running` 任务时 → `Stopped`”，其余为 stutter（见 T7 边界）。

`TaskHandle`：move-only、可空；析构只 detach；`RequestCancel` 终态 no-op；`Detach` 放弃
观察 → 模型 `DropHandle(tid)` 为纯 stutter（T7）。`TaskScope`：`Submit` 成功才保存句柄、
`Adopt` 拒绝空句柄、`CancelAll` 幂等非阻塞、析构 `CancelAll`、`Clear` 不取消 → 模型
`ScopeAdd`（对应成功 `Submit`/`Adopt` 的成员加入）、`ScopeClose`（对应 `CancelAll`/析构
的可见取消效果 + 成员清空）；`Clear`/不等待/析构时序不建模。

## 3. 抽象状态与初始状态

Lean 见 `lean/Tasks/Core.lean`。

```
PoolState   = running | stopping | stopped
TaskState   = queued | running | succeeded | failed | cancelled
Error       = full | stopped | alreadyExists | notQueued | notRunning | noSuchTask
Res α       = ok α | err Error

State = {
  pool      : PoolState
  queue     : List Nat          -- FIFO；队首为下一个可取任务
  cap       : Nat               -- 创建后不变
  tasks     : Nat → Option TaskState
  cancelReq : Nat → Bool
  rootCancel: Bool
  scopes    : Nat → List Nat    -- scope -> 成员任务 id
  nextId    : Nat
}
State.init cap = { pool := running, queue := [], cap, tasks := fun _ => none,
                   cancelReq := fun _ => false, rootCancel := false,
                   scopes := fun _ => [], nextId := 0 }
terminal st = st ∈ {succeeded, failed, cancelled}
ObserveCancel s t = s.cancelReq t || s.rootCancel
anyRunning s = 扫描 [0, s.nextId) 是否存在 tasks t = some running
```

## 4. 动作语义（全函数，显式返回）

动作标签：`submit tid | begin tid | finishOk tid | finishFail tid | requestCancel tid |
stop | join | scopeAdd scope tid | scopeClose scope | dropHandle tid`。
`exec s a : Res Unit × State`；`step s a := (exec s a).2`。

| 动作 | 前置/分支 | 成功效果 | 失败（状态恒等） |
|---|---|---|---|
| `Submit(tid)` | 池非 `Running` → `stopped`；`tasks tid` 已存在 → `alreadyExists`；`cap ≤ queue.length` → `full` | `queue := queue ++ [tid]`；`nextId := max nextId (tid+1)`；`tasks tid := queued`；`cancelReq tid := false` | 各错误分支状态完全恒等 |
| `Begin(tid)` | 仅当 `queue = t :: rest` 且 `t = tid`；否则 `notQueued` | `queue := rest`；若 `ObserveCancel s tid` 则 `tasks tid := cancelled`，否则 `tasks tid := running` | 非队首/空队列：状态恒等 |
| `FinishOk(tid)` | `tasks tid = some running` | `tasks tid := succeeded` | 其它状态：`notRunning`，恒等 |
| `FinishFail(tid)` | `tasks tid = some running` | `tasks tid := failed` | 其它状态：`notRunning`，恒等 |
| `RequestCancel(tid)` | `tasks tid = some st` 且 `st` 非终态 | `cancelReq tid := true`（任务状态不变） | 终态/未知 id：no-op（恒等） |
| `ScopeAdd(scope,tid)` | `tasks tid = some st` | 若 `tid ∉ scopes scope` 则加入；否则恒等 | 未知任务：`noSuchTask`，恒等；不取消/不改任务 |
| `ScopeClose(scope)` | 总是 ok | 对每个 `u ∈ scopes scope`：若 `tasks u = some st` 且 `st` 非终态则 `cancelReq u := true`（终态成员连 `cancelReq` 也不改）；`scopes scope := []`；其它 scope/非成员/任务状态不变 | — |
| `Stop` | 池 `Running` | 对原队列每个 `u`：`tasks u := cancelled`；`queue := []`；`rootCancel := true`；`pool := stopping`（若原状态存在 `Running` 任务）否则 `stopped` | 池已非 `Running`：no-op（幂等） |
| `Join` | 池非 `Running` 且 `anyRunning s = false` | `pool := stopped`；其它不变 | 否则 stutter（真实 C++ 阻塞/等待不建模） |
| `DropHandle(tid)` | 总是 ok | 无（恒等） | — |

建模说明：

* `Begin` 只作用于**队首**（C++ worker 从 `queue_.front()` 取）。设计 §10.3 写的是
  `Begin(tid)`；FIFO 取队首是具体化，T1–T7 的证明对象不变。
* `Stop` 在 `Running` 上清队列并置 `rootCancel`；`Stopping` 表示仍有 `Running` 任务
  （可能此前已 `Finish*` 完，直到 `Join` 才转 `Stopped`）。`anyRunning` 的扫描覆盖
  `[0,nextId)`，由 `Inv.bound` 保证完整。
* 终态任务上的 `RequestCancel`、`ScopeClose` 的终态成员是**严格恒等**（连 `cancelReq`
  也不改），对应 C++ `TaskHandle::RequestCancel` 在终态 no-op 与析构时对已完成任务
  不会再影响状态。
* `nextId` 是抽象 ghost：`Submit(tid)` 允许任意从未提交的 `tid`，成功时把上界推进到
  `max nextId (tid+1)`；之后同一 id 因已存在而不可重用（T5）。

## 5. 不变量 `Inv` 与 T1

Lean：`Invariant.lean:21`（`T1`）、`:27`（`Inv`）、`:510`（`inv_step`）、`:525`
（`trInv`）、`:531`（`mtrInv`）、`:538`/`:542`（`run_inv`/`reachable_inv`）。

```
T1 s  := s.queue.Nodup ∧ s.queue.length ≤ s.cap ∧
         ∀ t, t ∈ s.queue ↔ s.tasks t = some queued
Inv s := T1 s ∧
         (∀ t st, s.tasks t = some st → t < s.nextId) ∧
         (s.pool ≠ running → s.rootCancel = true) ∧
         (s.pool ≠ running → s.queue = [])
```

* **T1（状态合法）**：`T1` 对初始状态与每个动作保持，因而对任意有限执行成立：
  `t1_run`（`Safety.lean:18` 的 `t1_reachable` 等）。推论：`Queued` 任务恰在队列中
  一次（`queued_iff` + `Nodup`）；`Running` 不在队列（`running_not_mem_queue`）；
  终态不在队列（`terminal_not_mem_queue`）；队列长度 ≤ 容量。
* `Inv` 是归纳不变量；对任意有限执行成立：`run_inv` / `reachable_inv`
  （经 CSLib `Cslib.LTS.mtrInv_of_trInv`；真实 `MTr`/`TrInv`/`MTrInv`，非本地自写）。
  注意 `Inv` 不声称覆盖所有良构性（例如 `cancelReq` 只存在于已提交任务、scope 成员
  存在性等未列入 `Inv`，需要时由动作引理直接给出）。

## 6. T2–T7（任意可达状态 / 任意动作）

Lean 定理均在 `Safety.lean`：

* **T2 终态吸收与错误恒等**
  * `t2_terminal_absorbed`（:46）：`Inv s` 下任意动作不改变已终态任务的状态/结果。
  * `t2_begin_nonhead_identity`：`Begin` 非队首 → `err notQueued` 且恒等；
    `t2_finishOk_wrong_state_identity` / `t2_finishFail_wrong_state_identity`：非
    `Running` 的 `Finish*` → `err notRunning` 且恒等；
    `t2_requestCancel_terminal_identity`：终态上的 `RequestCancel` 整体恒等；
    `Submit` 的 `stopped/full/alreadyExists` 恒等见 `submit_stopped_eq`/
    `submit_full_eq`/`submit_dup_eq`（`Invariant.lean`）。
* **T3 终态来源**
  * `t3_cancelled_only_from_queued`（:218）：若动作后首次出现 `Cancelled`，则此前必为
    `Queued`（实际只经 `Begin` 见取消或 `Stop` 清队列）。
  * `t3_succeeded_only_from_running`（:353）、`t3_failed_only_from_running`（:487）：
    `Succeeded/Failed` 只能从 `Running` 产生（分别经 `FinishOk`/`FinishFail`）。
* **T4 取消隔离与根取消**
  * `t4_requestCancel_isolation`（:624）：`RequestCancel(t)` 只可能改 `t` 的
    `cancelReq`；所有任务状态与 `rootCancel` 不变；`u ≠ t` 的 `cancelReq u` 不变。
  * `t4_requestCancel_active`：非终态 `t` 上确实置位；终态为整体恒等（T2）。
  * `t4_rootCancel_visible`（:661）：`rootCancel = true` ⇒ 对所有 `t`
    `ObserveCancel s t = true`（定义即 `cancelReq t || rootCancel`）。
  * `t4_stop_rootCancel`（:666）：`Stop` 后 `rootCancel = true`（包含池已停时的幂等
    分支，用 `Inv`）。
  * `t4_scopeClose_nonmember`（:675）：`u ∉ scopes scope` 时 `cancelReq u` 不变；
    `t4_scopeClose_tasks`/`t4_scopeClose_rootCancel`：任务状态与 `rootCancel` 不变；
    `t4_scopeClose_member_active`：非终态成员置位。
* **T5 提交纪律**
  * `t5_submit_stopped_identity` / `t5_submit_full_identity` /
    `t5_submit_already_exists_identity`：错误返回且状态恒等。
  * `t5_submit_ok_effect`：成功精确效果（入队尾、`nextId := max nextId (tid+1)`、
    `tasks tid := queued`、`cancelReq tid := false`）。
  * `t5_nextId_mono`（:725）：任意动作 `nextId` 单调不减。
  * `t5_submit_preserves_other_tasks`：成功 `Submit` 不改变其它任务状态（不覆盖）。
  * `t5_submit_id_lt_nextId`：成功提交后 `tid < nextId`；已存在 id 必失败（不重用）。
* **T6 scope 纪律**
  * `t6_scopeAdd_tasks`/`t6_scopeAdd_cancelReq`/`t6_scopeAdd_rootCancel`：
    `ScopeAdd` 不改任务状态/取消标记/根取消；`t6_scopeAdd_member`：加入后为成员。
  * `t6_scopeClose_tasks_unchanged`：`ScopeClose` 不改任务状态；
    `t6_scopeClose_terminal_member`（:896）：终态成员 `cancelReq` 不变；
    `t6_scopeClose_nonmember`：非成员不变；`t6_scopeClose_removes`：该 scope 清空；
    `t6_scopeClose_other_scope`：其它 scope 不变。
  * 幂等：`t6_scopeClose_idem_cancelReq`（:913）/`_idem_scopes`/`_idem_tasks`/
    `_idem_rootCancel`/`_idem_queue`/`_idem_pool`/`_idem_nextId`（逐字段）。
* **T7 `Stop`/`Join`/`DropHandle`**
  * `t7_stop_clears_queue`（:951）：任意可达状态 `Stop` 后 `queue = []`。
  * `t7_stop_cancels_queued`（:960）：`Stop` 把原队列每个任务置 `cancelled`。
  * `t7_stop_preserves_terminal`：`Stop` 不改变任何已终态任务结果（T2 的特例）。
  * `t7_stop_pool`：`Running` 上 `Stop` 后池为 `stopping` 或 `stopped`。
  * `t7_join_tasks_unchanged`（:990）：`Join` 不改任何任务状态。
  * `t7_join_stops`：池非 `Running` 且无 `Running` 任务时 `Join` 后池为 `stopped`；
    `t7_join_running_noop`/`t7_join_busy_noop`：真实阻塞等待在模型中是 stutter。
  * `t7_dropHandle_noop`：`DropHandle` 为纯 stutter（不取消、不改状态）。

## 7. 正例可达见证（`Examples.lean`，非空真）

容量 `cap = 3`、`s0 = State.init 3`；每个状态都由真实 `run s0 [... ]` 给出，并配
`Reachable`（CSLib `MTr` 经 `mtr_run`）与 `Inv`（`run_inv`）；具体投影由内核 `decide`
检查（无 `native_decide`）：

1. **成功**：`[submit 1, begin 1, finishOk 1]` → 任务 1 `succeeded`、队列空、
   `nextId = 2`、无取消（`wOk_task` 等）。
2. **取消**：`[submit 1, requestCancel 1, begin 1]` → 任务 1 `cancelled`、
   `cancelReq 1 = true`、`rootCancel = false`（`wCancel_*`）。
3. **隔离**：`[submit 1, submit 2, requestCancel 1, begin 1, begin 2]` → 任务 1
   `cancelled`、任务 2 `running`、`cancelReq 2 = false`（`wIso_*`）。
4. **ScopeClose**：`[submit 1, submit 2, submit 3, scopeAdd 7 1, scopeAdd 7 2,
   scopeClose 7]` → 非成员 3 保持 `cancelReq 3 = false`、成员 1/2 被置位、任务状态
   均为 `queued`、scope 7 清空（`wScope_*`）；重复关闭 `wScopeTwice_*` 不再影响非成员。
5. **Stop → Join**：`[submit 1, submit 2, submit 3, begin 1]` 后队列 `[2,3]`、任务 1
   `running`；`stop` 后队列空、任务 2/3 `cancelled`、任务 1 `running`、池 `stopping`、
   `rootCancel = true`；仍 `running` 时 `join` 保持 `stopping`；`finishOk 1` 后
   `join` → `stopped`，任务 1 `succeeded`（`wStop*`/`wJoinBusy*`/`wStopped*`）。
6. **错误恒等实例**：`wScopePre_finishOk_error`（`Queued` 上 `FinishOk`）、
   `wOk_finishOk_error`（终态上 `FinishOk`）、`wStopped_submit_rejected`（停池后提交）、
   `wStopPre_begin_nonhead`（非队首 `Begin`）。

## 8. 缺陷变体与可达反例（`Defects.lean`）

每个反例都给出正确模型的可达前置状态与 `Inv`、正确模型的精确结果、缺陷模型的精确错误
结果（具体值由内核 `decide` 验证），并用一条定理直接陈述被违反的 T 公式/来源限制：

| 缺陷 | 变体行为 | 反例（可达前置状态） | 违反 |
|---|---|---|---|
| `DefectSharedCancel`（`defectRequestCancelShared`） | `RequestCancel(t)` 把所有非终态任务 `cancelReq` 置 `true`（旧全局令牌） | `[submit 1, submit 2, submit 3, scopeAdd 7 1, scopeAdd 7 2]` 后取消 1：正确 `cancelReq 2 = false`，缺陷 `true`（`defect_sharedCancel_counterexample`） | T4 隔离（`defect_sharedCancel_violates_t4`） |
| `DefectStopKeepsQueue`（`defectStopKeepsQueue`） | `Stop` 只置 `pool := stopped`、`rootCancel := true`，不清队列/不置 `Cancelled` | `[submit 1, submit 2, submit 3, begin 1]` 后 `stop`：正确清队列、2/3 `cancelled`，缺陷保留 `[2,3]` 且 `queued`（`defect_stopKeepsQueue_counterexample`） | T7（`defect_stopKeepsQueue_violates_t7`：队列非空且不满足 `Inv`） |
| `DefectDoubleFinish`（`defectFinishOk`/`defectFinishFail`） | `Finish*` 无条件改写状态（可从 `Queued`/终态） | `wStopPre` 的 `Queued` 任务 2 上正确 `FinishOk` → `err notRunning` 保持 `queued`，缺陷 → `ok` 且 `succeeded`（`defect_doubleFinish_from_queued`）；`wOk` 的 `Succeeded` 任务 1 上正确 `FinishFail` 拒绝保持 `succeeded`，缺陷 → `failed`（`defect_doubleFinish_terminal`） | T2 终态吸收 / T3 来源（`defect_doubleFinish_violates_t3`） |
| `DefectScopeCancelsAll`（`defectScopeCloseCancelsAll`） | `ScopeClose(s)` 忽略成员集合，取消所有非终态任务 | `wScopePre`（scope 7 仅含 1、2；3 是非成员）上 `scopeClose 7`：正确 `cancelReq 3 = false` 且 2 为成员，缺陷 `cancelReq 3 = true`、`cancelReq 2 = true`（`defect_scopeCancelsAll_counterexample`） | T6 非成员隔离（`defect_scopeCancelsAll_violates_t6`） |

反例不是“删定理/引入 axiom”，而是单独的变体函数；正确模型的 T1–T7 定理仍对全部可达
状态/任意动作成立。

## 9. 相对设计 §10.3 的补充/具体化（均不改变 T1–T7 目标）

1. **新增 `ScopeAdd(scope,tid)` 动作**：设计 §10.3 的动作清单没有 scope 成员加入动作，
   若严格照做则 `scopes` 恒为空、T6 空真。本模型增加 `ScopeAdd` 对应 C++
   `TaskScope::Submit` 成功路径/`TaskScope::Adopt` 的成员加入；T6 因此在非空 scope 上
   非空真，并有正例/缺陷见证。这是必要的小扩展，已在总对账中记录。
2. **`Begin` 仅队首**（FIFO）：对应 C++ worker 从队首取任务；设计 §10.3 的 `Begin(tid)`
   在本模型具体化为“仅队首成功”。
3. **错误枚举**：除 `ErrorFull`/`ErrorStopped` 外增加 `ErrorAlreadyExists`、
   `ErrorNotQueued`、`ErrorNotRunning`、`ErrorNoSuchTask`，用于显式表达 T2/T5 的失败
   前置状态恒等；`Submit` 的错误优先级为：非 `Running` → 已存在 → 满。
4. **`Stop` 的池状态**：`Running` 上 `Stop` 后按是否存在 `Running` 任务置
   `Stopping`/`Stopped`；池非 `Running` 上 `Stop` 幂等 no-op。设计只要求移动到
   `Stopping/Stopped`。
5. **`Join` 的阻塞抽象**：真实 `Join` 在 `Running` 或仍有运行任务时阻塞等待；模型只
   记录“无运行任务且池非 `Running` ⇒ `Stopped`”，等待/调度/时间不建模。
6. **未做可选公平活性**：设计 §10.3 的 `WorkerFair`/最终终态是可选扩展，本模型未做；
   不声称任何活性/公平性/无死锁。

## 10. 不含/不证事项

* **不是 C++ refinement**；不证明 `WorkerPool`/`TaskHandle`/`TaskScope`/
  `CancellationToken` 的实现满足本模型；不证明 RAII 析构时序/不等待/无 UAF。
* 不建模线程/数据竞争/原子内存序/内存分配失败/异常穿越/C++ UB/ABI/引用计数/空句柄。
* 不建模物理时间、调度器/公平性、吞吐/延迟、`Join` 真实阻塞、取消延迟。
* 不建模 `EventSink`/日志/进度/trace、`IngressEvent`、协议内核、EngineBinding、
  EngineIngress、hook/引擎/业务语义（与本模型无关）。
* 不建模任务结果值/异常内容（`Succeeded`/`Failed` 只区分终态）；不建模 `TaskScope`
  的 `Clear`/`Size`/成员句柄保留、`TaskScope` 自身析构顺序。
* 没有 TLA+/TLC/Apalache 模型，没有 Z3 证明，也不以 C++ 测试替代形式证明。
* `Inv` 是归纳所需最小不变量；未把所有可能的状态良构性（如 `cancelReq` 仅存在于已
  提交任务）列入 `Inv`。

## 11. 定理规模与公理审计

* 5 个源码模块（`Core`、`Invariant`、`Safety`、`Examples`、`Defects`）：**146 条
  theorem/lemma**（Core 3、Invariant 35、Safety 51、Examples 48、Defects 9）。
* `Tasks/Axioms.lean` 对全部 146 条逐条 `#print axioms`；仅出现 Lean 标准公理
  `propext`/`Classical.choice`/`Quot.sound` 的子集，**无 `sorryAx`、无
  `Lean.ofReduceBool`、无自定义 axiom**。分布：P+C+Q 107、P+C 19、P 11、P+Q 5、无 4。
* 源码扫描无 `sorry`/`admit`/`native_decide` 等禁用构造；没有 TLA+ 模型。
* 复现：在 `formal/tasks/lean` 运行 `lake build` 与
  `lake env lean Tasks/Axioms.lean`（依赖路径按本机布局调整）。

## 12. 边界总览

本模型只证明抽象任务池协议的安全性质，不是 C++ refinement；线程/原子内存序、
真实阻塞、`shared_ptr` 引用计数、C++ 析构/UB、调度器与物理时间不在范围内，也不提供
活性/公平性结论。模型结论不能替代 C++ 测试与实现审查。
