# 组合提交门禁协议（热重载会话 × 世代句柄/epoch）

> 状态：形式规格（尚未实现 C++）。本目录只继续理论形式化；不接 CMake/CI/发布，
> 不修改模板核心。两种前序模型分别见 `formal/hot-reload/` 与
> `formal/handles/`，本规格验证它们组合时最关键的一条端到端接口：
>
> **一个迟到的异步结果，只有在提交时同时通过「活动插件会话代次」与「有效世代句柄
> （含 slot/live/gen/epoch）」两道门禁，才能改变领域状态；任一旧代/旧回合/
> 失效句柄/旧任务所有者都使其完全无效果。**
>
> 本模型是两种协议的提交相关投影（重新联合建模），不是对两套 Lean 项目的机械
> import；未重证热重载的资源槽/AllowOverlap/FinishDrain 或句柄模型的全部细节。

## 1. 范围与非目标

### 目标

将前两组协议在**同一个主线程串行状态机**中组合：

- 插件会话层：每个插件有当前活动会话代次 `Active(p)`；`Attach(p)` 签发下一代，
  `DetachSession(p,g)` 只吊销当前代；旧代提交失败。
- 句柄层：`Handle = (slot, gen, epoch)`，`ValidHandle(h)` 要求槽位存活、slot 的
  gen 等于、epoch 等于当前 round epoch 且 gen>0；`Bind/DetachHandle/NewEpoch`
  改变这些事实。
- 任务层：插件在当前活动会话下为某个有效句柄提交异步任务（`Submit`），worker
  完成后标记（`Complete`），主线程 `TryCommit` 再次检查**会话门禁 + 任务归属 +
  句柄门禁**，全部通过才调用纯 `commit(op)` 并消费任务；迟到/旧代结果失败为
  整个状态恒等。
- 证明：成功提交必然同时满足两道门禁；仅会话陈旧/仅句柄陈旧/仅 epoch 陈旧
  各自都会使提交无效果；`Complete` 等旁路动作不能写领域状态；存在合法
  `Submit → Complete → TryCommit` 成功路径（非空真）。

### 非目标 / 未在本模型重证

- 不重证热重载模型的资源槽、`AllowOverlap`、`FinishDrain`、detach 排空等细节；
  本模型的 session 只保留提交门禁所需的 `Active/Attach/DetachSession`。
  并发/未结算旧代是否仍 draining 不影响“只有 Active 代才可提交”的门禁；完整
  联合状态机的组合细化留待未来。
- 不重证句柄模型的所有幽灵/失效永久细节之外的内容；组合模型保留 `ValidHandle`
  及 `live/gen/epoch` 生命周期迁移和必要的单调/永久性（Lean 侧）。
- 不定义直接同步写入的新动作；实现中同步写入必须使用同一“两门禁”判定。本模型
  只证明异步 `TryCommit` 路径；直接写入的单独定理可后续用同一守卫特化。
- 不证明 C++ 实现、引擎身份/serial、线程/内存模型、ABI、gamedata/Build ID、
  领域 commit 语义、异常安全、整数回绕/耗尽或活性。
- 不把 TLA+ 有限实例结论外推为任意规模；不把 Lean 抽象模型等同于实现。

## 2. 抽象状态

类型参数：`P`（插件身份）、`S`（槽位/命名空间键）、`J`（有界任务槽）、`Op`
（提交操作）、`Sigma`（领域持久状态）；`P,S,J` 需要可判定相等（仅用于函数表）。
`commit : Op → Sigma → Sigma` 是任意纯全函数。

- 会话层：
  - `active : P → Nat`：当前活动会话代，0 表示无；
  - `sessGen : P → Nat`：已签发的最大会话代（初始 0，只增）。
- 句柄层：
  - `live : S → Bool`（初始 false）；
  - `gen : S → Nat`（初始 0；成功 Bind 严格 +1；live 时 >0）；
  - `epoch : Nat`（初始 0；NewEpoch 严格 +1）；
  - `Handle(s,g,e)` 值结构含 `slot : S`、`gen : Nat`、`epoch : Nat`。
- 任务层：
  - `jobState : J → idle | pending | done`；
  - 对非 idle 任务记录其所有者三元组 `owner[j] = (p, g, h)`，其中 `p` 是插件、
    `g` 是提交时的会话代、`h` 是该任务**提交时捕获**的句柄（不得在完成/提交时
    重新从 slot 拼一个新句柄）；idle 任务无有效 owner。等价表示可用 `Option
    (P × Nat × Handle)`。
- 领域/验证：
  - `mem : Sigma`；
  - `lastCommit : Option (P × Nat × Handle)` 幽灵量：初始 none；成功
    `TryCommit` 设为提交三元组；成功的会话/句柄生命周期迁移清空；其余动作
    不改。它不参与任何业务守卫，只用于检查最近一次提交是否合法（以及缺陷
    反例的状态可观察性）。实现可只保留只读调试统计。
- 有效谓词（与 `formal/handles` 相同）：
  ```text
  ValidHandle(h, s)  ⇔  live[h.slot] = true
                    ∧  gen[h.slot] = h.gen
                    ∧  h.gen > 0
                    ∧  epoch = h.epoch
  ```
- 会话有效谓词（本模型所需）：`SessionActive(p, g) ⇔ g > 0 ∧ active[p] = g`。

## 3. 迁移规则

所有操作只在游戏主线程串行执行；`Complete` 建模为 worker 完成后在安全点投递的
主线程事件，可以与任意其他步骤交错。每个无效调用都必须使**整个状态恒等**
（stutter；允许在实现中返回等价错误，但不能写入）。`HandleOf` 沿用
`formal/handles` 的纯读语义，本组合模型主要验证已捕获句柄的使用。

### 3.1 会话层

- `Attach(p)`：仅当 `active[p] = 0`；
  - `g' = sessGen[p] + 1`；`active[p] := g'`；`sessGen[p] := g'`；
  - `lastCommit := none`；不动句柄/任务/`mem`。
  - `active[p] ≠ 0` 时无效果（不覆盖活动会话）。
  - 本投影没有 Draining/AllowOverlap；允许前代已 Detach 后立即 Attach 新代。
    旧代任务/句柄记录仍保留，提交由门禁与 owner 拦截。
- `DetachSession(p, g)`：仅当 `SessionActive(p, g)`（即 `g>0 ∧ active[p]=g`）；
  - `active[p] := 0`；`lastCommit := none`；不动句柄/任务/`mem`/`sessGen`；
  - 旧代/重复/零代/错误 p 的 Detach 无效果，不冻结新代会话。

### 3.2 句柄/回合层

- `Bind(slot)`：仅当 `live[slot] = false`；
  - `gen[slot] := gen[slot] + 1`；`live[slot] := true`；`lastCommit := none`；
  - 不改 `epoch`/`mem`/会话/任务；live 槽再次 Bind 无效果；不覆盖活动对象。
- `DetachHandle(slot, g)`：仅当 `live[slot] ∧ gen[slot] = g`；
  - `live[slot] := false`；保留 `gen`；`lastCommit := none`；不改 `epoch`/`mem`/
    会话/任务；旧代/重复/错误 g/空槽均无效果（不杀新 Bind）。
- `NewEpoch()`：`epoch := epoch + 1`；`lastCommit := none`；不改 `live`/`gen`/
  `mem`/会话/任务。旧 epoch 句柄通过 `ValidHandle` 的 epoch 项失效。
- 组合模型中无单独的 `HandleOf` 迁移；`Submit` 的句柄参数必须是调用方按
  `HandleOf` 语义取得的当前有效句柄（`Submit` 自己仍会验证）。本模型省略
  `TryUse`；`TryCommit` 内联了相同的 `ValidHandle` 检查。

### 3.3 任务与提交

- `Submit(p, g, h, j)`：仅当
  `SessionActive(p,g) ∧ jobState[j] = idle ∧ ValidHandle(h, s)`；
  - `jobState[j] := pending`；`owner[j] := (p,g,h)`；
  - 不改 `mem`/`lastCommit`/会话/句柄/其它任务。
  - 其他情况（含旧代会话、无效句柄、占用任务槽）无效果。
- `Complete(j)`：仅当 `jobState[j] = pending`；
  - `jobState[j] := done`；`owner[j]`（含捕获句柄）保留；
  - 不改 `mem`/`lastCommit`/会话/句柄/其它任务；可迟到（原会话已 Detach/换代、
    句柄已失效、epoch 已推进后均可发生），但只改状态标记。
- `ReclaimDone(p, g, j)`：仅当 `jobState[j] = done ∧ owner[j] = (p,g,h)`（某个 h）；
  - `jobState[j] := idle`；owner 清空/忽略；不改 `mem`/`lastCommit`/会话/句柄；
  - 不要求 p 的会话当前活动；仅回收自身归属的 done；pending 不可回收/复用；
  - 旧代/错 owner 无效果；不能清掉其他代的 done 任务。
- `TryCommit(p, g, j, op)`：
  - **成功当且仅当**：
    1. `SessionActive(p,g)`（会话门禁：当前活动会话代匹配）；
    2. `jobState[j] = done` 且 `owner[j] = (p,g,h)`（任务槽/关联会话代/捕获句柄都
       完全归因于此 token；不允许新代消费旧代任务）；
    3. `ValidHandle(h, s)`（句柄门禁：slot live、gen 匹配且 >0、epoch 匹配当前）；
  - 成功：`mem := commit(op, mem)`；`lastCommit := some (p,g,h)`；
    `jobState[j] := idle`（owner 清空）；其他表/`epoch`/`live`/`gen` 不变；
  - 任一条件不满足：**整个状态恒等**；不消费任务、不写 `mem`/`lastCommit`；
    之后可由 `ReclaimDone(p,g,j)` 按原 owner 清理（如果 done）。
  - 关键：检查的是 `owner[j]` 中提交时捕获的 `h`，不是在 TryCommit 时用当前
    slot/gen/epoch 重新生成句柄；不能以“新句柄 + 旧任务”或“改字段”绕过。

## 4. 安全不变量（验证目标）

状态型不变量：

- **C1 会话结构（SessionAccounting）**：`active[p] ∈ {0, sessGen[p]}`；
  `sessGen` 只在成功 Attach 严格 +1；不会出现 `active[p]` 指向未签发代；
  `SessionActive(p,g) ⇒ g>0 ∧ active[p]=g`（定义）；活跃会话至多一个（`active`
  为函数）。
- **C2 句柄结构（HandleAccounting）**：`live[s] ⇒ gen[s]>0`；`gen`/`epoch`
  在任意从初始状态可达的执行中单调不减、每次成功 Bind/NewEpoch 严格增；
  `ValidHandle` 定义如上；曾有效句柄失效永久（可从 `formal/handles` 同型引理
  在组合中重证或沿用其证明思路）。
- **C3 任务簿记（JobAccounting）**：`jobState[j] = idle ⇔ owner[j] = none`（等价
  地 idle 时无有效 owner）；`pending/done` 时 owner 为 `(p,g,h)`，`g>0` 且
  `g ≤ sessGen[p]`；`done` 的 owner 在 Complete/单体交错的任意时刻保持不变
  （直到成功 TryCommit/ReclaimDone 清空）；不存在“owner 属于其他任务”的别名。
- **C4 提交门禁健全（CommitSound / BothGates）**：若
  `lastCommit = some(p,g,h)`，则当前状态满足
  `SessionActive(p,g) ∧ ValidHandle(h, s)`。生命周期迁移在使任一事实失效时必须
  清空/刷新 `lastCommit`；`Submit`/`Complete`/`ReclaimDone` 不使其失效。
- **C5 成功提交效果/非空真（CommitEffect）**：当 C4 门禁三条件均成立时
  `TryCommit` 确实写入 `mem := commit(op, mem)`、置 `lastCommit := some
  (p,g,h)` 并释放该 job；存在从 `State.init` 出发的
  `Attach(p) → Bind(s) → Submit(p,g,h,j) → Complete(j) → TryCommit(p,g,j,op)`
  合法路径，终态 `mem = commit(op, init.mem)` 且 `lastCommit` 为上述三元组。
  （证明门禁不是“永远拒绝”的空真式。）

单步安全结论（C5–C7，均为整状态恒等）：

- **C5 旧会话不写（SessionStaleNoEffect）**：当 `active[p] ≠ g`（含 g=0/旧代/
  错误代/未 attach）时，任意 h、任意 job 状态下 `TryCommit(p,g,j,op)` 等于原
  状态；**即使句柄仍有效、任务 done 且属于该旧代 token** 也无效果。
- **C6 旧句柄/旧回合不写（HandleStaleNoEffect）**：当 `SessionActive(p,g)` 且
  jobState/owner 均完全匹配 `(p,g,h)` 为 done 时，若 `¬ValidHandle(h,s)`
  （槽位空、gen 不匹配/旧代、h.gen=0、epoch 不匹配/旧回合），`TryCommit` 仍等于
  原状态；不得写 `mem`/`lastCommit`/清 job。
- **C7 旁路不可写（NoBackdoorCommit）**：`Attach`、`DetachSession`、`Bind`、
  `DetachHandle`、`NewEpoch`、`Submit`、`Complete`、`ReclaimDone` 的任何成功
  执行都不改变 `mem`；`Complete` 只改变该 job 的 done 标记，永不直接调用
  `commit`；`Submit`/`ReclaimDone` 也不写 `lastCommit`。只有成功的 `TryCommit`
  可以改变 `mem` 并设置 `lastCommit`。
- **C8 失败卫生/幂等（FailureHygiene）**：无效 `TryCommit`/`Submit`/`Complete`/
  `ReclaimDone`/会话/句柄迁移均不改任何状态；重复 Complete/ReclaimDone/
  DetachSession/DetachHandle 无二次写入；无效的旧代生命周期动作不影响新代。

## 5. 缺陷版本与非空反例（模型须覆盖）

缺陷只在 **`TryCommit`** 的门禁上注入（`Submit`/`Complete` 等保持正确守卫），
使反例明确归因于提交门禁；正常配置所有缺陷关闭。

1. **`DefectSkipSessionGate`**：`TryCommit` 去掉会话门禁
   `SessionActive(p,g)`（仍检查 job done/owner 与 `ValidHandle(h)`）。
   - 反例路径：`Attach(p)`（g=1）→ `Bind(s)`（gen=1）→
     `Submit(p,1,h(s,1,epoch=0),j)` → `Complete(j)` → `DetachSession(p,1)` →
     `Attach(p)`（g=2）→ `TryCommit(p,1,j,op)`。
   - 句柄仍有效、job 仍归 `(p,1,h)` done；正确模型整状态无效果；缺陷模型写
     `mem/lastCommit` 且清 job，`lastCommit` 的会话代 1 与当前 active=2 不符
     （违反 C4）。也可让 Detach 后无 active（active=0）提交，但 `SessionActive`
     含 g>0 时不成立，同样应拒绝。
2. **`DefectSkipHandleGate`**：`TryCommit` 去掉整个 `ValidHandle(h)` 检查（仍
   要求活动会话与 job owner 匹配）。
   - 反例（旧 gen）：`Attach(p)`→`Bind(s)`→`Submit(p,1,h1,j)`→`Complete`→
     `DetachHandle(s,1)`→`Bind(s)`（gen=2）→`TryCommit(p,1,j,op)`。
     当前会话仍活动，旧 h1 的 gen=1 与当前 gen=2 不符；正确无效果，缺陷写入
     `mem/lastCommit`。反例（epoch）同理可在 Complete 后 `NewEpoch()` 再提交，
     证明也覆盖旧回合（若模型单独实现 `DefectSkipEpochGate` 则更直接）。
   - `ValidHandle` 的四个合取项（live/gen/正 gen/epoch）均属门禁；测试至少
     展示 live 或 gen 与 epoch 中的两种失效原因，不得只测 `h.gen=0` 这种
     Submit 本就拒绝的不可达路径。
3. **`DefectSkipEpochGate`（可选但推荐）**：只去掉 epoch 相等项（保留 live、
   gen 匹配、gen>0 与会话/job 检查）。
   - 反例：`Attach(p)`→`Bind(s)`→`Submit(p,1,h(e=0),j)`→`Complete`→
     `NewEpoch()`（epoch=1）→`TryCommit(p,1,j,op)`。正确模型（同前序 handles
     模型）拒绝；缺陷模型写入且 `lastCommit.h.epoch=0 ≠ epoch=1`，违反 C4。
   - 旧回合陷阱不可被“live/gen 仍匹配”绕过。

正确模型必须满足 C1–C8；缺陷配置必须使 C4（或对应的 C5/C6）真的被违反，
并给出可达轨迹与具体值（Lean 用 theorem + `decide`/`#eval`；TLA 用
`INVARIANT` 失败到达反例）。`Safety` 不应只是 `LastCommit` 的恒真重述：
C4 在缺陷中必须被反例证伪，C5–C7 作为动作等式/框架定理或显式 skip 检查。

## 6. 环境假设与边界

1. 主线程串行；worker 只投递 `Complete` 事件（主线程安全点执行），不直接改表；
   `Complete` 可与任意操作交错。无公平性/活性：Complete 可永不发生。
2. 会话层是热重载提交相关投影：Draining/资源槽/AllowOverlap/FinishDrain 未在
   本模型重证；它们不影响“只有当前活动会话代可提交”的结论，但完整联合模型的
   机械化组合/细化尚未做。`Attach` 在本投影只是在 `active[p]=0` 时签发下一代；
   对应热重载模型任一种 `AllowOverlap` 策略下成为 Active 的会话都满足此门禁。
3. 句柄层继承 `formal/handles/SPEC.md` §5 全部假设：引擎/binding 提供可信的
   Bind/Detach 事件与原始代次、Slot 命名空间唯一、句柄不防伪造、无整数回绕
   （`gen/epoch` 用无界 Nat；具体实现上限 fail-closed）、无 C++ 内存/线程证明。
4. 任务表中的句柄必须是 `Submit` 时捕获的 `(slot,gen,epoch)`；`Complete` 不改
   owner/handle；实现不得在完成/提交时用当前 slot 重新拼 h。模型只允许通过
   `Submit` 建立 owner。
5. 仅 `TryCommit` 的异步提交被直接建模；同步写入/其它 effectful 操作若存在，
   必须复用相同的 `SessionActive ∧ ValidHandle` 门禁，本模型不单独证明它们。
6. `ReclaimDone` 可按原 owner 清理 done（即使会话已死/句柄已失效）；pending
   不得回收/复用；`TryCommit` 失败不消费 done 任务，需另行回收。
7. 组合模型的有限 TLA+ 实例只检查所列常量域；g=0/越界 token 不在 with 域。
   模型不证明任意 `P/S/J` 有限性（Lean 对任意 `DecidableEq` 类型参数化）。

## 7. 机器模型与验收

| 规格 | Lean 4 + CSLib（`formal/composition/lean/`） | PlusCal/TLA+（`formal/composition/tla/`） |
|---|---|---|
| 状态/动作 | 参数化 `P/S/J/Op/Sigma/commit`；`Attach/DetachSession/Bind/DetachHandle/NewEpoch/Submit/Complete/ReclaimDone/TryCommit` 全函数，无效 stutter；用真实 CSLib `LTS/MTr/TrInv/MTrInv`（可用 `MTr.comp`） | PlusCal 多步一个主线程循环、`either` 选择全部动作（含无效 skip/任意参数）；常量 `Plugins/Slots/Jobs/Ops/MaxSessGen/MaxSlotsGen/MaxEpoch` 与缺陷开关；允许/缺陷配置 |
| C1–C8 | 单步/框架/无效果/成功效果定理 + `Inv`（含 `lastCommit` valid、live_pos、job accounting）对任意有限执行；至少证明 C4/C5/C6/C7 整状态等式与合法 Commit 存在性 | 可达状态不变量（范围/会计/Commit 门禁 sound/lastCommit 有效等）+ 完整 Next/TLC 穷尽；Apalache 有界/缩小实例 |
| 缺陷反例 | `BuggyTryCommitSkipSession`、`BuggyTryCommitSkipHandle`（至少 2 个；最好加 SkipEpoch）及从 init 可达具体轨迹；证明正确/缺陷结果不同并违反 C4 | 至少 2（推荐 3）缺陷配置，正确配置必过、缺陷配置 TLC/Apalache 均 exit 12 + 原生 invariant violation；记录关键末态 |
| 非空/界 | 合法 `Attach→Bind→Submit→Complete→TryCommit` 定理；无界 Nat 抽象、整数回绕/活性/引擎不证 | 需有界有限域和允许值；覆盖范围/边界（完整 vs 缩小实例）诚实披露；至少一个合法成功提交轨迹以证明不是死锁/恒拒绝 |

验证与边界：

- Lean 4 工程（`lean/`）证明会话门禁 + 有效句柄/epoch 双门禁的提交安全性、失败恒等、
  单调/失效与成功路径非空；三个缺陷变体有可达反例。`Composition/Axioms.lean` 全量
  322 条 `#print axioms`，仅使用 Lean 标准公理子集，无 `sorry`/自定义 `axiom`/
  `native_decide`。在工程目录运行 `lake build` 与
  `lake env lean Composition/Axioms.lean`（`cslib` path 需按本机调整）。
- PlusCal/TLA+ 工程（`tla/`）对完整/缩小有限实例给出 TLC 穷尽与 Apalache 有界检查；
  `tla/RESULTS.md` 记录正确、缺陷、可达性与诊断配置的结果及未覆盖边界。
- 模型是会话/句柄/提交协议的提交相关投影，不重证热重载资源/排空/overlap 或句柄的
  全部历史细节；不证明 C++ 实现、线程/内存/ABI、机器整数或活性。
