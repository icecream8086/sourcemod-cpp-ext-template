import Ingress.Core
import Ingress.View

/-!
# EngineIngress 运行期命令语义（全函数抽象状态机）

本文件给出 `formal/ingress/SPEC.md` §3 的全部运行期命令的可执行抽象语义，以及
CSLib `LTS`/`MTr` 使用的动作标签与单步全函数。

建模约定（均为**抽象**，不是 C++ refinement）：

* 所有命令都是全函数 `State → ... → Res α × State`；失败时返回 `err` 且（除非明确
  说明）状态恒等。动作参数携带环境非确定性：
  - `iok uok : Nat → Bool`：provider `Install` / `Uninstall` 调用结果（`true` = `Ok`）；
  - `reply : Nat → Reply`：handler 调用结果（正常 verdict / 抛异常 / 非法 decision）；
  - `reentrant cmd`：在 handler 回调（`in_dispatch_ = true`）期间发起的任一变异入口。
    C++ 在每个变异入口先检查 `in_dispatch_` 并返回 `Conflict` 且不改状态；模型把这类
    嵌套调用抽象为独立的 stuttering 动作（见 `reentrantExec`）。模型不建模 handler
    内部的任意副作用、读查询或重入时序。
* `Install` 的 provider 分组计划 `plan` 作为动作参数，由 `planCheck` 守卫（等价于
  “实现按解析结果构造了一个合法分组”）；C++ 的分组是确定性的，任何通过守卫的 plan
  在语义上等价（组内 capability 顺序可能不同，不影响任何定理）。provider 调用按
  `plan` 的严格递增 provider 下标顺序进行，与 C++ 的注册顺序一致。
* 请求 capability 列表在模型中用 `List.dedup` 规范化（C++ 先排序再去重）；错误分类
  在“多个同时非法”的请求上可能因排序优先级不同而与 C++ 不同（见 SPEC 边界说明），
  所有安全性/无效果/隔离/代次结论不依赖该顺序。
* C++ `DispatchIntercept` 在遇到 handler 异常/非法 decision 时把已折叠的 Override
  丢弃并返回 `Internal`；模型 `foldIntercept` 完全一致。`DispatchObserveInline` 与
  `DrainSafePoint` 捕获异常后继续调用其余匹配 handler；模型以“对每个匹配订阅取一次
  reply”的全函数 `reply : Nat → Reply` 表示，异常仅表现为该 handler 的 reply 为
  `threw`（同名 handler 多次订阅时每次调用得到同一 reply，是不影响安全结论的抽象限制）。
- 重入标志 `in_dispatch_` 不进入状态；dispatch 动作原子执行。`Act.reentrant` 的单步
  语义就是 `Conflict` + 状态恒等（`reentrantExec` 的返回）。
-/

namespace Ingress

/-! ## 匹配订阅与 handler 折叠 -/

/-- 一次投递对应的匹配订阅调用列表：按订阅注册顺序，过滤出 `(kind, mode)` 与事件匹配的
订阅，并取 `(handlerId, reply)`。 -/
def matched (r : Record) (ev : Event) (reply : Nat → Reply) : List (Nat × Reply) :=
  (r.subs.filter (fun sub => decide (sub.1.kind = ev.kind ∧ sub.1.mode = ev.mode))).map
    (fun sub => (sub.2, reply sub.2))

theorem mem_matched {r : Record} {ev : Event} {reply : Nat → Reply} {x : Nat × Reply} :
    x ∈ matched r ev reply ↔
      ∃ sub ∈ r.subs, sub.1.kind = ev.kind ∧ sub.1.mode = ev.mode ∧
        x = (sub.2, reply sub.2) := by
  unfold matched
  rw [List.mem_map]
  constructor
  · rintro ⟨sub, hsub, rfl⟩
    rw [List.mem_filter] at hsub
    simp only [decide_eq_true_eq] at hsub
    exact ⟨sub, hsub.1, hsub.2.1, hsub.2.2, rfl⟩
  · rintro ⟨sub, hsub, hk, hm, rfl⟩
    refine ⟨sub, ?_, rfl⟩
    rw [List.mem_filter]
    exact ⟨hsub, by simp [hk, hm]⟩

/-- Intercept 折叠（`DispatchIntercept`）：首个 `Supercede` 立即短路返回；否则最后一个
`Override` 胜出；handler 抛异常或返回非法 decision 时返回 `Internal`（此前已折叠的
Override 不泄漏为成功 verdict）。 -/
def foldInterceptAux (folded : Verdict) : List (Nat × Reply) → Res Verdict
  | [] => .ok folded
  | (_, rp) :: rest =>
      match rp with
      | .threw => .err .internal
      | .invalid => .err .internal
      | .verdict v =>
          match v.decision with
          | .ignore => foldInterceptAux folded rest
          | .override => foldInterceptAux ⟨.override, v.result⟩ rest
          | .supercede => .ok ⟨.supercede, v.result⟩

/-- 与 `foldInterceptAux` 同步的“实际被调用 handler 列表”：在首个 `Supercede` 或首个
错误 reply 处停止，并包含该次调用。用于“失败/过期事件不调用 handler”等陈述。 -/
def interceptInvokedAux : List (Nat × Reply) → List Nat
  | [] => []
  | (h, rp) :: rest =>
      match rp with
      | .threw => [h]
      | .invalid => [h]
      | .verdict v =>
          match v.decision with
          | .ignore => h :: interceptInvokedAux rest
          | .override => h :: interceptInvokedAux rest
          | .supercede => [h]

/-- Observe 折叠（`DispatchObserveInline` / `DrainSafePoint`）：忽略所有 verdict；
只要任一匹配 handler 抛异常则 `Internal`，否则总是 `Ignore / 0`。 -/
def observeFaulted (xs : List (Nat × Reply)) : Bool :=
  xs.any (fun x => x.2 == Reply.threw)

def foldObserve (xs : List (Nat × Reply)) : Res Verdict :=
  if observeFaulted xs then .err .internal else .ok ⟨.ignore, 0⟩

theorem foldObserve_ok (xs : List (Nat × Reply)) (h : observeFaulted xs = false) :
    foldObserve xs = .ok ⟨.ignore, 0⟩ := by
  unfold foldObserve
  simp [h]

theorem observeFaulted_iff (xs : List (Nat × Reply)) :
    observeFaulted xs = true ↔ ∃ x ∈ xs, x.2 = .threw := by
  unfold observeFaulted
  rw [List.any_eq_true]
  constructor
  · rintro ⟨x, hx, hb⟩
    exact ⟨x, hx, by simpa using hb⟩
  · rintro ⟨x, hx, hb⟩
    exact ⟨x, hx, by simp [hb]⟩

/-- 初始 `Ignore / 0` 出发的 Intercept 折叠。 -/
def foldIntercept (xs : List (Nat × Reply)) : Res Verdict :=
  foldInterceptAux ⟨.ignore, 0⟩ xs

/-! ## 请求检查与 provider 调用模拟 -/

/-- 安装请求（`IngressInstallRequest` 的模型投影）。 -/
structure InstallReq where
  point : Nat
  session : Nat
  caps : List Cap
  handler : Option Nat
  deriving DecidableEq, Repr

/-- 按请求顺序返回首个能力解析错误（C++ `Install` 的能力检查循环）：
`unsupported`/sync 不匹配 → `Permission`，`conflict` → `Conflict`。 -/
def reqError (env : List Provider) : List Cap → Option Err
  | [] => none
  | c :: cs =>
      match resolve env c.kind c.mode with
      | .unsupported => some .permission
      | .conflict => some .conflict
      | .unique _ offer => if offer = c then reqError env cs else some .permission

/-- 按计划顺序调用 provider `Install`：返回（已尝试分组，是否全部成功）。失败的 provider
也包含在已尝试列表中（C++ `attempted.push_back(index)` 在调用前发生）。 -/
def runInstalls (iok : Nat → Bool) : List Group → List Group × Bool
  | [] => ([], true)
  | g :: gs =>
      if iok g.pid then
        let r := runInstalls iok gs
        (g :: r.1, r.2)
      else ([g], false)

/-! ## 运行期命令 -/

/-- `Install`：校验 → 消耗代次 → 依次调用 provider（失败则逆序防御性回滚）→ 发布或隔离。
仅成功时发布 active 记录；回滚全部成功时除 `gen` 消耗外状态恒等；回滚失败时写入
`Quarantined` 记录（`active=false, subs=[]`，`groups=attempted`）。 -/
def installExec (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) : Res Token × State :=
  if req.point = 0 then (.err .invalidArgument, s)
  else if req.session = 0 then (.err .invalidArgument, s)
  else if req.caps = [] then (.err .invalidArgument, s)
  else if req.caps.any (fun c => !(c.wf)) then (.err .invalidArgument, s)
  else
    let reqN := req.caps.dedup
    match s.hooks req.point with
    | some _ => (.err .conflict, s)
    | none =>
        match reqError s.env reqN with
        | some e => (.err e, s)
        | none =>
            if !planCheck s.env reqN plan then (.err .invalidArgument, s)
            else if s.gen ≥ s.maxGen then (.err .conflict, s)
            else
              let gen' := s.gen + 1
              let tok : Token := ⟨req.point, req.session, gen'⟩
              let s1 := { s with gen := gen' }
              let r := runInstalls iok plan
              let attempted := r.1
              if r.2 then
                let rec' : Record :=
                  { token := tok, caps := reqN, groups := plan,
                    subs := match req.handler with
                      | none => []
                      | some h => reqN.map (fun c => (c, h)),
                    active := true }
                (.ok tok, { s1 with hooks := Function.update s1.hooks req.point (some rec') })
              else if attempted.all (fun g => uok g.pid) then
                (.err .providerError, s1)
              else
                let q : Record :=
                  { token := tok, caps := reqN, groups := attempted, subs := [], active := false }
                (.err .internal, { s1 with hooks := Function.update s1.hooks req.point (some q) })

/-- `Uninstall`：token 无效 → `InvalidArgument`；无记录或 token 不完全相等 → `NotFound`
（状态恒等，绝不触碰更新安装）；相等时先撤销可见性并清空订阅，再逆序调用 provider
`Uninstall`：全部成功则删除记录，否则保留为 `Quarantined` 并返回 `ProviderError`。 -/
def uninstallExec (s : State) (tok : Token) (uok : Nat → Bool) : Res Unit × State :=
  if tok.valid then
    match s.hooks tok.point with
    | none => (.err .notFound, s)
    | some r =>
        if r.token = tok then
          let r' := { r with active := false, subs := [] }
          if r.groups.all (fun g => uok g.pid) then
            (.ok (), { s with hooks := Function.update s.hooks tok.point none })
          else
            (.err .providerError, { s with hooks := Function.update s.hooks tok.point (some r') })
        else (.err .notFound, s)
  else (.err .invalidArgument, s)

/-- `Subscribe`：null handler / 形状非法的 capability → `InvalidArgument`；token 非当前
active 或 capability 不精确相等（含 sync 位）于已安装记录 → `NotFound`；否则追加一条订阅。 -/
def subscribeExec (s : State) (tok : Token) (cap : Cap) (handler : Option Nat) :
    Res Unit × State :=
  match handler with
  | none => (.err .invalidArgument, s)
  | some h =>
      if cap.shapeWF then
        match findActive s tok with
        | none => (.err .notFound, s)
        | some r =>
            match findCap r cap.kind cap.mode with
            | some ic =>
                if ic = cap then
                  let r' : Record := { r with subs := r.subs ++ [(cap, h)] }
                  (.ok (), { s with hooks := Function.update s.hooks tok.point (some r') })
                else (.err .notFound, s)
            | none => (.err .notFound, s)
      else (.err .invalidArgument, s)

/-- `Unsubscribe`：null handler → `InvalidArgument`；token 非当前 active → `NotFound`；
该 handler 在该 token 下无订阅 → `NotFound` 且状态恒等；否则删除其全部订阅。 -/
def unsubscribeExec (s : State) (tok : Token) (handler : Option Nat) : Res Unit × State :=
  match handler with
  | none => (.err .invalidArgument, s)
  | some h =>
      match findActive s tok with
      | none => (.err .notFound, s)
      | some r =>
          if r.subs.any (fun sub => decide (sub.2 = h)) then
            let subs' := r.subs.filter (fun sub => !(decide (sub.2 = h)))
            let r' : Record := { r with subs := subs' }
            (.ok (), { s with hooks := Function.update s.hooks tok.point (some r') })
          else (.err .notFound, s)

/-- `EmitEvent`：token 非当前 active → `NotFound`；`(kind, mode)` 未安装或能力异步 →
`Permission`；事件格式非法 → `InvalidArgument`。所有分支状态恒等。Observe 忽略 verdict；
Intercept 按 `foldIntercept` 折叠。 -/
def emitExec (s : State) (ev : Event) (reply : Nat → Reply) : Res Verdict × State :=
  if ev.wf then
    match findActive s ev.token with
    | none => (.err .notFound, s)
    | some r =>
        match findCap r ev.kind ev.mode with
        | none => (.err .permission, s)
        | some c =>
            if c.sync then
              if ev.mode = .intercept then
                (foldIntercept (matched r ev reply), s)
              else (foldObserve (matched r ev reply), s)
            else (.err .permission, s)
  else (.err .invalidArgument, s)

/-- `PostEvent`：格式非法 → `InvalidArgument`；token 非当前 active → `NotFound`；能力未安装
或 mode 为 `Intercept` → `Permission`；队满（含 capacity=0）→ `Conflict` 且不驱逐、不改队列；
否则追加到队尾（FIFO）。 -/
def postExec (s : State) (ev : Event) : Res Unit × State :=
  if ev.wf then
    match findActive s ev.token with
    | none => (.err .notFound, s)
    | some r =>
        match findCap r ev.kind ev.mode with
        | none => (.err .permission, s)
        | some _ =>
            if ev.mode = .intercept then (.err .permission, s)
            else if s.queue.length ≥ s.capacity then (.err .conflict, s)
            else (.ok (), { s with queue := s.queue ++ [ev] })
  else (.err .invalidArgument, s)

/-- `DrainSafePoint` 报告（`IngressDispatchReport`）外加一个**模型幽灵计数**
`handlerCalls`：排空期间实际发起的 handler 调用次数（C++ 报告不返回它；仅用于陈述
“被丢弃/过期事件不调用 handler”和非空性，不参与任何状态迁移）。 -/
structure Report where
  processed : Nat
  dispatched : Nat
  droppedStale : Nat
  droppedInvalid : Nat
  handlerFailures : Nat
  handlerCalls : Nat
  deriving DecidableEq, Repr

/-- 安全点排空循环：队首起至多 `maxEvents` 条；逐条按**当前** active token 重新校验。
token 失效 → `droppedStale`；格式/能力缺失/Intercept → `droppedInvalid`；否则 `dispatched`
并调用匹配 handler（异常计入 `handlerFailures` 后继续）。 -/
def drainStep (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    List Event → Report → Report × List Event
  | [], rep => (rep, [])
  | ev :: rest, rep =>
      if rep.processed < maxEvents then
        let rep1 := { rep with processed := rep.processed + 1 }
        if ev.wf then
          match findActive s ev.token with
          | none =>
              drainStep s maxEvents reply rest
                { rep1 with droppedStale := rep1.droppedStale + 1 }
          | some r =>
              match findCap r ev.kind ev.mode with
              | none =>
                  drainStep s maxEvents reply rest
                    { rep1 with droppedInvalid := rep1.droppedInvalid + 1 }
              | some _ =>
                  if ev.mode = .intercept then
                    drainStep s maxEvents reply rest
                      { rep1 with droppedInvalid := rep1.droppedInvalid + 1 }
                  else
                    let xs := matched r ev reply
                    let fails := (xs.filter (fun x => x.2 == Reply.threw)).length
                    drainStep s maxEvents reply rest
                      { rep1 with dispatched := rep1.dispatched + 1,
                                   handlerFailures := rep1.handlerFailures + fails,
                                   handlerCalls := rep1.handlerCalls + xs.length }
        else
          drainStep s maxEvents reply rest
            { rep1 with droppedInvalid := rep1.droppedInvalid + 1 }
      else (rep, ev :: rest)

/-- `DrainSafePoint`：永远返回 `ok report`（重入由 `Act.reentrant` 表示）；状态仅把队列
替换为剩余后缀，hooks/gen/env/容量都不变。 -/
def drainExec (s : State) (maxEvents : Nat) (reply : Nat → Reply) : Res Report × State :=
  let r := drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩
  (.ok r.1, { s with queue := r.2 })

/-- 幽灵观测：一次 `EmitEvent` 实际匹配到的 handler 调用数（仅在通过 token/capability/sync
校验后非零；验证失败为 0）。与 `emitExec` 使用同一 `matched` 列表。 -/
def emitCalls (s : State) (ev : Event) (reply : Nat → Reply) : Nat :=
  if ev.wf then
    match findActive s ev.token with
    | none => 0
    | some r =>
        match findCap r ev.kind ev.mode with
        | none => 0
        | some c => if c.sync then (matched r ev reply).length else 0
  else 0

/-- 重入的变异入口：C++ 中所有变异入口在 `in_dispatch_ = true` 时返回 `Conflict` 且不改
状态；模型把它作为独立动作（handler 调用期间可能发生的嵌套调用）。 -/
inductive ReentrantCmd where
  | install
  | uninstall
  | subscribe
  | unsubscribe
  | emit
  | post
  | drain
  deriving DecidableEq, Repr

/-- 动作标签：命令 + 环境非确定性输入。 -/
inductive Act where
  | install (req : InstallReq) (plan : List Group) (iok uok : Nat → Bool)
  | uninstall (tok : Token) (uok : Nat → Bool)
  | subscribe (tok : Token) (cap : Cap) (handler : Option Nat)
  | unsubscribe (tok : Token) (handler : Option Nat)
  | emit (ev : Event) (reply : Nat → Reply)
  | post (ev : Event)
  | drain (maxEvents : Nat) (reply : Nat → Reply)
  | reentrant (cmd : ReentrantCmd)

/-- 重入动作的（统一）返回：`Conflict`，状态恒等。 -/
def reentrantExec (s : State) : Res Unit × State := (.err .conflict, s)

/-- 单步全函数。 -/
def step (s : State) : Act → State
  | .install req plan iok uok => (installExec s req plan iok uok).2
  | .uninstall tok uok => (uninstallExec s tok uok).2
  | .subscribe tok cap h => (subscribeExec s tok cap h).2
  | .unsubscribe tok h => (unsubscribeExec s tok h).2
  | .emit ev reply => (emitExec s ev reply).2
  | .post ev => (postExec s ev).2
  | .drain maxEvents reply => (drainExec s maxEvents reply).2
  | .reentrant _ => (reentrantExec s).2

/-! ## CSLib `LTS` / `MTr` 与有限执行 -/

/-- 运行期动作系统的标记迁移系统（CSLib `Cslib.LTS`）：标签是 `Act`，转移是 `step` 后的
确定性状态。 -/
def lts : Cslib.LTS State Act :=
  { Tr := fun s a t => t = step s a }

/-- 顺序执行一个动作列表（`foldl`）。 -/
def run (s : State) (acts : List Act) : State :=
  acts.foldl step s

/-- 从一个状态到终点的有限可达关系（存在动作列表，CSLib `MTr`）。 -/
def Reachable (s0 t : State) : Prop :=
  ∃ acts : List Act, lts.MTr s0 acts t

/-- 任意动作列表对应 CSLib `MTr` 的一步，终点为 `run` 的结果。 -/
theorem mtr_run (s : State) (acts : List Act) : lts.MTr s acts (run s acts) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL (lts := lts) (s2 := step s a) rfl (ih (step s a))

/-- 确定性模型下 `MTr` 的终点唯一等于 `run`。 -/
theorem mtr_eq_run {s t : State} {acts : List Act} (h : lts.MTr s acts t) :
    t = run s acts := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [run] using ih

/-- 可达 ↔ 存在动作列表使终点等于 `run`。 -/
theorem reachable_iff_exists_run {s0 t : State} :
    Reachable s0 t ↔ ∃ acts : List Act, t = run s0 acts := by
  constructor
  · rintro ⟨acts, h⟩
    exact ⟨acts, mtr_eq_run h⟩
  · rintro ⟨acts, rfl⟩
    exact ⟨acts, mtr_run s0 acts⟩

end Ingress
