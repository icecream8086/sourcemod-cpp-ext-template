# EngineIngress / Provider 生命周期与安全模型 — 规格（SPEC）

> 位置：`formal/ingress/`（主机接入基础设施/适配层的形式模型，**游戏无关**，不写 L4D2/业务语义）。
> 与 `formal/handles`、`formal/callbacks`、`formal/unified` 等**协议内核**模型并列但独立：
> 本项目不 import 也不修改那些模型，不宣称对 C++ 的 refinement。
> 本 SPEC 是 Lean 4 + CSLib 模型（`lean/Ingress/`）的规范说明；机器证明见 `lean/`，
> 结果摘要与边界见 `lean/RESULTS.md`。

## 1. 定位与范围

`EngineIngress`（`include/template_ext/engine_ingress.h`）是扩展的 SDK-free 入站事件
端口；`IngressRuntime`（`src/runtime/ingress/ingress_runtime.cpp`）在单一 owner 线程上
维护 hook point 安装记录、HookToken、订阅、有界 FIFO 与分发；`IIngressProvider`
（`src/runtime/ingress/provider.h`）是 runtime 与具体 provider（host callback / typed
inline hook）之间的私有 seam。本模型只刻画这一层**运行期协议状态机**：

* HookPoint / EventKind / Session / InstallGeneration / HookToken 的抽象标识与绑定；
* IngressMode（Observe/Intercept）、IngressCapability 的 `(event_kind, mode, synchronous)`
  与 provider 能力解析的唯一性/冲突；
* Install 事务、回滚、Quarantine、代次单调与不复用、重复安装/重试；
* Subscribe / Unsubscribe 的订阅生命周期；
* Emit/Post/DrainSafePoint 的 token/capability/synchronous 门禁、有界 FIFO、安全点
  重新校验、旧/过期事件丢弃；
* Intercept verdict 折叠（`Supercede > Override > Ignore`）、Observe 忽略 verdict、
  handler 异常/非法 decision 的 fail-closed，以及 provider 把 `Result<IngressVerdict>`
  应用到原调用上的抽象语义（任何 Error 回退原行为；只有成功的 `Supercede` 跳过原调用）。

**不在范围内**：C++ 实现细节/refinement、ABI、typed thunk、SafetyHook/Zydis/SourceHook、
真实引擎 hook 点、内存模型、线程/锁/原子量、物理时间活性、gamedata/Build ID、
协议内核（session/handle/epoch/ticket 的活体校验）、领域/游戏语义、`uint32/uint64`
位宽与溢出、浮点。详见 §11。

## 2. C++ 语义来源与对应关系

| C++ 位置 | 语义 | Lean 模型 |
|---|---|---|
| `engine_ingress.h:118-119` | `EventKind`（0 无效，非零可扩展） | `Nat`；0 视为无效（`Cap.shapeWF/c.wf`, `Event.wf`） |
| `engine_ingress.h:137-141` | `IngressMode {Observe, Intercept}` | `Mode`（两个构造子；非法枚举字节值不在模型中） |
| `engine_ingress.h:158-163` | `IngressDecision {Ignore, Override, Supercede}` | `Decision` |
| `engine_ingress.h:165-171` | `IngressVerdict {decision, result}` | `Verdict`（`result : Nat`，不证机器位宽） |
| `engine_ingress.h:173-189` | `IngressCapability {event_kind, mode, sync}`；Intercept 需 sync | `Cap`、`Cap.wf`、`Cap.shapeWF` |
| `engine_ingress.h:224-237` | `HookToken {point, session, install}` 三段非零 | `Token`、`Token.valid` |
| `engine_ingress.h:252-265` | `IngressEvent` 自包含信封（args[4]/data[64]） | `Event {token, kind, mode, payload}`（载荷抽象；见 §11） |
| `engine_ingress.h:295-300` | `HookPointState {Idle, Installed, Quarantined}` | `hooks p = none` / `some r, r.active` / `some r, ¬r.active` |
| `engine_ingress.h:308-317` | `IngressDispatchReport` 五计数 | `Report` 五计数 + 幽灵 `handlerCalls`（模型附加，C++ 不返回） |
| `engine_ingress.h:319-330` | `queue_capacity`、`max_install_generation`（0 fail-closed） | `State.capacity`、`State.maxGen` |
| `engine_ingress.h:355-369` | `Install` 事务/错误分类 | `installExec`（§6.1） |
| `engine_ingress.h:371-376` | `Uninstall` 同步撤销/Quarantine/重试 | `uninstallExec`（§6.2） |
| `engine_ingress.h:378-389` | `Subscribe` / `Unsubscribe` | `subscribeExec` / `unsubscribeExec`（§6.3） |
| `engine_ingress.h:408-417` | `EmitEvent` 门禁与 verdict | `emitExec`（§6.4） |
| `engine_ingress.h:419-423` | `PostEvent` 只入 Observe/有界队列 | `postExec`（§6.5） |
| `engine_ingress.h:425-430` | `DrainSafePoint` 逐条重校验 | `drainStep`/`drainExec`（§6.6） |
| `ingress_runtime.cpp:192-311` | `ComputeCapabilityView`（usable/malformed/冲突） | `Provider.ok`、`claims`、`resolve`、`supports`、`verified`、`available`（`View.lean`） |
| `ingress_runtime.cpp:388-545` | `Install` 全部检查、代次消耗、顺序调用/逆序回滚、隔离 | `installExec`；`ActionLemmas.lean`、`Safety.lean` §3 |
| `ingress_runtime.cpp:547-585` | `Uninstall`：先失效/清订阅再 teardown，失败保留隔离 | `uninstallExec` |
| `ingress_runtime.cpp:587-642` | `Subscribe` / `Unsubscribe` | `subscribeExec` / `unsubscribeExec` |
| `ingress_runtime.cpp:648-715` | `DispatchIntercept`（首个 Supercede 短路、末个 Override、异常/非法→Internal）、`DispatchObserveInline`（忽略 verdict、继续调用、异常→Internal） | `foldInterceptAux`、`foldObserve`、`matched`（`Step.lean`、`FoldLemmas.lean`） |
| `ingress_runtime.cpp:717-781` | `EmitEvent` / `PostEvent` | `emitExec` / `postExec` |
| `ingress_runtime.cpp:783-843` | `DrainSafePoint` 逐条 token/capability 重校验、FIFO、计数 | `drainStep` / `drainExec` |
| `provider.h:12-81` | provider 契约：异常边界、idempotent Uninstall、install 前不发布、fail-closed Emit | 模型的环境非确定性输入、`Applied/applyVerdict`、`reentrantExec` |
| `docs/ENGINE-INGRESS.md` §2–§4、§7.4 | 数据流、能力矩阵、fail-closed 规则 | 具体环境 `Examples.envTwo` 模拟该形状（非游戏语义） |
| `docs/ENGINE-SAFETY.md` | 引擎交互安全原则（fail-closed） | `Applied` 抽象语义与 `emit_error_fail_closed` 等 |

> 行号以 2026-12-27 工作区版本为准；若 C++ 后续修改，需要同步核对本表。

## 3. 抽象数据域与编码

所有模型类型与函数定义在 `lean/Ingress/Core.lean`（基础）与 `lean/Ingress/Step.lean`（命令）。

* `EventKind`、`HookPointId`、`SessionGeneration`、`InstallGeneration` ⇒ `Nat`；`0` 表示
  C++ 的 invalid（`Token.valid = point≠0 ∧ session≠0 ∧ install≠0`、`Event.wf` 要求
  token 合法且 kind≠0）。`HandlerId` 是抽象 `Nat`（实际为调用方拥有的指针），`Option Nat`
  区分 null handler。`ProviderId` 是环境列表下标（0 起，`ProviderId=0` 合法）。
* `Mode = observe | intercept`（C++ 的非法枚举底层值不在模型内，见 §11）。
* `Cap = {kind : Nat, mode : Mode, sync : Bool}`；`Cap.wf` ⇔ `kind ≠ 0 ∧ (mode=observe ∨
  sync=true)`；`Cap.shapeWF` ⇔ `kind ≠ 0`（供 `Subscribe` 复刻 C++ 的检查）。
* `Token = {point, session, install : Nat}`；`Event = {token, kind, mode, payload : Nat}`。
* `Verdict = {decision, result : Nat}`；`HandlerReply = verdict Verdict | threw | invalid`。
* `Res α = ok α | err Err`，`Err = invalidArgument | conflict | permission | notFound |
  internal | providerError`（`providerError` 抽象具体 provider 错误种类）。
* `Provider = {verified, available : Bool, caps : List Cap}`；环境 `Env = List Provider`
  是构造期静态表（`State.env`），`Status()/Capabilities()` 的每次调用结果抽象为常量表；
  provider 抛异常/未验证/不可用/malformed 统一折叠为 `Provider.ok = false`。
* `Group = {pid : Nat, caps : List Cap}`；安装计划是 `List Group`。
* `Record = {token, caps : List Cap, groups : List Group, subs : List (Cap × Nat), active : Bool}`。
* `State = {env, gen, maxGen, capacity : ...; hooks : Nat → Option Record; queue : List Event}`。
  `hooks p = none` 即 Idle；`some r` 且 `r.active` 即 Installed；`some r` 且 `¬r.active`
  即 Quarantined。`State.init env capacity maxGen` 的 `gen=0`、`hooks≡none`、`queue=[]`。
* 请求 `InstallReq = {point, session : Nat, caps : List Cap, handler : Option Nat}`。

### 3.1 Provider capability 视图（`View.lean`）

* `Provider.usable p := verified && available`；
  `Provider.capsWF p`：每个 cap `wf`，且同一 `(kind, mode)` 不出现两种 `sync`；
  `Provider.ok p := usable && capsWF`。
* `claimsFor pr p k m`：若 `pr.ok` 则取该 provider 对 `(k,m)` 的首个同键 cap 为一条
  `(p,c)`，否则空（对应 C++ `provider_claims` 每 provider 每 key 一条）。
* `claims env k m`：按注册顺序（`List.range env.length`）收集全部 `Provider.ok` 的 claim。
* `resolve env k m`：`[] → unsupported`；`[x] → unique x.1 x.2`；`≥2 → conflict`。
* `supports env c`：`resolve env c.kind c.mode = unique _ offer ∧ offer = c`（含 sync 位）。
* `allOK env := env.all Provider.ok`；
  `noConflicts env := ∀ k m, (claims env k m).length ≤ 1`；
  `verified env := env ≠ [] ∧ allOK env = true ∧ noConflicts env`；
  `available env := ∃ k m p c, resolve env k m = unique p c`。
* **注意（与 C++ 一致）**：`Install` 只按被请求 capability 的解析结果做门禁，并不要求
  全局 `verified`：无关 provider 不可用/malformed 只会让 `verified=false`，不会阻塞或
  静默替代另一个唯一可信 provider 的 capability（`Nonvacuity.bad_unrelated_provider_still_resolves`）。

### 3.2 安装计划 `PlanOK` / `planCheck`

C++ 的 provider 分组由 `std::map<provider_index, vector<cap>>` 确定性产生（按 provider
下标升序调用，逆序回滚）。模型把“实现构造的合法计划”作为动作参数 `plan : List Group`，
用可执行的 `planCheck env reqN plan`（Bool）守卫：

```
PlanOK env req plan :=
  (∀ c∈req, c.wf) ∧ req.Nodup ∧
  (∀ g∈plan, g.caps ≠ [] ∧ ∀ c∈g.caps, c∈req ∧
      ∃ offer, resolve env c.kind c.mode = unique g.pid offer ∧ offer = c) ∧
  (∀ c∈req, ∃ g∈plan, c∈g.caps) ∧
  (plan.map pid).Nodup ∧ plan.Pairwise (fun a b => a.pid < b.pid)
```

`planCheck_true_imp_PlanOK` 证明守卫通过 ⇒ `PlanOK`。任何满足守卫的 plan 在语义上等价
（组内 capability 顺序只影响展示，不影响任何定理）。不合法的 plan 在模型里以
`InvalidArgument` 拒绝且状态恒等；C++ 没有该参数/该错误来源（模型内部抽象，见 §11）。

## 4. 状态不变量 `Inv`

`Invariant.lean` 定义：

```
RecInv env p r :=
  r.token.point = p ∧ r.token.valid ∧
  (∀ c∈r.caps, c.wf) ∧ r.caps.Nodup ∧ KeyUnique r.caps ∧ r.caps ≠ [] ∧
  r.groups ≠ [] ∧ (r.groups.map pid).Nodup ∧ r.groups.Pairwise (pid <) ∧
  (∀ g∈r.groups, g.caps ≠ [] ∧ ∀ c∈g.caps, c∈r.caps ∧
      ∃ offer, resolve env c.kind c.mode = unique g.pid offer ∧ offer = c) ∧
  (r.active → ∀ c∈r.caps, ∃ g∈r.groups, c∈g.caps) ∧
  (¬r.active → r.subs = []) ∧
  (∀ sub∈r.subs, sub.1 ∈ r.caps)

Inv s :=
  s.gen ≤ s.maxGen ∧
  (∀ p r, s.hooks p = some r → RecInv s.env p r) ∧
  (∀ p r, s.hooks p = some r → r.token.install ≤ s.gen) ∧
  s.queue.length ≤ s.capacity ∧
  (∀ e∈s.queue, e.wf ∧ e.mode = observe)
```

含义：记录必须与 hook point 绑定；token 合法且代次不超过当前 `gen`；capability 非空、
去重、`(kind, mode)` 唯一、全部良构；分组非空且严格按 provider 下标递增，并与唯一
解析结果逐位一致（含 sync）；活跃记录的分组覆盖全部 capability；非活跃（隔离）记录
无订阅；订阅只指向已安装 capability；队列不超过容量且只含良构 Observe 事件。

`Inv.step` 对每条命令的每个分支（含失败/过期/重入）保持（`Preservation.lean`），并由
CSLib 提升为任意有限执行：

```
trInv      : lts.TrInv Inv
mtrInv     : lts.MTrInv Inv := Cslib.LTS.mtrInv_of_trInv trInv
execution_inv : lts.MTr s acts t → Inv s → Inv t
run_inv / reachable_inv : 从 State.init 沿任意有限动作序列/可达状态满足 Inv
```

其中 `lts : Cslib.LTS State Act := { Tr := fun s a t => t = step s a }`，`step` 是覆盖
全部 `Act` 的全函数；`MTr` 即 `Cslib.LTS.MTr`。因此 `Inv` 对**任意**有限命令序列成立，
不依赖具体环境/初始参数（`env`、`capacity`、`maxGen` 任意）。

## 5. 命令语义（全函数）

所有命令都在 `Step.lean` 中定义为 `State → ... → Res α × State`；`step` 取 `.2`。
动作 `Act` 携带环境非确定性：`iok/uok : Nat → Bool`（provider Install/Uninstall 调用
结果）、`reply : Nat → Reply`（handler 调用结果）、`plan`（安装计划）、以及
`reentrant cmd`（见 §5.8）。自然数算术为无界 `Nat`。

### 5.1 `Install`（`installExec`）

检查顺序（模型与 C++ 一致，除 plan 参数外）：

1. `req.point = 0` / `req.session = 0` → `InvalidArgument`，状态恒等；
2. `req.caps = []` → `InvalidArgument`，恒等；
3. 任一请求 cap `wf=false`（包括异步 Intercept）→ `InvalidArgument`，恒等；
4. `reqN := req.caps.dedup`；若 `s.hooks req.point` 已有记录（active 或 quarantined）→
   `Conflict`，恒等；
5. `reqError env reqN`（按请求顺序首个解析错误；`unsupported`/sync 不匹配 ⇒ `Permission`，
   `conflict` ⇒ `Conflict`）→ 对应错误，恒等；
6. `planCheck env reqN plan = false` → `InvalidArgument`，恒等（模型内部守卫）；
7. `s.gen ≥ s.maxGen` → `Conflict`，恒等（`maxGen=0` 时所有安装失败；耗尽不回绕）；
8. 消耗代次：`gen' := s.gen + 1`；`tok := {point, session, gen'}`；`s1 := s[gen:=gen']`；
9. 按 `plan` 顺序调用 provider（`runInstalls iok plan`），记录已尝试前缀 `attempted`；
10. 全部成功：发布 active 记录（`token=tok, caps=reqN, groups=plan`, 若 `handler=some h`
    则 `subs = [(c,h) | c∈reqN]`，否则空），状态 `gen+1`、仅更新 `hooks[point]`，返回
    `ok tok`；
11. 某 provider 安装失败：对 `attempted` 逆序调用 `Uninstall`（`uok`）：
    - 全部回滚成功：返回 `err providerError`，状态 `genState s`（仅 `gen+1`，hooks/队列
      恒等；没有发布任何记录/token）；
    - 任一回滚失败：返回 `err internal`，状态 `installQuarantineState`：`gen+1`，请求点
      写入 `Quarantined` 记录 `{token=tok, caps=reqN, groups=attempted, subs=[], active=false}`。

注意：C++ 的 `attempted.push_back(index)` 在调用 provider 之前发生，因此失败 provider
也在 `attempted` 中并收到防御性 `Uninstall`；`runInstalls` 的已尝试列表同样包含它。
provider 调用结果与 C++ 的“抛异常→`Internal` / 返回错误→原错误”抽象为 `providerError`/
`internal`；具体 provider 错误种类不建模。

### 5.2 `Uninstall`（`uninstallExec`）

1. `tok.valid = false` → `InvalidArgument`，恒等；
2. `s.hooks tok.point = none` → `NotFound`，恒等；
3. 记录 token `r.token ≠ tok` → `NotFound`，恒等（**绝不触碰更新的安装/其它 point**）；
4. 相等：先置 `active := false`、`subs := []`；再逆序对 `r.groups` 调用 provider
   `Uninstall(uok)`：
   - 全部成功：删除记录（`uninstallRemovedState`，`hooks[point] := none`），`ok ()`；
   - 任一失败：记录保留为隔离形态（`active=false, subs=[]`，`groups` 不变），
     返回 `err providerError`（`uninstallQuarantineState`）。

`gen`、队列、env、capacity、maxGen 不变；其它 hook point 不变。

### 5.3 `Subscribe` / `Unsubscribe`

* `Subscribe(tok, cap, handler)`：
  `handler = none` → `InvalidArgument`；`cap.shapeWF = false` → `InvalidArgument`；
  `findActive s tok = none` → `NotFound`；`findCap r cap.kind cap.mode` 缺失或
  `ic ≠ cap`（含 sync 位）→ `NotFound`；否则在 `r.subs` 末尾追加 `(cap, h)`，`ok ()`。
  允许同一 handler 对同一 capability 重复订阅（C++ 为 `push_back`，Unsubscribe 按
  handler 删除全部）。
* `Unsubscribe(tok, handler)`：
  `handler = none` → `InvalidArgument`；`findActive s tok = none` → `NotFound`；
  该 handler 在 `r.subs` 中不存在 → `NotFound` 且恒等；否则删除其全部订阅，`ok ()`。

`findActive s tok` 精确复刻 C++ `FindActiveByToken`：按 `tok.point` 查记录，要求
`active=true` 且 `token` 完全相等（point + session + install）。

### 5.4 `EmitEvent`（`emitExec`）

1. `ev.wf = false` → `InvalidArgument`，恒等；
2. `findActive s ev.token = none` → `NotFound`，恒等（旧/伪造/他 point token 均在此拒绝）；
3. `findCap r ev.kind ev.mode = none` → `Permission`，恒等；
4. `c.sync = false` → `Permission`，恒等（Observe 异步能力不能同步 Emit）；
5. `c.sync = true`：`ev.mode = intercept` 时结果 = `foldIntercept (matched r ev reply)`；
   否则 `foldObserve (matched r ev reply)`；状态始终等于 `s`（**所有分支**状态恒等）。

`matched r ev reply` 是按订阅注册顺序过滤出 `(sub.1.kind, sub.1.mode) = (ev.kind, ev.mode)`，
并取 `(handlerId, reply handlerId)` 的列表。`emitCalls`（幽灵）在通过 1–4 后等于
`(matched r ev reply).length`，否则 0。

### 5.5 `PostEvent`（`postExec`）

1. `ev.wf = false` → `InvalidArgument`，恒等；
2. `findActive s ev.token = none` → `NotFound`，恒等；
3. `findCap r ev.kind ev.mode = none` → `Permission`，恒等；
4. `ev.mode = intercept` → `Permission`，恒等（Intercept 只能同步 Emit）；
5. `s.queue.length ≥ s.capacity` → `Conflict`，恒等（**不驱逐**任何已入队事件；
   `capacity = 0` 时恒在此拒绝）；
6. 否则 `ok ()`，`queue := queue ++ [ev]`（FIFO 尾插）。

`Post` 不要求 `c.sync=false`（同步 Observe 能力的事件也可入队；与 C++ 一致）。

### 5.6 `DrainSafePoint`（`drainStep` / `drainExec`）

从队首循环弹出，直到队列空或 `processed = maxEvents`；每条：

* `processed += 1`；
* `ev.wf = false` → `droppedInvalid += 1`；
* `findActive s ev.token = none`（按**当前** state 重新校验）→ `droppedStale += 1`，
  不调用 handler、不增加调用计数；
* `findCap` 缺失或 `ev.mode = intercept` → `droppedInvalid += 1`；
* 否则 `dispatched += 1`；对每个匹配订阅调用 handler：
  - `reply = threw` → `handlerFailures += 1`，继续调用其余匹配订阅；
  - 其它 reply（含 `invalid`）被忽略（Observe 无视 verdict）；
  - 幽灵 `handlerCalls += (matched r ev reply).length`。

`drainExec` 恒返回 `ok report`（重入由 `Act.reentrant` 单独建模）；状态只把 `queue` 替换
为剩余后缀（`s.queue.drop k`），`hooks/gen/env/capacity/maxGen` 不变。`processed` 单调不减；
`processed = dispatched + droppedStale + droppedInvalid` 的计数关系由 `drainStep_all_stale`
在“全部过期”情形给出完整形式，一般情形只证明分支行为与不变量（见 §11）。

### 5.7 `InstallGeneration`（`Generation.lean`）

* 每个动作的 `gen` 要么不变，要么（仅安装事务真正进入 provider 调用阶段）`+1`：
  `step_gen_cases`、`step_gen_mono`；
* 沿任意有限执行 `gen` 单调不减：`mtr_gen_mono`、`run_gen_mono`；
* 成功安装：`tok.install = s.gen + 1` 且新状态 `gen = s.gen + 1`（`installExec_ok_gen`）；
  安装失败（回滚成功/失败）只消耗代次、不发布成功 token；
* **任意两次按时间先后成功的安装，其 token 的 `install` 严格递增**：
  `successive_install_gens_strict`（中间可夹任意有限执行）⇒ token 永不复用；
* 通用一步形式：当前记录 token ≠ `tok` ⇒ `Uninstall(tok)` 返回 `NotFound` 且状态恒等
  （`uninstall_stale_by_token_ne`、`uninstallExec_mismatch`）；
* 组合定理：安装→成功卸载→重装后，旧 token 不拆新装且返回 `NotFound`/恒等：
  `old_token_cannot_uninstall_reinstall`（具体见证 `witness_old_token_not_found`）。

### 5.8 重入

C++ 在每个变异入口先检查 `in_dispatch_` 并返回 `Conflict` 且不改状态；handler 回调期间
`in_dispatch_ = true`。模型把 handler 调用期间的任意嵌套变异调用抽象为独立动作
`Act.reentrant cmd`，其语义 `reentrantExec s = (.err .conflict, s)`，保持 `Inv`
（`inv_reentrant`）。模型**不**建模重入调用与 dispatch 的交错时序、读查询或 handler
内部任意副作用（见 §11）。

## 6. Verdict 折叠与 provider 侧 fail-closed

### 6.1 Intercept（`foldInterceptAux` / `foldIntercept`）

依次处理匹配的 `(handler, reply)`：

* `threw` / `invalid` → 立即返回 `err internal`（丢弃此前已折叠的 `Override`）；
* `verdict {ignore, _}` → 继续；
* `verdict {override, r}` → `folded := {override, r}` 后继续；
* `verdict {supercede, r}` → **立即**返回 `ok {supercede, r}`（后续 reply 不再处理）。

`FoldLemmas.lean` 证明（`pre` 中所有 reply 均为非 Supercede 的 verdict）：

| 性质 | 定理 |
|---|---|
| 全为 Ignore ⇒ `ok ⟨ignore,0⟩` | `foldInterceptAux_ignore` / `foldIntercept_ignore` |
| 不含 Supercede ⇒ `ok (lastOverride ⟨ignore,0⟩ xs)`（`Override > Ignore`，后 Override 覆盖前 Override） | `foldInterceptAux_override_only` / `foldIntercept_override_only` |
| `pre ++ (h, verdict vS) :: post` 且 `vS.decision = supercede` ⇒ `ok ⟨supercede, vS.result⟩`（短路；`post` 任意） | `foldInterceptAux_supercede` / `foldIntercept_supercede` |
| `pre ++ (h, rp) :: post`，`rp = threw ∨ invalid` ⇒ `err internal`（fail-closed） | `foldInterceptAux_error` / `foldIntercept_error_before_supercede` |
| 成功结果要么是初始 `Ignore/0`，要么等于某个 reply 中的 verdict（不凭空产生判决） | `foldInterceptAux_ok_witness` / `foldIntercept_ok_witness` |

`Safety.lean` 把上述定理接到 `EmitEvent`（前提：事件良构、token 当前 active、capability
已安装且 `sync=true`、`ev.mode=intercept`）：

* `emit_intercept_supercede_wins`、`emit_intercept_override_only`、
  `emit_intercept_ignore_only`、`emit_intercept_error_before_supercede`；
* 具体型：`emit_intercept_throw_after_override_internal`（Override 7 后抛异常 ⇒ Internal）；
  见证 `witness_override_beats_later_ignore`、`witness_supercede_beats_override`、
  `witness_supercede_short_circuits_later_throw`、`witness_throw_before_supercede_internal`、
  `witness_invalid_after_override_internal`（由内核 `decide` 验证具体输出）。

### 6.2 Observe（`foldObserve` / `DispatchObserveInline` / `DrainSafePoint`）

* 任何 handler verdict（含 Override/Supercede/非法 decision）都被忽略；只要存在匹配
  handler 的 `threw` reply，Emit 返回 `err internal`（仍已调用所有匹配 handler；
  “继续调用”体现在 `matched` 列表固定/全量折叠）；
* 否则返回 `ok ⟨ignore,0⟩`。定理：`foldObserve_ok`、`emit_observe_ok_is_ignore`、
  `emit_observe_ok_ignore`、`emit_observe_fault_internal`、`witness_observe_ignores_supercede`。
* `DrainSafePoint` 的 handler 异常只计入 `handlerFailures` 并继续（`drainStep` 定义 +
  `drainStep_all_stale` 的零调用情形）。

### 6.3 Provider 侧应用（`Applied` / `applyVerdict`）

C++ 的 provider（如 `SafetyHookProvider`）必须把 `sink.Emit` 的 `Result<IngressVerdict>`
应用到原调用上。模型抽象：

```
inductive Applied | original | override (r : Nat) | supercede (r : Nat)
def applyVerdict : Res Verdict → Applied
  | err _  => original
  | ok v   => match v.decision with
              | ignore => original | override => override v.result | supercede => supercede v.result
callsOriginal      : supercede ⇒ false，其余 ⇒ true
returnsOriginal o  : original ⇒ o，override r / supercede r ⇒ r
```

定理（`Safety.lean`）：`applyVerdict_err`、`applyVerdict_err_fail_closed`、
`applyVerdict_ignore/override/supercede`、`applyVerdict_override_calls_original`、
`applyVerdict_supercede_skips`、`applyVerdict_skips_original_iff`
（`callsOriginal = false ↔ ∃ v, r = ok v ∧ v.decision = supercede`）、
`emit_error_fail_closed`（任何 Emit 错误 ⇒ 状态恒等且 `applyVerdict (err e) = original`
调用原函数/返回原结果）、`emit_observe_ok_fail_closed`（Observe 成功也不改变原行为）。

含义：**失败从不吞掉原方法/提交**；`Override` 仍调用原函数只替换返回值；只有成功返回的
`Supercede` 才跳过原函数。这对应 `docs/ENGINE-SAFETY.md` 与 `provider.h` 的 fail-closed
契约（provider 必须将 sink Error 视为 Ignore）。模型不刻画真实 thunk/原函数副作用本身，
只刻画“是否调用原函数/返回什么”的抽象语义（§11）。

## 7. 已证明的安全性质索引（按任务要求）

| # | 要求 | 主要定理（Lean 名，均 `Ingress.` 前缀） | 模块 |
|---|---|---|---|
| 1 | `(event_kind, mode)` 至多唯一 provider；冲突拒绝；capability 不满足/模式冲突/同步位不匹配拒绝 | `resolve_unique_provider`, `resolve_unique_provider_unique`, `resolve_conflict_of_two_providers`, `unique_support_provider`, `not_verified_of_conflict`, `install_ok_resolve`, `install_ok_provider_unique`, `install_not_ok_of_conflict`, `install_not_ok_of_sync_mismatch`, `install_not_ok_of_unsupported`, `intercept_async_not_wf`, `install_invalid_intercept_async`, `supports_wf`, `not_verified_nil`, `not_available_nil`, `supports_nil_env` | View, Safety, PlanLemmas |
| 2 | Install 事务/回滚/隔离/代次/重复安装/重试 | `installExec_ok_spec`, `installExec_ok`（成功精确状态）, `installExec_invalid_*`, `installExec_conflict_existing`, `installExec_cap_error`, `installExec_invalid_plan`, `installExec_gen_exhausted`, `installExec_provider_error`, `installExec_quarantine`, `install_rollback_ok_shape`, `install_quarantine_shape`, `quarantine_blocks_same_point`, `old_token_cannot_uninstall_reinstall`, `step_gen_cases`, `step_gen_mono`, `mtr_gen_mono`, `installExec_ok_gen`, `successive_install_gens_strict` | ActionLemmas, Safety, Generation |
| 3 | HookToken 精确绑定；旧/他 token 卸载/删除 NotFound 恒等；重复卸载；旧 token 不拆新装；Quarantine 重试/幂等/有界失败 | `uninstallExec_invalid`, `uninstallExec_none`, `uninstallExec_mismatch`, `uninstall_stale_by_token_ne`, `uninstallExec_ok_spec`, `uninstallExec_fail_spec`, `uninstall_success_state`, `uninstall_after_success_notFound`, `uninstall_success_stale_emit/post`, `uninstall_failure_quarantine_state`, `uninstall_failure_stale_emit/post`, `uninstall_quarantine_retry_fail_identity`, `old_token_cannot_uninstall_reinstall` | ActionLemmas, Generation, Safety |
| 4 | 事件仅在当前 active token + 已安装 capability + sync 下 Emit；过期 token 无效果且零 handler 调用；Post 只入 Observe；有界队列/满不驱逐/容量 0；安全点过期丢弃零调用 | `emitExec_not_wf/stale/no_cap/async`, `emitExec_ok_implies`, `emitExec_ok_active`, `emitExec_state`, `emitCalls_*`, `postExec_not_wf/stale/no_cap/intercept/full/ok`, `postExec_ok_spec`, `postExec_ok_active`, `post_full_conflict_no_evict`, `post_zero_capacity_conflict`, `drainStep_suffix`, `drainExec_queue_suffix`, `drainStep_processed_ge`, `drain_head_stale`, `drainStep_all_stale`, `drain_all_stale_report`, `inv_drain` | ActionLemmas, Safety, Preservation |
| 5 | Verdict 折叠优先（Supercede > Override > Ignore）、短路、Observe 忽略、异常/非法 fail-closed、provider 回退原行为 | FoldLemmas 全部；`emit_intercept_supercede_wins`, `emit_intercept_override_only`, `emit_intercept_ignore_only`, `emit_intercept_error_before_supercede`, `emit_intercept_throw_after_override_internal`, `emit_observe_ok_is_ignore`, `emit_observe_ok_ignore`, `emit_observe_fault_internal`, `applyVerdict_*`, `emit_error_fail_closed`, `emit_observe_ok_fail_closed` | FoldLemmas, Safety |
| 6 | 任意有限执行：初始、单步、CSLib `TrInv`/`MTrInv`、`run`/可达；失败动作无效果；正例可达；≥3 缺陷反例；边界 | `init_inv`, `inv_step`, `inv_install/uninstall/subscribe/unsubscribe/emit/post/drain/reentrant`, `trInv`, `mtrInv`, `execution_inv`, `run_inv`, `reachable_inv`；`Nonvacuity.lean`（可达/`decide` 见证）；`Defects.lean`（5 个缺陷，`defect1..5_*`） | Invariant, Preservation, Nonvacuity, Defects |
| 7 | 抽象边界 | 本 SPEC §8、§11；`README.md` | — |

## 8. 正例可达见证（非空真）

`Nonvacuity.lean` 在具体环境 `envTwo`（2 个 provider、3 项 capability、2 个 handler）
上给出由 `run` + CSLib `MTr` 证明可达、由内核 `decide` 检查具体状态投影的见证：

* `w1 = run s0 [aReqHost1]`：gen=1，active token `tokA=⟨1,7,1⟩`，caps=[capClient,capFrame]，
  订阅数=2；`w1_inv`；`w1_reachable`；
* `w2 = run s0 [aReqHost1, aPostClient1]`：queue=[42]（len=1）；
  `w2_drain_report : reportOfDrain w2 1 wDrain = some ⟨1,1,0,0,0,1⟩`（processed=1,
  dispatched=1, droppedStale=0, droppedInvalid=0, failures=0, handlerCalls=1）；
* `w3`（排空后）：queue=[]、token 保持；`w4`（卸载后）：active token=none、hooks 1=none、
  gen=1；`w5`（重装后）：active token `tokB=⟨1,7,2⟩`、gen=2、订阅数=2；
  `w5_old_uninstall_code : (uninstallExec w5 tokA okAll).1 = .err .notFound`；
* `witness_old_token_not_found`：`tokA ≠ tokB ∧ tokA.install < tokB.install ∧
  uninstallExec u3 tokA okAll = (.err .notFound, u3)`（形式化组合定理，非仅 decide）；
* `witness_duplicate_uninstall`、`witness_old_session_rejected`（旧 session/旧 install）；
* Intercept：`h1/h2`（hook 安装 + 第二订阅者）；具体 emit 结果见 §6.1 与
  `witness_*` 定理（Override 7 / Supercede 9 / throw→Internal / Observe 忽略）；
* Quarantine：`q1 = run s0 [aMixedInstall 3 11 false false]`：gen=1、tokenOf=some tokQuar、
  active=false、activeToken=none、subs=0、groups=[0,1]；`q_reinstall_conflict`（Conflict）、
  `q_reinstall_no_effect`、`q_emit_blocked`（NotFound，calls=0）、`q_retry_ok`（ok,
  移除、gen 不变）、`q_retry_reinstall_ok`（新 token ⟨3,11,2⟩）、`q_retry_reinstall_state`；
* 回滚成功：`r1 = run s0 [aMixedInstall 4 12 false true]`：gen=1、hooks 4=none；
  `r1_failed_code = .err .providerError`；`r1_retry_install_ok = .ok ⟨4,12,2⟩`；
* 边界：`conflict_env_install_conflict`（重复 provider ⇒ Conflict）、
  `unsupported_env_install_permission`、`async_intercept_install_invalid`、
  `sync_mismatch_install_permission`、`empty_env_install_permission`、`empty_env_status`、
  `bad_unrelated_provider_still_resolves`、`envWithBad_not_verified`、
  `zero_capacity_post_conflict`、`full_queue_post_conflict`、`full_queue_no_evict`
  （queue 仍为 [42]）、`wStale_drain_report = some ⟨1,0,1,0,0,0⟩`（卸载后的过期排队事件：
  processed=1, droppedStale=1, dispatched=0, handlerCalls=0）。

## 9. 缺陷变体（真实可达反例）

每个反例定理都包含：反例前状态在**正确模型**中 `Reachable`（`run` + `mtr_run`），正确
模型在同一输入上的安全结果，以及缺陷模型的错误结果（具体状态投影/输出由内核 `decide`
验证）。缺陷函数与正确函数只在注释所述一处不同。

| 缺陷 | 变体 | 反例定理 | 正确 vs 缺陷（同一可达输入） |
|---|---|---|---|
| D1 | `uninstallIgnoringToken`：按 point 找记录后直接 teardown，不比较 `r.token = tok` | `defect1_old_token_tears_down_new_install` | 可达态 `u3`（安装→卸载→重装，active `tokB`）：正确 `Uninstall(tokA)` = `NotFound` 且 active 仍 `tokB`；缺陷 = `ok ()` 且 tokenOf=none（新装被拆） |
| D2 | `emitIgnoringToken`：按 point 查 active 记录，忽略 token.session/install 完全相等 | `defect2_emit_ignores_token` | 可达态 `h2`（`tokHook=⟨2,9,1⟩` active，两个 handler）：旧 session 事件 `⟨2,8,1⟩`：正确 `NotFound`；缺陷分发并返回 `ok ⟨supercede,9⟩` |
| D3 | `installWithoutQuarantine`：回滚失败被当作普通 `ProviderError`，不写 Quarantined 记录 | `defect3_rollback_failure_not_quarantined` | 起点 `s0`（零步可达）：正确 = `err internal` + 隔离，重装 `Conflict`；缺陷 = `err providerError`、请求点为空，重装立即 `ok ⟨3,11,2⟩` |
| D4 | `foldInterceptLastWins` + `emitWrongPriority`：最后一个 verdict 胜出，非优先级折叠、不短路 | `defect4_wrong_priority` | 可达态 `h2`：`Override 7, Ignore 0`：正确 `Override 7` / 缺陷 `Ignore 0`；`Supercede 9, Override 7`：正确 `Supercede 9` / 缺陷 `Override 7`；`Supercede 9, threw`：正确短路 `Supercede 9` / 缺陷 `Internal` |
| D5 | `postNoCapacityCheck`：跳过硬容量检查 | `defect5_queue_overflow` | 可达态 `wFull`（capacity=1, queue=[42]）：正确 `Conflict`、queue 保持 [42]、len=1；缺陷 `ok ()`、queue=[42,2]、len=2 > capacity |

## 10. 定理规模与公理审计

* 源文件：13 个模型/实例模块 + 根 `Ingress.lean`；`theorem/lemma` 声明总数 **355**
  （Core 10, View 39, Step 6, FoldLemmas 11, ActionLemmas 71, Invariant 13, PlanLemmas 11,
  Preservation 18, Generation 13, Safety 56, Examples 17, Nonvacuity 85, Defects 5）。
* `Ingress/Axioms.lean` 对全部 355 条 theorem/lemma 逐条运行 `#print axioms`；
  355/355 条被覆盖，0 缺失/重复/非标准公理。分布：
  `159 [Classical.choice, propext]`、`85 [propext]`、`72 [Classical.choice, Quot.sound, propext]`、
  `23 [Quot.sound, propext]`、`16 []`；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义公理。
* 对去注释后的 13 个源模块扫描 `sorry`/`axiom`/`native_decide`/`unsafe`/
  `implemented_by`/`extern`/`Lean.ofReduceBool` 等：0 命中。
* 全部具体见证/反例使用内核 `decide`（`decide_eq_true`/归约），未使用 `native_decide`。

## 11. 抽象边界、未覆盖事项与已知缺口（诚实披露）

**明确不证明 / 不在模型内：**

1. **无 C++ refinement**：没有从本模型到 `IngressRuntime` / provider C++ 实现的
   refinement/模拟证明；模型只对照源码手工抽象，语义等价性靠本 SPEC 与代码走查，
   不是机器认证。C++ 的 `std::map`/`std::vector`/`std::span`、异常内存分配、析构
   `best-effort` teardown（`~Impl`）均不在模型内（模型没有 runtime 销毁动作，Uninstall
   之后/重装后的旧 token 行为由 `NotFound` 覆盖）。
2. **机器整数与边界**：所有计数/代次/标识均为无界 `Nat`；不证 `uint32_t`/`uint64_t`
   位宽、`size_t`、`max_install_generation = UINT64_MAX` 的溢出行为、`arg_count ≤ 4`、
   `data_size ≤ 64`、`args[4]/data[64]` 内容与截断；越界事件/信封在模型中直接以
   `InvalidArgument` 抽象（`Event.wf` 只含 token 合法 ∧ kind≠0）。浮点不涉及。
3. **非法枚举底层值**：C++ `IngressMode`/`IngressDecision` 的非法整数值不在 Lean 归纳
   类型内；`Subscribe` 的“非法 mode → InvalidArgument”分支没有对应反例；
   handler 返回非法 decision 用 `Reply.invalid` 单独表示（Intercept→Internal，
   Observe/Drain 忽略）。
4. **请求排序与错误优先级**：C++ `Install` 先 `sort` 再 `unique`；模型用 `List.dedup`
   （保持输入首次出现顺序）。对成功安装与被接受的能力集合完全等价；对**同时含多种
   非法项**的请求，首个报错的类别（Permission vs Conflict）可能因排序顺序不同而与
   C++ 不同。所有安全性/事务/隔离/代次结论不依赖该顺序。相同 capability 的重复项
   在两侧都被去重。
5. **安装计划**：C++ 的分组确定性计算；模型把 plan 作为动作参数并用 `planCheck` 守卫，
   允许组内 capability 任意顺序（C++ 按 sort 后顺序）。`plan` 非法时模型返回
   `InvalidArgument`（C++ 无此错误源）——这只是模型的内部守卫，不代表 C++ 行为。
   provider 调用顺序（pid 严格升序）与逆序回滚、attempted 含失败 provider 均保持一致。
6. **Provider/环境抽象**：`Status()/Capabilities()` 的返回值是静态 env；provider 的
   `Status/Capabilities` 抛异常、`verified/available=false`、capability malformed/同键
   sync 冲突都折叠成 `Provider.ok=false`（该 provider 不计入 claims），不区分
   `detail` 字符串、`conflicts` 计数或具体失败原因。`Install` 的 provider 错误统一为
   `providerError`、回滚失败/抛异常为 `internal`；具体 `<provider kind>` 错误码不建模。
   provider 的**物理**安装状态（hook 是否真的已装入/卸净、trampoline/原始字节、重定位、
   引擎内部状态）不建模：`install_quarantine`/`uninstall_quarantine` 的语义只保证 runtime
   记录与可重试入口；“回滚全部成功 ⇒ 无残留”仅指 runtime 记录/状态恒等（+ `gen` 消耗），
   不代表对真实 hook 已恢复的证明（那是 provider/引擎职责与 C++ 测试范围）。
7. **事件/载荷**：`Event.payload` 是抽象 Nat；`source/sequence`、逐字节 args/data、
   载荷语义与自包含性不建模；`Event.wf` 不检查 `arg_count/data_size`（模型事件都被视为
   满足上界）。`Post` 不检查 `c.sync=false`（与 C++ 一致），同步 Observe 入队是允许的。
8. **队列**：有界 FIFO 用 `List Event`（尾插/头弹）表示，`maxEvents : Nat` 任意；
   不建模 `size_t` 默认值 `max`。`Uninstall` 不扫描队列（与 C++ 一致）：旧事件仍占槽位
   直到 `DrainSafePoint` 丢弃；因此“旧事件占槽导致 Post Conflict，直到安全点排空”是
   真实语义（模型允许），无活性/必排空保证。**缺口**：`Inv` 只保证队列元素良构且为
   Observe；模型**未**证明“可达状态下 Drain 的 `droppedInvalid` 恒为 0”，也未证明一般
   （混合有效/过期）情形下 `handlerCalls = Σ dispatched 的 matched 长度`；已证明的是
   `drainStep_all_stale`（全部过期时 0 dispatch/0 调用/全计 droppedStale）、单头过期
   只增加 processed/droppedStale 的 `drain_head_stale`、队列后缀/不变量/processed 单调。
   原因是 `Inv` 未含“入队时 token 活跃且 capability 已安装”的历史关系；这是明确的
   可加强点，不影响“过期事件不调用 handler”的结论（由排除分支直接给出）。
9. **Reentrancy/线程**：单 owner 线程串行契约、`in_dispatch_` 标志、无锁/无原子量是
   C++ 前提，不在模型内；重入只作为 stuttering `Conflict` 动作（`Act.reentrant`），
   不与 dispatch 交错，不建模 handler 内读查询、嵌套事件或跨线程 marshal；无内存模型。
10. **活性/公平性/死锁**：**不证明**任何活性、公平性、无死锁或最终交付；只证明有限
    安全不变量与一步/任意有限执行的保持。队列可能长期非空、隔离可能一直重试失败、
    Quarantined 点只能人工重试 `Uninstall(faulted_token)`；没有“Drain 最终被调用”或
    “provider 最终成功”的假设/结论。`DrainSafePoint` 的 `processed` 上界（≤ maxEvents、
    ≤ 旧队列长度）可由定义/`drainStep_processed_ge`/后缀引理读出，但未另列完整计数
    等式定理（除全过期情形外）。
11. **重入之外的命令副作用**：handler 的外部副作用、provider 的 emith 副作用、原函数
    副作用与“提交”不在模型内；fail-closed 只证明 runtime 的判决/返回错误与
    `applyVerdict` 抽象调用语义（是否调用原函数/返回哪个标量），不证明原函数/提交自身
    的原子性或幂等。
12. **其它**：未建模 runtime 析构（`~IngressRuntime` 的 best-effort teardown/忽略错误）、
    异常穿越边界的内存分配失败、`operator delete`/生命周期；不建模 provider 的
    注册/构造期槽位表（`SafetyHookProvider` 的 8 槽、target 校验、`/proc/self/maps`）、
    host callback 的 SourceMod 适配器和 timer、真实引擎 hook 点/gamedata/build-id——
    这些均属于 C++/绑定层，不是本抽象层的定理对象。游戏/业务语义、L4D2 等完全无关。
13. **Axioms/告警**：仅依赖 Lean 标准公理（propext/Classical.choice/Quot.sound），无
    `sorryAx`/`Lean.ofReduceBool`/自定义 axiom；源码或依赖可能产生非错误的编译器提示，
    不改变模型的公理结论。
14. **provider 错误/异常与 teardown 粒度**：模型以 `iok/uok : Nat → Bool` 抽象 provider
    Install/Uninstall 调用，不区分 provider 显式返回错误（C++ 保留具体 `<provider kind>`
    错误码）与抛异常（`Internal`），也不记录逆序回滚/teardown 的逐调用轨迹（只按成功/
    失败聚合判定）。同一 handler 多次订阅时 `reply : Nat → Reply` 每次返回同一值，不能
    复现 C++ 每次调用独立返回/抛异常。这些是抽象粒度限制，不影响已证的失败/过期无效果、
    优先级、回滚隔离与代次单调结论，但不构成逐动作 C++ refinement。

## 12. 验证与边界

* Lean 项目：`formal/ingress/lean/`（`lakefile.toml` 依赖 `cslib`；
  `lean-toolchain` = `leanprover/lean4:v4.37.0-rc1`）；入口库 `Ingress`。
* 在 `formal/ingress/lean` 运行 `lake build` 与
  `lake env lean Ingress/Axioms.lean`（调整 `cslib` path 为本机 checkout）。
* `Ingress/Axioms.lean` 对 355 条 theorem/lemma 全量 `#print axioms`，仅出现标准公理
  子集（或空集）；无 `sorry`、自定义 `axiom`、`native_decide`。详细分布与边界见
  `formal/ingress/lean/RESULTS.md`。
* 模型是游戏无关的抽象状态机：不证明 C++ refinement、ABI、typed thunk、
  SafetyHook/Zydis、真实引擎 hook、线程/内存模型、机器整数、物理时间或活性。
