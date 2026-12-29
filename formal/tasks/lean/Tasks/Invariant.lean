import Tasks.Core

/-!
# 状态不变量与 CSLib `TrInv`/`MTrInv` 提升

`Inv s` 是抽象执行器状态的安全不变量：

* `T1`：队列 `Nodup`、长度不超过容量、任务处于 `Queued` 当且仅当它在队列中一次；
* `bound`：所有已存在任务 id 都小于 `nextId`（使 `anyRunning` 对 `[0,nextId)` 的扫描
  覆盖全部任务，且 `nextId` 只增不复用有意义）；
* `rootCancel_of_not_running`：池非 `Running` 时根取消标记必为真；
* `queue_empty_of_not_running`：池非 `Running` 时队列必为空。

`Inv` 对每个动作保持（本文件），再由 CSLib `Cslib.LTS.mtrInv_of_trInv` 提升为任意
有限执行的 `MTrInv`，即 `run_inv` / `reachable_inv`。T2–T7 的迁移级结论在 `Safety.lean`。
-/

namespace Tasks

/-- T1：状态合法（队列有界且无重复；`Queued` 当且仅当在队列中）。 -/
structure T1 (s : State) : Prop where
  nodup : s.queue.Nodup
  bounded : s.queue.length ≤ s.cap
  queued_iff : ∀ t, t ∈ s.queue ↔ s.tasks t = some .queued

/-- 可达状态安全不变量。 -/
structure Inv (s : State) : Prop where
  t1 : T1 s
  bound : ∀ t st, s.tasks t = some st → t < s.nextId
  rootCancel_of_not_running : s.pool ≠ .running → s.rootCancel = true
  queue_empty_of_not_running : s.pool ≠ .running → s.queue = []

/-- `¬ terminal st = true` 推出 `terminal st = false`（Bool 二值）。 -/
theorem terminal_false_of_not_true {st : TaskState} (h : ¬ terminal st = true) :
    terminal st = false := by
  cases hb : terminal st <;> simp_all

/-! ## 单动作结果等式 -/

theorem submit_ok_eq {s : State} {tid : Nat} (hp : s.pool = .running)
    (hf : s.tasks tid = none) (hr : ¬ s.cap ≤ s.queue.length) :
    submitExec s tid = (.ok (), { s with
      queue := s.queue ++ [tid]
      tasks := fun u => if u = tid then some .queued else s.tasks u
      cancelReq := fun u => if u = tid then false else s.cancelReq u
      nextId := max s.nextId (tid + 1) }) := by
  simp [submitExec, setTask, hp, hf, hr]

theorem submit_stopped_eq {s : State} {tid : Nat} (hp : s.pool ≠ .running) :
    submitExec s tid = (.err .stopped, s) := by
  simp [submitExec, hp]

theorem submit_dup_eq {s : State} {tid : Nat} {st : TaskState}
    (hp : s.pool = .running) (ht : s.tasks tid = some st) :
    submitExec s tid = (.err .alreadyExists, s) := by
  simp [submitExec, hp, ht]

theorem submit_full_eq {s : State} {tid : Nat}
    (hp : s.pool = .running) (hf : s.tasks tid = none)
    (hfull : s.cap ≤ s.queue.length) :
    submitExec s tid = (.err .full, s) := by
  simp [submitExec, hp, hf, hfull]

theorem begin_nil_eq {s : State} {tid : Nat} (hq : s.queue = []) :
    beginExec s tid = (.err .notQueued, s) := by
  simp [beginExec, hq]

theorem begin_ne_eq {s : State} {tid t : Nat} {rest : List Nat}
    (hq : s.queue = t :: rest) (hne : t ≠ tid) :
    beginExec s tid = (.err .notQueued, s) := by
  simp [beginExec, hq, hne]

theorem begin_cancelled_eq {s : State} {tid t : Nat} {rest : List Nat}
    (hq : s.queue = t :: rest) (ht : t = tid)
    (hc : ObserveCancel s tid = true) :
    beginExec s tid = (.ok (), setTask { s with queue := rest } tid .cancelled) := by
  subst t
  simp [beginExec, setTask, hq, hc]

theorem begin_running_eq {s : State} {tid t : Nat} {rest : List Nat}
    (hq : s.queue = t :: rest) (ht : t = tid)
    (hc : ObserveCancel s tid = false) :
    beginExec s tid = (.ok (), setTask { s with queue := rest } tid .running) := by
  subst t
  simp [beginExec, setTask, hq, hc]

theorem finishOk_running_eq {s : State} {tid : Nat}
    (h : s.tasks tid = some .running) :
    finishOkExec s tid = (.ok (), setTask s tid .succeeded) := by
  simp [finishOkExec, setTask, h]

theorem finishOk_not_running_eq {s : State} {tid : Nat}
    (h : s.tasks tid ≠ some .running) :
    finishOkExec s tid = (.err .notRunning, s) := by
  unfold finishOkExec
  cases hst : s.tasks tid with
  | none => rfl
  | some st =>
      cases st with
      | running => exact absurd hst h
      | queued => rfl
      | succeeded => rfl
      | failed => rfl
      | cancelled => rfl

theorem finishFail_running_eq {s : State} {tid : Nat}
    (h : s.tasks tid = some .running) :
    finishFailExec s tid = (.ok (), setTask s tid .failed) := by
  simp [finishFailExec, setTask, h]

theorem finishFail_not_running_eq {s : State} {tid : Nat}
    (h : s.tasks tid ≠ some .running) :
    finishFailExec s tid = (.err .notRunning, s) := by
  unfold finishFailExec
  cases hst : s.tasks tid with
  | none => rfl
  | some st =>
      cases st with
      | running => exact absurd hst h
      | queued => rfl
      | succeeded => rfl
      | failed => rfl
      | cancelled => rfl

theorem requestCancel_terminal_eq {s : State} {tid : Nat} {st : TaskState}
    (h : s.tasks tid = some st) (ht : terminal st = true) :
    requestCancelExec s tid = (.ok (), s) := by
  simp [requestCancelExec, h, ht]

theorem requestCancel_active_eq {s : State} {tid : Nat} {st : TaskState}
    (h : s.tasks tid = some st) (ht : terminal st = false) :
    requestCancelExec s tid = (.ok (), addCancel s tid) := by
  simp [requestCancelExec, addCancel, h, ht]

theorem requestCancel_none_eq {s : State} {tid : Nat}
    (h : s.tasks tid = none) :
    requestCancelExec s tid = (.ok (), s) := by
  simp [requestCancelExec, h]

/-! ## 初始状态满足 `Inv` -/

theorem init_inv (cap : Nat) : Inv (State.init cap) where
  t1 := by
    refine ⟨by simp [State.init], by simp [State.init], ?_⟩
    intro t
    simp [State.init]
  bound := by
    intro t st h
    simp [State.init] at h
  rootCancel_of_not_running := by
    intro h
    simp [State.init] at h
  queue_empty_of_not_running := by
    intro h
    simp [State.init] at h

/-! ## 逐动作保持 -/

/-- 只改动 `cancelReq` / `scopes` 等 `Inv` 不观察的字段时，`Inv` 的机械提升。 -/
theorem Inv.of_controls_equal {s t : State} (h : Inv s)
    (hpool : t.pool = s.pool) (hqueue : t.queue = s.queue) (hcap : t.cap = s.cap)
    (htasks : t.tasks = s.tasks) (hnext : t.nextId = s.nextId)
    (hroot : t.rootCancel = s.rootCancel) : Inv t := by
  have ht1 : T1 t := by
    refine ⟨?_, ?_, ?_⟩
    · rw [hqueue]; exact h.t1.nodup
    · rw [hqueue, hcap]; exact h.t1.bounded
    · intro u; rw [hqueue, htasks]; exact h.t1.queued_iff u
  refine ⟨ht1, ?_, ?_, ?_⟩
  · intro u st hu
    rw [htasks] at hu
    rw [hnext]
    exact h.bound u st hu
  · intro hnr
    rw [hpool] at hnr
    rw [hroot]
    exact h.rootCancel_of_not_running hnr
  · intro hnr
    rw [hpool] at hnr
    rw [hqueue]
    exact h.queue_empty_of_not_running hnr

theorem inv_requestCancel {s : State} (h : Inv s) (tid : Nat) :
    Inv (requestCancelExec s tid).2 := by
  unfold requestCancelExec
  cases hst : s.tasks tid with
  | none =>
      simp [hst]
      exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl
  | some st =>
      by_cases ht : terminal st = true
      · simp [hst, ht]
        exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl
      · simp [hst, ht]
        exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl

theorem inv_scopeAdd {s : State} (h : Inv s) (scope tid : Nat) :
    Inv (scopeAddExec s scope tid).2 := by
  unfold scopeAddExec
  cases hst : s.tasks tid with
  | none =>
      simp [hst]
      exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl
  | some st =>
      by_cases hm : tid ∈ s.scopes scope
      · simp [hst, hm]
        exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl
      · simp [hst, hm]
        exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl

theorem inv_scopeClose {s : State} (h : Inv s) (scope : Nat) :
    Inv (scopeCloseExec s scope).2 := by
  unfold scopeCloseExec
  dsimp only
  exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl

theorem inv_dropHandle {s : State} (h : Inv s) (tid : Nat) :
    Inv (dropHandleExec s tid).2 := by
  unfold dropHandleExec
  exact Inv.of_controls_equal h rfl rfl rfl rfl rfl rfl

theorem inv_submit {s : State} (h : Inv s) (tid : Nat) :
    Inv (submitExec s tid).2 := by
  by_cases hp : s.pool = .running
  · cases htask : s.tasks tid with
    | some st =>
        have hs : submitExec s tid = (.err .alreadyExists, s) :=
          submit_dup_eq hp htask
        rw [hs]
        exact h
    | none =>
        by_cases hfull : s.cap ≤ s.queue.length
        · have hs : submitExec s tid = (.err .full, s) :=
            submit_full_eq hp htask hfull
          rw [hs]
          exact h
        · let s' : State := { s with
            queue := s.queue ++ [tid]
            tasks := fun u => if u = tid then some .queued else s.tasks u
            cancelReq := fun u => if u = tid then false else s.cancelReq u
            nextId := max s.nextId (tid + 1) }
          have hs : submitExec s tid = (.ok (), s') :=
            submit_ok_eq hp htask hfull
          rw [hs]
          refine ⟨?_, ?_, ?_, ?_⟩
          · refine ⟨?_, ?_, ?_⟩
            · rw [List.nodup_append]
              refine ⟨h.t1.nodup, by simp, ?_⟩
              intro a ha b hb
              rw [List.mem_singleton] at hb
              subst b
              intro heq
              have hq : s.tasks a = some .queued := (h.t1.queued_iff a).mp ha
              rw [heq, htask] at hq
              cases hq
            · simp only [s', List.length_append, List.length_singleton]
              omega
            · intro u
              by_cases hu : u = tid
              · subst u
                simp [s', List.mem_append]
              · simp [s', List.mem_append, hu, h.t1.queued_iff u]
          · intro u st hu
            by_cases hu' : u = tid
            · subst u
              have hlt : tid < max s.nextId (tid + 1) := by omega
              simpa [s'] using hlt
            · have hu_old : s.tasks u = some st := by simpa [s', hu'] using hu
              have hlt := h.bound u st hu_old
              have hle : s.nextId ≤ max s.nextId (tid + 1) := Nat.le_max_left _ _
              exact Nat.lt_of_lt_of_le hlt hle
          · intro hnr
            exfalso
            exact hnr hp
          · intro hnr
            exfalso
            exact hnr hp
  · have hs : submitExec s tid = (.err .stopped, s) := submit_stopped_eq hp
    rw [hs]
    exact h

theorem inv_begin_aux {s : State} (h : Inv s) {tid : Nat} {rest : List Nat}
    (hq : s.queue = tid :: rest) {stNew : TaskState} (ht : stNew ≠ .queued) :
    Inv (setTask { s with queue := rest } tid stNew) := by
  have hnd : s.queue.Nodup := h.t1.nodup
  rw [hq] at hnd
  obtain ⟨ht_notin, hrest_nd⟩ := List.nodup_cons.mp hnd
  refine ⟨?_, ?_, ?_, ?_⟩
  · refine ⟨hrest_nd, ?_, ?_⟩
    · have hb := h.t1.bounded
      rw [hq] at hb
      simp only [List.length_cons] at hb
      show rest.length ≤ s.cap
      omega
    · intro u
      by_cases hu : u = tid
      · rw [hu]
        constructor
        · intro hm
          exact absurd hm ht_notin
        · intro hsome
          simp [setTask] at hsome
          exact absurd hsome ht
      · have hqiff := h.t1.queued_iff u
        rw [hq] at hqiff
        simp only [List.mem_cons] at hqiff
        simp [hu] at hqiff
        simpa [setTask, hu] using hqiff
  · intro u st hu
    by_cases hu' : u = tid
    · subst u
      have hmem : tid ∈ s.queue := by rw [hq]; simp
      have hqueued : s.tasks tid = some .queued := (h.t1.queued_iff tid).mp hmem
      exact h.bound tid .queued hqueued
    · have hu_old : s.tasks u = some st := by simpa [setTask, hu'] using hu
      exact h.bound u st hu_old
  · intro hnr
    exact h.rootCancel_of_not_running hnr
  · intro hnr
    have hq0 : s.queue = [] := h.queue_empty_of_not_running hnr
    rw [hq] at hq0
    cases hq0

theorem inv_begin {s : State} (h : Inv s) (tid : Nat) :
    Inv (beginExec s tid).2 := by
  cases hq : s.queue with
  | nil =>
      have hs : beginExec s tid = (.err .notQueued, s) := begin_nil_eq hq
      rw [hs]
      exact h
  | cons t rest =>
      by_cases ht : t = tid
      · subst t
        by_cases hc : ObserveCancel s tid = true
        · have hs : beginExec s tid =
              (.ok (), setTask { s with queue := rest } tid .cancelled) :=
            begin_cancelled_eq hq rfl hc
          rw [hs]
          exact inv_begin_aux h hq (by decide)
        · have hcf : ObserveCancel s tid = false := by
            cases hobs : ObserveCancel s tid <;> simp_all
          have hs : beginExec s tid =
              (.ok (), setTask { s with queue := rest } tid .running) :=
            begin_running_eq hq rfl hcf
          rw [hs]
          exact inv_begin_aux h hq (by decide)
      · have hs : beginExec s tid = (.err .notQueued, s) :=
          begin_ne_eq hq ht
        rw [hs]
        exact h

theorem inv_finishOk {s : State} (h : Inv s) (tid : Nat) :
    Inv (finishOkExec s tid).2 := by
  cases htask : s.tasks tid with
  | none =>
      have hs : finishOkExec s tid = (.err .notRunning, s) :=
        finishOk_not_running_eq (by simp [htask])
      rw [hs]
      exact h
  | some st =>
      cases st with
      | running =>
          have hs : finishOkExec s tid = (.ok (), setTask s tid .succeeded) :=
            finishOk_running_eq htask
          rw [hs]
          refine ⟨?_, ?_, h.rootCancel_of_not_running, h.queue_empty_of_not_running⟩
          · refine ⟨h.t1.nodup, h.t1.bounded, ?_⟩
            intro u
            by_cases hu : u = tid
            · subst u
              have hnotmem : tid ∉ s.queue := by
                intro hm
                have hq : s.tasks tid = some .queued := (h.t1.queued_iff tid).mp hm
                rw [htask] at hq
                cases hq
              simp [setTask, hnotmem]
            · simp [setTask, hu, h.t1.queued_iff u]
          · intro u st' hu
            by_cases hu' : u = tid
            · subst u
              exact h.bound tid .running htask
            · have hu_old : s.tasks u = some st' := by simpa [setTask, hu'] using hu
              exact h.bound u st' hu_old
      | queued =>
          have hs : finishOkExec s tid = (.err .notRunning, s) :=
            finishOk_not_running_eq (by simp [htask])
          rw [hs]
          exact h
      | succeeded =>
          have hs : finishOkExec s tid = (.err .notRunning, s) :=
            finishOk_not_running_eq (by simp [htask])
          rw [hs]
          exact h
      | failed =>
          have hs : finishOkExec s tid = (.err .notRunning, s) :=
            finishOk_not_running_eq (by simp [htask])
          rw [hs]
          exact h
      | cancelled =>
          have hs : finishOkExec s tid = (.err .notRunning, s) :=
            finishOk_not_running_eq (by simp [htask])
          rw [hs]
          exact h

theorem inv_finishFail {s : State} (h : Inv s) (tid : Nat) :
    Inv (finishFailExec s tid).2 := by
  cases htask : s.tasks tid with
  | none =>
      have hs : finishFailExec s tid = (.err .notRunning, s) :=
        finishFail_not_running_eq (by simp [htask])
      rw [hs]
      exact h
  | some st =>
      cases st with
      | running =>
          have hs : finishFailExec s tid = (.ok (), setTask s tid .failed) :=
            finishFail_running_eq htask
          rw [hs]
          refine ⟨?_, ?_, h.rootCancel_of_not_running, h.queue_empty_of_not_running⟩
          · refine ⟨h.t1.nodup, h.t1.bounded, ?_⟩
            intro u
            by_cases hu : u = tid
            · subst u
              have hnotmem : tid ∉ s.queue := by
                intro hm
                have hq : s.tasks tid = some .queued := (h.t1.queued_iff tid).mp hm
                rw [htask] at hq
                cases hq
              simp [setTask, hnotmem]
            · simp [setTask, hu, h.t1.queued_iff u]
          · intro u st' hu
            by_cases hu' : u = tid
            · subst u
              exact h.bound tid .running htask
            · have hu_old : s.tasks u = some st' := by simpa [setTask, hu'] using hu
              exact h.bound u st' hu_old
      | queued =>
          have hs : finishFailExec s tid = (.err .notRunning, s) :=
            finishFail_not_running_eq (by simp [htask])
          rw [hs]
          exact h
      | succeeded =>
          have hs : finishFailExec s tid = (.err .notRunning, s) :=
            finishFail_not_running_eq (by simp [htask])
          rw [hs]
          exact h
      | failed =>
          have hs : finishFailExec s tid = (.err .notRunning, s) :=
            finishFail_not_running_eq (by simp [htask])
          rw [hs]
          exact h
      | cancelled =>
          have hs : finishFailExec s tid = (.err .notRunning, s) :=
            finishFail_not_running_eq (by simp [htask])
          rw [hs]
          exact h

theorem inv_stop {s : State} (h : Inv s) : Inv (stopExec s).2 := by
  by_cases hp : s.pool = .running
  · let s' : State := { s with
      pool := (if anyRunning s then .stopping else .stopped)
      queue := []
      tasks := fun u => if u ∈ s.queue then some .cancelled else s.tasks u
      rootCancel := true }
    have hs : stopExec s = (.ok (), s') := by simp [stopExec, hp, s']
    rw [hs]
    refine ⟨?_, ?_, ?_, ?_⟩
    · refine ⟨by simp [s'], by simp [s'], ?_⟩
      intro u
      constructor
      · intro hm
        simp [s'] at hm
      · intro htu
        by_cases hu : u ∈ s.queue
        · simp [s', hu] at htu
        · simp [s', hu] at htu
          have hm : u ∈ s.queue := (h.t1.queued_iff u).mpr htu
          exact absurd hm hu
    · intro u st hu
      by_cases hmem : u ∈ s.queue
      · have hq : s.tasks u = some .queued := (h.t1.queued_iff u).mp hmem
        exact h.bound u .queued hq
      · have hu_old : s.tasks u = some st := by simpa [s', hmem] using hu
        exact h.bound u st hu_old
    · intro _; simp [s']
    · intro _; simp [s']
  · have hs : stopExec s = (.ok (), s) := by simp [stopExec, hp]
    rw [hs]
    exact h

theorem inv_join {s : State} (h : Inv s) : Inv (joinExec s).2 := by
  by_cases hc : s.pool ≠ .running ∧ anyRunning s = false
  · have hs : joinExec s = (.ok (), { s with pool := .stopped }) := by
      simp [joinExec, hc]
    rw [hs]
    refine ⟨?_, ?_, ?_, ?_⟩
    · refine ⟨h.t1.nodup, h.t1.bounded, h.t1.queued_iff⟩
    · intro u st hu
      exact h.bound u st hu
    · intro _
      exact h.rootCancel_of_not_running hc.1
    · intro _
      exact h.queue_empty_of_not_running hc.1
  · have hs : joinExec s = (.ok (), s) := by
      simp [joinExec, hc]
    rw [hs]
    exact h

/-- 单步保持。 -/
theorem inv_step {s : State} (h : Inv s) (a : Act) : Inv (step s a) := by
  cases a with
  | submit tid => exact inv_submit h tid
  | begin tid => exact inv_begin h tid
  | finishOk tid => exact inv_finishOk h tid
  | finishFail tid => exact inv_finishFail h tid
  | requestCancel tid => exact inv_requestCancel h tid
  | stop => exact inv_stop h
  | join => exact inv_join h
  | scopeAdd scope tid => exact inv_scopeAdd h scope tid
  | scopeClose scope => exact inv_scopeClose h scope
  | dropHandle tid => exact inv_dropHandle h tid

/-! ## CSLib `TrInv` / `MTrInv` 与任意有限执行 -/

theorem trInv : lts.TrInv Inv := by
  intro s1 a s2 htr hs
  have hs2 : s2 = step s1 a := htr
  rw [hs2]
  exact inv_step hs a

theorem mtrInv : lts.MTrInv Inv :=
  Cslib.LTS.mtrInv_of_trInv trInv

theorem execution_inv {s t : State} {acts : List Act} (h : lts.MTr s acts t) (hs : Inv s) :
    Inv t :=
  mtrInv s acts t h hs

theorem run_inv (cap : Nat) (acts : List Act) :
    Inv (run (State.init cap) acts) :=
  execution_inv (mtr_run (State.init cap) acts) (init_inv cap)

theorem reachable_inv {cap : Nat} {t : State}
    (h : Reachable (State.init cap) t) : Inv t := by
  obtain ⟨acts, hmtr⟩ := h
  exact execution_inv hmtr (init_inv cap)

end Tasks
