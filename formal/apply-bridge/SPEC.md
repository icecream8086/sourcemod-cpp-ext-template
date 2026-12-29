# `Validate → Apply` 等价桥 — 规格（SPEC）

本文件是 [`formal/apply-bridge/lean/`](lean/) 的规格与边界说明。模型把热路径的
`Validate → Apply` 原地更新与旧 copy-commit 路径放进同一个抽象迁移系统，显式证明
拒绝零变化、成功状态完全相等、Apply 仅在验证通过后发生、热路径状态码/错误映射一致，
并给出正例与缺陷反例。

> **这不是 C++ refinement。** 模型与 C++ 没有机器检查的 simulation/refinement 关系；
> 不证明 `BasicProtocolKernel`/`InPlaceProtocolKernel` 的实现满足模型。`DomainSpec`
> 是调用方/领域实现必须满足的**显式假设/义务**（旧 `commit : Op → Mem → Option Mem`
> 与 `Domain.validate/apply` 的关系），不是 Lean 对 C++ `commit`/`apply` 的证明。
> 所有解释与后续实现对照以本文件 §7、§8 的边界为准。

## 0. 定位与范围

* **建模对象**：冷控制命令之外的 `Validate → Apply` 热路径语义，包括 API/错误分类、
  Domain 抽象、状态/元数据更新条件，以及新旧路径在同内存与任务状态下的一致性。
* **建模的协议热路径子集**：现有 `BasicProtocolKernel::try_write` /
  `try_commit`（只读门禁 + `commit` + ghosts/job 复位）对比计划
  `InPlaceProtocolKernel` 的 `validate`（协议门 + `Domain::Validate`）→ `apply`
  （只改领域内存）→ 协议副作用记录。
* **不建模**：冷控制命令（`attach`/`detach_session`/`finish_drain`/`register`/
  `unregister`/`bind`/`detach_handle`/`new_epoch`/`submit`/`complete`/
  `reclaim_done`）、`snapshot`/查询/`check_invariants`/`self_check`、布局构造/查找表/
  分配器/异常内容/错误字符串/冷格式化函数、机器整数位宽/回绕/耗尽、线程/内存序/
  性能/缓存、ABI/SDK/引擎、领域业务语义、批量 Observe（当前没有该 API，
  本模型不改变可观察语义）。详见 §7。
* **独立性**：新组 `formal/apply-bridge` 不 import 任何旧 Lean 组（也不 import
  `formal/tasks`），旧八组不 import 它；不修改旧模型/旧证据。

## 1. 与现有 C++ 的逐项对应（手工抽象）

行号仅供参考，以当前实现符号为准：

* [`include/template_ext/protocol.h`](../../include/template_ext/protocol.h)：
  `ProtocolConfig`（201）、`JobState`（241）、`CommitRecord`（248）、
  `JobView`（295）、`ProtocolSnapshot`（317）、`valid_handle`（1089）、
  `try_commit`（934–983）、`try_write`（1005–1037）、`JobRow`（1500+）。
* [`include/template_ext/result.h`](../../include/template_ext/result.h)：
  `ErrorKind`（16–27）、`Error`（29+）。
* 对照旧抽象状态的字段命名参考 [`formal/unified/SPEC.md`](../unified/SPEC.md) 与
  [`formal/unified/lean/Unified/Core.lean`](../unified/lean/Unified/Core.lean)
  （不 import、不复制其证明）。

| Lean 模型 | 现有 C++ / 设计 | 说明与抽象边界 |
|---|---|---|
| `State.enableDirectWrite` | `ProtocolConfig.enable_direct_write` | 初始配置；只建模热路径，未证明冷命令保持它 |
| `knownP/knownS/knownJ` | 闭世界 `PluginId`/`EntitySlotId`/`JobId` 查找表 | 抽象为 `Bool` 表；未知 ID→unknown；不复刻强类型零值/哈希表/稠密索引 |
| `active : P → Nat` | `sessions_[pi].active` | 0=无活动会话；SessionGeneration 抽象为 `Nat` |
| `sessGen : P → Nat` | `sessions_[pi].sess_gen` | 模型只读它之外的热门禁；`sessGen` 本身不参与写/提交门禁（除 `active` 外） |
| `live/gen` | `live_[]` / `gen_[]` | `validHandleB` 精确对应 `valid_handle` 的已知槽、live、gen 相等、gen>0、epoch 相等 |
| `epoch` | `epoch_` | 抽象 `Nat`；`0` 是合法初值 |
| `jobPlugin/state/ownerGen/handle/ticket/payload/confirmed` | `JobRow` + `job_payloads_` | `handle` 用 `Option` 以表达 commit 后 `reset()`；`ticket` 保留；`payload/confirmed` 在 commit 清空 |
| `mem` | `State mem_` | 任意领域类型 `Mem`，不建模内部列布局/深拷贝 |
| `lastWriter` | `sessions_[pi].last_writer` | 成功 write/commit 置本插件为 g；失败不变 |
| `handleLastWrite` | `handle_last_write_` | 成功 write/commit 置本次提交/传入 handle；失败不变 |
| `lastCommit` | `last_commit_` | 成功 write/commit 置 `(plugin,g,handle)`；失败不变 |
| `Handle S` | `EntityHandle{slot,gen,epoch}` | `slot` 抽象为 `S`（强类型非零域由实际类型保证，模型用 `knownS` 表示布局存在性） |

旧 `try_commit`/`try_write` 在领域 `commit` 失败（C++ 捕获异常）时返回
`ErrorKind::Internal` 且零变化；本抽象模型把该失败抽象为
`commit ... = none` → `LegacyError.domainRejected`。新路径把
`Domain.validate ≠ 0` 变为 `ProtocolOutcome{DomainRejected, code}`。两者的**错误类别**
一致（`domainRejected`），但**冷格式化**按设计不同：旧异常→`Internal`，新
`DomainRejected` 由 `Domain.format(code)` 决定。见 §6 与 §7。

## 2. 抽象类型、状态与初始状态

Lean 文件：[`lean/ApplyBridge/Core.lean`](lean/ApplyBridge/Core.lean)。

### 2.1 参数与枚举

* 参数：`P S J Op Mem : Type*`，`P`/`J` 带 `DecidableEq`（用于函数更新与门禁判定）；
  `Op` 任意操作类型；`Mem` 任意领域内存类型。
* `Handle S := { slot : S, gen : Nat, epoch : Nat }`。
* `JobState := idle | pending | done`。
* `CommitRecord P S := { plugin : P, generation : Nat, handle : Handle S }`。
* `ErrorKind`：九项完整列出（`other/invalidArgument/notFound/conflict/permission/
  timeout/cancelled/io/internal`）。
* `ProtocolStatus`：列出设计 §4.3 的全部 29 个枚举项；模型热路径门禁只会产生其中
  8 个（§6），其余冷/未建模项保留枚举便于映射覆盖检查。
* `ProtocolOutcome := { status : ProtocolStatus, domain : Nat }`；`domain` 仅在
  `status = DomainRejected` 时有语义；门禁失败时模型固定为 0。
* `LegacyError := gate ProtocolStatus | domainRejected`；`LegacyError.toErrorKind`
  对 `gate` 使用旧门禁表，对 `domainRejected` 为 `some internal`。

### 2.2 状态

```text
State(P,S,J,Op,Mem) = {
  enableDirectWrite : Bool,
  knownP : P → Bool, knownS : S → Bool, knownJ : J → Bool,
  active : P → Nat, sessGen : P → Nat,
  live : S → Bool, gen : S → Nat, epoch : Nat,
  jobPlugin : J → P, jobState : J → JobState,
  jobOwnerGen : J → Nat, jobHandle : J → Option (Handle S),
  jobTicket : J → Nat, jobPayload : J → Option Op,
  confirmed : J → Nat,
  mem : Mem,
  lastWriter : P → Nat, handleLastWrite : Option (Handle S),
  lastCommit : Option (CommitRecord P S)
}
```

`State.init` 给出空的初始协议状态（所有计数器 0、live=false、jobs idle、ghosts
空，`mem` 与静态 `jobPlugin` 由调用者给出，`enableDirectWrite`/闭世界表由调用者给出）。
模型**不建模冷命令**，因此示例的 `demoInit` 是一个“冷控制面完成后”的具体热前态，
不能声称它能由 `State.init` 经本模型的迁移到达；`ReachableNew` 是相对给定热前态
（`demoInit`）在已建模热迁移上的 CSLib `MTr` 可达性（见 §5）。

## 3. 动作语义与领域假设

### 3.1 共享协议门

`gate s cmd : GateResult Op`（`pass op` / `reject LegacyError`）按现有 C++ 分支顺序检查：

| 顺序 | `write p g h op` | `commit p g j` | 失败状态/旧错误 |
|---:|---|---|---|
| 1 | `knownP p = false` | `knownP p = false` | `UnknownPlugin` |
| 2 | `enableDirectWrite = false` | `knownJ j = false` | `DirectWriteDisabled` / `UnknownJob` |
| 3 | `g = 0 ∨ active p ≠ g` | `g = 0 ∨ active p ≠ g` | `SessionInactive` |
| 4 | `¬ validHandleB s h` | `jobState j ≠ done` | `InvalidHandle` / `JobNotDone` |
| 5 | — | `jobPlugin j ≠ p ∨ jobOwnerGen j ≠ g` | `JobOwnerMismatch` |
| 6 | — | `jobHandle j = none` 或 handle 无效 | `InvalidHandle` |
| 7 | — | `jobPayload j = none` | `MissingPayload` |
| 通过 | 返回 `pass op`（调用方传入 op） | 返回 `pass op`（accepted payload） | — |

`validHandleB s h := knownS h.slot && live h.slot && gen h.slot == h.gen &&
0 < h.gen && epoch == h.epoch`，对应 C++ `valid_handle`。模型将 C++ 的
`FindPlugin`/`FindJob`/`FindEntitySlot` 抽象为闭世界 `known*` 表，把 C++ 的强类型
零值检查抽象为 `knownS` 不含零标识符/`h.gen > 0`；不建模具体数值编码与机器回绕。
`try_commit` 不接收 op 参数：`op` **只**来自 `jobPayload j`；`try_write` 的 op 来自
调用方参数。

### 3.2 旧的 copy-commit 迁移 `stepOld`

```text
stepOld commit s cmd =
  match gate s cmd with
  | reject e  => (s, error e)
  | pass op   =>
      match commit op s.mem with
      | none   => (s, error domainRejected)
      | some m => (recordSideEffects { s with mem := m } cmd op, ok)
```

`commit : Op → Mem → Option Mem` 是旧的纯函数/可能失败领域提交的抽象；`none` 表示旧
路径抛异常/拒绝，C++ 冷侧捕获为错误且状态恒等。`recordSideEffects` 是协议副作用记录
（§3.4），**不写 mem**；成功时旧路径先得到新 mem，再记录 ghost/job。

### 3.3 新的 `Validate → Apply` 迁移 `stepNew`

```text
Domain D = { validate : Op → Mem → Nat,     -- 0=通过；非 0=DomainRejected code
             apply    : Op → Mem → Mem,     -- 总函数、不失败（建模约定）
             format   : Nat → ErrorKind }   -- 冷边界 DomainRejected 格式化

validate D s cmd =
  match gate s cmd with
  | reject e => rejected { status := gateStatus e, domain := 0 }
  | pass op  =>
      if D.validate op s.mem = 0 then
        accepted ⟨op, gate-pass proof, validate-zero proof⟩
      else
        rejected { status := DomainRejected, domain := D.validate op s.mem }

stepNew D s cmd =
  match validate D s cmd with
  | rejected out => (s, error out)
  | accepted a   =>
      let s1 := { s with mem := D.apply a.op s.mem }
      let s2 := recordSideEffects s1 cmd a.op
      (s2, ok)
```

* `Accepted` 是**携带证明的校验结果**（协议门通过且 `validate = 0`）；`applyMem`
  只接受 `Accepted`，因此结构上不可能在任一验证失败前调用 `Domain.apply`。
* `validate` 并非由 `stepOld` 的复制定义；协议门与 `Domain.validate` 独立，旧
  `stepOld` 只调用 `commit`；二者的关系是下面的 `DomainSpec` 假设。
* 模型把 `D.apply` 约定为全函数（对应设计 §4.3 `noexcept`/不失败），不建模失败、
  异常、分配或 UndoLog。

### 3.4 成功协议副作用 `recordSideEffects`

`recordSideEffects s cmd _op` 不触碰 `mem`：

* **write**：`lastCommit := some (p,g,h)`；`lastWriter[p] := g`；
  `handleLastWrite := some h`。jobs、tickets、sessions active/sessGen、句柄表、
  epoch、payload 均不变。
* **commit**：读取 `captured = s.jobHandle j`（门禁已保证为有效捕获 handle）；
  `lastCommit := captured.map (fun h => (p,g,h))`；`lastWriter[p] := g`；
  `handleLastWrite := captured`；目标 job：`state := idle`、`ownerGen := 0`、
  `handle := none`、`payload := none`、`confirmed := 0`；**`jobTicket[j]` 保留**。
  其它 job（含 ticket）、sessions、句柄表、epoch 不变。

### 3.5 领域假设 `DomainSpec D commit`

```text
DomainSpec D commit :=
  (∀ op m, D.validate op m = 0 ↔ ∃ m', commit op m = some m')
  ∧ (∀ op m m', commit op m = some m' → D.apply op m = m')
```

即：
1. `validate` 恰好在旧 `commit` 有结果时返回 0（旧路径能成功 ⇔ 新校验通过）；
2. 旧成功时，新 `apply` 的结果等于旧 `commit` 返回的新内存。

这是**领域侧义务/假设**：Lean 只在 `DomainSpec` 下证明桥；不证明任何 C++ Domain
实现满足它，也不证明真实业务 `commit`/`apply` 的语义。后续 C++ 实现必须用测试与代码
审查验证每个领域履行该义务（见 §8）。

## 4. 不变量与证明义务

### 4.1 基本不变量

`Invariant.lean`：

```text
IdleShape s j := s.jobState j = idle →
  s.jobOwnerGen j = 0 ∧ s.jobHandle j = none ∧
  s.jobPayload j = none ∧ s.confirmed j = 0
Inv s := ∀ j, IdleShape s j
```

证明：
* `Inv.applyMem`、`Inv.recordWrite`、`Inv.recordCommit`、`Inv.recordSideEffects`：
  只改 `mem`/ghost 或按 commit 精确复位目标 job，保持 `Inv`；
* `init_inv`：空初态满足 `Inv`；
* `inv_stepNew` / `runNew_inv`：新迁移与任意有限执行保持；
* `reachable_inv`：经 CSLib `MTr` 提升到任意可达状态（`mtr_eq_run_new` + `runNew_inv`）。

示例中 `wWrite_inv`/`wCommit_inv`/`wSeq_inv` 给出具体可达状态的 `Inv` 见证；
`demoInitInv` 因所有 job 初始为 done（前提空真）而满足 `Inv`。这不是完整 U1–U6
协议不变量；本模型只声称桥所需的最小不变量，不重证旧 `Unified` 的全部 U1–U6。

### 4.2 义务 → 定理映射

| 设计义务（§4.6/任务书） | Lean 定理（`ApplyBridge` 命名空间） | 内容 |
|---|---|---|
| 1. 拒绝恒等 + 新旧同错/同类别 | `stepNew_not_validatePass`、`stepNew_reject_zero_change`、`stepNew_gate_reject_identity`、`stepNew_domain_reject_identity`、`bridge_failure_identity_and_category` | `ValidatePass` 不成立 ⇒ 新步返回原状态与 error；门禁/领域拒绝各自精确返回原状态；`bridge_failure_identity_and_category` 同时给出新旧状态均等于输入、旧也拒绝、抽象 `ErrorClass` 一致 |
| 2. 通过验证 ⇒ 新旧成功结果完全相等 | `bridge_gate_pass_success`、`bridge_success_iff`、`bridge_success_states_eq`、`bridge_old_new_agree` | 在 `DomainSpec` 下，新成功 ⇔ 旧成功；成功时 `(stepNew).1 = (stepOld).1` 整状态相等（包含 mem、ghost、lastWriter、handleLastWrite、lastCommit、job 复位/ticket 保留、其它字段不变） |
| 3. Apply 仅在门禁+领域验证通过后 | `validate_of_gate_reject`、`validate_of_gate_pass_zero`、`validate_of_gate_pass_nonzero`、`stepNew_accepted`、`stepNew_ok_iff_validatePass`、`stepNew_changes_implies_validatePass`、`stepNew_apply_only_after_validate`、`stepNew_no_change_of_not_validatePass` | `Accepted` 构造携带 gate/proof；新成功或任何状态变化都蕴含 `ValidatePass`；非通过时状态等于输入，不会走到 `applyMem`；`applyMem` 只改 mem |
| 4. 状态码/错误映射一致 | `old_gate_error_kind_table`、`gate_error_mapping_matches_old`、`gate_reject_cold_mapping_agrees`、`domain_failure_category_agrees`、`domain_rejected_cold_formatter`、`old_domain_failure_kind`、`demo_domain_cold_kind_matches_old` | 旧门禁表逐项列出；8 个热门禁状态的新旧 ErrorKind 完全一致；旧 domain 捕获→`Internal`，新 `DomainRejected` 使用 domain formatter 且抽象类别一致；演示 domain formatter 为 internal 时冷 kind 也一致 |
| 5. 非空正例 | `wWrite_reachable`、`wCommit_reachable`、`wSeq_reachable`、`wWrite_mem`、`wCommit_mem`、`wSeq_mem`、`wWrite_ghosts_jobs`、`wCommit_job_reset`、`wCommit_other_job_preserved`、`wCommit_ghosts`、`wSeq_job_reset`、`wSeq_ghosts`、`wReject_identity`、`wDomainReject_identity`、`positive_and_reject_witness` | 见 §5：具体小配置下 write/commit/顺序执行成功与拒绝，状态字段由内核 `decide`/约简验证 |
| 6. 缺陷反例 | `defectApplyBeforeValidate`、`defectGhostBeforeValidate`、`defect_apply_before_validate_counterexample`、`defect_apply_before_validate_violates_zero_change`、`defect_ghost_before_validate_counterexample`、`defect_ghost_before_validate_violates_zero_change`、`main_model_reject_zero_change` | 见 §5：先写 mem、先改 ghost 才拒绝的变体在可达状态上给出反例；主模型的一般零变化定理不具该缺陷 |
| 7. 不变量/可达性质 | `Inv`、`init_inv`、`inv_stepNew`、`runNew_inv`、`reachable_inv` | 空闲 job 形状对任意有限热执行保持；正例状态有 `Inv` 见证 |

所有列出的定理均在 `lean/ApplyBridge/Axioms.lean` 中有 `#print axioms`；
审计与边界见 [`lean/RESULTS.md`](lean/RESULTS.md)。

## 5. 非空正例与缺陷反例

### 5.1 具体小配置（`Examples.lean`）

* 类型：`P = S = J = Fin 2`，`Op = Nat`，`Mem = Nat`。
* Domain：`m + op ≤ 100` 时 `validate = 0`、`apply op m = m + op`、`commit = some (m + op)`；
  否则 `validate = 1`、`commit = none`；`format _ = .internal`。
  `demo_domainSpec : DomainSpec demoDomain demoCommit` 已证（同时是一般 `DomainSpec`
  的非空实例）。
* 热前态 `demoInit`（冷控制面后的配置初态）：`enableDirectWrite=true`；
  plugin 0 的 `active=sessGen=7`；slot 0 live、gen 3、epoch 2、handle
  `demoHandle = {slot=0,gen=3,epoch=2}`；job 0 done、ownerGen 7、handle demoHandle、
  ticket 5、payload 5、confirmed 5；job 1 done、ownerGen 7、handle demoHandle、
  ticket 9、payload 4、confirmed 9；`mem=10`；ghost 为空/0。
* 性能/可达性口径：`demoInit` 是模型的**配置初态**（不是 `State.init` 后的模型内
  冷命令路径）；`ReachableNew demoDomain demoInit t` 使用 CSLib `MTr`/`mtr_run_new`
  在已建模热迁移上从 `demoInit` 可达。该限制在 §2.2 与 §7 明示，不把冷 setup 冒充
  已证。

正例（真实 `runNew`/`stepNew`，具体字段由内核 `decide`/约简验证）：

| 场景 | 结果 | 定理 |
|---|---|---|
| `try_write`：plugin 0，g=7，h=`demoHandle`，op=2 | `mem=12`；`lastCommit=(0,7,h)`、`lastWriter[0]=7`、`handleLastWrite=h`；jobs/tickets 不变 | `wWrite_reachable`、`wWrite_mem`、`wWrite_ghosts_jobs` |
| `try_commit`：plugin 0，g=7，job=0（payload=5） | `mem=15`；目标 job idle、ownerGen=0、handle=none、payload=none、confirmed=0，**ticket=5 保留**；job 1 全字段保留（含 ticket=9）；ghost 更新 | `wCommit_reachable`、`wCommit_mem`、`wCommit_job_reset`、`wCommit_other_job_preserved`、`wCommit_ghosts` |
| 顺序 `[write +2, commit +5]` | `mem=17`；job 0 复位且 ticket=5；job 1 保持 done/ticket=9；ghost 为最后一次 commit 的 `(0,7,h)` | `wSeq_reachable`、`wSeq_mem`、`wSeq_job_reset`、`wSeq_ghosts`、`wSeq_eq_run` |
| 拒绝：从 `wWrite` 调用过期 `write g=6` | `SessionInactive`，状态严格等于 `wWrite`（mem=12、ghost 等不变） | `wReject_identity`、`positive_and_reject_witness` |
| 领域拒绝：从 `demoInit` 调用 `write op=100`（10+100>100） | `DomainRejected{domain=1}`，状态严格等于 `demoInit` | `wDomainReject_identity` |
| 旧/新具体一致 | 成功场景同状态；`demo_domainSpec` 使一般桥定理可实例化 | `demo_old_new_agree_write` |

`positive_and_reject_witness` 将上述可达性、`Inv` 与具体值打包，确保正例不是空真。

### 5.2 两个缺陷变体（`Defects.lean`）

均为单独函数，不修改主模型/不删定理：

* **Defect A `defectApplyBeforeValidate`**：write 分支在 `validate` 之前先执行
  `mem := D.apply op s.mem`；若 `validate` 拒绝，仍返回错误但保留已改的 mem。
  在可达 `wWrite` 上用过期 `write g=6, op=2`：正确 `stepNew` 返回 `wWrite`，缺陷
  返回相同 `SessionInactive` 错误但 `mem=14`（正确为 12），
  `defectApply_before_validate_counterexample` 证明该可达反例、`
  defect_apply_before_validate_violates_zero_change` 直接说明违反失败零变化。
* **Defect B `defectGhostBeforeValidate`**：write 分支在 `validate` 之前先把
  `lastCommit := (p,g,h)`、`lastWriter[p] := g`；拒绝时仍返回错误。
  同一可达前置 `wWrite`、同一过期命令：正确 ghost 保持前次成功 write 的
  `(0,7,h)`/`lastWriter[0]=7`，缺陷 ghost 变为 `(0,6,h)`/`lastWriter[0]=6`；
  `defect_ghost_before_validate_counterexample` 与
  `defect_ghost_before_validate_violates_zero_change` 证明违反 ghost 零变化。
* 主模型不为缺陷：`stepNew_apply_only_after_validate` 与
  `stepNew_reject_zero_change` 对任意状态/命令成立；具体调用
  `main_model_reject_zero_change` 也验证同一可达拒绝路径恒等。

## 6. 热路径状态/错误映射表

### 6.1 旧门禁表（`old_gate_error_kind_table`，由 `protocol.h` 的 `Fail` 分支读得）

| 热门禁 `ProtocolStatus`（模型） | 旧 `ErrorKind` | 旧消息（代码位置，仅参考） |
|---|---|---|
| `UnknownPlugin` | `InvalidArgument` | `"protocol: unknown plugin id"` |
| `UnknownJob` | `InvalidArgument` | `"protocol: unknown job id"` |
| `DirectWriteDisabled` | `Permission` | `"protocol: direct write is disabled"` |
| `SessionInactive` | `Conflict` | `"protocol: session is not active"` |
| `InvalidHandle` | `Conflict` | `"protocol: handle is invalid"` |
| `JobNotDone` | `Conflict` | `"protocol: job is not done"` |
| `JobOwnerMismatch` | `Permission` | `"protocol: job owner mismatch"` |
| `MissingPayload` | `NotFound` | `"protocol: accepted payload missing"` |

模型不建模错误字符串；只证明上表的状态级映射。`isHotGateStatus` 恰对上述 8 项为
`true`；`gate_error_mapping_matches_old` 证明新的
`protocolStatusErrorKind` 与 `oldGateErrorKind` 在这 8 项逐项相等（每项均可用内核
`decide` 检查）。`gate_reject_cold_mapping_agrees` 进一步证明冷映射在门禁拒绝时与旧
`ErrorKind` 一致。

### 6.2 领域拒绝与完整枚举

* `DomainRejected(code)`：新路径 `coldErrorKind D` 调用 `D.format code`；旧路径
  `commit = none` 抽象为 `LegacyError.domainRejected`，旧冷 kind 为
  `some ErrorKind.internal`。抽象类别 `outcomeClass` 与 `legacyErrorClass` 均为
  `domainRejected`（`domain_failure_category_agrees`）；不声称新自定义 formatter 的
  冷 `ErrorKind` 与旧 `Internal` 逐值相等。演示 Domain 的 formatter 返回 `.internal`，
  因而该具体实例两者一致（`demo_domain_cold_kind_matches_old`）。
* `ProtocolStatus` 的其余枚举项（`UnknownResource`、`SessionAlreadyActive`、
  `SessionGenerationExhausted`、`SessionMustDrain`、`ResourceBusy`、
  `ResourceOwnerMismatch`、`NotDraining`、`SlotLive`、`StaleHandle`、`JobBusy`、
  `JobNotPending`、`StaleTicket`、`EntityGenerationExhausted`、`EpochExhausted`、
  `JobTicketExhausted`、`AllocationFailed`、`InvariantViolation`）属于冷命令/
  未建模热路径/旧路径专用，模型 `oldGateErrorKind` 对它们返回 `none`，没有对它们的
  C++ 冷格式化/错误优先级作证明；`DomainCommitThrew` 仅旧路径概念，新模型不产生。
  这一“全枚举列出、8 项热门禁等价覆盖”的口径不把未建模项冒充已审计。

## 7. 未建模事项与不夸大边界

1. **不是 C++ refinement**：无模拟关系、无 C++ 代码抽取/FFI/生成；模型不证明
   `BasicProtocolKernel`/`InPlaceProtocolKernel` 的实现、模板实例化、`noexcept`
   静态断言或分配器。
2. **领域语义是假设**：`DomainSpec` 的 `validate_zero_iff`/`apply_eq_of_commit`
   是义务，不是从 C++ 或具体业务推导的定理；真实 `commit`/`apply` 的正确性、
   `Apply` 不失败/无异常/无分配、payload/State 的可移动/析构约束在 C++ 侧测试或
   静态检查，不在本模型内。
3. **冷控制面/布局**：`attach`/`detach_session`/`finish_drain`/`register`/
   `unregister`/`bind`/`detach_handle`/`new_epoch`/`submit`/`complete`/
   `reclaim_done`、`snapshot`/`check_invariants`/`self_check`、冷错误消息/
   `ToError` 格式化、布局构造/查找/分配、排序/序列化、`draining`/`dead`/resources
   的集合语义均未建模；因此模型不声称完整 U1–U6 或旧 `Unified` 的所有命令等价。
4. **抽象域与机器语义**：所有计数器/世代/epoch/ticket 是 `Nat`，不证明 `uint64`
   位宽/回绕/耗尽（`max_sess_gen`/`max_slot_gen`/`max_epoch`/`max_ticket` 与
   `SessionGenerationExhausted` 等未建模）；不建模强类型零值运行期防御的具体编码、
   堆内存/缓存/布局/AoS/SoA、指针/对齐/大小、异常对象/消息字符串、分配失败。
5. **并发/系统**：不建模线程、锁、内存序、主线程假设、调度器、物理时间、延迟、
   性能或臭名昭著的重入/生命周期；不证明活性/公平性。
6. **批量 Observe**：本模型只证明现有逐事件 `try_write`/`try_commit` 的两条热路径
   等价，没有批量 Observe 模型/定理；当前没有批量事件 API，本模型也不构成对任何
   未来批量语义的批准。
7. **可达性范围**：`demoInit` 是配置好的热前态（假设冷 setup 已完成），
   `ReachableNew` 只对这些已建模热迁移而言；模型不证明从空 `State.init` 构造
   `demoInit` 的冷路径。正例/反例用于排除空洞与展示具体行为，不替代 C++ 测试。
8. **不变量范围**：`Inv` 只包含空闲 job 复位形状；未证明完整协议不变量、ghost 与
   当前活动会话的一致性、ticket 高水位语义、所有 U1–U6 结构良构性。旧模型已审计的
   结论不因本模型自动扩展或重证。

## 8. 对 C++ 实现的对照/验证要求

本模型给出 C++ 实现需要保持的规范（实施/修改时逐条以 C++ 测试与审查落实）：

1. 新 kernel 的 `try_write`/`try_commit` 协议门与旧 kernel 复用同一守卫/转移语义，
   包括 §3.1 的**分支顺序**、unknown/plugin/job、direct-write 开关、active/
   `g=0`、job done、job owner gen/plugin、捕获 handle 有效性、payload 存在性；
   旧错误消息/`ErrorKind` 不得回归。
2. 任何门禁或 `Domain::Validate` 失败都在**首次写入前**返回：不得改 `mem`、jobs、
   jobs payload/handle/owner/confirmed、`lastCommit`/`lastWriter`/`handleLastWrite`。
3. 成功后：`mem` 结果 = 旧 `commit(op, mem)` 的新 mem；`lastCommit`/`lastWriter`/
   `handleLastWrite` 更新；`try_commit` 只复位目标 job（state idle、owner gen=0、
   owner handle reset、payload reset、confirmed=0）并**保留 ticket**；其它 job/
   sessions/resources/handles/epoch 不变；`try_write` 不改 jobs。
4. Domain 侧：为每个领域实现验证 `DomainSpec` 两条件（特别旧 `commit` 会抛/拒绝的
   输入恰是 `Validate != 0`；旧成功结果与 `Apply` 逐输入/内存相等），并验证
   `Apply` 无失败/无异常/无分配、所改字段/列范围符合设计 §4.5；差分测试覆盖
   正常、拒绝、边界、上界耗尽、payload 缺失、旧/新错误优先级与消息。
5. 测试/基准必须验证 `try_write`/`try_commit` 的 `noexcept`、0 分配、布局尺寸/
   偏移与 `static_assert`；这是 C++ 工程证据，不是本 Lean 模型结论。
6. 本模型不覆盖的冷命令/payload 生命周期/`Complete`/`Submit`/`ReclaimDone` 等
   仍需旧回归测试和与实现的对照；旧 `Unified`/`Tasks` 等的已审计边界不能被本模型
   夸大替代。

## 9. 与其他模型和文档的关系

* 旧模型：`hot-reload`、`handles`、`composition`、`callbacks`、`unified`、`progress`、
  `ingress`、`tasks`。本组独立可编译，不 import 旧组；旧组也不 import 本组。
* 对 `formal/unified`：只在字段/错误语义上做手工对齐参考（会话/句柄/job/ghost/
  `TryWrite`/`TryCommit`），不把本组当成 U1–U6 的重新证明，也不把旧组 `commit :
  Op → Sigma → Sigma` 的纯总函数直接套为旧 `Option` 路径；本组的 `commit` 明确允许
  `none` 并对应旧异常/拒绝。
* 对 C++ 实现：本模型给出上述等价条件与拒绝零变化义务；字段/错误消息、布局、
  分配、`noexcept`、差分测试与真实领域 `commit/apply` 的验证属于 C++ 工程证据，
  不能由 Lean 代替。
* 不改变可观察语义；当前没有批量 Observe API，模型也不涉及该主题。

## 10. 验证与边界

* 规格/模型源码：本文件、[`README.md`](README.md)、[`lean/`](lean/)。
* `ApplyBridge/Axioms.lean` 对全部 99 条 theorem/lemma 逐条 `#print axioms`，仅出现
  `propext`/`Classical.choice`/`Quot.sound` 的子集（或空集）；无 `sorry`、无自定义
  `axiom`、无 `native_decide`。详细分布与边界见 [`lean/RESULTS.md`](lean/RESULTS.md)。
* 模型是参数化抽象迁移，`DomainSpec` 是假设；不证明 C++ 实现、机器整数、分配、
  异常、线程或业务语义。
