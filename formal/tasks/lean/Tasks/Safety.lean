import Tasks.Invariant

/-!
# T1–T7 安全性质

本文件给出 `SPEC.md` §4 的 T1–T7 迁移级/任意有限执行结论（T1 + 不变量已在
`Invariant.lean` 对任意有限执行证明）。记号约定：

* 终态 `terminal st = true` 当且仅当 `st ∈ {Succeeded, Failed, Cancelled}`；
* `ObserveCancel s t = s.cancelReq t || s.rootCancel`；
* 所有定理对**任意** `State`（可达状态用 `Inv` / `Reachable` 前提约束）与任意动作成立。
-/

namespace Tasks

/-! ## T1：状态合法（对任意有限执行） -/

theorem t1_reachable {cap : Nat} {t : State}
    (h : Reachable (State.init cap) t) : T1 t :=
  (reachable_inv h).t1

theorem t1_run (cap : Nat) (acts : List Act) : T1 (run (State.init cap) acts) :=
  (run_inv cap acts).t1

/-- `Running` 的任务不在队列中。 -/
theorem running_not_mem_queue {s : State} (h : Inv s) {t : Nat}
    (ht : s.tasks t = some .running) : t ∉ s.queue := by
  intro hm
  have hq : s.tasks t = some .queued := (h.t1.queued_iff t).mp hm
  rw [ht] at hq
  cases hq

/-- 终态的任务不在队列中。 -/
theorem terminal_not_mem_queue {s : State} (h : Inv s) {t : Nat} {st : TaskState}
    (ht : s.tasks t = some st) (hterm : terminal st = true) : t ∉ s.queue := by
  intro hm
  have hq : s.tasks t = some .queued := (h.t1.queued_iff t).mp hm
  rw [ht] at hq
  have hst : st = .queued := by cases hq; rfl
  subst hst
  simp [terminal] at hterm

/-! ## T2：终态吸收与错误前置状态恒等 -/

/-- 终态吸收：在满足 `Inv` 的状态上，任意动作都不改变已终态任务的状态。 -/
theorem t2_terminal_absorbed {s : State} (h : Inv s) (a : Act) :
    ∀ t st, s.tasks t = some st → terminal st = true →
      (exec s a).2.tasks t = some st := by
  intro t st htask ht
  cases a with
  | submit tid =>
      change (submitExec s tid).2.tasks t = some st
      by_cases hp : s.pool = .running
      · cases htid : s.tasks tid with
        | some st' =>
            rw [submit_dup_eq hp htid]
            exact htask
        | none =>
            by_cases hfull : s.cap ≤ s.queue.length
            · rw [submit_full_eq hp htid hfull]
              exact htask
            · rw [submit_ok_eq hp htid hfull]
              by_cases htu : t = tid
              · subst t
                rw [htid] at htask
                cases htask
              · simpa [htu] using htask
      · rw [submit_stopped_eq hp]
        exact htask
  | begin tid =>
      change (beginExec s tid).2.tasks t = some st
      cases hq : s.queue with
      | nil =>
          rw [begin_nil_eq hq]
          exact htask
      | cons t' rest =>
          by_cases ht' : t' = tid
          · subst t'
            by_cases hc : ObserveCancel s tid = true
            · rw [begin_cancelled_eq hq rfl hc]
              by_cases htu : t = tid
              · subst t
                have hmem : tid ∈ s.queue := by rw [hq]; simp
                have hqueued : s.tasks tid = some .queued := (h.t1.queued_iff tid).mp hmem
                rw [hqueued] at htask
                have hst : st = .queued := by cases htask; rfl
                subst hst
                simp [terminal] at ht
              · simpa [setTask, htu] using htask
            · have hcf : ObserveCancel s tid = false := by
                cases hobs : ObserveCancel s tid <;> simp_all
              rw [begin_running_eq hq rfl hcf]
              by_cases htu : t = tid
              · subst t
                have hmem : tid ∈ s.queue := by rw [hq]; simp
                have hqueued : s.tasks tid = some .queued := (h.t1.queued_iff tid).mp hmem
                rw [hqueued] at htask
                have hst : st = .queued := by cases htask; rfl
                subst hst
                simp [terminal] at ht
              · simpa [setTask, htu] using htask
          · rw [begin_ne_eq hq ht']
            exact htask
  | finishOk tid =>
      change (finishOkExec s tid).2.tasks t = some st
      by_cases hrun : s.tasks tid = some .running
      · rw [finishOk_running_eq hrun]
        by_cases htu : t = tid
        · subst t
          rw [hrun] at htask
          have hst : st = .running := by cases htask; rfl
          subst hst
          simp [terminal] at ht
        · simpa [setTask, htu] using htask
      · rw [finishOk_not_running_eq hrun]
        exact htask
  | finishFail tid =>
      change (finishFailExec s tid).2.tasks t = some st
      by_cases hrun : s.tasks tid = some .running
      · rw [finishFail_running_eq hrun]
        by_cases htu : t = tid
        · subst t
          rw [hrun] at htask
          have hst : st = .running := by cases htask; rfl
          subst hst
          simp [terminal] at ht
        · simpa [setTask, htu] using htask
      · rw [finishFail_not_running_eq hrun]
        exact htask
  | requestCancel tid =>
      change (requestCancelExec s tid).2.tasks t = some st
      cases hst : s.tasks tid with
      | none =>
          rw [requestCancel_none_eq hst]
          exact htask
      | some st' =>
          by_cases ht' : terminal st' = true
          · rw [requestCancel_terminal_eq hst ht']
            exact htask
          · rw [requestCancel_active_eq hst (terminal_false_of_not_true ht')]
            exact htask
  | stop =>
      change (stopExec s).2.tasks t = some st
      by_cases hp : s.pool = .running
      · let s' : State := { s with
          pool := (if anyRunning s then .stopping else .stopped)
          queue := []
          tasks := fun u => if u ∈ s.queue then some .cancelled else s.tasks u
          rootCancel := true }
        have hs : stopExec s = (.ok (), s') := by simp [stopExec, hp, s']
        rw [hs]
        have hnotmem : t ∉ s.queue := terminal_not_mem_queue h htask ht
        simp [s', hnotmem]
        exact htask
      · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
        rw [hs]
        exact htask
  | join =>
      change (joinExec s).2.tasks t = some st
      by_cases hc : s.pool ≠ .running ∧ anyRunning s = false
      · have hs : joinExec s = (.ok (), { s with pool := .stopped }) := by
          simp [joinExec, hc]
        rw [hs]
        exact htask
      · have hs : joinExec s = (.ok (), s) := by simp [joinExec, hc]
        rw [hs]
        exact htask
  | scopeAdd scope tid =>
      change (scopeAddExec s scope tid).2.tasks t = some st
      unfold scopeAddExec
      cases hst : s.tasks tid with
      | none =>
          simp [hst]
          exact htask
      | some st' =>
          by_cases hm : tid ∈ s.scopes scope
          · simp [hst, hm]
            exact htask
          · simp [hst, hm]
            exact htask
  | scopeClose scope =>
      change (scopeCloseExec s scope).2.tasks t = some st
      unfold scopeCloseExec
      exact htask
  | dropHandle tid =>
      change (dropHandleExec s tid).2.tasks t = some st
      exact htask

/-- T2 的失败前置状态恒等：`Begin` 在 `tid` 不是队首时返回 `ErrorNotQueued` 且状态恒等。 -/
theorem t2_begin_nonhead_identity {s : State} {tid : Nat}
    (h : ∀ t rest, s.queue = t :: rest → t ≠ tid) :
    beginExec s tid = (.err .notQueued, s) := by
  cases hq : s.queue with
  | nil => exact begin_nil_eq hq
  | cons t rest => exact begin_ne_eq hq (h t rest hq)

/-- `FinishOk` 从非 `Running` 前置状态调用时返回 `ErrorNotRunning` 且状态恒等。 -/
theorem t2_finishOk_wrong_state_identity {s : State} {tid : Nat}
    (h : s.tasks tid ≠ some .running) :
    finishOkExec s tid = (.err .notRunning, s) :=
  finishOk_not_running_eq h

/-- `FinishFail` 从非 `Running` 前置状态调用时返回 `ErrorNotRunning` 且状态恒等。 -/
theorem t2_finishFail_wrong_state_identity {s : State} {tid : Nat}
    (h : s.tasks tid ≠ some .running) :
    finishFailExec s tid = (.err .notRunning, s) :=
  finishFail_not_running_eq h

/-- 终态任务上的 `RequestCancel` 恒等（连 `cancelReq` 也不变）。 -/
theorem t2_requestCancel_terminal_identity {s : State} {tid : Nat} {st : TaskState}
    (h : s.tasks tid = some st) (ht : terminal st = true) :
    requestCancelExec s tid = (.ok (), s) :=
  requestCancel_terminal_eq h ht

/-! ## T3：终态的来源 -/

/-- `Cancelled` 只能来自先前的 `Queued`（经由 `Begin` 看到取消，或 `Stop` 清队列）。 -/
theorem t3_cancelled_only_from_queued {s : State} (h : Inv s) (a : Act) {t : Nat}
    (hnot : s.tasks t ≠ some .cancelled)
    (hafter : (exec s a).2.tasks t = some .cancelled) :
    s.tasks t = some .queued := by
  cases a with
  | submit tid =>
      change (submitExec s tid).2.tasks t = some .cancelled at hafter
      by_cases hp : s.pool = .running
      · cases htid : s.tasks tid with
        | some st' =>
            rw [submit_dup_eq hp htid] at hafter
            exact absurd hafter hnot
        | none =>
            by_cases hfull : s.cap ≤ s.queue.length
            · rw [submit_full_eq hp htid hfull] at hafter
              exact absurd hafter hnot
            · rw [submit_ok_eq hp htid hfull] at hafter
              by_cases htu : t = tid
              · subst t
                simp at hafter
              · simp [htu] at hafter
                exact absurd hafter hnot
      · rw [submit_stopped_eq hp] at hafter
        exact absurd hafter hnot
  | begin tid =>
      change (beginExec s tid).2.tasks t = some .cancelled at hafter
      cases hq : s.queue with
      | nil =>
          rw [begin_nil_eq hq] at hafter
          exact absurd hafter hnot
      | cons t' rest =>
          by_cases ht' : t' = tid
          · subst t'
            by_cases hc : ObserveCancel s tid = true
            · rw [begin_cancelled_eq hq rfl hc] at hafter
              by_cases htu : t = tid
              · subst t
                have hmem : tid ∈ s.queue := by rw [hq]; simp
                exact (h.t1.queued_iff tid).mp hmem
              · simp [setTask, htu] at hafter
                exact absurd hafter hnot
            · have hcf : ObserveCancel s tid = false := by
                cases hobs : ObserveCancel s tid <;> simp_all
              rw [begin_running_eq hq rfl hcf] at hafter
              by_cases htu : t = tid
              · subst t
                simp [setTask] at hafter
              · simp [setTask, htu] at hafter
                exact absurd hafter hnot
          · rw [begin_ne_eq hq ht'] at hafter
            exact absurd hafter hnot
  | finishOk tid =>
      change (finishOkExec s tid).2.tasks t = some .cancelled at hafter
      by_cases hrun : s.tasks tid = some .running
      · rw [finishOk_running_eq hrun] at hafter
        by_cases htu : t = tid
        · subst t
          simp [setTask] at hafter
        · simp [setTask, htu] at hafter
          exact absurd hafter hnot
      · rw [finishOk_not_running_eq hrun] at hafter
        exact absurd hafter hnot
  | finishFail tid =>
      change (finishFailExec s tid).2.tasks t = some .cancelled at hafter
      by_cases hrun : s.tasks tid = some .running
      · rw [finishFail_running_eq hrun] at hafter
        by_cases htu : t = tid
        · subst t
          simp [setTask] at hafter
        · simp [setTask, htu] at hafter
          exact absurd hafter hnot
      · rw [finishFail_not_running_eq hrun] at hafter
        exact absurd hafter hnot
  | requestCancel tid =>
      change (requestCancelExec s tid).2.tasks t = some .cancelled at hafter
      unfold requestCancelExec at hafter
      cases hst : s.tasks tid with
      | none =>
          simp [hst] at hafter
          exact absurd hafter hnot
      | some st' =>
          by_cases ht' : terminal st' = true
          · simp [hst, ht'] at hafter
            exact absurd hafter hnot
          · simp [hst, ht', addCancel] at hafter
            exact absurd hafter hnot
  | stop =>
      change (stopExec s).2.tasks t = some .cancelled at hafter
      by_cases hp : s.pool = .running
      · let s' : State := { s with
          pool := (if anyRunning s then .stopping else .stopped)
          queue := []
          tasks := fun u => if u ∈ s.queue then some .cancelled else s.tasks u
          rootCancel := true }
        have hs : stopExec s = (.ok (), s') := by simp [stopExec, hp, s']
        rw [hs] at hafter
        by_cases hmem : t ∈ s.queue
        · exact (h.t1.queued_iff t).mp hmem
        · simp [s', hmem] at hafter
          exact absurd hafter hnot
      · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
        rw [hs] at hafter
        exact absurd hafter hnot
  | join =>
      change (joinExec s).2.tasks t = some .cancelled at hafter
      by_cases hc : s.pool ≠ .running ∧ anyRunning s = false
      · have hs : joinExec s = (.ok (), { s with pool := .stopped }) := by
          simp [joinExec, hc]
        rw [hs] at hafter
        exact absurd hafter hnot
      · have hs : joinExec s = (.ok (), s) := by simp [joinExec, hc]
        rw [hs] at hafter
        exact absurd hafter hnot
  | scopeAdd scope tid =>
      change (scopeAddExec s scope tid).2.tasks t = some .cancelled at hafter
      unfold scopeAddExec at hafter
      cases hst : s.tasks tid with
      | none =>
          simp [hst] at hafter
          exact absurd hafter hnot
      | some st' =>
          by_cases hm : tid ∈ s.scopes scope
          · simp [hst, hm] at hafter
            exact absurd hafter hnot
          · simp [hst, hm] at hafter
            exact absurd hafter hnot
  | scopeClose scope =>
      change (scopeCloseExec s scope).2.tasks t = some .cancelled at hafter
      unfold scopeCloseExec at hafter
      exact absurd hafter hnot
  | dropHandle tid =>
      change (dropHandleExec s tid).2.tasks t = some .cancelled at hafter
      exact absurd hafter hnot

/-- `Succeeded` 只能来自先前的 `Running`（且动作是 `FinishOk`）。 -/
theorem t3_succeeded_only_from_running {s : State} (h : Inv s) (a : Act) {t : Nat}
    (hnot : s.tasks t ≠ some .succeeded)
    (hafter : (exec s a).2.tasks t = some .succeeded) :
    s.tasks t = some .running := by
  cases a with
  | submit tid =>
      change (submitExec s tid).2.tasks t = some .succeeded at hafter
      by_cases hp : s.pool = .running
      · cases htid : s.tasks tid with
        | some st' =>
            rw [submit_dup_eq hp htid] at hafter
            exact absurd hafter hnot
        | none =>
            by_cases hfull : s.cap ≤ s.queue.length
            · rw [submit_full_eq hp htid hfull] at hafter
              exact absurd hafter hnot
            · rw [submit_ok_eq hp htid hfull] at hafter
              by_cases htu : t = tid
              · subst t
                simp at hafter
              · simp [htu] at hafter
                exact absurd hafter hnot
      · rw [submit_stopped_eq hp] at hafter
        exact absurd hafter hnot
  | begin tid =>
      change (beginExec s tid).2.tasks t = some .succeeded at hafter
      cases hq : s.queue with
      | nil =>
          rw [begin_nil_eq hq] at hafter
          exact absurd hafter hnot
      | cons t' rest =>
          by_cases ht' : t' = tid
          · subst t'
            by_cases hc : ObserveCancel s tid = true
            · rw [begin_cancelled_eq hq rfl hc] at hafter
              by_cases htu : t = tid
              · subst t
                simp [setTask] at hafter
              · simp [setTask, htu] at hafter
                exact absurd hafter hnot
            · have hcf : ObserveCancel s tid = false := by
                cases hobs : ObserveCancel s tid <;> simp_all
              rw [begin_running_eq hq rfl hcf] at hafter
              by_cases htu : t = tid
              · subst t
                simp [setTask] at hafter
              · simp [setTask, htu] at hafter
                exact absurd hafter hnot
          · rw [begin_ne_eq hq ht'] at hafter
            exact absurd hafter hnot
  | finishOk tid =>
      change (finishOkExec s tid).2.tasks t = some .succeeded at hafter
      by_cases hrun : s.tasks tid = some .running
      · rw [finishOk_running_eq hrun] at hafter
        by_cases htu : t = tid
        · subst t
          exact hrun
        · simp [setTask, htu] at hafter
          exact absurd hafter hnot
      · rw [finishOk_not_running_eq hrun] at hafter
        exact absurd hafter hnot
  | finishFail tid =>
      change (finishFailExec s tid).2.tasks t = some .succeeded at hafter
      by_cases hrun : s.tasks tid = some .running
      · rw [finishFail_running_eq hrun] at hafter
        by_cases htu : t = tid
        · subst t
          simp [setTask] at hafter
        · simp [setTask, htu] at hafter
          exact absurd hafter hnot
      · rw [finishFail_not_running_eq hrun] at hafter
        exact absurd hafter hnot
  | requestCancel tid =>
      change (requestCancelExec s tid).2.tasks t = some .succeeded at hafter
      unfold requestCancelExec at hafter
      cases hst : s.tasks tid with
      | none =>
          simp [hst] at hafter
          exact absurd hafter hnot
      | some st' =>
          by_cases ht' : terminal st' = true
          · simp [hst, ht'] at hafter
            exact absurd hafter hnot
          · simp [hst, ht', addCancel] at hafter
            exact absurd hafter hnot
  | stop =>
      change (stopExec s).2.tasks t = some .succeeded at hafter
      by_cases hp : s.pool = .running
      · let s' : State := { s with
          pool := (if anyRunning s then .stopping else .stopped)
          queue := []
          tasks := fun u => if u ∈ s.queue then some .cancelled else s.tasks u
          rootCancel := true }
        have hs : stopExec s = (.ok (), s') := by simp [stopExec, hp, s']
        rw [hs] at hafter
        by_cases hmem : t ∈ s.queue
        · simp [s', hmem] at hafter
        · simp [s', hmem] at hafter
          exact absurd hafter hnot
      · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
        rw [hs] at hafter
        exact absurd hafter hnot
  | join =>
      change (joinExec s).2.tasks t = some .succeeded at hafter
      by_cases hc : s.pool ≠ .running ∧ anyRunning s = false
      · have hs : joinExec s = (.ok (), { s with pool := .stopped }) := by
          simp [joinExec, hc]
        rw [hs] at hafter
        exact absurd hafter hnot
      · have hs : joinExec s = (.ok (), s) := by simp [joinExec, hc]
        rw [hs] at hafter
        exact absurd hafter hnot
  | scopeAdd scope tid =>
      change (scopeAddExec s scope tid).2.tasks t = some .succeeded at hafter
      unfold scopeAddExec at hafter
      cases hst : s.tasks tid with
      | none =>
          simp [hst] at hafter
          exact absurd hafter hnot
      | some st' =>
          by_cases hm : tid ∈ s.scopes scope
          · simp [hst, hm] at hafter
            exact absurd hafter hnot
          · simp [hst, hm] at hafter
            exact absurd hafter hnot
  | scopeClose scope =>
      change (scopeCloseExec s scope).2.tasks t = some .succeeded at hafter
      unfold scopeCloseExec at hafter
      exact absurd hafter hnot
  | dropHandle tid =>
      change (dropHandleExec s tid).2.tasks t = some .succeeded at hafter
      exact absurd hafter hnot

/-- `Failed` 只能来自先前的 `Running`（且动作是 `FinishFail`）。 -/
theorem t3_failed_only_from_running {s : State} (h : Inv s) (a : Act) {t : Nat}
    (hnot : s.tasks t ≠ some .failed)
    (hafter : (exec s a).2.tasks t = some .failed) :
    s.tasks t = some .running := by
  cases a with
  | submit tid =>
      change (submitExec s tid).2.tasks t = some .failed at hafter
      by_cases hp : s.pool = .running
      · cases htid : s.tasks tid with
        | some st' =>
            rw [submit_dup_eq hp htid] at hafter
            exact absurd hafter hnot
        | none =>
            by_cases hfull : s.cap ≤ s.queue.length
            · rw [submit_full_eq hp htid hfull] at hafter
              exact absurd hafter hnot
            · rw [submit_ok_eq hp htid hfull] at hafter
              by_cases htu : t = tid
              · subst t
                simp at hafter
              · simp [htu] at hafter
                exact absurd hafter hnot
      · rw [submit_stopped_eq hp] at hafter
        exact absurd hafter hnot
  | begin tid =>
      change (beginExec s tid).2.tasks t = some .failed at hafter
      cases hq : s.queue with
      | nil =>
          rw [begin_nil_eq hq] at hafter
          exact absurd hafter hnot
      | cons t' rest =>
          by_cases ht' : t' = tid
          · subst t'
            by_cases hc : ObserveCancel s tid = true
            · rw [begin_cancelled_eq hq rfl hc] at hafter
              by_cases htu : t = tid
              · subst t
                simp [setTask] at hafter
              · simp [setTask, htu] at hafter
                exact absurd hafter hnot
            · have hcf : ObserveCancel s tid = false := by
                cases hobs : ObserveCancel s tid <;> simp_all
              rw [begin_running_eq hq rfl hcf] at hafter
              by_cases htu : t = tid
              · subst t
                simp [setTask] at hafter
              · simp [setTask, htu] at hafter
                exact absurd hafter hnot
          · rw [begin_ne_eq hq ht'] at hafter
            exact absurd hafter hnot
  | finishOk tid =>
      change (finishOkExec s tid).2.tasks t = some .failed at hafter
      by_cases hrun : s.tasks tid = some .running
      · rw [finishOk_running_eq hrun] at hafter
        by_cases htu : t = tid
        · subst t
          simp [setTask] at hafter
        · simp [setTask, htu] at hafter
          exact absurd hafter hnot
      · rw [finishOk_not_running_eq hrun] at hafter
        exact absurd hafter hnot
  | finishFail tid =>
      change (finishFailExec s tid).2.tasks t = some .failed at hafter
      by_cases hrun : s.tasks tid = some .running
      · rw [finishFail_running_eq hrun] at hafter
        by_cases htu : t = tid
        · subst t
          exact hrun
        · simp [setTask, htu] at hafter
          exact absurd hafter hnot
      · rw [finishFail_not_running_eq hrun] at hafter
        exact absurd hafter hnot
  | requestCancel tid =>
      change (requestCancelExec s tid).2.tasks t = some .failed at hafter
      unfold requestCancelExec at hafter
      cases hst : s.tasks tid with
      | none =>
          simp [hst] at hafter
          exact absurd hafter hnot
      | some st' =>
          by_cases ht' : terminal st' = true
          · simp [hst, ht'] at hafter
            exact absurd hafter hnot
          · simp [hst, ht', addCancel] at hafter
            exact absurd hafter hnot
  | stop =>
      change (stopExec s).2.tasks t = some .failed at hafter
      by_cases hp : s.pool = .running
      · let s' : State := { s with
          pool := (if anyRunning s then .stopping else .stopped)
          queue := []
          tasks := fun u => if u ∈ s.queue then some .cancelled else s.tasks u
          rootCancel := true }
        have hs : stopExec s = (.ok (), s') := by simp [stopExec, hp, s']
        rw [hs] at hafter
        by_cases hmem : t ∈ s.queue
        · simp [s', hmem] at hafter
        · simp [s', hmem] at hafter
          exact absurd hafter hnot
      · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
        rw [hs] at hafter
        exact absurd hafter hnot
  | join =>
      change (joinExec s).2.tasks t = some .failed at hafter
      by_cases hc : s.pool ≠ .running ∧ anyRunning s = false
      · have hs : joinExec s = (.ok (), { s with pool := .stopped }) := by
          simp [joinExec, hc]
        rw [hs] at hafter
        exact absurd hafter hnot
      · have hs : joinExec s = (.ok (), s) := by simp [joinExec, hc]
        rw [hs] at hafter
        exact absurd hafter hnot
  | scopeAdd scope tid =>
      change (scopeAddExec s scope tid).2.tasks t = some .failed at hafter
      unfold scopeAddExec at hafter
      cases hst : s.tasks tid with
      | none =>
          simp [hst] at hafter
          exact absurd hafter hnot
      | some st' =>
          by_cases hm : tid ∈ s.scopes scope
          · simp [hst, hm] at hafter
            exact absurd hafter hnot
          · simp [hst, hm] at hafter
            exact absurd hafter hnot
  | scopeClose scope =>
      change (scopeCloseExec s scope).2.tasks t = some .failed at hafter
      unfold scopeCloseExec at hafter
      exact absurd hafter hnot
  | dropHandle tid =>
      change (dropHandleExec s tid).2.tasks t = some .failed at hafter
      exact absurd hafter hnot

/-! ## T4：取消隔离与根取消可见性 -/

/-- `RequestCancel(t)` 只改变 `t` 的 `cancelReq`：其它任务的 `cancelReq`、所有任务状态
与 `rootCancel` 不变。 -/
theorem t4_requestCancel_isolation (s : State) (tid : Nat) :
    (∀ u, u ≠ tid → (requestCancelExec s tid).2.cancelReq u = s.cancelReq u) ∧
    (∀ u, (requestCancelExec s tid).2.tasks u = s.tasks u) ∧
    (requestCancelExec s tid).2.rootCancel = s.rootCancel := by
  refine ⟨?_, ?_, ?_⟩
  · intro u hu
    unfold requestCancelExec
    cases hst : s.tasks tid with
    | none => simp [hst]
    | some st =>
        by_cases ht : terminal st = true
        · simp [hst, ht]
        · simp [hst, ht, addCancel, hu]
  · intro u
    unfold requestCancelExec
    cases hst : s.tasks tid with
    | none => simp [hst]
    | some st =>
        by_cases ht : terminal st = true
        · simp [hst, ht]
        · simp [hst, ht, addCancel]
  · unfold requestCancelExec
    cases hst : s.tasks tid with
    | none => simp [hst]
    | some st =>
        by_cases ht : terminal st = true
        · simp [hst, ht]
        · simp [hst, ht, addCancel]

/-- 非终态任务上的 `RequestCancel(t)` 确实置位 `cancelReq t`。 -/
theorem t4_requestCancel_active {s : State} {tid : Nat} {st : TaskState}
    (h : s.tasks tid = some st) (ht : terminal st = false) :
    (requestCancelExec s tid).2.cancelReq tid = true := by
  rw [requestCancel_active_eq h ht]
  simp [addCancel]

/-- 根取消标记为真时，所有任务都可见取消。 -/
theorem t4_rootCancel_visible {s : State} {t : Nat} (h : s.rootCancel = true) :
    ObserveCancel s t = true := by
  simp [ObserveCancel, h]

/-- `Stop` 之后（任意可达状态）`rootCancel` 为真。 -/
theorem t4_stop_rootCancel {s : State} (h : Inv s) :
    (stopExec s).2.rootCancel = true := by
  by_cases hp : s.pool = .running
  · simp [stopExec, hp]
  · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
    rw [hs]
    exact h.rootCancel_of_not_running hp

/-- `ScopeClose(scope)` 不影响任何非成员任务的 `cancelReq`（也不改任务状态/根取消）。 -/
theorem t4_scopeClose_nonmember {s : State} (scope : Nat) {u : Nat}
    (hu : u ∉ s.scopes scope) :
    (scopeCloseExec s scope).2.cancelReq u = s.cancelReq u := by
  simp [scopeCloseExec, scopeCancelFlag, hu]

theorem t4_scopeClose_tasks (s : State) (scope u : Nat) :
    (scopeCloseExec s scope).2.tasks u = s.tasks u := by
  simp [scopeCloseExec]

theorem t4_scopeClose_rootCancel (s : State) (scope : Nat) :
    (scopeCloseExec s scope).2.rootCancel = s.rootCancel := by
  simp [scopeCloseExec]

/-- `ScopeClose(scope)` 对非终态成员置 `cancelReq`。 -/
theorem t4_scopeClose_member_active {s : State} (scope : Nat) {t : Nat}
    (hmem : t ∈ s.scopes scope) {st : TaskState} (hst : s.tasks t = some st)
    (ht : terminal st = false) :
    (scopeCloseExec s scope).2.cancelReq t = true := by
  simp [scopeCloseExec, scopeCancelFlag, hmem, hst, ht]

/-! ## T5：提交纪律 -/

theorem t5_submit_stopped_identity {s : State} {tid : Nat} (h : s.pool ≠ .running) :
    submitExec s tid = (.err .stopped, s) :=
  submit_stopped_eq h

theorem t5_submit_full_identity {s : State} {tid : Nat}
    (hp : s.pool = .running) (hf : s.tasks tid = none)
    (hfull : s.cap ≤ s.queue.length) :
    submitExec s tid = (.err .full, s) :=
  submit_full_eq hp hf hfull

/-- 已存在/已用过的 id 不能被再次 `Submit`（不覆盖、不重用）。 -/
theorem t5_submit_already_exists_identity {s : State} {tid : Nat} {st : TaskState}
    (hp : s.pool = .running) (h : s.tasks tid = some st) :
    submitExec s tid = (.err .alreadyExists, s) :=
  submit_dup_eq hp h

/-- 成功 `Submit` 的精确效果：入队尾 `Queued`、保存 id 上界、清该 id 的取消标记。 -/
theorem t5_submit_ok_effect {s : State} {tid : Nat}
    (hp : s.pool = .running) (hf : s.tasks tid = none)
    (hroom : ¬ s.cap ≤ s.queue.length) :
    submitExec s tid = (.ok (), { s with
      queue := s.queue ++ [tid]
      tasks := fun u => if u = tid then some .queued else s.tasks u
      cancelReq := fun u => if u = tid then false else s.cancelReq u
      nextId := max s.nextId (tid + 1) }) :=
  submit_ok_eq hp hf hroom

/-- `nextId` 对任意动作单调不减。 -/
theorem t5_nextId_mono (s : State) (a : Act) : s.nextId ≤ (exec s a).2.nextId := by
  cases a with
  | submit tid =>
      change s.nextId ≤ (submitExec s tid).2.nextId
      by_cases hp : s.pool = .running
      · cases htask : s.tasks tid with
        | some st =>
            rw [submit_dup_eq hp htask]
            try exact Nat.le_refl _
        | none =>
            by_cases hfull : s.cap ≤ s.queue.length
            · rw [submit_full_eq hp htask hfull]
              try exact Nat.le_refl _
            · rw [submit_ok_eq hp htask hfull]
              exact Nat.le_max_left _ _
      · rw [submit_stopped_eq hp]
        try exact Nat.le_refl _
  | begin tid =>
      change s.nextId ≤ (beginExec s tid).2.nextId
      cases hq : s.queue with
      | nil =>
          rw [begin_nil_eq hq]
          try exact Nat.le_refl _
      | cons t' rest =>
          by_cases ht' : t' = tid
          · subst t'
            by_cases hc : ObserveCancel s tid = true
            · rw [begin_cancelled_eq hq rfl hc]
              try exact Nat.le_refl _
            · have hcf : ObserveCancel s tid = false := by
                cases hobs : ObserveCancel s tid <;> simp_all
              rw [begin_running_eq hq rfl hcf]
              try exact Nat.le_refl _
          · rw [begin_ne_eq hq ht']
            try exact Nat.le_refl _
  | finishOk tid =>
      change s.nextId ≤ (finishOkExec s tid).2.nextId
      by_cases hrun : s.tasks tid = some .running
      · rw [finishOk_running_eq hrun]
        try exact Nat.le_refl _
      · rw [finishOk_not_running_eq hrun]
        try exact Nat.le_refl _
  | finishFail tid =>
      change s.nextId ≤ (finishFailExec s tid).2.nextId
      by_cases hrun : s.tasks tid = some .running
      · rw [finishFail_running_eq hrun]
        try exact Nat.le_refl _
      · rw [finishFail_not_running_eq hrun]
        try exact Nat.le_refl _
  | requestCancel tid =>
      change s.nextId ≤ (requestCancelExec s tid).2.nextId
      cases hst : s.tasks tid with
      | none =>
          rw [requestCancel_none_eq hst]
          try exact Nat.le_refl _
      | some st =>
          by_cases ht : terminal st = true
          · rw [requestCancel_terminal_eq hst ht]
            try exact Nat.le_refl _
          · rw [requestCancel_active_eq hst (terminal_false_of_not_true ht)]
            try exact Nat.le_refl _
  | stop =>
      change s.nextId ≤ (stopExec s).2.nextId
      by_cases hp : s.pool = .running
      · let s' : State := { s with
          pool := (if anyRunning s then .stopping else .stopped)
          queue := []
          tasks := fun u => if u ∈ s.queue then some .cancelled else s.tasks u
          rootCancel := true }
        have hs : stopExec s = (.ok (), s') := by simp [stopExec, hp, s']
        rw [hs]
        try exact Nat.le_refl _
      · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
        rw [hs]
        try exact Nat.le_refl _
  | join =>
      change s.nextId ≤ (joinExec s).2.nextId
      by_cases hc : s.pool ≠ .running ∧ anyRunning s = false
      · have hs : joinExec s = (.ok (), { s with pool := .stopped }) := by
          simp [joinExec, hc]
        rw [hs]
        try exact Nat.le_refl _
      · have hs : joinExec s = (.ok (), s) := by simp [joinExec, hc]
        rw [hs]
        try exact Nat.le_refl _
  | scopeAdd scope tid =>
      change s.nextId ≤ (scopeAddExec s scope tid).2.nextId
      unfold scopeAddExec
      cases hst : s.tasks tid with
      | none =>
          simp [hst]
      | some st =>
          by_cases hm : tid ∈ s.scopes scope
          · simp [hst, hm]
          · simp [hst, hm]
  | scopeClose scope =>
      change s.nextId ≤ (scopeCloseExec s scope).2.nextId
      unfold scopeCloseExec
      try exact Nat.le_refl _
  | dropHandle tid =>
      change s.nextId ≤ (dropHandleExec s tid).2.nextId
      try exact Nat.le_refl _

/-- 成功 `Submit(tid)` 不会改变任何其它任务的既有状态（不覆盖）。 -/
theorem t5_submit_preserves_other_tasks {s : State} {tid : Nat}
    (hp : s.pool = .running) (hf : s.tasks tid = none)
    (hroom : ¬ s.cap ≤ s.queue.length) {u : Nat} (hu : u ≠ tid) {st : TaskState}
    (h : s.tasks u = some st) :
    (submitExec s tid).2.tasks u = some st := by
  rw [submit_ok_eq hp hf hroom]
  simpa [hu] using h

/-- 成功 `Submit(tid)` 之后新 id 严格小于 `nextId`。 -/
theorem t5_submit_id_lt_nextId {s : State} {tid : Nat}
    (hp : s.pool = .running) (hf : s.tasks tid = none)
    (hroom : ¬ s.cap ≤ s.queue.length) :
    tid < (submitExec s tid).2.nextId := by
  rw [submit_ok_eq hp hf hroom]
  have : tid < max s.nextId (tid + 1) := by omega
  simpa using this

/-! ## T6：scope 纪律 -/

theorem t6_scopeAdd_tasks (s : State) (scope tid u : Nat) :
    (scopeAddExec s scope tid).2.tasks u = s.tasks u := by
  unfold scopeAddExec
  cases hst : s.tasks tid with
  | none => simp [hst]
  | some st =>
      by_cases hm : tid ∈ s.scopes scope
      · simp [hst, hm]
      · simp [hst, hm]

theorem t6_scopeAdd_cancelReq (s : State) (scope tid u : Nat) :
    (scopeAddExec s scope tid).2.cancelReq u = s.cancelReq u := by
  unfold scopeAddExec
  cases hst : s.tasks tid with
  | none => simp [hst]
  | some st =>
      by_cases hm : tid ∈ s.scopes scope
      · simp [hst, hm]
      · simp [hst, hm]

theorem t6_scopeAdd_rootCancel (s : State) (scope tid : Nat) :
    (scopeAddExec s scope tid).2.rootCancel = s.rootCancel := by
  unfold scopeAddExec
  cases hst : s.tasks tid with
  | none => simp [hst]
  | some st =>
      by_cases hm : tid ∈ s.scopes scope
      · simp [hst, hm]
      · simp [hst, hm]

/-- scope 成员加入后属于该 scope。 -/
theorem t6_scopeAdd_member {s : State} (scope : Nat) {tid : Nat}
    (h : s.tasks tid ≠ none) :
    tid ∈ (scopeAddExec s scope tid).2.scopes scope := by
  unfold scopeAddExec
  cases hst : s.tasks tid with
  | none => exact absurd hst h
  | some st =>
      by_cases hm : tid ∈ s.scopes scope
      · simpa [hst, hm] using hm
      · simp [hst, hm]

/-- `ScopeClose(scope)` 不改任何任务状态。 -/
theorem t6_scopeClose_tasks_unchanged (s : State) (scope u : Nat) :
    (scopeCloseExec s scope).2.tasks u = s.tasks u :=
  t4_scopeClose_tasks s scope u

/-- 终态成员不因 `ScopeClose` 改变 `cancelReq`。 -/
theorem t6_scopeClose_terminal_member {s : State} (scope : Nat) {t : Nat}
    (hmem : t ∈ s.scopes scope) {st : TaskState} (hst : s.tasks t = some st)
    (ht : terminal st = true) :
    (scopeCloseExec s scope).2.cancelReq t = s.cancelReq t := by
  simp [scopeCloseExec, scopeCancelFlag, hmem, hst, ht]

/-- `ScopeClose` 之后该 scope 为空。 -/
theorem t6_scopeClose_removes (s : State) (scope : Nat) :
    (scopeCloseExec s scope).2.scopes scope = [] := by
  simp [scopeCloseExec]

/-- `ScopeClose(scope)` 不影响其它 scope 的成员集合。 -/
theorem t6_scopeClose_other_scope (s : State) {scope sc : Nat} (h : sc ≠ scope) :
    (scopeCloseExec s scope).2.scopes sc = s.scopes sc := by
  simp [scopeCloseExec, h]

/-- `ScopeClose(scope)` 是幂等的（第二次不产生任何进一步效果）。 -/
theorem t6_scopeClose_idem_cancelReq (s : State) (scope u : Nat) :
    (scopeCloseExec (scopeCloseExec s scope).2 scope).2.cancelReq u =
      (scopeCloseExec s scope).2.cancelReq u := by
  simp [scopeCloseExec, scopeCancelFlag]

theorem t6_scopeClose_idem_scopes (s : State) (scope u : Nat) :
    (scopeCloseExec (scopeCloseExec s scope).2 scope).2.scopes u =
      (scopeCloseExec s scope).2.scopes u := by
  by_cases hu : u = scope <;> simp [scopeCloseExec, hu]

theorem t6_scopeClose_idem_tasks (s : State) (scope u : Nat) :
    (scopeCloseExec (scopeCloseExec s scope).2 scope).2.tasks u =
      (scopeCloseExec s scope).2.tasks u := by
  simp [scopeCloseExec]

theorem t6_scopeClose_idem_rootCancel (s : State) (scope : Nat) :
    (scopeCloseExec (scopeCloseExec s scope).2 scope).2.rootCancel =
      (scopeCloseExec s scope).2.rootCancel := by
  simp [scopeCloseExec]

theorem t6_scopeClose_idem_queue (s : State) (scope : Nat) :
    (scopeCloseExec (scopeCloseExec s scope).2 scope).2.queue =
      (scopeCloseExec s scope).2.queue := by
  simp [scopeCloseExec]

theorem t6_scopeClose_idem_pool (s : State) (scope : Nat) :
    (scopeCloseExec (scopeCloseExec s scope).2 scope).2.pool =
      (scopeCloseExec s scope).2.pool := by
  simp [scopeCloseExec]

theorem t6_scopeClose_idem_nextId (s : State) (scope : Nat) :
    (scopeCloseExec (scopeCloseExec s scope).2 scope).2.nextId =
      (scopeCloseExec s scope).2.nextId := by
  simp [scopeCloseExec]

/-! ## T7：`Stop` 清队列、结果保留、`Join` 纪律 -/

/-- `Stop` 之后队列恒为空（任意可达状态）。 -/
theorem t7_stop_clears_queue {s : State} (h : Inv s) :
    (stopExec s).2.queue = [] := by
  by_cases hp : s.pool = .running
  · simp [stopExec, hp]
  · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
    rw [hs]
    exact h.queue_empty_of_not_running hp

/-- `Stop` 把原队列中的每个任务置为 `Cancelled`。 -/
theorem t7_stop_cancels_queued {s : State} (h : Inv s) {t : Nat} (hmem : t ∈ s.queue) :
    (stopExec s).2.tasks t = some .cancelled := by
  by_cases hp : s.pool = .running
  · let s' : State := { s with
      pool := (if anyRunning s then .stopping else .stopped)
      queue := []
      tasks := fun u => if u ∈ s.queue then some .cancelled else s.tasks u
      rootCancel := true }
    have hs : stopExec s = (.ok (), s') := by simp [stopExec, hp, s']
    rw [hs]
    simp [s', hmem]
  · have hq0 : s.queue = [] := h.queue_empty_of_not_running hp
    rw [hq0] at hmem
    cases hmem

/-- `Stop` 不改变已处于 `Succeeded/Failed/Cancelled` 的任务结果。 -/
theorem t7_stop_preserves_terminal {s : State} (h : Inv s) {t : Nat} {st : TaskState}
    (htask : s.tasks t = some st) (ht : terminal st = true) :
    (stopExec s).2.tasks t = some st :=
  t2_terminal_absorbed h .stop t st htask ht

/-- `Stop` 从 `Running` 只能转到 `Stopping` 或 `Stopped`。 -/
theorem t7_stop_pool {s : State} (hp : s.pool = .running) :
    (stopExec s).2.pool = .stopping ∨ (stopExec s).2.pool = .stopped := by
  by_cases hr : anyRunning s = true
  · simp [stopExec, hp, hr]
  · have hrf : anyRunning s = false := by cases h : anyRunning s <;> simp_all
    simp [stopExec, hp, hrf]

/-- `Join` 永远不改变任何任务状态。 -/
theorem t7_join_tasks_unchanged (s : State) (u : Nat) :
    (joinExec s).2.tasks u = s.tasks u := by
  by_cases hc : s.pool ≠ .running ∧ anyRunning s = false
  · have hs : joinExec s = (.ok (), { s with pool := .stopped }) := by
      simp [joinExec, hc]
    rw [hs]
    try simp
  · have hs : joinExec s = (.ok (), s) := by simp [joinExec, hc]
    rw [hs]

/-- `Join` 在池非 `Running` 且无 `Running` 任务时把池置为 `Stopped`。 -/
theorem t7_join_stops {s : State} (hnotrun : s.pool ≠ .running)
    (hrun : anyRunning s = false) :
    (joinExec s).2.pool = .stopped := by
  have hc : s.pool ≠ .running ∧ anyRunning s = false := ⟨hnotrun, hrun⟩
  simp [joinExec, hc]

/-- `Join` 在池仍为 `Running` 时是 stutter（真实 C++ 中会阻塞等待，等待不在模型内）。 -/
theorem t7_join_running_noop {s : State} (h : s.pool = .running) :
    (joinExec s).2 = s := by
  have hc : ¬ (s.pool ≠ .running ∧ anyRunning s = false) := by simp [h]
  simp [joinExec, hc]

/-- `Join` 在仍有 `Running` 任务时是 stutter（真实 C++ 中等待其完成）。 -/
theorem t7_join_busy_noop {s : State} (h : anyRunning s = true) :
    (joinExec s).2 = s := by
  have hc : ¬ (s.pool ≠ .running ∧ anyRunning s = false) := by simp [h]
  simp [joinExec, hc]

/-- `DropHandle` 不改变任何状态（C++ 中丢弃观察句柄不影响任务/取消）。 -/
theorem t7_dropHandle_noop (s : State) (tid : Nat) :
    dropHandleExec s tid = (.ok (), s) := rfl

end Tasks
