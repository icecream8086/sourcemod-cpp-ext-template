import Tasks.Examples

/-!
# 缺陷变体与真实可达反例

每个缺陷都是与正确模型只差一处的变体函数；每个反例定理都给出：

* 反例发生前状态在正确模型中**可达**（`Reachable` + `run` 动作列表，由 CSLib `mtr_run`
  见证）且满足 `Inv`；
* 正确模型在同一输入上的安全结果；
* 缺陷模型在同一输入上的错误结果（具体状态投影/返回值，由内核 `decide` 验证，不使用
  `native_decide`）。

缺陷列表（对应 `SPEC.md` §6 与设计 §10.3）：

1. `DefectSharedCancel`：`RequestCancel(t)` 误置所有非终态任务的 `cancelReq`（旧全局令牌
   语义）→ 违反 T4 取消隔离；
2. `DefectStopKeepsQueue`：`Stop` 只置池状态与 `rootCancel`，不清队列、不把队列任务置
   `Cancelled` → 违反 T7（且违反 `Inv` 的“非 `Running` ⇒ 队列为空”）；
3. `DefectDoubleFinish`：允许从 `Queued` 或终态再次 `Finish*` 改状态 → 违反 T2 终态吸收
   与 T3“成功/失败只能来自 `Running`”；
4. `DefectScopeCancelsAll`：`ScopeClose(s)` 取消 scope 外的所有任务 → 违反 T6 scope
   纪律。
-/

namespace Tasks

/-! ## 缺陷 1：共享取消标记（旧全局令牌） -/

/-- 与 `RequestCancel` 相同返回形状，但把所有非终态任务的 `cancelReq` 都置为 `true`。 -/
def defectRequestCancelShared (s : State) (_tid : Nat) : Res Unit × State :=
  (.ok (), { s with
    cancelReq := fun u =>
      match s.tasks u with
      | some st => (!terminal st) || s.cancelReq u
      | none => s.cancelReq u })

/-- 可达反例：两个排队任务，取消任务 1。正确模型 `cancelReq 2 = false`（T4 隔离），
缺陷模型 `cancelReq 2 = true`。 -/
theorem defect_sharedCancel_counterexample :
    Reachable s0 wScopePre ∧ Inv wScopePre ∧
      wScopePre.cancelReq 2 = false ∧
      (requestCancelExec wScopePre 1).2.cancelReq 2 = false ∧
      (defectRequestCancelShared wScopePre 1).2.cancelReq 2 = true := by
  refine ⟨wScopePre_reachable, ?_, by decide, by decide, by decide⟩
  exact run_inv 3 [.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2]

/-- 该反例直接违反 T4 隔离公式：`RequestCancel(1)` 不应改变 `u = 2` 的 `cancelReq`。 -/
theorem defect_sharedCancel_violates_t4 :
    ¬ (∀ u, u ≠ 1 → (defectRequestCancelShared wScopePre 1).2.cancelReq u =
        wScopePre.cancelReq u) := by
  intro h
  have h2 := h 2 (by decide)
  have hb : (defectRequestCancelShared wScopePre 1).2.cancelReq 2 = true := by decide
  have ha : wScopePre.cancelReq 2 = false := by decide
  rw [hb, ha] at h2
  cases h2

/-! ## 缺陷 2：`Stop` 保留队列且不取消排队任务 -/

/-- 与 `Stop` 相同入口，但只置 `pool := Stopped` 与 `rootCancel := true`，不清队列、
不把队列任务置 `Cancelled`。 -/
def defectStopKeepsQueue (s : State) : Res Unit × State :=
  if s.pool = .running then
    (.ok (), { s with pool := .stopped, rootCancel := true })
  else (.ok (), s)

/-- 可达反例：`Stop` 前队列 `[2, 3]`、任务 1 `Running`。正确模型清空队列并把 2/3 置
`Cancelled`；缺陷模型保留队列与 `Queued` 状态。 -/
theorem defect_stopKeepsQueue_counterexample :
    Reachable s0 wStopPre ∧ Inv wStopPre ∧
      wStopPre.queue = [2, 3] ∧
      (stopExec wStopPre).2.queue = [] ∧
      (stopExec wStopPre).2.tasks 2 = some .cancelled ∧
      (stopExec wStopPre).2.tasks 3 = some .cancelled ∧
      (defectStopKeepsQueue wStopPre).2.queue = [2, 3] ∧
      (defectStopKeepsQueue wStopPre).2.tasks 2 = some .queued ∧
      (defectStopKeepsQueue wStopPre).2.tasks 3 = some .queued := by
  refine ⟨wStopPre_reachable, ?_, by decide, by decide, by decide, by decide,
    by decide, by decide, by decide⟩
  exact run_inv 3 [.submit 1, .submit 2, .submit 3, .begin 1]

/-- 该反例直接违反 T7“Stop 后队列为空”，并且不满足可达不变量 `Inv`
（非 `Running` 状态队列非空）。 -/
theorem defect_stopKeepsQueue_violates_t7 :
    (defectStopKeepsQueue wStopPre).2.queue ≠ [] ∧
      ¬ Inv (defectStopKeepsQueue wStopPre).2 := by
  constructor
  · decide
  · intro h
    have hnr : (defectStopKeepsQueue wStopPre).2.pool ≠ .running := by decide
    have hq := h.queue_empty_of_not_running hnr
    have hq2 : (defectStopKeepsQueue wStopPre).2.queue = [2, 3] := by decide
    rw [hq] at hq2
    cases hq2

/-! ## 缺陷 3：重复 `Finish*`（从 `Queued` 或终态强制改写状态） -/

def defectFinishOk (s : State) (tid : Nat) : Res Unit × State :=
  (.ok (), setTask s tid .succeeded)

def defectFinishFail (s : State) (tid : Nat) : Res Unit × State :=
  (.ok (), setTask s tid .failed)

/-- 可达反例（从 `Queued`）：`wStopPre` 中任务 2 处于 `Queued`；正确 `FinishOk` 返回
`ErrorNotRunning` 且保持 `Queued`，缺陷模型置为 `Succeeded`。 -/
theorem defect_doubleFinish_from_queued :
    Reachable s0 wStopPre ∧ Inv wStopPre ∧
      wStopPre.tasks 2 = some .queued ∧
      (finishOkExec wStopPre 2).1 = .err .notRunning ∧
      (finishOkExec wStopPre 2).2.tasks 2 = some .queued ∧
      (defectFinishOk wStopPre 2).1 = .ok () ∧
      (defectFinishOk wStopPre 2).2.tasks 2 = some .succeeded := by
  refine ⟨wStopPre_reachable, ?_, by decide, by decide, by decide, by decide, by decide⟩
  exact run_inv 3 [.submit 1, .submit 2, .submit 3, .begin 1]

/-- 从 `Queued` 产生 `Succeeded` 违反 T3 的来源限制（正确模型只允许从 `Running`）。 -/
theorem defect_doubleFinish_violates_t3 :
    wStopPre.tasks 2 ≠ some .running ∧
      wStopPre.tasks 2 ≠ some .succeeded ∧
      (defectFinishOk wStopPre 2).2.tasks 2 = some .succeeded := by
  decide

/-- 可达反例（从终态）：`wOk` 中任务 1 已 `Succeeded`；正确 `FinishFail` 返回
`ErrorNotRunning` 且保持 `Succeeded`，缺陷模型改写为 `Failed`（违反 T2 终态吸收）。 -/
theorem defect_doubleFinish_terminal :
    Reachable s0 wOk ∧ Inv wOk ∧
      wOk.tasks 1 = some .succeeded ∧
      (finishFailExec wOk 1).1 = .err .notRunning ∧
      (finishFailExec wOk 1).2.tasks 1 = some .succeeded ∧
      (defectFinishFail wOk 1).2.tasks 1 = some .failed := by
  refine ⟨wOk_reachable, wOk_inv, by decide, by decide, by decide, by decide⟩

/-! ## 缺陷 4：`ScopeClose` 取消 scope 外的任务 -/

/-- 与 `ScopeClose` 相同作用域清理，但把所有非终态任务的 `cancelReq` 都置为 `true`
（忽略成员集合）。 -/
def defectScopeCloseCancelsAll (s : State) (scope : Nat) : Res Unit × State :=
  (.ok (), { s with
    cancelReq := fun u =>
      match s.tasks u with
      | some st => (!terminal st) || s.cancelReq u
      | none => s.cancelReq u
    scopes := fun sc => if sc = scope then [] else s.scopes sc })

/-- 可达反例：scope 7 只含任务 1；`ScopeClose(7)` 正确模型只取消任务 1，任务 2/3 保持
`cancelReq = false`；缺陷模型把任务 2、3 也置为取消。 -/
theorem defect_scopeCancelsAll_counterexample :
    Reachable s0 wScopePre ∧ Inv wScopePre ∧
      1 ∈ wScopePre.scopes 7 ∧ 2 ∈ wScopePre.scopes 7 ∧ 3 ∉ wScopePre.scopes 7 ∧
      wScopePre.cancelReq 3 = false ∧
      (scopeCloseExec wScopePre 7).2.cancelReq 1 = true ∧
      (scopeCloseExec wScopePre 7).2.cancelReq 2 = true ∧
      (scopeCloseExec wScopePre 7).2.cancelReq 3 = false ∧
      (defectScopeCloseCancelsAll wScopePre 7).2.cancelReq 3 = true ∧
      (defectScopeCloseCancelsAll wScopePre 7).2.cancelReq 2 = true := by
  refine ⟨wScopePre_reachable, ?_, by decide, by decide, by decide, by decide,
    by decide, by decide, by decide, by decide, by decide⟩
  exact run_inv 3 [.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2]

/-- 该反例直接违反 T6 的非成员隔离公式：`3 ∉ scopes 7` 时 `cancelReq 3` 不应改变。 -/
theorem defect_scopeCancelsAll_violates_t6 :
    3 ∉ wScopePre.scopes 7 ∧
      (defectScopeCloseCancelsAll wScopePre 7).2.cancelReq 3 ≠ wScopePre.cancelReq 3 := by
  constructor <;> decide

end Tasks
