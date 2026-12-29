import Callbacks.Invariant
import Composition.Safety

set_option linter.unusedSectionVars false

/-!
# Projection refinement to the real imported `Composition` model

`project` erases resources, draining/dead sets, job tickets/payloads and the
diagnostic ghosts, and keeps the session/handle/job/memory/ghost-commit fields.
It maps our `State` to the actual `Composition.State` of the imported
`smcpp-composition-lean` package (no redefinition or copying).

For every command, a step either leaves the projection unchanged (stutter:
failed guards, bounds exhaustion, resource/drain operations, wrong tickets,
duplicate completions) or is exactly one old `Composition.Act` step.  By
induction every finite command list projects to an old action list; hence old
`Composition.Inv` and `CommitSound` hold on the projections of all reachable
states.
-/

namespace Callbacks

open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-- Erase the callbacks-only fields and keep the `Composition.State` projection. -/
def project (s : State P R S J Op Sigma) : Composition.State P S J Sigma where
  active := s.active
  sessGen := s.sessGen
  live := s.live
  gen := s.gen
  epoch := s.epoch
  jobState := s.jobState
  owner := s.jobOwner
  mem := s.mem
  lastCommit := s.lastCommit

@[simp] theorem project_active (s : State P R S J Op Sigma) (p : P) :
    (project s).active p = s.active p := rfl

@[simp] theorem project_sessGen (s : State P R S J Op Sigma) (p : P) :
    (project s).sessGen p = s.sessGen p := rfl

@[simp] theorem project_live (s : State P R S J Op Sigma) (slot : S) :
    (project s).live slot = s.live slot := rfl

@[simp] theorem project_gen (s : State P R S J Op Sigma) (slot : S) :
    (project s).gen slot = s.gen slot := rfl

@[simp] theorem project_epoch (s : State P R S J Op Sigma) :
    (project s).epoch = s.epoch := rfl

@[simp] theorem project_jobState (s : State P R S J Op Sigma) (j : J) :
    (project s).jobState j = s.jobState j := rfl

@[simp] theorem project_jobOwner (s : State P R S J Op Sigma) (j : J) :
    (project s).owner j = s.jobOwner j := rfl

@[simp] theorem project_mem (s : State P R S J Op Sigma) :
    (project s).mem = s.mem := rfl

@[simp] theorem project_lastCommit (s : State P R S J Op Sigma) :
    (project s).lastCommit = s.lastCommit := rfl

theorem project_init (mem : Sigma) :
    project (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) mem) =
      Composition.State.init (P := P) (S := S) (J := J) (Sigma := Sigma) mem := rfl

/-- The handle gate is the same proposition on both sides. -/
theorem validHandle_project {s : State P R S J Op Sigma} {h : Handle S} :
    ValidHandle h s ↔ Composition.ValidHandle h (project s) := by
  simp [ValidHandle, Composition.ValidHandle, project]

/-- The session gate is the same proposition on both sides. -/
theorem sessionActive_project {s : State P R S J Op Sigma} {p : P} {g : Nat} :
    SessionActive s p g ↔ Composition.SessionActive (project s) p g := by
  simp [SessionActive, Composition.SessionActive, project]

/-- The owner-match predicate is the same proposition on both sides. -/
theorem ownerMatches_project {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} :
    OwnerMatches s p g j ↔ Composition.ownerMatches (project s) p g j := by
  simp [OwnerMatches, Composition.ownerMatches, project]
  cases s.jobOwner j with
  | none => simp
  | some x =>
      rcases x with ⟨p', g', h⟩
      simp

/-! ## Single-step simulation -/

/-- Every command step, successful or rejected, either stutters in the old model
or is exactly one old `Composition.step`. -/
theorem step_projection (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) :
    project (step cfg s c) = project s ∨
      ∃ a : Composition.Act P S J Op,
        project (step cfg s c) = Composition.step cfg.commit (project s) a := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · right
        refine ⟨.attach p, ?_⟩
        have hs : step cfg s (.attach p) =
            { s with
                active := Function.update s.active p (s.sessGen p + 1)
                sessGen := Function.update s.sessGen p (s.sessGen p + 1)
                lastCommit := none } := by
          simp only [step, exec_attach_of_guard hg]
        rw [hs]
        simp [Composition.step, Composition.attach, project, hg.1]
      · left
        rw [step, exec_attach_error hg]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · right
        refine ⟨.detachSession p g, ?_⟩
        have hs : step cfg s (.detachSession p g) =
            { s with
                active := Function.update s.active p 0
                owner := Function.update s.owner p
                  (fun r => if s.owner p r = g then 0 else s.owner p r)
                draining := Function.update s.draining p (insert g (s.draining p))
                lastCommit := none } := by
          simp only [step, exec_detachSession_of_guard hg]
        rw [hs]
        have hcomp : Composition.SessionActive (project s) p g :=
          sessionActive_project.mp ⟨hg.1, hg.2⟩
        simp only [Composition.step, Composition.detachSession]
        rw [ite_eq_left hcomp]
        rfl
      · left
        rw [step, exec_detachSession_error hg]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · left
        rw [step, exec_finishDrain_of_guard hg]
        rfl
      · left
        rw [step, exec_finishDrain_error hg]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · left
        rw [step, exec_register_of_guard hg]
        rfl
      · left
        rw [step, exec_register_error hg]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · left
        rw [step, exec_unregister_of_guard hg]
        rfl
      · left
        rw [step, exec_unregister_error hg]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · right
        refine ⟨.bind slot, ?_⟩
        have hs : step cfg s (.bind slot) =
            { s with
                live := Function.update s.live slot true
                gen := Function.update s.gen slot (s.gen slot + 1)
                lastCommit := none } := by
          simp only [step, exec_bind_of_guard hg]
        rw [hs]
        simp [Composition.step, Composition.bind, project, hg.1]
      · left
        rw [step, exec_bind_error hg]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · right
        refine ⟨.detachHandle slot g, ?_⟩
        have hs : step cfg s (.detachHandle slot g) =
            { s with
                live := Function.update s.live slot false
                lastCommit := none } := by
          simp only [step, exec_detachHandle_of_guard hg]
        rw [hs]
        simp [Composition.step, Composition.detachHandle, project, hg]
      · left
        rw [step, exec_detachHandle_error hg]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · right
        refine ⟨.newEpoch, ?_⟩
        have hs : step cfg s .newEpoch =
            { s with epoch := s.epoch + 1, lastCommit := none } := by
          simp only [step, exec_newEpoch_of_guard hg]
        rw [hs]
        simp [Composition.step, Composition.newEpoch, project]
      · left
        rw [step, exec_newEpoch_error hg]
  | submit p g h j =>
      by_cases hg : SubmitGuard cfg s p g h j
      · right
        refine ⟨.submit p g h j, ?_⟩
        have hs : step cfg s (.submit p g h j) =
            { s with
                jobTicket := Function.update s.jobTicket j (s.jobTicket j + 1)
                jobState := Function.update s.jobState j pending
                jobOwner := Function.update s.jobOwner j (some (p, g, h))
                jobPayload := Function.update s.jobPayload j none
                confirmedTicket := Function.update s.confirmedTicket j 0
                sealedPayload := Function.update s.sealedPayload j none } := by
          simp only [step, exec_submit_of_guard hg]
        rw [hs]
        have hcomp : Composition.SessionActive (project s) p g :=
          sessionActive_project.mp ⟨hg.1, hg.2.1⟩
        have hgv : Composition.ValidHandle h (project s) := (validHandle_project).mp hg.2.2.2.1
        have hgr : Composition.SessionActive (project s) p g ∧
            (project s).jobState j = Composition.JobState.idle ∧
            Composition.ValidHandle h (project s) := ⟨hcomp, hg.2.2.1, hgv⟩
        simp only [Composition.step, Composition.submit]
        rw [ite_eq_left hgr]
        rfl
      · left
        rw [step, exec_submit_error hg]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · right
        refine ⟨.complete j, ?_⟩
        have hs : step cfg s (.complete j ticket payload) =
            { s with
                jobState := Function.update s.jobState j done
                jobPayload := Function.update s.jobPayload j (some payload)
                confirmedTicket := Function.update s.confirmedTicket j ticket
                sealedPayload := Function.update s.sealedPayload j (some payload) } := by
          simp only [step, exec_complete_of_guard hg]
        rw [hs]
        simp [Composition.step, Composition.complete, project, hg.1]
      · left
        rw [step, exec_complete_error hg]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · right
        refine ⟨.reclaimDone p g j, ?_⟩
        have hs : step cfg s (.reclaimDone p g j) =
            { s with
                jobState := Function.update s.jobState j idle
                jobOwner := Function.update s.jobOwner j none
                jobPayload := Function.update s.jobPayload j none
                confirmedTicket := Function.update s.confirmedTicket j 0
                sealedPayload := Function.update s.sealedPayload j none } := by
          simp only [step, exec_reclaimDone_of_guard hg]
        rw [hs]
        have hom : Composition.ownerMatches (project s) p g j :=
          (ownerMatches_project).mp hg.2.2
        have hgr : (project s).jobState j = Composition.JobState.done ∧
            Composition.ownerMatches (project s) p g j := ⟨hg.2.1, hom⟩
        simp only [Composition.step, Composition.reclaimDone]
        rw [ite_eq_left hgr]
        rfl
      · left
        rw [step, exec_reclaimDone_error hg]
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        right
        refine ⟨.tryCommit p g j op, ?_⟩
        have hs : step cfg s (.tryCommit p g j) =
            { s with
                mem := cfg.commit op s.mem
                lastCommit := some (p, g, hh)
                jobState := Function.update s.jobState j idle
                jobOwner := Function.update s.jobOwner j none
                jobPayload := Function.update s.jobPayload j none
                confirmedTicket := Function.update s.confirmedTicket j 0
                sealedPayload := Function.update s.sealedPayload j none } := by
          simp only [step, heq]
        have hv : ValidHandle hh s := by
          have hrest := hg.2.2.2
          simpa [ho, hp] using hrest
        have hg0 : 0 < g := hg.1
        have hact : s.active p = g := hg.2.1
        have hd : s.jobState j = done := hg.2.2.1
        have hcomp : Composition.SessionActive (project s) p g :=
          sessionActive_project.mp ⟨hg0, hact⟩
        have hvg : Composition.ValidHandle hh (project s) := (validHandle_project).mp hv
        have hop : (project s).owner j = some (p, g, hh) := by simpa using ho
        have hgr : Composition.SessionActive (project s) p g ∧
            (project s).jobState j = Composition.JobState.done ∧
            True ∧ True ∧ Composition.ValidHandle hh (project s) :=
          ⟨hcomp, hd, trivial, trivial, hvg⟩
        rw [hs]
        simp only [Composition.step, Composition.tryCommit, hop]
        rw [dite_eq_left hgr]
        rfl
      · left
        rw [step, exec_tryCommit_error hg]

/-! ## Finite command lists and CSLib `MTr` -/

/-- Every finite command list has an old abstract action list with the same
projected endpoint. -/
theorem run_projection (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) :
    ∃ acts : List (Composition.Act P S J Op),
      project (run cfg s cmds) = Composition.run cfg.commit (project s) acts := by
  induction cmds generalizing s with
  | nil => exact ⟨[], rfl⟩
  | cons c cs ih =>
      obtain ⟨acts, hacts⟩ := ih (step cfg s c)
      rcases step_projection cfg s c with hst | ⟨a, ha⟩
      · refine ⟨acts, ?_⟩
        have hrun : run cfg s (c :: cs) = run cfg (step cfg s c) cs := rfl
        rw [hrun, hacts, hst]
      · refine ⟨a :: acts, ?_⟩
        have hrun : run cfg s (c :: cs) = run cfg (step cfg s c) cs := rfl
        rw [hrun, hacts, ha]
        rfl

/-- CSLib multi-step simulation: every finite callbacks execution projects to an
old `Composition` multi-step execution with the same endpoint. -/
theorem project_mtr_simulation (cfg : Config Op Sigma) {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)}
    (h : (lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg).MTr
      s cmds t) :
    ∃ acts : List (Composition.Act P S J Op),
      (Composition.lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op)
        cfg.commit).MTr (project s) acts (project t) := by
  have ht : t = run cfg s cmds := mtr_eq_run cfg h
  subst ht
  obtain ⟨acts, hacts⟩ := run_projection cfg s cmds
  refine ⟨acts, ?_⟩
  have hm := Composition.mtr_run (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op)
    cfg.commit (project s) acts
  rw [← hacts] at hm
  exact hm

/-! ## Transfer of the old safety invariant -/

/-- The projection of every finite run from `State.init` satisfies the actual old
`Composition.Inv` (via `Composition.run_inv`). -/
theorem projection_invariant (cfg : Config Op Sigma) (mem : Sigma)
    (cmds : List (Cmd P R S J Op)) :
    Composition.Inv (project (run cfg (State.init mem) cmds)) := by
  obtain ⟨acts, hacts⟩ := run_projection cfg (State.init mem) cmds
  rw [hacts, project_init]
  exact Composition.run_inv (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op)
    cfg.commit mem acts

/-- Projection of any reachable state satisfies the old invariant. -/
theorem project_reachable_inv (cfg : Config Op Sigma) {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) :
    Composition.Inv (project t) := by
  obtain ⟨cmds, rfl⟩ := (reachable_iff_exists_run cfg).mp hr
  exact projection_invariant cfg mem cmds

/-- Old commit soundness on the projection of every reachable state. -/
theorem project_reachable_commitSound (cfg : Config Op Sigma) {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) :
    Composition.CommitSound (project t) :=
  (project_reachable_inv cfg hr).commitSound

/-- Old last-commit guard on the projection of every reachable state. -/
theorem project_reachable_lastCommit_guard (cfg : Config Op Sigma) {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    {p : P} {g : Nat} {h : Composition.Handle S}
    (hw : (project t).lastCommit = some (p, g, h)) :
    Composition.SessionActive (project t) p g ∧
      Composition.ValidHandle h (project t) :=
  (project_reachable_inv cfg hr).lastCommit_valid p g h hw

end Callbacks
