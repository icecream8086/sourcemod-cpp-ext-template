# 异步完成事件、任务票号与执行接口（联合资源/句柄生命周期投影）

> 状态：形式规格（尚未实现 C++）。本目录只继续理论形式化；不接 CMake/CI/发布，
> 不修改模板核心。前序模型见 `formal/hot-reload/`、`formal/handles/` 与
> `formal/composition/`。
>
> 本层补的是**执行接口/回调抽象**，并同时把热重载的资源/排空生命周期与句柄/epoch
> 生命周期联合进一个模型：
>
> - 任务槽被 `ReclaimDone`/提交消费后可再次 `Submit`；旧模型 `Complete(j)` 只按
>   job 槽号匹配，无法区分“旧任务的迟到/重复完成事件”与“新任务自己的完成事件”，
>   可能把新 `pending` 任务提前标成 `done` 并带入旧载荷。本规格为每次 `Submit`
>   签发单调**任务票号**，完成事件必须携带 `(job, ticket, payload)`，只让当前
>   pending 且票号匹配的事件生效一次；`TryCommit` **只提交已完成事件捕获的载荷**，
>   不接受调用方在提交时另传操作。
> - 所有公共命令有显式 `Result/Error` 语义：失败必须返回错误并保持**整个状态恒等**。
> - gen/epoch/session/ticket 计数器都有显式上界；达到上界时 fail-closed 返回
>   `CounterExhausted`，绝不越过上界/回绕复用。具体实现可选择不超过机器位宽容量
>   的上界；模型证明限于该抽象上界，不证明机器算术本身。
> - 在热重载完整会话/资源/排空层上增加 `AllowOverlap`、Draining/Dead、资源归属，
>   在句柄层保留 gen/epoch，在任务层使用票号+载荷。Lean 侧证明它**细化**
>   `formal/composition/` 的旧提交投影（每步要么投影不变，要么等于旧抽象的一步，
>   含 stutter 模拟）；旧投影中直接写入、旧热重载的无句柄任务等不在本投影的
>   可观察动作里（见 §6）。

## 1. 范围与非目标

### 目标（Lean + TLA+ 验证内容）

1. **票号事件关闭迟到/重复完成漏洞**：`Submit` 递增 `jobTicket[j]` 并返回票号；
   `Complete(j,ticket,payload)` 只接受当前 `pending` 且 `ticket = jobTicket[j]`；
   接受后置 `done` 且保存 `payload`；重复 Complete（即使票号相同/不同载荷）或
   旧票号在重提交后到达都无效果，不能覆盖已完成载荷、不能推进新任务。
2. **提交只使用已捕获结果**：`TryCommit(p,g,j)` 不接收 `op` 参数；仅当会话/任务
   归属/done/句柄/载荷全部通过时调用 `commit(payload)`；提交时调用方另传操作
   不能绕过。`TryCommit` 成功消费任务但保留 `jobTicket[j]` 高水位，供下次
   `Submit` 继续递增。
3. **显式结果/失败卫生**：所有命令返回 `Ok ...` 或 `Error ...`；失败返回非 Ok 且
   核心状态（含所有表、计数器、payload、幽灵量）完全不变；无效/重复/旧代/旧票号
   调用都不部分写入。
4. **上界与 fail-closed**：`sessGen/gen/epoch/jobTicket` 带显式 `Max*` 参数；
   成功递增仅在 `< Max` 时发生，失败返回 `CounterExhausted`；上界内计数器单调、
   代次/票号不复用；达上界拒绝而非回绕。
5. **完整资源/排空生命周期联合**：`Attach` 遵守 `AllowOverlap` 与 Draining；
   `DetachSession` 只吊销当前活动代、清本代资源、标记 Draining；`FinishDrain`
   只把 Draining 代转 Dead；`Register/Unregister` 只允许当前活动代且独占资源；
   Dead/Draining 无资源、不能再活动。并发/并存的旧代 Draining 不影响句柄/epoch
   规则；旧代资源/会话不能写。
6. **提交双门禁仍成立**：`TryCommit` 必须当前活动会话 + done + 捕获 owner `(p,g,h)`
   + `ValidHandle(h)`；成功写 `mem` 并记录 `lastCommit=(p,g,h)`（幽灵量）；
   `lastCommit=some(p,g,h)` 不变量给出当前会话与句柄同时有效；旧会话/旧 gen/
   dead handle/旧 epoch/旧票号/TryCommit 失败全部整状态恒等。
7. **Lean 机制细化**：定义 `project : HardenedState → Composition.State`（擦除
   资源/排空/票号/载荷/结果诊断，保留旧投影的会话/handle/job/mem/lastCommit）。
   初始状态映射到 `Composition.State.init`；每一条加固模型命令（含内部资源/
   排空动作、被拒绝的事件、回绕/上界失败）在执行后，投影要么保持原样，要么恰好
   等于旧 `Composition.step` 的一个动作（`Complete` 接受事件映射到旧
   `Complete(j)`，`TryCommit` 成功映射到旧 `TryCommit(..., payload)`；其余对齐）。
   由归纳得到任意有限执行序列的投影可由旧抽象动作序列（允许零步 stutter）模拟，
   且旧 `Composition` 的安全不变量在投影状态上成立。旧模型必须被真实 import
   （路径依赖）而不是复制一份改名。

### 非目标 / 未在本层重证

- 不证明 C++ 实现、线程/内存模型、ABI、引擎绑定/serial/指针复用、gamedata/
  Build ID、SourceMod VM；不证明 `commit` 的领域语义或异常安全。
- 不证明事件队列/调度器的实现或活性：模型只规定**主线程安全点执行的事件处理器**
  的语义；`Complete` 可以任意迟到/重复/乱序发生，等待/公平性不证，pending 事件
  可能永不完成。worker 本身无写核心状态迁移。
- 不证明整数机器算术/Rust/C++ 溢出；抽象 `Nat` + 显式上界只证明按上界 fail-closed
  的协议行为，真实实现需选小于机器上限的 `Max*` 并使用足够宽的类型。
- 不重证旧 `HotReload` 的无句柄任务 `Apply` / `TryWrite` 路径，也不建模直接同步
  写入 `TryWrite`；它们不在本投影可观察动作中（见 §6）。不重证热重载全部 I1–I9
  的完整任务表/订阅细节：本模型资源层只保留资源槽、会话阶段与分配策略，任务层
  已升级为带句柄+票号+载荷的事件任务。
- 不证明多主线程并行、锁/原子性或页外别名；仍假设单主线程串行修改核心表。
- TLA+ 有限实例仅检查所列常量域；`g=0`/越界 token 不在 with 域；其有限结论不
  外推为任意规模。Lean 的参数化安全定理对任意 `P/R/S/J/Op/Sigma` 与任意纯
  `commit`/上界成立。

## 2. 类型与状态

参数（Lean 任意 `Type`；`P/R/S/J` 需 `[DecidableEq]`）：

- `P`：插件身份；`R`：资源槽（Hook/Timer/订阅等共用，订阅须一一映射到资源槽）；
  `S`：实体/玩家句柄槽（命名空间已折进 `S`）；`J`：任务槽；`Op`：工作结果载荷；
  `Sigma`：领域状态；`commit : Op → Sigma → Sigma` 任意纯全函数。
- `allowOverlap : Bool`：Attach 策略参数（不作为可变状态）。
- 上界参数 `MaxSessGen, MaxSlotGen, MaxEpoch, MaxTicket : Nat`（均为抽象上界，
  初值 0；实现可将其设为不超过机器位宽上限的值）。

状态结构：

- 会话/资源：
  - `active : P → Nat`：当前活动会话代（0 无）；
  - `sessGen : P → Nat`：已签发的最大会话代高水位（0..MaxSessGen）；
  - `draining : P → Finset Nat`、`dead : P → Finset Nat`：处于 Draining / Dead 的
    代次集合（0 不出现）；
  - `owner : P → R → Nat`：资源归属代次（0 空闲）。
- 句柄：
  - `live : S → Bool`；`gen : S → Nat`（0..MaxSlotGen）；`epoch : Nat`
    （0..MaxEpoch）；
  - `Handle : Type`，值 `{ slot : S, gen : Nat, epoch : Nat }`；
  - `ValidHandle(h, s) ⇔ live[h.slot] = true ∧ gen[h.slot] = h.gen ∧
    0 < h.gen ∧ epoch = h.epoch`。
- 任务：
  - `jobState : J → idle | pending | done`；
  - `jobOwner : J → Option (P × Nat × Handle)`：idle 为 none；pending/done 存
    提交时捕获的 `(p,g,h)`（不得从当前槽重新拼接）；
  - `jobTicket : J → Nat`（0..MaxTicket）：每 job 槽的票号高水位，Submit 成功
    严格 +1；即使完成/回收也保留，永不复用；
  - `jobPayload : J → Option Op`：仅 accepted Complete 写入；idle/pending 为 none；
    提交消费/回收清 none。
- 验证/诊断幽灵量：
  - `lastCommit : Option (P × Nat × Handle)`：初始 none；成功的
    Attach/DetachSession/Bind/DetachHandle/NewEpoch 清空；成功 TryCommit 设为
    `(p,g,h)`；Submit/Complete/ReclaimDone/FinishDrain/Register/Unregister/
    失败调用不改。实现可仅设备只读统计；不参与业务守卫。
  - 模型可另设缺陷检测 ghost（如 `confirmedTicket`、`sealedPayload`；由 accepted
    Complete 更新），它们不参与守卫/正常写入、投影擦除。若实现不保存，不影响 API；
    仅用于让“旧票号不能完成新任务/重复完成不能覆盖载荷”成为可检查状态不变量。
- 初始状态：`active=0`、`sessGen=0`、`draining=∅`、`dead=∅`、`owner=0`、
  `live=false`、`gen=0`、`epoch=0`、jobState=idle、jobOwner=none、`jobTicket=0`、
  `jobPayload=none`、`lastCommit=none`，`mem` 由调用者给出。

## 3. 公共命令、结果与迁移

主线程串行调用；worker 只产生不可信/可迟到的事件值，不直接改表。每个命令的
结果形如 `Result α`（`Ok value | Error Error`，具体 `Error` 构造可细分；至少能
区分会话无效、上界耗尽、需排空、任务忙、句柄无效、任务非 pending、票号过期、
任务非 done、归属不符、载荷缺失/资源冲突等）。**任何 `Error` 都必须返回原状态**；
下面每个 `*` 守卫失败即 `Error` + 原状态，绝不部分写入。实现可决定失败分类优先级，
但成功条件与效果必须如下。成功返回值采用统一 `Option Nat` 载荷：
`Attach` 成功返回 `Ok (some g')`（新会话代），`Submit` 成功返回
`Ok (some ticket)`（新任务票号），其余命令成功返回 `Ok none`；失败一律
`Error ...` 且无状态变化。

### 3.1 会话与资源

- `Attach(p)`：成功条件
  `active[p]=0 ∧ sessGen[p] < MaxSessGen ∧ (allowOverlap=true ∨ draining[p]=∅)`；
  失败可返回 `SessionActive`/`CounterExhausted`/`MustDrain`。
  - 效果：`g' := sessGen[p]+1`；`active[p]:=g'`；`sessGen[p]:=g'`；
    `lastCommit:=none`；不动 draining/dead/资源/句柄/任务/`mem`；成功返回
    `Ok (some g')`。
  - `active[p]≠0` 不覆盖；非 overlap 且仍有 Draining 时拒绝（必须先 FinishDrain）；
    overlap 允许新代挂起而旧代仍 Draining。`draining/dead` 是集合，不因新 Attach 清空。
- `DetachSession(p,g)`：成功条件 `0<g ∧ active[p]=g`；失败 `SessionInactive`。
  - 效果：`active[p]:=0`；清空所有 `owner[p,r]=g` 的资源槽（只清该代）；
    `draining[p] := insert g (draining[p])`；`lastCommit:=none`；不动 sessGen/
    dead/句柄/任务/`mem`。重复/旧代/0 代/错插件无效果。
- `FinishDrain(p,g)`：成功条件 `0<g ∧ g ∈ draining[p]`；失败 `NotDraining`。
  - 效果：`draining[p] := erase g (draining[p])`；`dead[p] := insert g (dead[p])`；
    不改 active/sessGen/discharging 其他/资源/句柄/任务/mem/lastCommit。
  - 重复/未 Draining/旧代无效果；模型只检查集合状态，不检查“排空完成/调用者是
    core”前提（该前提仍是实现/活性假设，见 §6）。
- `Register(p,g,r)`：成功条件
  `0<g ∧ active[p]=g ∧ owner[p,r]=0`；失败 `SessionInactive`/`ResourceBusy`。
  - 效果：`owner[p,r]:=g`；其他全不变（含 lastCommit/mem/任务/句柄）。
- `Unregister(p,g,r)`：成功条件
  `0<g ∧ active[p]=g ∧ owner[p,r]=g`；失败 `SessionInactive`/`OwnerMismatch`。
  - 效果：`owner[p,r]:=0`；其他全不变；空槽/错代/旧代无效果。

### 3.2 句柄/回合

- `Bind(s)`：成功条件 `!live[s] ∧ gen[s] < MaxSlotGen`；失败
  `SlotLive`/`CounterExhausted`。
  - 效果：`gen[s]:=gen[s]+1`；`live[s]:=true`；`lastCommit:=none`；不动 epoch/
    mem/资源/会话/任务。
- `DetachHandle(s,g)`：成功条件 `live[s] ∧ gen[s]=g ∧ 0<g`；失败 `StaleHandle`。
  - 效果：`live[s]:=false`；保留 gen；`lastCommit:=none`；不动 epoch/mem/其他。
- `NewEpoch()`：成功条件 `epoch < MaxEpoch`；失败 `CounterExhausted`。
  - 效果：`epoch:=epoch+1`；`lastCommit:=none`；不动 live/gen/session/resources/
    jobs/mem。达到 MaxEpoch 后返回错误且 epoch 不变（不回绕）。

### 3.3 任务提交与完成事件

- `Submit(p,g,h,j)`：成功条件
  `0<g ∧ active[p]=g ∧ jobState[j]=idle ∧ ValidHandle(h) ∧ jobTicket[j] < MaxTicket`；
  失败可返回 `SessionInactive`/`JobBusy`/`InvalidHandle`/`CounterExhausted`。
  - 效果：`jobTicket[j] := jobTicket[j]+1`；`jobState[j]:=pending`；
    `jobOwner[j]:=some(p,g,h)`；`jobPayload[j]:=none`；其他不变
    （尤其 `mem`/`lastCommit` 不变）。成功返回该新票号
    `Ok (some (jobTicket[j]))`。
  - 票号捕获在任务表高水位，旧任务/旧事件不携带未来票号；不得重复使用旧票号。
    `Submit` 自身只允许有效句柄；但句柄/会话可在完成前失效，提交时仍重验。
- `Complete(j,ticket,payload)`：主线程在安全点执行的事件处理器（worker 只产生
  事件值，不直接调用）。
  - 成功当且仅当 `jobState[j]=pending ∧ jobTicket[j]=ticket`；
  - 效果：`jobState[j]:=done`；`jobPayload[j]:=some payload`；owner/其他不变
    （不改 `mem`/`lastCommit`/ticket/其他 job/资源/会话/句柄）。
  - 若 job 为 idle、done、票号不匹配/0/越界：返回 `JobNotPending` / `StaleTicket`，
    整个状态恒等；**done 后重复完成不得覆盖 payload**（即使票号相同）。
  - 接受事件恰好一次；重复/乱序/迟到事件由条件自动拒绝。允许任意延迟，不要求
    原会话仍 Active 或句柄仍有效（done 后提交门禁才重新验证）。
- `ReclaimDone(p,g,j)`：成功条件
  `0<g ∧ jobState[j]=done ∧ jobOwner[j]=some(p,g,h)`（p/g 匹配）；
  - 效果：`jobState[j]:=idle`；`jobOwner[j]:=none`；`jobPayload[j]:=none`；
    `jobTicket[j]` 保留；其他全不变（**不要求**活动会话或有效句柄；不写
    `mem`/`lastCommit`）。
  - pending 不可回收；旧代/错 owner/重复/错误 ticket 不适用（该命令不带 ticket）
    无效果/错误；旧代回收不碰新代任务。
- `TryCommit(p,g,j)`：**不接收载荷参数**。
  - 成功当且仅当：`0<g ∧ active[p]=g`（活动会话）∧ `jobState[j]=done` ∧
    `jobOwner[j]=some(p,g,h)`（p/g/捕获句柄全匹配）∧ `ValidHandle(h)` ∧
    `jobPayload[j]=some payload`；
  - 效果：`mem := commit payload mem`；`lastCommit := some(p,g,h)`；
    `jobState[j]:=idle`；`jobOwner[j]:=none`；`jobPayload[j]:=none`；
    `jobTicket[j]` 保留；其他全不变。
  - 任一条件不满足：失败（`SessionInactive`/`JobNotDone`/`OwnerMismatch`/
    `InvalidHandle`/`MissingPayload` 等）且整个状态恒等；不消费 job、不写 mem/
    lastCommit。提交的载荷必须来自该 job 当前 accepted Complete 捕获的 payload；
    调用方没有可传入任意 op 的入口。

### 3.4 事件/工作线程边界

- 模型不包含 worker 直接修改核心状态的迁移。真实 worker 只能生成
  `(j, ticket, payload)` 完成事件投递主线程安全点；主线程执行 `Complete`。事件可能
  重复、乱序、延迟或来自已 Detach/Dead 的会话/失效句柄；`Complete` 仅按
  `pending ∧ ticket` 处理，不检查会话/句柄（那些在 `TryCommit` 重新检查）。
- 单主线程串行调用上述命令；同一时刻只有一个核心命令在执行。无公平性/最终送达。

## 4. 安全不变量（验证目标）

- **K1 会话/资源会计（SessionResourceAccounting）**：
  - `sessGen[p] ≤ MaxSessGen`；`active[p]=0 ∨ active[p]=sessGen[p]`；
  - 成功 Attach 严格增加 `sessGen`，其他动作不增加；旧代不能再次 Active；
  - `owner[p,r] ≠ 0 ⇒ active[p]=owner[p,r]`（资源只属当前活动代）；
  - `draining/dead` 元素均在 `1..sessGen[p]`；二者不相交；均不含当前 `active[p]`
    （若非 0）；成功 Detach 把 g 加 draining 并清其资源，FinishDrain 只把
    draining→dead，Dead 不回 Draining/Active；`DetachSession`/`FinishDrain`/
    `Unregister` 的旧/重复调用无效果。
  - 配置参数：`AllowOverlap=false` 时成功 Attach 还必须 `draining[p]=∅`；
    `AllowOverlap=true` 可并存 draining 旧代与新 active。
- **K2 句柄/计数边界（HandleCounters）**：
  - `gen[s] ≤ MaxSlotGen`、`epoch ≤ MaxEpoch`、`live[s] ⇒ 0<gen[s]`；
  - 所有计数器只增/不变、不越过上界；成功 Bind/NewEpoch 严格 +1，达界失败状态不变；
  - gen 只增不复用，曾有效句柄失效永久（Detach/重 Bind/NewEpoch 后不再 Valid）；
    `ValidHandle` 精确定义（live ∧ gen=g ∧ g>0 ∧ epoch=e）。
- **K3 任务/票号会计（JobTicketAccounting）**：
  - `jobTicket[j] ≤ MaxTicket`；成功 Submit 严格 +1 且返回新值，其他动作不改变
    票号；票号历史值永不复用；
  - `jobState[j] ≠ idle ⇒ 0 < jobTicket[j]`（非空闲任务必有正票号；可达的 0 票
    Complete 因而不可能匹配，不能把新任务的判断建立在任意不可达 0 票状态上）；
  - `jobState[j]=idle ⇔ jobOwner[j]=none`；idle/pending 时 `jobPayload[j]=none`；
    `done` 时 `jobOwner=some(p,g,h)` 且 `jobPayload=some payload`；
    `pending` 时 owner 存在且 payload=none；
  - 非 idle 时 `0<g≤sessGen[p]` 且 `g` 来自活动代 Submit 时的 token；捕获的 `h`
    在 Submit 时 Valid，后续可能失效但不会被改写；
  - pending 不可回收/复用；ReclaimDone 只清自身 done owner/payload；TryCommit 成功
    清目标 job 的 owner/payload/state、保留 ticket，且不改其他 job；
  - 旧代/错误 owner 的 Reclaim/TryCommit 无效果。
- **K4 完成事件唯一/不改写（CompletionSound）**：
  - `jobState[j]=done ⇒` 其当前 `jobPayload` 是由一次 `ticket=jobTicket[j]` 且当时
    `jobState=pending` 的 `Complete(j,ticket,payload)` 写入，且该次事件是使该 job
    pending→done 的唯一一次；此后任何重复/迟到/错票 Complete 不改变状态；
  - 旧票号事件（曾属于旧 Submit）在 `ReclaimDone`/`TryCommit` 后再次 Submit
    （票号严格变大）到达时不得把新 pending 标为 done、不得写入旧 payload，也不得
    覆盖已完成 payload；
  - 缺陷反例：忽略票号/允许覆盖 done payload 必须使 K4 的可检查强形式失败。
- **K5 提交门禁与载荷来源（CommitGate/PayloadProvenance）**：
  - `lastCommit=some(p,g,h) ⇒ 0<g ∧ active[p]=g ∧ ValidHandle(h)`；
  - 只有成功 `TryCommit` 可以改变 `mem`；成功 TryCommit 必须同时满足两门禁、
    done/owner/payload，并将 `mem` 变为 `commit payload mem`（payload 来自该
    job 的 accepted Complete，不是调用参数）；Submit/Complete/ReclaimDone/
    Register/Unregister/FinishDrain/会话/句柄生命周期/失败事件均不写 `mem`；
  - Attach/DetachSession/Bind/DetachHandle/NewEpoch 清空 `lastCommit`；
    Submit/Complete/ReclaimDone/FinishDrain/Register/Unregister 不改它；
    TryCommit 失败不改它。
- **K6 结果/失败卫生（ResultHygiene）**：
  - 每个命令失败返回 `Error` 且**整个状态恒等**（包括所有核心表、计数器、
    payload、幽灵量）；成功返回 `Ok` 并只产生上述字段变化；
  - 计数器达上界、错误会话/代、空/重槽、无效句柄、非 idle Submit、非 pending/
    错票 Complete、未 done/错 owner/旧代 TryCommit、pending 回收、旧代 detach/
    FinishDrain、冲突资源均无效果；
  - 幂等/重复调用不二次写入（除 NewEpoch 成功推进、Submit 幂等保护、Complete
    只接受一次等已定义情形；无效重复全部 stutter）。
- **K7 非空真与细化（Refinement）**：
  - 存在合法有限成功路径（在相应上界>0下）：
    `Attach → Bind → Submit → Complete(new ticket, payload) → TryCommit`，
    末态 `mem=commit payload init.mem`、`lastCommit=(p,g,h)`、job idle 且 ticket 保留；
    合法会话/资源/句柄生命周期路径也可达；Safety 不是恒拒绝/死锁式空真。
  - **Lean 投影细化**：定义 `project` 擦除资源/排空/票号/载荷/诊断 ghost，映射到
    `Composition.State P S J Sigma`（旧 `S` 对应本模型句柄槽 `S`；资源槽 `R` 被
    擦除）；`project State.init = Composition.State.init`，且对每条加固命令
    `project (exec s a).state` 要么等于 `project s`，要么等于
    `Composition.step commit (project s) act` 对某个旧 `Act`；
    - 接受 `Complete(j,ticket,payload)` → 旧 `complete j`（pending→done）；
    - `TryCommit(p,g,j)` → 旧 `tryCommit p g j payload`（由 owner 捕获的 h）；
    - `Attach/DetachSession/Bind/DetachHandle/NewEpoch/Submit/ReclaimDone` 成功分别
      映射到同名旧动作；被拒绝的边界/事件/内部动作映射到零步 stutter；
    - 允许旧抽象有加固模型没有的更多可达路径（例如无引用的旧抽象 Complete），
      但加固模型的每个有限执行投影可由旧抽象动作（零/一步）序列模拟，故旧
      `Composition` 的安全不变量在投影上成立。
  - **TLA+ 有限检查**：不要求机制化 refinement 证明，但需覆盖正确/缺陷配置的
    安全不变量与反例、上界/资源/结算状态，见 §7。

## 5. 缺陷版本与非空反例（模型须覆盖）

缺陷只改变对应层行为；其他动作/守卫保持正确；正确配置全部缺陷关闭。

1. **`DefectIgnoreTicket`（必选）**：`Complete(j,ticket,payload)` 忽略票号检查，
   仍检查 `pending`（其他正确）。
   - 反例：`Attach(p)→Bind(s)→Submit(p,g,h,j)`（票号 1）`→Complete(j,1,opA)
     →TryCommit(p,g,j)`（消费，mem=commit A，ticket 保留 1）`→Submit(...j)`
     （票号 2，pending，新 owner）`→Complete(j,1,opB)`。正确模型：票号 1≠2，
     状态不变（仍 pending/payload none）；缺陷模型把新任务提前置 done、写入旧
     payload B；随后 `TryCommit` 正确拒绝（pending），缺陷提交 B（过早/旧结果）。
     幽灵 `confirmedTicket` 可由 accepted Complete 记录：正确 done⇒
     confirmedTicket=jobTicket，缺陷为 1≠2。轨迹需真正 MTr/可达，且从正确
     初始状态开始、无不可达参数（票号 1 是旧任务已签发过的真实票号）。
2. **`DefectCompleteOverwriteDone`（必选）**：`Complete` 在票号匹配时允许
   `done` 状态也重写 payload（去掉 `pending` 必备条件；idle/错票仍拒绝）。
   - 反例：`Attach→Bind→Submit`（票号 1）`→Complete(j,1,opA)`（done，payload A）
     `→Complete(j,1,opB)`（重复同票号，opB≠opA）`→TryCommit`。正确模型第二次
     Complete 被拒状态不变，提交 A；缺陷模型 payload 被覆盖为 B，TryCommit 提交 B。
     诊断 ghost `sealedPayload` 在首次 pending→done 记录，不变量要求 done 时
     payload=sealedPayload（直到 idle 清空），缺陷违反。
3. **`DefectIgnoreCounterBound`（必选/建议）**：移除一个或多个递增命令的上界
   失败检查（例如 `Attach`/`Bind`/`NewEpoch`/`Submit` 允许在计数=max 时继续
   `+1`；其他守卫仍正确）。
   - 反例：在可达序列中把某计数器推到 `Max` 后再成功递增，使 `sessGen/gen/
     epoch/jobTicket > Max`（违反 K1/K2/K3 上界）或回绕复用代次（若缺陷定义为
     回绕到 0 则违反严格单调/失效）。正确模型返回 `CounterExhausted` 且状态不变。
     若 TLA/Apalache 时间有限，可只对 `jobTicket` 或 `gen` 一个计数器实现此缺陷，
     但必须真实可达并命中明确上界/单调不变量，并注明范围。
（三个缺陷均须在 TLA+ 与 Lean 的最终归档中各有一个主/定向反例配置；若某模型
只实现两项，必须在 RESULTS/README 明确列为未覆盖，不得算通过全部。）

## 6. 环境假设与边界 / 投影

1. **进程/线程模型**：核心表和 `Complete` 只在游戏主线程安全点串行执行；worker
   只投递事件值 `(job,ticket,payload)`。模型不证明队列实现、线程可见性、原子性、
   内存序；实现需以有界队列/安全点投递并保证不直接调 `commit`。
2. **事件载荷可信度**：`payload` 来自 worker 的结果，可能是过期/错误/恶意值；
   票号只绑定事件属于哪次 Submit，保护任务生命周期；worker 计算载荷的正确性
   和领域语义不属于抽象安全。`Complete` 接受后载荷不可被再次覆盖；`TryCommit`
   只提交 accepted payload 一次。
3. **上界**：`Max*` 是抽象 Nat 参数；真实整数溢出/wrap 未证明。实现必须选足够宽
   的无符号类型并把失败门禁做成无回绕的 fail-closed；`Max*=0` 时对应递增命令
   永远失败（模型允许，具体配置需合理上界）。本模型不保证上界耗尽后的活性/恢复。
4. **资源/订阅**：资源槽 `R` 代表 Hook/Timer/订阅等统一归属；每个订阅须一一映射
   到本表的一个资源槽或由实现证明等价的所有权/注销约束；模型不建模底层
   install/uninstall 幂等性与回调重入（由绑定/测试负责）。
5. **排空**：`FinishDrain` 的前提（core 调用、队列/回调已排空）仍是实现契约，
   模型只检查状态 Draining；`AllowOverlap` 两种取值都建模，模型不规定选择策略。
6. **与旧模型关系**：
   - 本模型是 `formal/composition/` 的加固 + 执行接口/资源扩展；Lean 用真实
     import 的 `Composition.State/step` 证明投影模拟（见 K7）。旧 composition 无
     ticket/payload/Result/上界/资源，且其 `Complete(j)`/`TryCommit(...,op)` 参数
     形式更宽；加固模型是其**更严格/更多隐藏状态的实现**，所以旧抽象可有多余
     行为不妨碍模拟。
   - 不含 `formal/hot-reload` 的无句柄任务 `Apply`/`TryWrite`；不含旧
     `formal/handles` 的直接 `TryUse`/`HandleOf` 动作（HandleOf 为纯读，可另由
     投影/API 层证明）。因此本模型不是旧 HotReload/Handles 两个完整 Lean 项目的
     机制化组合；它只机制化细化到旧 `Composition` 投影，并独立证明资源/排空和
     票号/结果语义。完整 HotReload/Handles 三向 refinement 留作后续（如实记录）。
7. **TLA+ 有限性**：`P/R/S/J`、上界、事件载荷取值域均有限；g=0/越界 token 不在
   with 选择域；Apalache 为有界；不把有限验证当无限证明；Lean 提供任意有限轨迹
   （Nat 上界参数）的安全与细化定理。

## 7. 机器模型与验收

| 规格 | Lean 4 + CSLib（`formal/callbacks/lean/`） | PlusCal/TLA+（`formal/callbacks/tla/`） |
|---|---|---|
| 状态/命令 | 参数化 `P/R/S/J/Op/Sigma/commit` + `AllowOverlap` + `Max*`；`exec : Cmd → State → State × Result` 或等价；真实 `Cslib.LTS/MTr/TrInv/MTrInv` 承载执行 | 有限常量 `Plugins/ResSlots/Slots/Jobs/Ops/Max*`、`AllowOverlap` 配置；PlusCal 动作含 Attach/DetachSession/FinishDrain/Register/Unregister/Bind/DetachHandle/NewEpoch/Submit/Complete/ReclaimDone/TryCommit（全部显式 skip/error 分支） |
| K1–K6 | 全部参数化定理；`Result` 错误→整状态恒等；计数器上界/不规则递增拒绝；资源/排空/句柄/票号/载荷/提交门禁/帧与幂等 | `INVARIANT Safety` 合取状态范围/资源会计/排空不相交/计数器界/job ticket-payload 会计/CompletionSound 的 ghost/CommitSound/成功提交见证；动作守卫/显式错误 skip + TLC 穷尽/Apalache 有界 |
| K7 细化 | **真实 import `Composition`**：`project` + `project_init` + 单步模拟/投影动作定理 + 任意有限序列 stutter 模拟 + 旧安全不变量转移；非空成功五步与资源/排空合法路径 | 不要求 TLA 机制化 refinement；检查正确配置与成功提交可达性 + 缺陷反例（与 Lean 定理边界区分） |
| 缺陷 | `DefectIgnoreTicket`、`DefectCompleteOverwriteDone`、`DefectIgnoreCounterBound` 及可执行/可达反例，正确模型同轨迹不同结果与不变量成立 | 至少 3 个缺陷配置（可做定向配置）均 exit 12 + 原生 invariant violation（TLC/Apalache），关键旧票号/覆盖载荷/越界末态写清；正确配置 TLC exit0 + Apalache exit0 正向 `NoError` |
| 上界/界 | 抽象 Nat + 显式 `Max*`；任意 Nat 上界成立；不证机器回绕/C++ | 明确有限常量/实例；完整 vs 缩小 Apalache 用 TLC DOT/BFS 覆盖证据；Apalache 未跑完整则不声称 |

验证与边界：

- Lean 4 工程（`lean/`）通过真实 import `../composition/lean` 证明 K1–K7；三个缺陷
  变体与可达反例、非空正例均在同一抽象迁移系统内。`Callbacks/Axioms.lean` 全量
  273 条 `#print axioms`，仅使用 Lean 标准公理子集，无 `sorry`/自定义 `axiom`/
  `native_decide`。在工程目录运行 `lake build` 与 `lake env lean Callbacks/Axioms.lean`
  （`cslib` 与 Composition path 依赖需按本机调整）。
- PlusCal/TLA+ 工程（`tla/`）对完整实例由 TLC 穷尽、对缩小实例由 TLC/Apalache 检查；
  `RESULTS.md` 记录正确配置、三个缺陷与可达性/生命周期见证的覆盖边界。
- 模型不证明 C++ 实现、机器整数回绕、线程/内存/ABI、引擎回调、业务语义或活性；
  投影细化只针对旧 `Composition` 的可观察动作，不能替代工程测试。
