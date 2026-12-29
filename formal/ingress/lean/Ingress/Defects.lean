import Ingress.Nonvacuity

/-!
# 缺陷变体与真实可达反例

每个缺陷都是一个与正确模型只差一处的变体函数；每个反例定理都同时给出：

* 反例发生前状态**在正确模型中可达**（`Reachable` + `run` 动作列表，由 `mtr_run` 见证）；
* 正确模型在同一输入上的安全结果（返回错误/状态不变/正确 verdict）；
* 缺陷模型在同一输入上的错误结果（具体状态投影/返回值，由内核 `decide` 验证）。

缺陷列表：

1. `uninstallIgnoringToken`：卸载只按 hook point 查记录，忽略 token 的 session/install
   代次 → 旧 token 拆掉重装后的新安装；
2. `emitIgnoringToken`：投递只按 hook point 查 active 记录，忽略 token 完全相等 →
   旧 session/旧 install 的事件仍分发并产生 verdict；
3. `installWithoutQuarantine`：安装回滚失败时当作普通失败（不写 Quarantined 记录）→
   同一 hook point 可立刻重装，丢失 teardown 重试入口；
4. `emitWrongPriority`：Intercept 折叠采用“最后一个 verdict 胜出”，忽略
   Supercede > Override > Ignore 与 Supercede 短路 → 错误 verdict 甚至错误地失败；
5. `postNoCapacityCheck`：`PostEvent` 跳过硬容量检查 → 有界 FIFO 可越界（不变量被破坏）。
-/

namespace Ingress

/-! ## 缺陷 1：卸载忽略 token 不匹配 -/

/-- 与 `uninstallExec` 相同，但只按 `tok.point` 找到记录后直接 teardown，**不比较**
`r.token = tok`（忽略 session/install 世代）。 -/
def uninstallIgnoringToken (s : State) (tok : Token) (uok : Nat → Bool) :
    Res Unit × State :=
  if tok.valid then
    match s.hooks tok.point with
    | none => (.err .notFound, s)
    | some r =>
        let r' := { r with active := false, subs := [] }
        if r.groups.all (fun g => uok g.pid) then
          (.ok (), uninstallRemovedState s tok)
        else
          (.err .providerError, uninstallQuarantineState s tok r)
  else (.err .invalidArgument, s)

/-- 可达反例：合法安装→成功卸载→重装得到新 token `tokB` 后，旧 token `tokA` 在正确模型
被 `NotFound` 拒绝且新安装保持 active；缺陷模型却成功卸载（新安装被拆掉）。 -/
theorem defect1_old_token_tears_down_new_install :
    Reachable s0 u3 ∧
      (uninstallExec u3 tokA okAll).1 = .err .notFound ∧
      activeTokenOf (uninstallExec u3 tokA okAll).2 1 = some tokB ∧
      (uninstallIgnoringToken u3 tokA okAll).1 = .ok () ∧
      tokenOf (uninstallIgnoringToken u3 tokA okAll).2 1 = none := by
  refine ⟨⟨[aReqHost1, aUninstall tokA, aReqHost1],
    mtr_run s0 [aReqHost1, aUninstall tokA, aReqHost1]⟩, ?_⟩
  decide

/-! ## 缺陷 2：投递忽略 token 完全相等（只按 point 找 active 记录） -/

def emitIgnoringToken (s : State) (ev : Event) (reply : Nat → Reply) :
    Res Verdict × State :=
  if ev.wf then
    match s.hooks ev.token.point with
    | none => (.err .notFound, s)
    | some r =>
        if r.active then
          match findCap r ev.kind ev.mode with
          | none => (.err .permission, s)
          | some c =>
              if c.sync then
                if ev.mode = .intercept then
                  (foldIntercept (matched r ev reply), s)
                else (foldObserve (matched r ev reply), s)
              else (.err .permission, s)
        else (.err .notFound, s)
  else (.err .invalidArgument, s)

/-- 可达反例：在 `tokHook = ⟨2,9,1⟩` 活跃的 hook 安装上，发送 `session=8` 的旧 token
事件（kind/mode 相同）。正确模型 `NotFound`；缺陷模型仍分发并返回 `Supercede 9`。 -/
theorem defect2_emit_ignores_token :
    Reachable s0 h2 ∧
      (emitExec h2 (evHook ⟨2, 8, 1⟩ 1) rOvrSup).1 = .err .notFound ∧
      (emitIgnoringToken h2 (evHook ⟨2, 8, 1⟩ 1) rOvrSup).1 =
        .ok ⟨.supercede, 9⟩ := by
  refine ⟨⟨[aReqHook2, aSubHook2], mtr_run s0 [aReqHook2, aSubHook2]⟩, ?_⟩
  decide

/-! ## 缺陷 3：安装回滚失败不进入 Quarantine -/

/-- 与 `installExec` 相同，但安装失败后的回滚分支里**忽略回滚失败**：即使 provider
teardown 失败也返回普通 `ProviderError`，不写入 `Quarantined` 记录（`gen` 仍 +1）。 -/
def installWithoutQuarantine (s : State) (req : InstallReq) (plan : List Group)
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
              if r.2 then
                let rec' : Record :=
                  { token := tok, caps := reqN, groups := plan,
                    subs := match req.handler with
                      | none => []
                      | some h => reqN.map (fun c => (c, h)),
                    active := true }
                (.ok tok, { s1 with hooks := Function.update s1.hooks req.point (some rec') })
              else
                -- BUG：不区分回滚是否成功，也不写 Quarantined 记录。
                (.err .providerError, s1)

/-- 可达反例：起点 `s0`（零步可达）。同一调用在正确模型返回 `Internal` 并把请求点
隔离（重装 Conflict）；缺陷模型返回普通 `ProviderError`、请求点为空，重装随即成功。 -/
theorem defect3_rollback_failure_not_quarantined :
    Reachable s0 s0 ∧
      (installExec s0 (reqMixed 3 11 (some 1)) planMixed
        (fun p => if p = 1 then false else true)
        (fun p => if p = 1 then false else true)).1 = .err .internal ∧
      (installWithoutQuarantine s0 (reqMixed 3 11 (some 1)) planMixed
        (fun p => if p = 1 then false else true)
        (fun p => if p = 1 then false else true)).1 = .err .providerError ∧
      (installExec q1 (reqMixed 3 11 (some 1)) planMixed okAll okAll).1 =
        .err .conflict ∧
      (let sBad := (installWithoutQuarantine s0 (reqMixed 3 11 (some 1)) planMixed
          (fun p => if p = 1 then false else true)
          (fun p => if p = 1 then false else true)).2
       (installExec sBad (reqMixed 3 11 (some 1)) planMixed okAll okAll).1 =
        .ok ⟨3, 11, 2⟩) := by
  refine ⟨⟨[], mtr_run s0 []⟩, ?_⟩
  decide

/-! ## 缺陷 4：错误的 verdict 折叠优先级 -/

/-- 错误折叠：递归到列表末尾，**最后一个** verdict 胜出；因此
`Override` 会被后续 `Ignore` 覆盖，`Supercede` 不再短路（后续 verdict 覆盖它、
后续异常也会让整个调用失败）。 -/
def foldLastWinsAux (last : Verdict) : List (Nat × Reply) → Res Verdict
  | [] => .ok last
  | (_, rp) :: rest =>
      match rp with
      | .threw => .err .internal
      | .invalid => .err .internal
      | .verdict v => foldLastWinsAux v rest

def foldInterceptLastWins (xs : List (Nat × Reply)) : Res Verdict :=
  foldLastWinsAux ⟨.ignore, 0⟩ xs

def emitWithFold (fold : List (Nat × Reply) → Res Verdict) (s : State) (ev : Event)
    (reply : Nat → Reply) : Res Verdict × State :=
  if ev.wf then
    match findActive s ev.token with
    | none => (.err .notFound, s)
    | some r =>
        match findCap r ev.kind ev.mode with
        | none => (.err .permission, s)
        | some c =>
            if c.sync then
              if ev.mode = .intercept then (fold (matched r ev reply), s)
              else (foldObserve (matched r ev reply), s)
            else (.err .permission, s)
  else (.err .invalidArgument, s)

def emitWrongPriority (s : State) (ev : Event) (reply : Nat → Reply) :
    Res Verdict × State :=
  emitWithFold foldInterceptLastWins s ev reply

def rSupOvr : Nat → Reply := replyAB (vSupercede 9) (vOverride 7)

/-- 可达反例（`h2`：两个 handler 的 Intercept 安装）。三种输入下缺陷折叠都给出错误结果：

* `Override 7, Ignore 0`：正确 `Override 7`；缺陷 `Ignore 0`；
* `Supercede 9, Override 7`：正确短路 `Supercede 9`；缺陷 `Override 7`；
* `Supercede 9, threw`：正确短路 `Supercede 9`；缺陷 `Internal`。 -/
theorem defect4_wrong_priority :
    Reachable s0 h2 ∧
      (emitExec h2 (evHook tokHook 1) rOvrIgn).1 = .ok ⟨.override, 7⟩ ∧
      (emitWrongPriority h2 (evHook tokHook 1) rOvrIgn).1 = .ok ⟨.ignore, 0⟩ ∧
      (emitExec h2 (evHook tokHook 1) rSupOvr).1 = .ok ⟨.supercede, 9⟩ ∧
      (emitWrongPriority h2 (evHook tokHook 1) rSupOvr).1 = .ok ⟨.override, 7⟩ ∧
      (emitExec h2 (evHook tokHook 1) rSupThrow).1 = .ok ⟨.supercede, 9⟩ ∧
      (emitWrongPriority h2 (evHook tokHook 1) rSupThrow).1 = .err .internal := by
  refine ⟨⟨[aReqHook2, aSubHook2], mtr_run s0 [aReqHook2, aSubHook2]⟩, ?_⟩
  decide

/-! ## 缺陷 5：`PostEvent` 跳过硬容量检查（队列越界） -/

def postNoCapacityCheck (s : State) (ev : Event) : Res Unit × State :=
  if ev.wf then
    match findActive s ev.token with
    | none => (.err .notFound, s)
    | some r =>
        match findCap r ev.kind ev.mode with
        | none => (.err .permission, s)
        | some _ =>
            if ev.mode = .intercept then (.err .permission, s)
            else (.ok (), postState s ev)
  else (.err .invalidArgument, s)

/-- 可达反例：容量为 1 且已含 [42] 的队列上再 `Post` 一条合法 Observe 事件。
正确模型 `Conflict` 且保持 [42]；缺陷模型成功入队为 [42, 2]，长度 2 > capacity 1，
破坏 `Inv.queue_bound`。 -/
theorem defect5_queue_overflow :
    Reachable (State.init envTwo 1 10) wFull ∧
      (postExec wFull (evClient tokA 2)).1 = .err .conflict ∧
      queuePayloads (postExec wFull (evClient tokA 2)).2 = [42] ∧
      (postNoCapacityCheck wFull (evClient tokA 2)).1 = .ok () ∧
      queuePayloads (postNoCapacityCheck wFull (evClient tokA 2)).2 = [42, 2] ∧
      (postNoCapacityCheck wFull (evClient tokA 2)).2.queue.length > wFull.capacity := by
  refine ⟨⟨[aReqHost1, aPostClient1],
    mtr_run (State.init envTwo 1 10) [aReqHost1, aPostClient1]⟩, ?_⟩
  decide

end Ingress
