import Ingress.Examples

/-!
# 正例可达见证（非空真）

本文件给出具体有限实例上的**真实可达执行**（`run` + CSLib `MTr`，由 `mtr_run` 见证），
并用内核 `decide` 检查具体状态投影/返回值（不使用 `native_decide`）：

1. 合法 host 安装 → `Post` 入队 → `DrainSafePoint` 分发 → `Uninstall` → 重装，每一步
   的 token/代次/队列/订阅数/报告计数都可计算；
2. 合法 hook（Intercept）安装 + 第二订阅者 → 三种 verdict 优先级与异常短路；
3. 安装回滚成功（只消耗代次）与回滚失败（隔离→阻塞重装→重试 teardown→重新安装）；
4. 边界：无 provider、重复 provider（冲突）、未支持模式、异步 Intercept、同步位不匹配、
   capacity=0、队列已满不驱逐、`verified=false` 的无关 provider 不阻塞逐 capability 解析。
-/

namespace Ingress

def s0 : State := State.init envTwo 2 10

/-! ## 1. host 安装 → 投递 → 排空 → 卸载 → 重装 -/

def w1 : State := run s0 [aReqHost1]
def w2 : State := run s0 [aReqHost1, aPostClient1]
def wDrain : Nat → Reply := replyAB (vSupercede 99) (vIgnore)
def w3 : State := run s0 [aReqHost1, aPostClient1, .drain 1 wDrain]
def w4 : State := run s0 [aReqHost1, aPostClient1, .drain 1 wDrain, aUninstall tokA]
def u2 : State := run s0 [aReqHost1, aUninstall tokA]
def u3 : State := run s0 [aReqHost1, aUninstall tokA, aReqHost1]
def w5 : State := run s0
  [aReqHost1, aPostClient1, .drain 1 wDrain, aUninstall tokA, aReqHost1]

theorem w1_reachable : Reachable s0 w1 := ⟨[aReqHost1], mtr_run s0 [aReqHost1]⟩
theorem w2_reachable : Reachable s0 w2 :=
  ⟨[aReqHost1, aPostClient1], mtr_run s0 [aReqHost1, aPostClient1]⟩
theorem w3_reachable : Reachable s0 w3 :=
  ⟨[aReqHost1, aPostClient1, .drain 1 wDrain],
    mtr_run s0 [aReqHost1, aPostClient1, .drain 1 wDrain]⟩
theorem w4_reachable : Reachable s0 w4 :=
  ⟨[aReqHost1, aPostClient1, .drain 1 wDrain, aUninstall tokA],
    mtr_run s0 [aReqHost1, aPostClient1, .drain 1 wDrain, aUninstall tokA]⟩
theorem w5_reachable : Reachable s0 w5 :=
  ⟨[aReqHost1, aPostClient1, .drain 1 wDrain, aUninstall tokA, aReqHost1],
    mtr_run s0 [aReqHost1, aPostClient1, .drain 1 wDrain, aUninstall tokA, aReqHost1]⟩

theorem w1_inv : Inv w1 := run_inv envTwo 2 10 [aReqHost1]
theorem w5_inv : Inv w5 := run_inv envTwo 2 10
  [aReqHost1, aPostClient1, .drain 1 wDrain, aUninstall tokA, aReqHost1]

theorem w1_gen : w1.gen = 1 := by decide
theorem w1_token : activeTokenOf w1 1 = some tokA := by decide
theorem w1_caps : activeCapsOf w1 1 = some [capClient, capFrame] := by decide
theorem w1_token_fields : tokA.point = 1 ∧ tokA.session = 7 ∧ tokA.install = 1 := by decide
theorem w1_subs : subsCountOf w1 1 = some 2 := by decide
theorem w1_queue_empty : queuePayloads w1 = [] := by decide

theorem w2_queue : queuePayloads w2 = [42] := by decide
theorem w2_queue_len : w2.queue.length = 1 := by decide
theorem w2_gen : w2.gen = 1 := by decide

/-- 安全点排空一条已入队的 Observe 事件：processed=1, dispatched=1, 无丢弃、0 失败、
1 次 handler 调用（幽灵计数）——正例非空真。 -/
theorem w2_drain_report :
    reportOfDrain w2 1 wDrain = some ⟨1, 1, 0, 0, 0, 1⟩ := by decide
theorem w3_queue_empty : queuePayloads w3 = [] := by decide
theorem w3_token_preserved : activeTokenOf w3 1 = some tokA := by decide
theorem w3_gen : w3.gen = 1 := by decide

theorem w4_token_none : activeTokenOf w4 1 = none := by decide
theorem w4_hooks_none : w4.hooks 1 = none := by decide
theorem w4_gen : w4.gen = 1 := by decide

theorem w5_token : activeTokenOf w5 1 = some tokB := by decide
theorem w5_gen : w5.gen = 2 := by decide
theorem w5_subs : subsCountOf w5 1 = some 2 := by decide
theorem w5_token_fields : tokB.install = 2 := by decide
theorem w5_old_uninstall_code : (uninstallExec w5 tokA okAll).1 = .err .notFound := by decide
theorem w5_old_uninstall_state :
    activeTokenOf (uninstallExec w5 tokA okAll).2 1 = some tokB ∧
      (uninstallExec w5 tokA okAll).2.gen = 2 := by decide

/-- 形式化的“旧 token 不拆新装”：正确执行 安装→卸载→重装 后，`Uninstall(tokA)` 返回
`NotFound` 且状态恒等；两次成功安装的代次严格递增。 -/
theorem witness_old_token_not_found :
    tokA ≠ tokB ∧ tokA.install < tokB.install ∧
      uninstallExec u3 tokA okAll = (.err .notFound, u3) := by
  have h1 : installExec s0 (reqHost 1 7 (some 1)) planHost okAll okAll = (.ok tokA, w1) := rfl
  have hU : uninstallExec w1 tokA okAll = (.ok (), u2) := rfl
  have h2 : installExec u2 (reqHost 1 7 (some 1)) planHost okAll okAll = (.ok tokB, u3) := rfl
  exact old_token_cannot_uninstall_reinstall h1 hU h2

/-- 安装后重复卸载同一 token：第一次成功移除，第二次 `NotFound` 且恒等。 -/
theorem witness_duplicate_uninstall :
    (uninstallExec w3 tokA okAll).1 = .ok () ∧
      (uninstallExec (uninstallExec w3 tokA okAll).2 tokA okAll).1 = .err .notFound := by
  decide

/-- 旧 session 属于 token 的一部分：同 point/session、不同 install 的 token 被拒绝；
同 point/install、不同 session 的 token 同样被拒绝（均不触碰当前安装）。 -/
theorem witness_old_session_rejected :
    (uninstallExec w3 ⟨1, 8, 1⟩ okAll).1 = .err .notFound ∧
      (uninstallExec w3 ⟨1, 7, 2⟩ okAll).1 = .err .notFound ∧
      activeTokenOf (uninstallExec w3 ⟨1, 8, 1⟩ okAll).2 1 = some tokA ∧
      activeTokenOf (uninstallExec w3 ⟨1, 7, 2⟩ okAll).2 1 = some tokA := by
  decide

/-! ## 2. Intercept 折叠、优先级与异常短路 -/

def h1 : State := run s0 [aReqHook2]
def h2 : State := run s0 [aReqHook2, aSubHook2]

def rOvrIgn : Nat → Reply := replyAB (vOverride 7) vIgnore
def rOvrSup : Nat → Reply := replyAB (vOverride 7) (vSupercede 9)
def rThrowSup : Nat → Reply := replyAB vThrow (vSupercede 9)
def rSupThrow : Nat → Reply := replyAB (vSupercede 9) vThrow
def rOvrInv : Nat → Reply := replyAB (vOverride 7) vInvalid

theorem h1_reachable : Reachable s0 h1 := ⟨[aReqHook2], mtr_run s0 [aReqHook2]⟩
theorem h2_reachable : Reachable s0 h2 :=
  ⟨[aReqHook2, aSubHook2], mtr_run s0 [aReqHook2, aSubHook2]⟩
theorem h1_token : activeTokenOf h1 2 = some tokHook := by decide
theorem h1_subs : subsCountOf h1 2 = some 1 := by decide
theorem h2_subs : subsCountOf h2 2 = some 2 := by decide
theorem h2_gen : h2.gen = 1 := by decide

/-- 后一个 handler 的 `Ignore` 不能覆盖前一个 `Override`（Override > Ignore）。 -/
theorem witness_override_beats_later_ignore :
    (emitExec h2 (evHook tokHook 1) rOvrIgn).1 = .ok ⟨.override, 7⟩ := by decide

/-- 后出现的 `Supercede` 胜过后面的 `Override`（Supercede > Override）。 -/
theorem witness_supercede_beats_override :
    (emitExec h2 (evHook tokHook 1) rOvrSup).1 = .ok ⟨.supercede, 9⟩ := by decide

/-- 首个 `Supercede` 短路：其后的 handler 抛异常不再被调用/影响结果。 -/
theorem witness_supercede_short_circuits_later_throw :
    (emitExec h2 (evHook tokHook 1) rSupThrow).1 = .ok ⟨.supercede, 9⟩ := by decide

/-- 首个 `Supercede` 之前的 handler 抛异常：`Internal`（fail-closed，不会返回成功判决）。 -/
theorem witness_throw_before_supercede_internal :
    (emitExec h2 (evHook tokHook 1) rThrowSup).1 = .err .internal := by decide

/-- 前一个 `Override` 之后出现非法 decision：同样 `Internal`（已折叠的 Override 被丢弃）。 -/
theorem witness_invalid_after_override_internal :
    (emitExec h2 (evHook tokHook 1) rOvrInv).1 = .err .internal := by decide

/-- Observe 事件忽略 handler 的 `Supercede`（恒 `Ignore / 0`）。 -/
theorem witness_observe_ignores_supercede :
    (emitExec w1 (evFrame tokA 1) (replyAB (vSupercede 99) vIgnore)).1 =
      .ok ⟨.ignore, 0⟩ := by decide

/-- 异步 Observe capability 不能走同步 `Emit`（`Permission`）。 -/
theorem witness_async_emit_permission :
    (emitExec w1 (evClient tokA 1) (replyAB (vSupercede 99) vIgnore)).1 =
      .err .permission := by decide

/-- 事件投递不改变 runtime 状态（Intercept 亦然）。 -/
theorem witness_emit_state_unchanged :
    (emitExec h2 (evHook tokHook 1) rOvrSup).2 = h2 :=
  emitExec_state h2 (evHook tokHook 1) rOvrSup

/-! ## 3. 安装回滚 / Quarantine / 重试 -/

/-- provider 1 安装失败、回滚也失败 → Internal + Quarantine 记录（groups=[0,1], active=false）。 -/
def q1 : State := run s0 [aMixedInstall 3 11 false false]

/-- provider 1 安装失败、回滚全部成功 → ProviderError，仅消耗代次（无记录）。 -/
def r1 : State := run s0 [aMixedInstall 4 12 false true]

theorem q1_reachable : Reachable s0 q1 :=
  ⟨[aMixedInstall 3 11 false false], mtr_run s0 [aMixedInstall 3 11 false false]⟩
theorem r1_reachable : Reachable s0 r1 :=
  ⟨[aMixedInstall 4 12 false true], mtr_run s0 [aMixedInstall 4 12 false true]⟩
theorem q1_inv : Inv q1 := run_inv envTwo 2 10 [aMixedInstall 3 11 false false]
theorem r1_inv : Inv r1 := run_inv envTwo 2 10 [aMixedInstall 4 12 false true]

theorem q1_gen : q1.gen = 1 := by decide
theorem q1_token : tokenOf q1 3 = some tokQuar := by decide
theorem q1_active_flag : activeFlagOf q1 3 = some false := by decide
theorem q1_active_token_none : activeTokenOf q1 3 = none := by decide
theorem q1_subs : subsCountOf q1 3 = some 0 := by decide
theorem q1_groups : groupPidsOf q1 3 = some [0, 1] := by decide

/-- Quarantined 点上的重装被 `Conflict` 拒绝，且状态不变（代次不消耗、记录保留）。 -/
theorem q_reinstall_conflict :
    (installExec q1 (reqMixed 3 11 (some 1)) planMixed okAll okAll).1 = .err .conflict := by decide
theorem q_reinstall_no_effect :
    tokenOf (installExec q1 (reqMixed 3 11 (some 1)) planMixed okAll okAll).2 3 =
      some tokQuar ∧
    (installExec q1 (reqMixed 3 11 (some 1)) planMixed okAll okAll).2.gen = 1 := by decide

/-- Quarantined 记录的 `Emit`（携带 faulted token）被 `NotFound` 拒绝且不调用 handler。 -/
theorem q_emit_blocked :
    (emitExec q1 (evHook tokQuar 1) rOvrSup).1 = .err .notFound ∧
      emitCalls q1 (evHook tokQuar 1) rOvrSup = 0 := by decide

/-- 重试 `Uninstall(faulted_token)`：teardown 全部成功 → 记录移除（Idle），代次不变。 -/
theorem q_retry_ok :
    (uninstallExec q1 tokQuar okAll).1 = .ok () ∧
      tokenOf (uninstallExec q1 tokQuar okAll).2 3 = none ∧
      (uninstallExec q1 tokQuar okAll).2.gen = 1 := by decide

/-- 重试成功后在同一 hook point 重新安装：得到新一代 token ⟨3,11,2⟩ 并变为 active。 -/
theorem q_retry_reinstall_ok :
    (installExec (uninstallExec q1 tokQuar okAll).2 (reqMixed 3 11 (some 1)) planMixed
      okAll okAll).1 = .ok ⟨3, 11, 2⟩ := by decide
theorem q_retry_reinstall_state :
    let s' := (installExec (uninstallExec q1 tokQuar okAll).2 (reqMixed 3 11 (some 1))
      planMixed okAll okAll).2
    s'.gen = 2 ∧ activeTokenOf s' 3 = some ⟨3, 11, 2⟩ ∧ subsCountOf s' 3 = some 2 := by
  decide

/-- 回滚全部成功：只消耗代次（gen=1），不发布 token/记录，也没有残留（hooks 4 = none）。 -/
theorem r1_gen : r1.gen = 1 := by decide
theorem r1_hooks_none : r1.hooks 4 = none := by decide
theorem r1_failed_code :
    (installExec s0 (reqMixed 4 12 (some 1)) planMixed
      (fun p => if p = 1 then false else true) okAll).1 = .err .providerError := by decide

/-- 回滚成功后同一 hook point 可以重新安装（拿到新代次，失败尝试的 token 未发布）。 -/
theorem r1_retry_install_ok :
    (installExec r1 (reqMixed 4 12 (some 1)) planMixed okAll okAll).1 =
      .ok ⟨4, 12, 2⟩ := by decide

/-! ## 4. 边界：无 provider / 冲突 / 模式与同步位 / 队列容量 -/

/-- 重复 provider 声明同一 `(1, Observe)`：`resolve` 冲突 → 安装返回 `Conflict` 且状态恒等。 -/
theorem conflict_env_install_conflict :
    (installExec (State.init envConflict 2 10)
      { point := 1, session := 7, caps := [capClient], handler := none }
      planHost okAll okAll).1 = .err .conflict := by decide

theorem conflict_env_resolve_conflict :
    resolve envConflict 1 .observe = .conflict := resolve_conflict_envConflict

/-- 不支持的模式（Observe 版的 hook kind）：`Permission`。 -/
theorem unsupported_env_install_permission :
    (installExec s0 (reqUnsupported 1 7) planHook okAll okAll).1 =
      .err .permission := by decide

/-- 异步 Intercept：`InvalidArgument`（不静默降级为 Observe）。 -/
theorem async_intercept_install_invalid :
    (installExec s0 (reqAsyncIntercept 1 7) planHook okAll okAll).1 =
      .err .invalidArgument := by decide

/-- 请求 sync 位与 provider 提供的不一致：`Permission`。 -/
theorem sync_mismatch_install_permission :
    (installExec s0 (reqSyncMismatch 1 7) planHost okAll okAll).1 =
      .err .permission := by decide

/-- 空 provider 表：任何安装都失败且状态恒等；无 capability 可支持。 -/
theorem empty_env_install_permission :
    (installExec (State.init [] 2 10) (reqHost 1 7 none) planHost okAll okAll).1 =
      .err .permission := by decide

theorem empty_env_status :
    ¬ verified ([] : List Provider) ∧ ¬ available ([] : List Provider) ∧
      supports ([] : List Provider) capClient = false :=
  ⟨not_verified_nil, not_available_nil, supports_nil_env capClient⟩

/-- 无关 provider 不可用（`verified=false`）时，唯一可信 provider 的 capability 仍可按
`(kind, mode, sync)` 精确解析并安装（不静默替代）。 -/
theorem bad_unrelated_provider_still_resolves :
    resolve envWithBad 1 .observe = .unique 0 capClient ∧
      (installExec (State.init envWithBad 2 10) (reqHost 1 7 (some 1)) planHost
        okAll okAll).1 = .ok tokA := by decide

theorem envWithBad_allOK_false : allOK envWithBad = false := by decide
theorem envWithBad_not_verified : ¬ verified envWithBad := by
  intro h
  have h1 := verified_allOK h
  rw [envWithBad_allOK_false] at h1
  cases h1

/-- 队列容量 0：即使 capability/token 有效，`Post` 也返回 `Conflict` 且队列不变。 -/
theorem zero_capacity_post_conflict :
    (postExec (run (State.init envTwo 0 10) [aReqHost1]) (evClient tokA 1)).1 =
      .err .conflict := by decide

/-- 容量 1 且已满：第二条 `Post` 返回 `Conflict`，原队列元素 [42] 不被驱逐。 -/
def wFull : State := run (State.init envTwo 1 10) [aReqHost1, aPostClient1]

theorem full_queue_post_conflict :
    (postExec wFull (evClient tokA 2)).1 = .err .conflict := by decide
theorem full_queue_no_evict :
    queuePayloads (postExec wFull (evClient tokA 2)).2 = [42] := by decide
theorem full_queue_depth : wFull.queue.length = 1 := by decide

/-- 队列中的过期事件（卸载后）在安全点被丢弃：`droppedStale` 计数、零 dispatch/调用。 -/
def wStale : State := run s0 [aReqHost1, aPostClient1, aUninstall tokA]

theorem wStale_reachable : Reachable s0 wStale :=
  ⟨[aReqHost1, aPostClient1, aUninstall tokA],
    mtr_run s0 [aReqHost1, aPostClient1, aUninstall tokA]⟩
theorem wStale_queue : queuePayloads wStale = [42] := by decide
theorem wStale_inv : Inv wStale := run_inv envTwo 2 10 [aReqHost1, aPostClient1, aUninstall tokA]
theorem wStale_drain_report :
    reportOfDrain wStale 10 wDrain = some ⟨1, 0, 1, 0, 0, 0⟩ := by decide
theorem wStale_drain_queue_empty :
    queuePayloads (drainExec wStale 10 wDrain).2 = [] := by decide

end Ingress
