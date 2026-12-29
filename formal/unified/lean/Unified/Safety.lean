import Unified.Preservation

set_option linter.unusedSectionVars false

/-!
# Unified safety consequences (U1–U6)

This file derives the reachable-state invariant for arbitrary finite executions
via CSLib `TrInv`/`MTrInv`, then states the safety consequences: session/resource
accounting, handle invalidation and bounds, ticket/payload bookkeeping, completion
soundness, memory-write gating and ghost update rules, fail-closed bounds and
error identity.
-/

namespace Unified

open Composition
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Reachable-state invariant and CSLib lifting -/

/-- Every public command preserves `Inv`, including all failures/stutters. -/
theorem inv_step (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (c : Cmd P R S J Op) :
    Inv cfg (step cfg commit s c) := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · exact inv_attach cfg commit hi p hg
      · rw [step, exec_attach_error cfg commit s p hg]; dsimp only; exact hi
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · exact inv_detachSession cfg commit hi p g hg
      · rw [step, exec_detachSession_error cfg commit s p g hg]; dsimp only; exact hi
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · exact inv_finishDrain cfg commit hi p g hg
      · rw [step, exec_finishDrain_error cfg commit s p g hg]; dsimp only; exact hi
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · exact inv_register cfg commit hi p g r hg
      · rw [step, exec_register_error cfg commit s p g r hg]; dsimp only; exact hi
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · exact inv_unregister cfg commit hi p g r hg
      · rw [step, exec_unregister_error cfg commit s p g r hg]; dsimp only; exact hi
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · exact inv_bind cfg commit hi slot hg
      · rw [step, exec_bind_error cfg commit s slot hg]; dsimp only; exact hi
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · exact inv_detachHandle cfg commit hi slot g hg
      · rw [step, exec_detachHandle_error cfg commit s slot g hg]; dsimp only; exact hi
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · exact inv_newEpoch cfg commit hi hg
      · rw [step, exec_newEpoch_error cfg commit s hg]; dsimp only; exact hi
  | submit p g h j =>
      by_cases hg : SubmitGuard cfg s p g h j
      · exact inv_submit cfg commit hi p g h j hg
      · rw [step, exec_submit_error cfg commit s p g h j hg]; dsimp only; exact hi
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · exact inv_complete cfg commit hi j ticket payload hg
      · rw [step, exec_complete_error cfg commit s j ticket payload hg]; dsimp only; exact hi
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · exact inv_reclaimDone cfg commit hi p g j hg
      · rw [step, exec_reclaimDone_error cfg commit s p g j hg]; dsimp only; exact hi
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op => exact inv_tryCommit cfg commit hi p g j hg hp
      · rw [step, exec_tryCommit_error cfg commit s p g j hg]; dsimp only; exact hi
  | tryWrite p g h op =>
      by_cases hg : TryWriteGuard cfg s p g h
      · exact inv_tryWrite cfg commit hi p g h op hg
      · rw [step, exec_tryWrite_error cfg commit s p g h op hg]; dsimp only; exact hi

/-- One-step relation preserves `Inv` (CSLib `TrInv`). -/
theorem trInv (cfg : Config) (commit : Op → Sigma → Sigma) :
    (lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg commit).TrInv
      (Inv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg) := by
  intro s1 c s2 htr hs
  have hs2 : s2 = step cfg commit s1 c := htr
  rw [hs2]
  exact inv_step cfg commit hs c

/-- Arbitrary finite executions preserve `Inv` (CSLib `MTrInv`, via
`Cslib.LTS.mtrInv_of_trInv`). -/
theorem mtrInv (cfg : Config) (commit : Op → Sigma → Sigma) :
    (lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg commit).MTrInv
      (Inv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg) :=
  Cslib.LTS.mtrInv_of_trInv (trInv cfg commit)

/-- From any state satisfying `Inv`, any finite `MTr` execution ends in a state
satisfying `Inv`. -/
theorem execution_inv (cfg : Config) (commit : Op → Sigma → Sigma)
    {s t : State P R S J Op Sigma} {cmds : List (Cmd P R S J Op)}
    (h : (lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg commit).MTr
      s cmds t) (hs : Inv cfg s) : Inv cfg t :=
  mtrInv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg commit
    s cmds t h hs

/-- Every finite execution from `State.init` satisfies `Inv`. -/
theorem run_inv (cfg : Config) (commit : Op → Sigma → Sigma)
    (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) (cmds : List (Cmd P R S J Op)) :
    Inv cfg (run cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) cmds) :=
  execution_inv cfg commit (mtr_run cfg commit
    (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      mem jobPlugin h₀) cmds) (init_inv cfg mem jobPlugin h₀)

/-- Every reachable state from `State.init` satisfies `Inv`. -/
theorem reachable_inv (cfg : Config) (commit : Op → Sigma → Sigma)
    {mem : Sigma} {jobPlugin : J → P} {h₀ : Handle S}
    {t : State P R S J Op Sigma}
    (hr : Reachable cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) t) :
    Inv cfg t := by
  rcases hr with ⟨cmds, hmtr⟩
  exact execution_inv cfg commit hmtr (init_inv cfg mem jobPlugin h₀)

/-! ## U1: session / resource safety consequences -/

theorem U1_sessGen_le {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    (p : P) : s.sessGen p ≤ cfg.maxSessGen := hi.session.sessGen_le p

theorem U1_active_zero_or_sessGen {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) : s.active p = 0 ∨ s.active p = s.sessGen p :=
  hi.session.active_accounting p

theorem U1_owner_active {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    {p : P} {r : R} (h : s.owner p r ≠ 0) : s.active p = s.owner p r :=
  hi.session.owner_active p r h

theorem U1_draining_bound {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    {p : P} {g : Nat} (h : g ∈ s.draining p) : 0 < g ∧ g ≤ s.sessGen p :=
  hi.session.draining_bound p g h

theorem U1_dead_bound {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    {p : P} {g : Nat} (h : g ∈ s.dead p) : 0 < g ∧ g ≤ s.sessGen p :=
  hi.session.dead_bound p g h

theorem U1_draining_dead_disjoint {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {p : P} {g : Nat} (h : g ∈ s.draining p) : g ∉ s.dead p :=
  hi.session.draining_dead_disjoint p g h

theorem U1_active_not_draining {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {p : P} (h : s.active p ≠ 0) : s.active p ∉ s.draining p :=
  hi.session.active_not_draining p h

theorem U1_active_not_dead {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {p : P} (h : s.active p ≠ 0) : s.active p ∉ s.dead p :=
  hi.session.active_not_dead p h

theorem U1_lastWriter_current {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {p : P} (h : s.lastWriter p ≠ 0) : s.lastWriter p = s.active p :=
  hi.session.lastWriter_current p h

/-- Under `allowOverlap = false`, a successful attach requires no draining
generations. -/
theorem U1_attach_nonoverlap_draining_empty {cfg : Config}
    {s : State P R S J Op Sigma} {p : P} (hg : AttachGuard cfg s p)
    (hno : cfg.allowOverlap = false) : s.draining p = ∅ := by
  rcases hg.2.2 with h | h
  · rw [hno] at h; exact absurd h (by decide)
  · exact h

/-- DetachSession with a stale, old or zero generation has no effect. -/
theorem detachSession_stale_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat)
    (hg : ¬ DetachSessionGuard s p g) :
    step cfg commit s (.detachSession p g) = s := by
  rw [step, exec_detachSession_error cfg commit s p g hg]

/-- FinishDrain of a non-draining/old generation has no effect. -/
theorem finishDrain_stale_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat)
    (hg : ¬ FinishDrainGuard s p g) :
    step cfg commit s (.finishDrain p g) = s := by
  rw [step, exec_finishDrain_error cfg commit s p g hg]

/-- Register with an inactive/old generation or busy slot has no effect. -/
theorem register_stale_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : ¬ RegisterGuard s p g r) :
    step cfg commit s (.register p g r) = s := by
  rw [step, exec_register_error cfg commit s p g r hg]

/-- Unregister with an inactive/old generation or wrong owner has no effect. -/
theorem unregister_stale_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : ¬ UnregisterGuard s p g r) :
    step cfg commit s (.unregister p g r) = s := by
  rw [step, exec_unregister_error cfg commit s p g r hg]

/-- Submit with an inactive/old generation fails without effect. -/
theorem submit_stale_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (j : J)
    (hg : ¬ SubmitGuard cfg s p g h j) :
    step cfg commit s (.submit p g h j) = s := by
  rw [step, exec_submit_error cfg commit s p g h j hg]

/-- TryWrite of a stale session token fails without effect. -/
theorem tryWrite_stale_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (op : Op)
    (hg : ¬ TryWriteGuard cfg s p g h) :
    step cfg commit s (.tryWrite p g h op) = s := by
  rw [step, exec_tryWrite_error cfg commit s p g h op hg]

/-- TryCommit of a stale session token fails without effect. -/
theorem tryCommit_stale_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hg : ¬ TryCommitGuard s p g j) :
    step cfg commit s (.tryCommit p g j) = s := by
  rw [step, exec_tryCommit_error cfg commit s p g j hg]

/-! ## U2: handle / epoch consequences -/

theorem U2_gen_le {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    (slot : S) : s.gen slot ≤ cfg.maxSlotGen := hi.handle.gen_le slot

theorem U2_epoch_le {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s) :
    s.epoch ≤ cfg.maxEpoch := hi.handle.epoch_le

theorem U2_live_pos {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    {slot : S} (h : s.live slot = true) : 0 < s.gen slot := hi.handle.live_pos slot h

theorem U2_handleLastWrite_valid {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {h : Handle S} (hw : s.handleLastWrite = some h) :
    ValidHandle h s := hi.handle.handleLastWrite_valid h hw

theorem U2_gen_le_of_live {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {slot : S} (h : s.live slot = true) :
    0 < s.gen slot ∧ s.gen slot ≤ cfg.maxSlotGen :=
  ⟨U2_live_pos hi h, U2_gen_le hi slot⟩

/-- Successful Bind strictly increments the slot generation. -/
theorem bind_gen_succ (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {slot : S} (hg : BindGuard cfg s slot) :
    (step cfg commit s (.bind slot)).gen slot = s.gen slot + 1 := by
  rw [step, exec_bind_of_guard cfg commit s slot hg]; simp

/-- Successful NewEpoch strictly increments the epoch. -/
theorem newEpoch_succ (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hg : NewEpochGuard cfg s) :
    (step cfg commit s .newEpoch).epoch = s.epoch + 1 := by
  rw [step, exec_newEpoch_of_guard cfg commit s hg]

/-- A detached slot invalidates every handle on that slot (live is false). -/
theorem detachHandle_invalidates_slot (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {slot : S} {g : Nat}
    (hg : DetachHandleGuard s slot g) {h : Handle S} (hslot : h.slot = slot) :
    ¬ ValidHandle h (step cfg commit s (.detachHandle slot g)) := by
  rw [step, exec_detachHandle_of_guard cfg commit s slot g hg]
  simp [ValidHandle, hslot, Function.update]

/-- Advancing the epoch invalidates every handle issued at the previous epoch. -/
theorem newEpoch_invalidates_old_epoch (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hg : NewEpochGuard cfg s) {h : Handle S}
    (hepoch : h.epoch = s.epoch) :
    ¬ ValidHandle h (step cfg commit s .newEpoch) := by
  rw [step, exec_newEpoch_of_guard cfg commit s hg]
  simp [ValidHandle, hepoch]

/-- Rebinding a detached slot increments its generation, invalidating a handle
that carried the old generation. -/
theorem bind_invalidates_old_gen (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {slot : S} (hg : BindGuard cfg s slot)
    {h : Handle S} (hslot : h.slot = slot) (hgen : h.gen = s.gen slot) :
    ¬ ValidHandle h (step cfg commit s (.bind slot)) := by
  rw [step, exec_bind_of_guard cfg commit s slot hg]
  simp [ValidHandle, hslot, hgen, Function.update]

/-! ## U3: ticket / job ownership consequences -/

theorem U3_ticket_le {cfg : Config} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    (j : J) : s.jobTicket j ≤ cfg.maxTicket := hi.jobs.ticket_le j

theorem U3_ticket_pos_of_ne_idle {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {j : J} (h : s.jobState j ≠ idle) : 0 < s.jobTicket j :=
  hi.jobs.ticket_pos_of_ne_idle j h

theorem U3_idle_iff_ownerGen_zero {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (j : J) : s.jobState j = idle ↔ s.jobOwnerGen j = 0 :=
  hi.jobs.idle_iff_ownerGen_zero j

theorem U3_nonidle_owner_bound {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {j : J} (h : s.jobState j ≠ idle) :
    0 < s.jobOwnerGen j ∧ s.jobOwnerGen j ≤ s.sessGen (s.jobPlugin j) :=
  hi.jobs.nonidle_owner_bound j h

theorem U3_payload_none_of_not_done {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {j : J} (h : s.jobState j ≠ done) : s.jobPayload j = none :=
  hi.jobs.payload_none_of_not_done j h

theorem U3_done_payload_exists {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {j : J} (h : s.jobState j = done) :
    ∃ op : Op, s.jobPayload j = some op :=
  hi.jobs.done_payload_exists j h

/-- Successful Submit issues exactly the next ticket and does not touch any
other job's ticket. -/
theorem submit_ticket_succ (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j : J}
    (hg : SubmitGuard cfg s p g h j) :
    (step cfg commit s (.submit p g h j)).jobTicket j = s.jobTicket j + 1 := by
  rw [step, exec_submit_of_guard cfg commit s p g h j hg]; simp

theorem submit_ticket_other (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j q : J}
    (hg : SubmitGuard cfg s p g h j) (hq : q ≠ j) :
    (step cfg commit s (.submit p g h j)).jobTicket q = s.jobTicket q := by
  rw [step, exec_submit_of_guard cfg commit s p g h j hg]
  simp [Function.update, hq]

/-- Submit captures the caller's handle in the job row. -/
theorem submit_captures_handle (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j : J}
    (hg : SubmitGuard cfg s p g h j) :
    (step cfg commit s (.submit p g h j)).jobHandle j = h ∧
      (step cfg commit s (.submit p g h j)).jobOwnerGen j = g ∧
      (step cfg commit s (.submit p g h j)).jobState j = pending := by
  rw [step, exec_submit_of_guard cfg commit s p g h j hg]
  exact ⟨by simp, by simp, by simp⟩

/-- In the correct model every command except Submit leaves all tickets
unchanged. -/
theorem step_ticket_eq_of_not_submit (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op)
    (hnot : ∀ (p : P) (g : Nat) (h : Handle S) (j : J), c ≠ .submit p g h j) :
    (step cfg commit s c).jobTicket = s.jobTicket := by
  cases c with
  | submit p g h j => exact absurd rfl (hnot p g h j)
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · rw [step, exec_attach_of_guard cfg commit s p hg]
      · rw [step, exec_attach_error cfg commit s p hg]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · rw [step, exec_detachSession_of_guard commit s p g hg]
      · rw [step, exec_detachSession_error cfg commit s p g hg]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · rw [step, exec_finishDrain_of_guard cfg commit s p g hg]
      · rw [step, exec_finishDrain_error cfg commit s p g hg]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · rw [step, exec_register_of_guard cfg commit s p g r hg]
      · rw [step, exec_register_error cfg commit s p g r hg]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · rw [step, exec_unregister_of_guard cfg commit s p g r hg]
      · rw [step, exec_unregister_error cfg commit s p g r hg]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · rw [step, exec_bind_of_guard cfg commit s slot hg]
      · rw [step, exec_bind_error cfg commit s slot hg]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · rw [step, exec_detachHandle_of_guard cfg commit s slot g hg]
      · rw [step, exec_detachHandle_error cfg commit s slot g hg]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · rw [step, exec_newEpoch_of_guard cfg commit s hg]
      · rw [step, exec_newEpoch_error cfg commit s hg]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · rw [step, exec_complete_of_guard cfg commit s j ticket payload hg]
      · rw [step, exec_complete_error cfg commit s j ticket payload hg]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · rw [step, exec_reclaimDone_of_guard cfg commit s p g j hg]
      · rw [step, exec_reclaimDone_error cfg commit s p g j hg]
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op => rw [step, exec_tryCommit_of_guard cfg commit s p g j hg hp]
      · rw [step, exec_tryCommit_error cfg commit s p g j hg]
  | tryWrite p g h op =>
      by_cases hg : TryWriteGuard cfg s p g h
      · rw [step, exec_tryWrite_of_guard cfg commit s p g h op hg]
      · rw [step, exec_tryWrite_error cfg commit s p g h op hg]

/-- No command ever changes a job's captured handle except Submit (which sets it
on an idle job).  In particular ReclaimDone and TryCommit retain it and
TryCommit does not reconstruct it from the current slot tuple. -/
theorem step_jobHandle_eq_of_not_submit (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op)
    (hnot : ∀ (p : P) (g : Nat) (h : Handle S) (j : J), c ≠ .submit p g h j) :
    (step cfg commit s c).jobHandle = s.jobHandle := by
  cases c with
  | submit p g h j => exact absurd rfl (hnot p g h j)
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · rw [step, exec_attach_of_guard cfg commit s p hg]
      · rw [step, exec_attach_error cfg commit s p hg]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · rw [step, exec_detachSession_of_guard commit s p g hg]
      · rw [step, exec_detachSession_error cfg commit s p g hg]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · rw [step, exec_finishDrain_of_guard cfg commit s p g hg]
      · rw [step, exec_finishDrain_error cfg commit s p g hg]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · rw [step, exec_register_of_guard cfg commit s p g r hg]
      · rw [step, exec_register_error cfg commit s p g r hg]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · rw [step, exec_unregister_of_guard cfg commit s p g r hg]
      · rw [step, exec_unregister_error cfg commit s p g r hg]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · rw [step, exec_bind_of_guard cfg commit s slot hg]
      · rw [step, exec_bind_error cfg commit s slot hg]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · rw [step, exec_detachHandle_of_guard cfg commit s slot g hg]
      · rw [step, exec_detachHandle_error cfg commit s slot g hg]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · rw [step, exec_newEpoch_of_guard cfg commit s hg]
      · rw [step, exec_newEpoch_error cfg commit s hg]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · rw [step, exec_complete_of_guard cfg commit s j ticket payload hg]
      · rw [step, exec_complete_error cfg commit s j ticket payload hg]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · rw [step, exec_reclaimDone_of_guard cfg commit s p g j hg]
      · rw [step, exec_reclaimDone_error cfg commit s p g j hg]
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op => rw [step, exec_tryCommit_of_guard cfg commit s p g j hg hp]
      · rw [step, exec_tryCommit_error cfg commit s p g j hg]
  | tryWrite p g h op =>
      by_cases hg : TryWriteGuard cfg s p g h
      · rw [step, exec_tryWrite_of_guard cfg commit s p g h op hg]
      · rw [step, exec_tryWrite_error cfg commit s p g h op hg]

/-- A pending job cannot be reclaimed (or committed): ReclaimDone and
TryCommit both require `done`. -/
theorem reclaimDone_pending_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hpending : s.jobState j = pending) :
    step cfg commit s (.reclaimDone p g j) = s := by
  have hg : ¬ ReclaimGuard s p g j := by
    intro h
    unfold ReclaimGuard at h
    rw [hpending] at h
    exact absurd h.2.1 (by decide)
  rw [step, exec_reclaimDone_error cfg commit s p g j hg]

theorem tryCommit_pending_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hpending : s.jobState j = pending) :
    step cfg commit s (.tryCommit p g j) = s := by
  have hg : ¬ TryCommitGuard s p g j := by
    intro h
    unfold TryCommitGuard at h
    rw [hpending] at h
    exact absurd h.2.2.1 (by decide)
  rw [step, exec_tryCommit_error cfg commit s p g j hg]

/-- ReclaimDone clears exactly the target job's state, owner generation,
payload and completion ghosts; it retains its ticket and captured handle and
leaves every other job unchanged. -/
theorem reclaimDone_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : ReclaimGuard s p g j) :
    let t := step cfg commit s (.reclaimDone p g j)
    t.jobState j = idle ∧ t.jobOwnerGen j = 0 ∧ t.jobPayload j = none ∧
      t.confirmedTicket j = 0 ∧ t.sealedPayload j = none ∧
      t.jobTicket j = s.jobTicket j ∧ t.jobHandle j = s.jobHandle j ∧
      (∀ q, q ≠ j → t.jobState q = s.jobState q ∧
        t.jobOwnerGen q = s.jobOwnerGen q ∧ t.jobPayload q = s.jobPayload q ∧
        t.jobTicket q = s.jobTicket q ∧ t.jobHandle q = s.jobHandle q) := by
  dsimp only
  rw [step, exec_reclaimDone_of_guard cfg commit s p g j hg]
  refine ⟨by simp, by simp, by simp, by simp, by simp, rfl, rfl, ?_⟩
  intro q hq
  simp [Function.update, hq]

/-- Successful TryCommit clears exactly the target job, retains its ticket and
captured handle, and records the captured tuple in the ghosts. -/
theorem tryCommit_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : TryCommitGuard s p g j) {op : Op} (hp : s.jobPayload j = some op) :
    let t := step cfg commit s (.tryCommit p g j)
    t.mem = commit op s.mem ∧
      t.lastCommit = some (p, g, s.jobHandle j) ∧
      t.lastWriter p = g ∧
      t.handleLastWrite = some (s.jobHandle j) ∧
      t.jobState j = idle ∧ t.jobOwnerGen j = 0 ∧ t.jobPayload j = none ∧
      t.confirmedTicket j = 0 ∧ t.sealedPayload j = none ∧
      t.jobTicket j = s.jobTicket j ∧ t.jobHandle j = s.jobHandle j ∧
      (∀ q, q ≠ j → t.jobState q = s.jobState q ∧
        t.jobOwnerGen q = s.jobOwnerGen q ∧ t.jobPayload q = s.jobPayload q) := by
  dsimp only
  rw [step, exec_tryCommit_of_guard cfg commit s p g j hg hp]
  refine ⟨rfl, rfl, by simp, rfl, by simp, by simp, by simp, by simp, by simp,
    rfl, rfl, ?_⟩
  intro q hq
  simp [Function.update, hq]

/-! ## U4: completion soundness and ticket discrimination -/

/-- Under `Inv`, a done job has its confirmed ticket equal to its current
ticket and its payload equal to the sealed payload. -/
theorem U4_completionSound {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) : CompletionSound s := hi.completionSound

theorem U4_done_confirmed {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {j : J} (hd : s.jobState j = done) :
    s.confirmedTicket j = s.jobTicket j :=
  (hi.ghosts.done_ghost j hd).1

theorem U4_done_payload_sealed {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {j : J} (hd : s.jobState j = done) :
    s.jobPayload j = s.sealedPayload j :=
  (hi.ghosts.done_ghost j hd).2

/-- In the correct model, Complete changes the state if and only if the job is
pending and the supplied ticket equals the job's current ticket. -/
theorem complete_changes_iff_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (j : J) (ticket : Nat) (payload : Op) :
    step cfg commit s (.complete j ticket payload) ≠ s ↔ CompleteGuard s j ticket := by
  constructor
  · intro hne
    by_contra hg
    exact hne (by rw [step, exec_complete_error cfg commit s j ticket payload hg])
  · intro hg heq
    have h1 := congrArg (fun st : State P R S J Op Sigma => st.jobState j) heq
    rw [step, exec_complete_of_guard cfg commit s j ticket payload hg] at h1
    simp only [Function.update_self] at h1
    rw [hg.1] at h1
    exact absurd h1 (by decide)

/-- A wrong (stale or zero) ticket makes Complete stutter on every state. -/
theorem complete_wrong_ticket_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (j : J) (ticket : Nat) (payload : Op)
    (hwrong : s.jobTicket j ≠ ticket) :
    step cfg commit s (.complete j ticket payload) = s := by
  have hg : ¬ CompleteGuard s j ticket := by
    intro h; exact hwrong h.2
  rw [step, exec_complete_error cfg commit s j ticket payload hg]

/-- On reachable states (`Inv`), a zero-ticket completion is always rejected and
has no effect. -/
theorem zero_ticket_complete_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (j : J) (payload : Op) :
    step cfg commit s (.complete j 0 payload) = s := by
  have hg : ¬ CompleteGuard s j 0 := by
    intro h
    have hpending : s.jobState j = pending := h.1
    have hpos := hi.jobs.ticket_pos_of_ne_idle j (by rw [hpending]; decide)
    have hzero : s.jobTicket j = 0 := h.2
    omega
  rw [step, exec_complete_error cfg commit s j 0 payload hg]

/-- Once a job is done, any repeated Complete leaves the state (and in
particular the sealed payload) unchanged; the payload is never overwritten. -/
theorem complete_done_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (j : J) (ticket : Nat) (payload : Op)
    (hdone : s.jobState j = done) :
    step cfg commit s (.complete j ticket payload) = s ∧
      (step cfg commit s (.complete j ticket payload)).jobPayload = s.jobPayload := by
  have hg : ¬ CompleteGuard s j ticket := by
    intro h
    unfold CompleteGuard at h
    rw [hdone] at h
    exact absurd h.1 (by decide)
  have hstep : step cfg commit s (.complete j ticket payload) = s := by
    rw [step, exec_complete_error cfg commit s j ticket payload hg]
  exact ⟨hstep, by rw [hstep]⟩

/-- The accepted `pending → done` transition seals exactly the supplied payload
and ticket into the completion ghosts. -/
theorem complete_accepted_seals (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hg : CompleteGuard s j ticket) :
    let t := step cfg commit s (.complete j ticket payload)
    t.jobState j = done ∧ t.jobPayload j = some payload ∧
      t.confirmedTicket j = ticket ∧ t.sealedPayload j = some payload ∧
      t.jobTicket j = s.jobTicket j ∧ t.mem = s.mem := by
  dsimp only
  rw [step, exec_complete_of_guard cfg commit s j ticket payload hg]
  exact ⟨by simp, by simp, by simp, by simp, rfl, rfl⟩

/-! ## U5: commit gate, memory writes and ghost update rules -/

theorem U5_lastCommit_guard {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) {p : P} {g : Nat} {h : Handle S}
    (hw : s.lastCommit = some (p, g, h)) :
    0 < g ∧ s.active p = g ∧ ValidHandle h s :=
  hi.commit.lastCommit_valid p g h hw

/-- Successful `TryCommit` commits exactly the accepted payload; it never takes
an operation from the caller and never reconstructs the captured handle. -/
theorem step_mem_tryCommit_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : TryCommitGuard s p g j) {op : Op} (hp : s.jobPayload j = some op) :
    (step cfg commit s (.tryCommit p g j)).mem = commit op s.mem := by
  rw [step, exec_tryCommit_of_guard cfg commit s p g j hg hp]

/-- Successful `TryWrite` commits the caller operation under the double gate. -/
theorem step_mem_tryWrite_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {op : Op}
    (hg : TryWriteGuard cfg s p g h) :
    (step cfg commit s (.tryWrite p g h op)).mem = commit op s.mem := by
  rw [step, exec_tryWrite_of_guard cfg commit s p g h op hg]

/-- Every command other than TryCommit/TryWrite leaves memory unchanged. -/
theorem step_mem_eq_self_of_not_commit_write (cfg : Config)
    (commit : Op → Sigma → Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op)
    (h1 : ∀ (p : P) (g : Nat) (j : J), c ≠ .tryCommit p g j)
    (h2 : ∀ (p : P) (g : Nat) (h : Handle S) (op : Op), c ≠ .tryWrite p g h op) :
    (step cfg commit s c).mem = s.mem := by
  cases c with
  | tryCommit p g j => exact absurd rfl (h1 p g j)
  | tryWrite p g h op => exact absurd rfl (h2 p g h op)
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · rw [step, exec_attach_of_guard cfg commit s p hg]
      · rw [step, exec_attach_error cfg commit s p hg]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · rw [step, exec_detachSession_of_guard commit s p g hg]
      · rw [step, exec_detachSession_error cfg commit s p g hg]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · rw [step, exec_finishDrain_of_guard cfg commit s p g hg]
      · rw [step, exec_finishDrain_error cfg commit s p g hg]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · rw [step, exec_register_of_guard cfg commit s p g r hg]
      · rw [step, exec_register_error cfg commit s p g r hg]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · rw [step, exec_unregister_of_guard cfg commit s p g r hg]
      · rw [step, exec_unregister_error cfg commit s p g r hg]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · rw [step, exec_bind_of_guard cfg commit s slot hg]
      · rw [step, exec_bind_error cfg commit s slot hg]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · rw [step, exec_detachHandle_of_guard cfg commit s slot g hg]
      · rw [step, exec_detachHandle_error cfg commit s slot g hg]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · rw [step, exec_newEpoch_of_guard cfg commit s hg]
      · rw [step, exec_newEpoch_error cfg commit s hg]
  | submit p g h j =>
      by_cases hg : SubmitGuard cfg s p g h j
      · rw [step, exec_submit_of_guard cfg commit s p g h j hg]
      · rw [step, exec_submit_error cfg commit s p g h j hg]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · rw [step, exec_complete_of_guard cfg commit s j ticket payload hg]
      · rw [step, exec_complete_error cfg commit s j ticket payload hg]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · rw [step, exec_reclaimDone_of_guard cfg commit s p g j hg]
      · rw [step, exec_reclaimDone_error cfg commit s p g j hg]

/-- Only a successful `TryCommit` (using the accepted payload) or a successful
`TryWrite` (using the caller operation) can change memory. -/
theorem only_successful_commit_or_direct_write_changes_mem (cfg : Config)
    (commit : Op → Sigma → Sigma) (s : State P R S J Op Sigma) (c : Cmd P R S J Op)
    (hchange : (step cfg commit s c).mem ≠ s.mem) :
    (∃ p g j op, c = .tryCommit p g j ∧ TryCommitGuard s p g j ∧
        s.jobPayload j = some op) ∨
    (∃ p g h op, c = .tryWrite p g h op ∧ TryWriteGuard cfg s p g h) := by
  cases c with
  | attach p =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.attach p)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | detachSession p g =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.detachSession p g)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | finishDrain p g =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.finishDrain p g)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | register p g r =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.register p g r)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | unregister p g r =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.unregister p g r)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | bind slot =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.bind slot)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | detachHandle slot g =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.detachHandle slot g)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | newEpoch =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s .newEpoch
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | submit p g h j =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.submit p g h j)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | complete j ticket payload =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.complete j ticket payload)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | reclaimDone p g j =>
      exfalso; apply hchange
      exact step_mem_eq_self_of_not_commit_write cfg commit s (.reclaimDone p g j)
        (by intro p g j hc; cases hc) (by intro p g h op hc; cases hc)
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op => exact Or.inl ⟨p, g, j, op, rfl, hg, hp⟩
      · exfalso; apply hchange
        rw [step, exec_tryCommit_error cfg commit s p g j hg]
  | tryWrite p g h op =>
      by_cases hg : TryWriteGuard cfg s p g h
      · exact Or.inr ⟨p, g, h, op, rfl, hg⟩
      · exfalso; apply hchange
        rw [step, exec_tryWrite_error cfg commit s p g h op hg]

theorem attach_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} (hg : AttachGuard cfg s p) :
    (step cfg commit s (.attach p)).lastCommit = none ∧
      (step cfg commit s (.attach p)).lastWriter p = 0 ∧
      (step cfg commit s (.attach p)).handleLastWrite = s.handleLastWrite := by
  simp [step, exec_attach_of_guard cfg commit s p hg]

theorem detachSession_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} (hg : DetachSessionGuard s p g) :
    (step cfg commit s (.detachSession p g)).lastCommit = none ∧
      (step cfg commit s (.detachSession p g)).lastWriter p = 0 ∧
      (step cfg commit s (.detachSession p g)).handleLastWrite = s.handleLastWrite := by
  simp [step, exec_detachSession_of_guard commit s p g hg]

theorem finishDrain_ghost_frame (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} (hg : FinishDrainGuard s p g) :
    (step cfg commit s (.finishDrain p g)).lastCommit = s.lastCommit ∧
      (step cfg commit s (.finishDrain p g)).lastWriter = s.lastWriter ∧
      (step cfg commit s (.finishDrain p g)).handleLastWrite = s.handleLastWrite := by
  simp [step, exec_finishDrain_of_guard cfg commit s p g hg]

theorem register_ghost_frame (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hg : RegisterGuard s p g r) :
    (step cfg commit s (.register p g r)).lastCommit = s.lastCommit ∧
      (step cfg commit s (.register p g r)).lastWriter = s.lastWriter ∧
      (step cfg commit s (.register p g r)).handleLastWrite = s.handleLastWrite := by
  simp [step, exec_register_of_guard cfg commit s p g r hg]

theorem unregister_ghost_frame (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hg : UnregisterGuard s p g r) :
    (step cfg commit s (.unregister p g r)).lastCommit = s.lastCommit ∧
      (step cfg commit s (.unregister p g r)).lastWriter = s.lastWriter ∧
      (step cfg commit s (.unregister p g r)).handleLastWrite = s.handleLastWrite := by
  simp [step, exec_unregister_of_guard cfg commit s p g r hg]

theorem bind_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {slot : S} (hg : BindGuard cfg s slot) :
    (step cfg commit s (.bind slot)).lastCommit = none ∧
      (step cfg commit s (.bind slot)).handleLastWrite = none ∧
      (step cfg commit s (.bind slot)).lastWriter = s.lastWriter := by
  simp [step, exec_bind_of_guard cfg commit s slot hg]

theorem detachHandle_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {slot : S} {g : Nat}
    (hg : DetachHandleGuard s slot g) :
    (step cfg commit s (.detachHandle slot g)).lastCommit = none ∧
      (step cfg commit s (.detachHandle slot g)).handleLastWrite = none ∧
      (step cfg commit s (.detachHandle slot g)).lastWriter = s.lastWriter := by
  simp [step, exec_detachHandle_of_guard cfg commit s slot g hg]

theorem newEpoch_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hg : NewEpochGuard cfg s) :
    (step cfg commit s .newEpoch).lastCommit = none ∧
      (step cfg commit s .newEpoch).handleLastWrite = none ∧
      (step cfg commit s .newEpoch).lastWriter = s.lastWriter := by
  simp [step, exec_newEpoch_of_guard cfg commit s hg]

theorem submit_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j : J}
    (hg : SubmitGuard cfg s p g h j) :
    let t := step cfg commit s (.submit p g h j)
    t.lastCommit = s.lastCommit ∧ t.lastWriter = s.lastWriter ∧
      t.handleLastWrite = s.handleLastWrite ∧
      t.confirmedTicket j = 0 ∧ t.sealedPayload j = none ∧
      t.jobPayload j = none ∧ t.jobState j = pending := by
  simp [step, exec_submit_of_guard cfg commit s p g h j hg]

theorem complete_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hg : CompleteGuard s j ticket) :
    let t := step cfg commit s (.complete j ticket payload)
    t.lastCommit = s.lastCommit ∧ t.lastWriter = s.lastWriter ∧
      t.handleLastWrite = s.handleLastWrite ∧
      t.confirmedTicket j = ticket ∧ t.sealedPayload j = some payload ∧
      t.jobPayload j = some payload ∧ t.jobState j = done := by
  simp [step, exec_complete_of_guard cfg commit s j ticket payload hg]

theorem reclaimDone_ghost_frame (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : ReclaimGuard s p g j) :
    let t := step cfg commit s (.reclaimDone p g j)
    t.lastCommit = s.lastCommit ∧ t.lastWriter = s.lastWriter ∧
      t.handleLastWrite = s.handleLastWrite ∧
      t.confirmedTicket j = 0 ∧ t.sealedPayload j = none := by
  simp [step, exec_reclaimDone_of_guard cfg commit s p g j hg]

theorem tryWrite_ghost_effects (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {op : Op}
    (hg : TryWriteGuard cfg s p g h) :
    let t := step cfg commit s (.tryWrite p g h op)
    t.mem = commit op s.mem ∧ t.lastCommit = some (p, g, h) ∧
      t.lastWriter p = g ∧ t.handleLastWrite = some h := by
  simp [step, exec_tryWrite_of_guard cfg commit s p g h op hg]

/-! ## U6: fail-closed bounds, disabled direct write and error identity -/

/-- If the session-generation counter is at its bound, Attach has no effect. -/
theorem attach_at_bound_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P)
    (hbound : cfg.maxSessGen ≤ s.sessGen p) :
    step cfg commit s (.attach p) = s := by
  have hg : ¬ AttachGuard cfg s p := by
    intro h; have := h.2.1; omega
  rw [step, exec_attach_error cfg commit s p hg]

/-- With an idle session at the generation bound, Attach reports
`counterExhausted` (fail-closed). -/
theorem attach_at_bound_reply_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (hactive : s.active p = 0)
    (hbound : cfg.maxSessGen ≤ s.sessGen p) :
    reply cfg commit s (.attach p) = .Error .counterExhausted := by
  have hlt : ¬ s.sessGen p < cfg.maxSessGen := by omega
  have hg : ¬ AttachGuard cfg s p := by
    intro h; exact hlt h.2.1
  rw [reply, exec_attach_error cfg commit s p hg]
  simp [attachError, hactive, hlt]

/-- If the slot generation is at its bound, Bind has no effect. -/
theorem bind_at_bound_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S)
    (hbound : cfg.maxSlotGen ≤ s.gen slot) :
    step cfg commit s (.bind slot) = s := by
  have hg : ¬ BindGuard cfg s slot := by
    intro h; have := h.2; omega
  rw [step, exec_bind_error cfg commit s slot hg]

theorem bind_at_bound_reply_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S) (hlive : s.live slot = false)
    (hbound : cfg.maxSlotGen ≤ s.gen slot) :
    reply cfg commit s (.bind slot) = .Error .counterExhausted := by
  have hg : ¬ BindGuard cfg s slot := by
    intro h; have := h.2; omega
  rw [reply, exec_bind_error cfg commit s slot hg]
  simp [bindError, hlive]

/-- If the epoch is at its bound, NewEpoch has no effect and reports
`counterExhausted`. -/
theorem newEpoch_at_bound_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (hbound : cfg.maxEpoch ≤ s.epoch) :
    step cfg commit s .newEpoch = s ∧
      reply cfg commit s .newEpoch = .Error .counterExhausted := by
  have hg : ¬ NewEpochGuard cfg s := by
    intro h; unfold NewEpochGuard at h; omega
  constructor
  · rw [step, exec_newEpoch_error cfg commit s hg]
  · rw [reply, exec_newEpoch_error cfg commit s hg]

/-- If the job ticket is at its bound, Submit has no effect. -/
theorem submit_at_bound_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (j : J)
    (hbound : cfg.maxTicket ≤ s.jobTicket j) :
    step cfg commit s (.submit p g h j) = s := by
  have hg : ¬ SubmitGuard cfg s p g h j := by
    intro hg'; have := hg'.2.2.2.2.2; omega
  rw [step, exec_submit_error cfg commit s p g h j hg]

theorem submit_at_bound_reply_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (j : J)
    (hactive : 0 < g ∧ s.active p = g) (hplugin : s.jobPlugin j = p)
    (hidle : s.jobState j = idle) (hvalid : ValidHandle h s)
    (hbound : cfg.maxTicket ≤ s.jobTicket j) :
    reply cfg commit s (.submit p g h j) = .Error .counterExhausted := by
  have hlt : ¬ s.jobTicket j < cfg.maxTicket := by omega
  have hg : ¬ SubmitGuard cfg s p g h j := by
    intro hg'; exact hlt hg'.2.2.2.2.2
  rw [reply, exec_submit_error cfg commit s p g h j hg]
  simp [submitError, hactive, hplugin, hidle, hvalid]

/-- Disabled direct write always fails with `directWriteDisabled` and has no
effect. -/
theorem tryWrite_disabled_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (op : Op)
    (hdis : cfg.enableDirectWrite = false) :
    step cfg commit s (.tryWrite p g h op) = s ∧
      reply cfg commit s (.tryWrite p g h op) = .Error .directWriteDisabled := by
  have hg : ¬ TryWriteGuard cfg s p g h := by
    intro hg'; unfold TryWriteGuard at hg'; rw [hdis] at hg'; exact absurd hg'.1 (by decide)
  constructor
  · rw [step, exec_tryWrite_error cfg commit s p g h op hg]
  · rw [reply, exec_tryWrite_error cfg commit s p g h op hg]
    simp [tryWriteError, hdis]

end Unified
