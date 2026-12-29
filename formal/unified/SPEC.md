# 统一抽象模型（HotReload × Handles × Callbacks + 直接同步写入）与三向细化

> 状态：形式规格（尚未实现 C++）。仅做抽象模型安全与 refinement；**不建模机器
> 整数位宽/回绕、C++、线程/内存模型、引擎绑定或活性**（活性/公平性另见
> `formal/progress/`）。不接 CMake/CI/发布，不修改模板核心。
>
> 本层把此前三个 Lean 模型接成一个**统一动作/状态机** `Unified`：
> - `formal/lean`（HotReload 完整会话/资源/排空/无句柄任务/`Apply`/`TryWrite`）；
> - `formal/handles/lean`（Handles 完整句柄表/`Bind`/`DetachHandle`/`NewEpoch`/
>   `HandleOf`/`TryUse`）；
> - `formal/callbacks/lean`（Callbacks 票号/载荷/显式 Result/上界/资源/排空/
>   `TryCommit`）。
>
> 并补上**双门禁的直接同步写入** `TryWrite(p,g,h,op)`：必须同时满足当前活动会话
> 代 `p,g` 与 `ValidHandle(h)`；成功则 `mem:=commit op mem`、记录幽灵量，不经过
> 任务/票号；任一失败返回错误且整状态恒等。这样 HotReload 的 `TryWrite`（只查
> 会话）与 Handles 的 `TryUse`（只查句柄）在统一模型里都成为同一条更严格的双
> 门禁动作，两个旧模型仍可由 stutter 模拟细化。

## 1. 目标与非目标

### 目标

1. **统一状态**：一个状态同时携带完整会话/资源/排空（含 `AllowOverlap`、
   `Activity`、Draining/Dead、资源 owner）、完整句柄/epoch、带静态 `jobPlugin`
   的统一任务表（同时包含票号、payload、捕获 session token/handle）、领域 `mem`
   与诊断幽灵量。
2. **统一动作**：`Attach/DetachSession/FinishDrain/Register/Unregister/Bind/
   DetachHandle/NewEpoch/Submit/Complete/ReclaimDone/TryCommit/TryWrite`；所有
   命令返回显式 `Result`，失败整状态恒等，四个 `Max*` 上界 fail-closed。
3. **三向 refinement（真实 import 旧项目）**：
   - `Unified` 投影到旧 `HotReload`（擦除句柄/票号/载荷/回调幽灵，统一任务表投影
     为 HotReload 静态 `jobPlugin` + `jobOwner` 代次 + 状态；`TryCommit` 映射旧
     `doApply`，`TryWrite` 映射旧 `doTryWrite`，`Submit/Complete/ReclaimDone` 映射
     同名动作）；
   - 投影到旧 `Handles`（擦除会话/资源/任务，保留 live/gen/epoch/mem 与
     `handleLastWrite`；`TryCommit` 与 `TryWrite` 成功映射旧 `tryUse`）；
   - 投影到旧 `Callbacks`（当 Config 的 `enableDirectWrite=false` 时；擦除静态
     jobPlugin 与 HotReload/Handles 的额外幽灵，任务表映射到回调 owner Option；
     全部回调命令映射；被 disabled 的 `TryWrite` 是 stutter）；
   - 每个投影证明初始映射、单步模拟（目标状态不变 = stutter 或恰为旧一步）、任意
     有限动作表/MTr 模拟，并把旧项目的安全不变量转移到统一可达状态；**真实
     path require/import 旧模块，不复制改名**。
4. **新安全后果**：失效/旧会话/旧句柄/旧 epoch/旧票号/重复完成/上界耗尽对任何
   命令都无效果；直接写入必须双门禁；只有 `TryCommit`/`TryWrite` 可改 `mem`；
   `lastCommit`/`lastWriter`/`handleLastWrite` 幽灵不变量成立；任务票号/payload
   只属于当前任务；资源只属活动代；Draining/Dead 不回退。
5. **非空反例与正例**：正常配置安全可满足且成功路径可达（合法异步提交、合法
   直接写入、资源/排空/overlap 生命周期）；至少三个缺陷反例：`IgnoreTicket`、
   **直接写跳过句柄门禁**、**直接写跳过会话门禁**（建议加 `IgnoreCounterBound`），
   均为真实可达轨迹、正确同轨迹拒绝、违反具体不变量。

### 非目标

- 不证明机器整数回绕/耗尽/C++/ABI/线程/内存/引擎绑定/领域业务/活性公平性
  （活性在 `formal/progress/` 就 Callbacks 模型单独证明）；`Max*` 是抽象 Nat 上界。
- 不证明 `FinishDrain` 的“调用者 core/排空已真正完成”前提，不证明队列实现；
  工作线程只产生完成事件，主线程安全点执行 `Complete`。
- `enableDirectWrite=true` 时旧 `Callbacks` 没有直接写入动作，因此不声称投影到旧
  Callbacks；旧 Callbacks 细化仅对 `enableDirectWrite=false` 的配置证明。旧
  `Callbacks` 的异步行为在统一模型中仍全部保留。
- 不重证旧项目的全部定理，只把关键安全不变量/提交门禁转移；不修改旧 formal 源。
- 不引入第二套 TLA+ 模型（本轮新层以 Lean 为准；旧 TLA+ 有限结果仍是对应旧模型
  的交叉检查，不替代本模型证明）。

## 2. 类型、配置与状态

参数：`P` 插件、`R` 资源槽、`S` 句柄槽、`J` 任务槽（均 `DecidableEq`）、
`Op`、`Sigma`、任意纯 `commit : Op → Sigma → Sigma`。配置 `Config`：
`allowOverlap : Bool`、`enableDirectWrite : Bool`、
`maxSessGen/maxSlotGen/maxEpoch/maxTicket : Nat`，以及 commit（或作为单独参数）。
`Handle S := {slot : S, gen : Nat, epoch : Nat}`；
`ValidHandle h s := live[h.slot] ∧ gen[h.slot]=h.gen ∧ 0<h.gen ∧ epoch=h.epoch`。

统一状态（名称可等价实现）：
- 会话/资源：`active : P→Nat`、`sessGen : P→Nat`、`draining/dead : P→Finset Nat`、
  `owner : P→R→Nat`。
- 句柄：`live : S→Bool`、`gen : S→Nat`、`epoch : Nat`。
- 任务（同时覆盖 HotReload 与 Callbacks 任务视图）：
  - `jobPlugin : J→P`（静态，来自 HotReload 初始化；任务归属插件）；
  - `jobState : J→idle|pending|done`；
  - `jobOwnerGen : J→Nat`（Submit 捕获的会话代；idle 时为 0）；
  - `jobHandle : J→Handle`（Submit 捕获的句柄；idle 时忽略）；
  - `jobTicket : J→Nat`（每 job 槽高水位，Submit +1，idle/reclaim 后保留）；
  - `jobPayload : J→Option Op`（仅 accepted Complete 写入，idle/pending none）。
- 领域：`mem : Sigma`。
- 诊断幽灵量（不参与任何业务守卫）：
  - `lastWriter : P→Nat`（HotReload `lastWriter`；成功 Attach/DetachSession 清本
    插件 p 为 0；成功 TryCommit/TryWrite 置提交的 `p→g`；其他动作不改）；
  - `handleLastWrite : Option (Handle S)`（Handles `lastWrite`；成功
    Bind/DetachHandle/NewEpoch 清 none；成功 TryCommit/TryWrite 置本次捕获/传入
    handle；其他动作不改）；
  - `lastCommit : Option (P × Nat × Handle S)`（Callbacks `lastCommit`；成功
    Attach/DetachSession/Bind/DetachHandle/NewEpoch 清 none；成功 TryCommit/TryWrite
    置 `(p,g,h)`；其他动作不改）；
  - `confirmedTicket : J→Nat`、`sealedPayload : J→Option Op`（Callbacks 完成
    诊断 ghost；Submit 清 0/none，accepted pending→done Complete 置 `ticket`/
    `some payload`，ReclaimDone/TryCommit 清 0/none，其他动作不改）。

初始状态：`active/sessGen/owner/gen/epoch/ticket/confirmedTicket/jobOwnerGen` 为 0，
live=false，draining/dead 空，jobState=idle，jobPayload/HandleLastWrite/lastCommit/
sealedPayload 为 none，`mem` 与 `jobPlugin` 由调用者给出；HotReload 初态还与
jobPlugin 匹配；Handles/Callbacks 忽略 jobPlugin。

## 3. 统一迁移（所有错误 = 原状态 + `Error`）

沿用 Callbacks 的命令/错误语义，仅新增 `TryWrite` 与静态 `jobPlugin` 约束。`Result`
载荷约定：Success `Attach` 返回 `Ok (some newGen)`，`Submit` 返回
`Ok (some ticket)`，其余成功 `Ok none`；失败 `Error` 且整个状态恒等。`Error`
类别至少区分会话无效/上界耗尽/需排空/任务忙/句柄无效/任务非 pending/票号过期/
任务非 done/归属不符/载荷缺失/资源忙/资源归属错/直接写入禁用等；实现可定优先级。

1. `Attach(p)`：同 Callbacks（`active[p]=0`、`sessGen[p]<maxSess`、`allowOverlap ∨
   draining[p]=∅`）；成功 `g'=sessGen[p]+1`、active/sessGen=g'、清
   `lastCommit:=none`、`lastWriter[p]:=0`；不动 `handleLastWrite`、资源/句柄/任务/
   mem。失败恒等。
2. `DetachSession(p,g)`：`0<g ∧ active[p]=g`；成功 active[p]=0、清本代资源、
   `draining[p]` 插入 g、清 `lastCommit=none`、`lastWriter[p]=0`；其余不变；
   失败恒等（旧代/重复不冻结新代）。
3. `FinishDrain(p,g)`：`0<g ∧ g∈draining[p]`；draining erase/dead insert；其余
   （含 mem/ghosts/jobs/session active/lastWriter/handleLastWrite）不变。
4. `Register/Unregister(p,g,r)`：同 Callbacks；仅当前活动代且资源独占/归属；
   不改 mem/ghosts/任务。
5. `Bind(s)`：`!live[s] ∧ gen[s]<maxSlot`；成功 gen+1/live=true/
   `lastCommit:=none`、`handleLastWrite:=none`；不动 mem/会话/资源/任务。
6. `DetachHandle(s,g)`：`live[s] ∧ gen[s]=g ∧ 0<g`；成功 live=false、保留 gen、
   `lastCommit:=none`、`handleLastWrite:=none`；不动 mem/epoch/其他。
7. `NewEpoch()`：`epoch<maxEpoch`；成功 epoch+1、`lastCommit:=none`、
   `handleLastWrite:=none`；不动 live/gen/会话/资源/任务/mem。
8. `Submit(p,g,h,j)`：成功条件
   `0<g ∧ active[p]=g ∧ jobPlugin[j]=p ∧ jobState[j]=idle ∧ ValidHandle(h) ∧
   jobTicket[j]<maxTicket`；成功 ticket+1、pending、`jobOwnerGen[j]:=g`、
   `jobHandle[j]:=h`、`jobPayload[j]:=none`、confirmed=0/sealed=none；不改
   mem/lastCommit/lastWriter/handleLastWrite；成功返回 `Ok (some ticket)`。
   `jobPlugin` 静态限制使统一任务表同时投影 HotReload（静态任务归属）与
   Callbacks（捕获 owner p）。
9. `Complete(j,ticket,payload)`：成功 iff `pending ∧ jobTicket[j]=ticket`；成功
   pending→done、`jobPayload[j]:=some payload`、`confirmedTicket[j]:=ticket`、
   `sealedPayload[j]:=some payload`；owner/其余不变（不写 mem/ghosts(lastCommit/
   lastWriter/handleLastWrite)/ticket）；失败/重复/错票/0 票/已 done 恒等；done 后
   绝不覆盖 payload。
10. `ReclaimDone(p,g,j)`：成功条件 `0<g ∧ done ∧ jobPlugin[j]=p ∧ jobOwnerGen[j]=g`；
    成功 idle、ownerGen=0、payload=none、confirmed=0/sealed=none、ticket 保留；
    不要求 active、不写 mem/lastCommit/lastWriter/handleLastWrite；pending 不可回收。
11. `TryCommit(p,g,j)`（无载荷参数）：成功 iff `0<g ∧ active[p]=g ∧ done ∧
    jobPlugin[j]=p ∧ jobOwnerGen[j]=g ∧ ValidHandle(jobHandle[j]) ∧
    jobPayload[j]=some payload`；成功 `mem:=commit payload mem`、
    `lastCommit:=some(p,g,jobHandle[j])`、`lastWriter[p]:=g`、
    `handleLastWrite:=some(jobHandle[j])`、job idle、ownerGen=0、payload=none、
    confirmed=0/sealed=none、ticket 保留；其余表不变。失败恒等（绝不从当前 slot
    重拼 h，调用方不能传 op）。
12. **`TryWrite(p,g,h,out)`（新增直接同步写入）**：
    - 成功 iff `enableDirectWrite=true ∧ 0<g ∧ active[p]=g ∧ ValidHandle(h)`；
    - 成功：`mem:=commit out mem`、`lastCommit:=some(p,g,h)`、`lastWriter[p]:=g`、
      `handleLastWrite:=some h`；不改会话/资源/句柄表/任务/票号/payload/epoch；
      返回 `Ok none`；
    - 若 `enableDirectWrite=false`：返回 `Error DirectWriteDisabled` 且恒等；
      会话/句柄任一不满足亦返回 Error 且恒等。
    - 不生成/消费 job/ticket；异步路径仍必须走 `Complete→TryCommit`。

所有失败/错误分支（含上界耗尽）必须整状态恒等（含全部 ghost 与 payload）。

## 4. 安全不变量与细化验收

- **U1 会话/资源**：`sessGen[p]≤maxSess`；`active[p]=0∨active[p]=sessGen[p]`；
  `owner[p,r]≠0⇒active[p]=owner[p,r]`；draining/dead 的元素∈`1..sessGen`、互不相交、
  不含当前 active；AllowOverlap=false 时成功 Attach 还须 draining=∅；旧代
  Detach/FinishDrain/Unregister/Register 无效果；`lastWriter[p]≠0 ⇒
  lastWriter[p]=active[p]`。
- **U2 句柄/上界**：`gen[s]≤maxSlot`、`epoch≤maxEpoch`、live⇒gen>0、
  `handleLastWrite=some h ⇒ ValidHandle h`（Handles `lastWrite` 不变量）；Bind/
  NewEpoch 严格增、达界失败恒等；**曾有效句柄失效后任意未来有限执行永久无效**：
  `invalidHandle_permanent`（`Unified/Invalidation.lean`，经真实 Handles 投影 MTr
  模拟与旧 `Handles.once_invalid_never_valid`/H8 证明）：若 `h` 在 `s` 有效，
  `s →* u` 后 `h` 在 `u` 无效，`u →* t` 为任意有限继续，则 `h` 在 `t` 仍无效；
  `after_detachHandle_never_valid`/`after_newEpoch_never_valid` 是具体失效动作版本；
  `invalidHandle_*_no_effect` 证明无效句柄的 `TryWrite`、捕获该句柄的 `TryCommit`、
  以该句柄 `Submit` 均整状态恒等。该永久性定理不需要 `Inv`，对任意状态成立；
  “曾有效”前提不可省，未 Bind 前无效的句柄可经合法 Bind 变有效
  （`demo_forged_handle_becomes_valid`）。
- **U3 任务/票号**：`jobTicket[j]≤maxTicket`；`jobState[j]≠idle ⇒ 0<jobTicket[j]`；
  非 idle ⇒ ownerGen≤sessGen[jobPlugin[j]] 且 ownerGen>0；idle⇔ownerGen=0 且
  (jobOwner Option none)；pending/done ⇒ payload pattern 符合（pending none、
  done some）；Submit 严格+1，其他动作不改 ticket；pending 不可回收；Reclaim/
  TryCommit 只清目标 job 的 owner/payload/state 保留 ticket，不改其他 job；
  `jobHandle[j]` 是 Submit 时捕获、之后不变直到 idle，不在 TryCommit 中重拼。
- **U4 完成唯一**：`CompletionSound`: done ⇒ `confirmedTicket=jobTicket ∧
  jobPayload=sealedPayload`；正确模型中 Complete 改变状态 iff pending∧票号匹配；
  错票/0票（由非 idle ticket>0）/重复 done 恒等且不覆盖 payload。
- **U5 提交/直接写门禁**：`lastCommit=some(p,g,h) ⇒ 0<g ∧ active[p]=g ∧
  ValidHandle(h)`（幽灵只由成功 TryCommit/TryWrite 设置、由生命周期动作清空）；
  只有成功 `TryCommit`/`TryWrite` 可改变 `mem`；前者用 accepted payload 且双门禁+
  任务归属/done，后者用调用 op 且双门禁（`enableDirectWrite` 时必须）；其余
  命令不改 mem；失败/错误命令不改任何字段。
- **U6 失败卫生/上界**：所有 Error/无效/重复/旧代/旧票号/旧 epoch/冲突资源
  调用整状态恒等；四上界 fail-closed，无回绕；Result 成功值与 SPEC §3 一致。
- **U7 细化**（真实 import；不是复制）：
  - `projectHotReload`、`projectHandles`、`projectCallbacks` 状态映射；
  - 各自 `project_init`：与旧 `State.init` 对齐（Callbacks 忽略 jobPlugin、
    HotReload 使用同一 `jobPlugin`、Handles 忽略 jobPlugin；mem 同一）；
  - `step_sim_hot`、`step_sim_handles`、`step_sim_callbacks`（Callbacks 只在
    `enableDirectWrite=false`）单步模拟：状态投影要么不变，要么为目标模块真实
    `step` 的一步（映射见 §1；HotReload/Handles `TryWrite` 成功映射旧动作）；
  - 由单步归纳出 `run_sim_*`/`mtr_sim_*`：任意有限命令表存在目标动作表（允许零步
    stutter）使投影等于目标 `run`/`MTr` 终点；并转移旧关键安全不变量（HotReload
    `Inv`、Handles `Inv`、Callbacks `Inv`/`CommitSound` 对应定理，真实引用旧模块）。
  - 投影方向是“统一模型（更严格、更多隐藏状态）→旧模型”；旧模型可有多余
    （如无句柄 TryWrite/TryUse、启用 direct write 的旧 Callbacks 不覆盖）行为，
    不声称反向。
- **U8 非空与缺陷**：
  - 正常配置存在合法可达路径：`Attach→Bind→Submit→Complete→TryCommit` 成功提交
    accepted payload；合法 `Attach→Bind→TryWrite` 成功直接写入并更新 ghosts；
    资源 Register/Unregister、DetachSession、FinishDrain、overlap true/false 路径
    可达；Safety 不空真。
  - 缺陷最小改动并给真实 Concrete/CSLib MTr 可达反例、正确模型同轨迹结果不同且
    不变量成立：至少 `IgnoreTicket`（忽略票号→K4/U4 违反）、
    `DirectWriteSkipHandle`（TryWrite 跳过 ValidHandle→旧句柄/旧 epoch/失效句柄
    经直接写污染 mem/lastCommit，违反 U2/U5）、`DirectWriteSkipSession`（TryWrite
    跳过 active 会话→旧会话经直接写污染，违反 U1/U5）；建议加
    `IgnoreCounterBound`（越上界）。所有缺陷仅替换目标命令，其他动作保持正确。
- **U9 模型边界**：不证机器整数/C++/线程/活性；不声称旧 HotReload/Handles 完整
  动作集在反向（旧→统一）可嵌入；不重证旧模型未覆盖的动作；Handles `HandleOf`
  仍为纯读（统一可定义同式纯函数并证明与旧等价，不作迁移）。

## 5. 机器模型与验证边界

- 目录：`formal/unified/lean/`（Lean 4.37 + CSLib，真实 path require
  `smcpp-hotreload-lean`、`smcpp-handles-lean`、`smcpp-composition-lean`、
  `smcpp-callbacks-lean`）；本文件为规格。独立工程，不改旧项目。
- 全量 `Unified/Axioms.lean` 覆盖 270 条 theorem/lemma（含 8 条 `@[simp] theorem` 与
  U2 定理），只使用标准公理子集，无 `sorry`/自定义 `axiom`/`native_decide`。在调整
  path 依赖后运行 `lake build` 与 `lake env lean Unified/ImportCheck.lean` 复核真实
  import 关系；`Unified/Axioms.lean` 单独执行 `#print axioms`。
- 三份投影均真实 import 旧工程并证明单步/任意有限 MTr 模拟与旧不变量转移；Callbacks
  投影只覆盖 `enableDirectWrite=false`。证据/边界见 `lean/RESULTS.md`。
- 模型不证明 C++ 实现、线程/内存/ABI、机器整数、引擎、活性或旧模型反向细化；`HandleOf`
  仍为纯读。模型是抽象安全性论证，不替代 C++ 测试、ASan 或真实引擎验证。
