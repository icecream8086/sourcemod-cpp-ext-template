import Unified.Safety
import HotReload.Preservation
import Handles.Preservation
import Callbacks.Invariant

set_option linter.unusedSectionVars false

/-!
# Three-way projection refinement to the real old models

The unified state projects to the actual imported types

* `HotReload.State` (erase handles/epoch, tickets/payloads/callbacks ghosts;
  `lastGen = sessGen`, `jobOwner = jobOwnerGen`, job state mapped);
* `Handles.State` (erase sessions/resources/jobs; keep `live/gen/epoch/mem`
  and map `handleLastWrite` to `Handles.Handle`);
* `Callbacks.State` (erase the static `jobPlugin`, `lastWriter`,
  `handleLastWrite` and `jobHandle` when idle; map the job row to the old
  `jobOwner : Option (P × Nat × Handle S)` field using `jobPlugin/jobOwnerGen/
  jobHandle`; all ghosts correspond directly).

The projections go **from the unified, stricter model to the old models**.
For every command, the projected step either stutters or is one real old step
(`HotReload.step`, `Handles.step`, `Callbacks.step`).  For `Callbacks` this is
proved only when `enableDirectWrite = false` (the old model has no direct-write
command).  By induction every finite unified execution projects to an old
finite execution with the same endpoint; old invariants are transferred both
directly and by invoking the old preservation theorems on the projected runs.
-/

namespace Unified

open Composition
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Helper maps and configurations -/

/-- Map the unified/Composition job state to the old `HotReload.JobState`. -/
def toHotJobState : JobState → HotReload.JobState
  | .idle => .idle
  | .pending => .pending
  | .done => .done

@[simp] theorem toHotJobState_idle : toHotJobState .idle = .idle := rfl
@[simp] theorem toHotJobState_pending : toHotJobState .pending = .pending := rfl
@[simp] theorem toHotJobState_done : toHotJobState .done = .done := rfl

theorem toHotJobState_eq_idle_iff (js : JobState) :
    toHotJobState js = .idle ↔ js = .idle := by cases js <;> simp [toHotJobState]

theorem toHotJobState_ne_idle_iff (js : JobState) :
    toHotJobState js ≠ .idle ↔ js ≠ .idle := by
  cases js <;> simp [toHotJobState]

/-- Convert a unified handle to the old `Handles.Handle` type (same data). -/
def toHandlesHandle (h : Handle S) : Handles.Handle S :=
  { slot := h.slot, gen := h.gen, epoch := h.epoch }

@[simp] theorem toHandlesHandle_slot (h : Handle S) :
    (toHandlesHandle h).slot = h.slot := rfl
@[simp] theorem toHandlesHandle_gen (h : Handle S) :
    (toHandlesHandle h).gen = h.gen := rfl
@[simp] theorem toHandlesHandle_epoch (h : Handle S) :
    (toHandlesHandle h).epoch = h.epoch := rfl

/-- Old `Callbacks.Config` corresponding to a unified config and commit. -/
def toCallbacksConfig (cfg : Config) (commit : Op → Sigma → Sigma) :
    Callbacks.Config Op Sigma where
  allowOverlap := cfg.allowOverlap
  maxSessGen := cfg.maxSessGen
  maxSlotGen := cfg.maxSlotGen
  maxEpoch := cfg.maxEpoch
  maxTicket := cfg.maxTicket
  commit := commit

/-! ## Projections -/

/-- Projection to old `HotReload.State`. -/
def projectHotReload (s : State P R S J Op Sigma) : HotReload.State P R J Sigma where
  mem := s.mem
  active := s.active
  lastGen := s.sessGen
  draining := s.draining
  dead := s.dead
  owner := s.owner
  jobPlugin := s.jobPlugin
  jobOwner := s.jobOwnerGen
  jobState := fun j => toHotJobState (s.jobState j)
  lastWriter := s.lastWriter

/-- Projection to old `Handles.State`. -/
def projectHandles (s : State P R S J Op Sigma) : Handles.State S Sigma where
  live := s.live
  gen := s.gen
  epoch := s.epoch
  mem := s.mem
  lastWrite := s.handleLastWrite.map toHandlesHandle

/-- The Callbacks-visible job owner row: `none` exactly on idle jobs. -/
def cbJobOwner (s : State P R S J Op Sigma) (j : J) :
    Option (P × Nat × Handle S) :=
  if s.jobState j = idle then none
  else some (s.jobPlugin j, s.jobOwnerGen j, s.jobHandle j)

@[simp] theorem cbJobOwner_idle {s : State P R S J Op Sigma} {j : J}
    (h : s.jobState j = idle) : cbJobOwner s j = none := by
  simp [cbJobOwner, h]

@[simp] theorem cbJobOwner_nonidle {s : State P R S J Op Sigma} {j : J}
    (h : s.jobState j ≠ idle) :
    cbJobOwner s j = some (s.jobPlugin j, s.jobOwnerGen j, s.jobHandle j) := by
  simp [cbJobOwner, h]

/-- Projection to old `Callbacks.State` (all fields of the unified state that
Callbacks knows; `lastWriter`/`handleLastWrite` are erased). -/
def projectCallbacks (s : State P R S J Op Sigma) :
    Callbacks.State P R S J Op Sigma where
  active := s.active
  sessGen := s.sessGen
  draining := s.draining
  dead := s.dead
  owner := s.owner
  live := s.live
  gen := s.gen
  epoch := s.epoch
  jobState := s.jobState
  jobOwner := cbJobOwner s
  jobTicket := s.jobTicket
  jobPayload := s.jobPayload
  mem := s.mem
  lastCommit := s.lastCommit
  confirmedTicket := s.confirmedTicket
  sealedPayload := s.sealedPayload

/-! ## Initial-state alignment -/

theorem project_init_hot (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) :
    projectHotReload (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op)
        (Sigma := Sigma) mem jobPlugin h₀) =
      HotReload.State.init mem jobPlugin := by
  rfl

theorem project_init_handles (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) :
    projectHandles (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op)
        (Sigma := Sigma) mem jobPlugin h₀) =
      Handles.State.init (Slot := S) (Sigma := Sigma) mem := by
  rfl

theorem project_init_callbacks (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) :
    projectCallbacks (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op)
        (Sigma := Sigma) mem jobPlugin h₀) =
      Callbacks.State.init (P := P) (R := R) (S := S) (J := J) (Op := Op)
        (Sigma := Sigma) mem := by
  rfl

/-! ## Gate correspondences -/

theorem validHandle_projectCallbacks {s : State P R S J Op Sigma} {h : Handle S} :
    Callbacks.ValidHandle h (projectCallbacks s) ↔ ValidHandle h s := Iff.rfl

theorem valid_handles_project {s : State P R S J Op Sigma} {h : Handle S} :
    Handles.Valid (toHandlesHandle h) (projectHandles s) ↔ ValidHandle h s := Iff.rfl

theorem handles_tryUse_of_valid (commit : Op → Sigma → Sigma)
    (s : Handles.State S Sigma) (h : Handles.Handle S) (op : Op)
    (hv : Handles.Valid h s) :
    Handles.tryUse commit s h op =
      { s with mem := commit op s.mem, lastWrite := some h } := by
  simp [Handles.tryUse, hv]

theorem projectHotReload_jobState_update (s : State P R S J Op Sigma) (j : J)
    (v : JobState) :
    (fun q => toHotJobState (Function.update s.jobState j v q)) =
      Function.update (fun q => toHotJobState (s.jobState q)) j (toHotJobState v) := by
  funext q
  by_cases hq : q = j <;> simp [Function.update, hq]

theorem sessionActive_projectCallbacks {s : State P R S J Op Sigma} {p : P} {g : Nat} :
    Callbacks.SessionActive (projectCallbacks s) p g ↔ SessionActive s p g := Iff.rfl

theorem cbOwnerMatches_iff {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hne : s.jobState j ≠ idle) :
    Callbacks.OwnerMatches (projectCallbacks s) p g j ↔
      s.jobPlugin j = p ∧ s.jobOwnerGen j = g := by
  simp [Callbacks.OwnerMatches, projectCallbacks, cbJobOwner, hne]

theorem submitGuard_to_callbacks (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j : J}
    (hg : SubmitGuard cfg s p g h j) :
    Callbacks.SubmitGuard (toCallbacksConfig cfg commit) (projectCallbacks s) p g h j := by
  rcases hg with ⟨a, b, c, d, e, f⟩
  exact ⟨a, b, d, e, f⟩

theorem reclaimGuard_to_callbacks {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : ReclaimGuard s p g j) :
    Callbacks.ReclaimGuard (projectCallbacks s) p g j := by
  rcases hg with ⟨hpos, hdone, hplug, hown⟩
  refine ⟨hpos, hdone, ?_⟩
  exact (cbOwnerMatches_iff (s := s) (p := p) (g := g) (j := j)
    (by rw [hdone]; decide)).mpr ⟨hplug, hown⟩

theorem tryCommitGuard_to_callbacks {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : TryCommitGuard s p g j) {op : Op} (hp : s.jobPayload j = some op) :
    Callbacks.TryCommitGuard (projectCallbacks s) p g j := by
  rcases hg with ⟨hpos, hact, hdone, hplug, hown, hvalid, hhas⟩
  unfold Callbacks.TryCommitGuard
  have hne : s.jobState j ≠ idle := by rw [hdone]; decide
  have howner : (projectCallbacks s).jobOwner j = some (p, g, s.jobHandle j) := by
    simp [projectCallbacks, cbJobOwner, hne, hplug, hown]
  have hpay : (projectCallbacks s).jobPayload j = some op := by
    simpa [projectCallbacks] using hp
  rw [howner, hpay]
  exact ⟨hpos, hact, hdone, rfl, rfl, validHandle_projectCallbacks.mpr hvalid⟩

/-! ## Single-step simulation: HotReload -/

theorem step_sim_hot (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op) :
    projectHotReload (step cfg commit s c) = projectHotReload s ∨
      ∃ a : HotReload.Act P R J Op,
        projectHotReload (step cfg commit s c) =
          HotReload.step cfg.allowOverlap commit (projectHotReload s) a := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · right
        refine ⟨.attach p, ?_⟩
        rw [step, exec_attach_of_guard cfg commit s p hg]
        dsimp only
        simp [HotReload.step, HotReload.doAttach, projectHotReload, hg.1, hg.2.2]
      · left
        rw [step, exec_attach_error cfg commit s p hg]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · right
        refine ⟨.detach p g, ?_⟩
        rw [step, exec_detachSession_of_guard commit s p g hg]
        dsimp only
        simp [HotReload.step, HotReload.doDetach, projectHotReload,
          (show g ≠ 0 by omega), hg.2]
        rfl
      · left
        rw [step, exec_detachSession_error cfg commit s p g hg]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · right
        refine ⟨.finishDrain p g, ?_⟩
        rw [step, exec_finishDrain_of_guard cfg commit s p g hg]
        dsimp only
        simp [HotReload.step, HotReload.doFinishDrain, projectHotReload,
          (show g ≠ 0 by omega), hg.2]
      · left
        rw [step, exec_finishDrain_error cfg commit s p g hg]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · right
        refine ⟨.register p g r, ?_⟩
        rw [step, exec_register_of_guard cfg commit s p g r hg]
        dsimp only
        simp [HotReload.step, HotReload.doRegister, updateOwner, projectHotReload,
          (show g ≠ 0 by omega), hg.2.1, hg.2.2]
      · left
        rw [step, exec_register_error cfg commit s p g r hg]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · right
        refine ⟨.unregister p g r, ?_⟩
        rw [step, exec_unregister_of_guard cfg commit s p g r hg]
        dsimp only
        simp [HotReload.step, HotReload.doUnregister, updateOwner, projectHotReload,
          (show g ≠ 0 by omega), hg.2.1, hg.2.2]
      · left
        rw [step, exec_unregister_error cfg commit s p g r hg]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · left
        rw [step, exec_bind_of_guard cfg commit s slot hg]
        dsimp only
        simp [projectHotReload]
      · left
        rw [step, exec_bind_error cfg commit s slot hg]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · left
        rw [step, exec_detachHandle_of_guard cfg commit s slot g hg]
        dsimp only
        simp [projectHotReload]
      · left
        rw [step, exec_detachHandle_error cfg commit s slot g hg]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · left
        rw [step, exec_newEpoch_of_guard cfg commit s hg]
        dsimp only
        simp [projectHotReload]
      · left
        rw [step, exec_newEpoch_error cfg commit s hg]
  | submit p g h j =>
      by_cases hg : SubmitGuard cfg s p g h j
      · right
        refine ⟨.submit p g j, ?_⟩
        rw [step, exec_submit_of_guard cfg commit s p g h j hg]
        dsimp only
        simp [HotReload.step, HotReload.doSubmit, projectHotReload,
          projectHotReload_jobState_update,
          (show g ≠ 0 by omega), hg.2.1, hg.2.2.1, hg.2.2.2.1]
      · left
        rw [step, exec_submit_error cfg commit s p g h j hg]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · right
        refine ⟨.complete j, ?_⟩
        rw [step, exec_complete_of_guard cfg commit s j ticket payload hg]
        dsimp only
        simp [HotReload.step, HotReload.doComplete, projectHotReload,
          projectHotReload_jobState_update, hg.1]
      · left
        rw [step, exec_complete_error cfg commit s j ticket payload hg]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · right
        refine ⟨.reclaimDone p g j, ?_⟩
        rw [step, exec_reclaimDone_of_guard cfg commit s p g j hg]
        dsimp only
        simp [HotReload.step, HotReload.doReclaimDone, projectHotReload,
          projectHotReload_jobState_update,
          (show g ≠ 0 by omega), hg.2.2.1, hg.2.2.2, hg.2.1]
      · left
        rw [step, exec_reclaimDone_error cfg commit s p g j hg]
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op =>
            right
            refine ⟨.apply p g j op, ?_⟩
            rw [step, exec_tryCommit_of_guard cfg commit s p g j hg hp]
            dsimp only
            simp [HotReload.step, HotReload.doApply, projectHotReload,
              projectHotReload_jobState_update,
              (show g ≠ 0 by omega), hg.2.1, hg.2.2.1, hg.2.2.2.1, hg.2.2.2.2.1]
      · left
        rw [step, exec_tryCommit_error cfg commit s p g j hg]
  | tryWrite p g h op =>
      by_cases hg : TryWriteGuard cfg s p g h
      · right
        refine ⟨.tryWrite p g op, ?_⟩
        rw [step, exec_tryWrite_of_guard cfg commit s p g h op hg]
        dsimp only
        simp [HotReload.step, HotReload.doTryWrite, projectHotReload,
          (show g ≠ 0 by omega), hg.2.2.1]
      · left
        rw [step, exec_tryWrite_error cfg commit s p g h op hg]

/-! ## Single-step simulation: Handles -/

theorem step_sim_handles (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op) :
    projectHandles (step cfg commit s c) = projectHandles s ∨
      ∃ a : Handles.Act S Op,
        projectHandles (step cfg commit s c) =
          Handles.step commit (projectHandles s) a := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · left
        simp [step, exec_attach_of_guard cfg commit s p hg, projectHandles]
      · left
        simp [step, exec_attach_error cfg commit s p hg, projectHandles]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · left
        simp [step, exec_detachSession_of_guard commit s p g hg, projectHandles]
      · left
        simp [step, exec_detachSession_error cfg commit s p g hg, projectHandles]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · left
        simp [step, exec_finishDrain_of_guard cfg commit s p g hg, projectHandles]
      · left
        simp [step, exec_finishDrain_error cfg commit s p g hg, projectHandles]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · left
        simp [step, exec_register_of_guard cfg commit s p g r hg, projectHandles]
      · left
        simp [step, exec_register_error cfg commit s p g r hg, projectHandles]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · left
        simp [step, exec_unregister_of_guard cfg commit s p g r hg, projectHandles]
      · left
        simp [step, exec_unregister_error cfg commit s p g r hg, projectHandles]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · right
        refine ⟨Handles.Act.bind slot, ?_⟩
        simp [step, exec_bind_of_guard cfg commit s slot hg, Handles.step, Handles.bind,
          projectHandles, hg.1]
      · left
        simp [step, exec_bind_error cfg commit s slot hg, projectHandles]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · right
        refine ⟨Handles.Act.detach slot g, ?_⟩
        simp [step, exec_detachHandle_of_guard cfg commit s slot g hg, Handles.step,
          Handles.detach, projectHandles, hg.1, hg.2.1, (show g ≠ 0 by omega)]
      · left
        simp [step, exec_detachHandle_error cfg commit s slot g hg, projectHandles]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · right
        refine ⟨Handles.Act.newEpoch, ?_⟩
        simp [step, exec_newEpoch_of_guard cfg commit s hg, Handles.step,
          Handles.newEpoch, projectHandles]
      · left
        simp [step, exec_newEpoch_error cfg commit s hg, projectHandles]
  | submit p g h j =>
      by_cases hg : SubmitGuard cfg s p g h j
      · left
        simp [step, exec_submit_of_guard cfg commit s p g h j hg, projectHandles]
      · left
        simp [step, exec_submit_error cfg commit s p g h j hg, projectHandles]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · left
        simp [step, exec_complete_of_guard cfg commit s j ticket payload hg, projectHandles]
      · left
        simp [step, exec_complete_error cfg commit s j ticket payload hg, projectHandles]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · left
        simp [step, exec_reclaimDone_of_guard cfg commit s p g j hg, projectHandles]
      · left
        simp [step, exec_reclaimDone_error cfg commit s p g j hg, projectHandles]
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op =>
            right
            refine ⟨Handles.Act.tryUse (toHandlesHandle (s.jobHandle j)) op, ?_⟩
            have hv : Handles.Valid (toHandlesHandle (s.jobHandle j)) (projectHandles s) :=
              valid_handles_project.mpr hg.2.2.2.2.2.1
            rw [step, exec_tryCommit_of_guard cfg commit s p g j hg hp]
            dsimp only
            simp only [Handles.step]
            rw [handles_tryUse_of_valid commit (projectHandles s) _ op hv]
            simp [projectHandles]
      · left
        simp [step, exec_tryCommit_error cfg commit s p g j hg, projectHandles]
  | tryWrite p g h op =>
      by_cases hg : TryWriteGuard cfg s p g h
      · right
        refine ⟨Handles.Act.tryUse (toHandlesHandle h) op, ?_⟩
        have hv : Handles.Valid (toHandlesHandle h) (projectHandles s) :=
          valid_handles_project.mpr hg.2.2.2
        rw [step, exec_tryWrite_of_guard cfg commit s p g h op hg]
        dsimp only
        simp only [Handles.step]
        rw [handles_tryUse_of_valid commit (projectHandles s) _ op hv]
        simp [projectHandles]
      · left
        simp [step, exec_tryWrite_error cfg commit s p g h op hg, projectHandles]

/-! ## Single-step simulation: Callbacks (only when direct write is disabled) -/

theorem step_sim_callbacks (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op)
    (hdis : cfg.enableDirectWrite = false) :
    projectCallbacks (step cfg commit s c) = projectCallbacks s ∨
      ∃ a : Callbacks.Cmd P R S J Op,
        projectCallbacks (step cfg commit s c) =
          Callbacks.step (toCallbacksConfig cfg commit) (projectCallbacks s) a := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · right
        refine ⟨.attach p, ?_⟩
        rw [step, exec_attach_of_guard cfg commit s p hg]
        dsimp only
        have hg' : Callbacks.AttachGuard (toCallbacksConfig cfg commit) (projectCallbacks s) p := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_attach_of_guard hg']
        simp [projectCallbacks]
        rfl
      · left
        simp [step, exec_attach_error cfg commit s p hg, projectCallbacks]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · right
        refine ⟨.detachSession p g, ?_⟩
        rw [step, exec_detachSession_of_guard commit s p g hg]
        dsimp only
        have hg' : Callbacks.DetachSessionGuard (projectCallbacks s) p g := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_detachSession_of_guard hg']
        simp [projectCallbacks]
        constructor <;> rfl
      · left
        simp [step, exec_detachSession_error cfg commit s p g hg, projectCallbacks]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · right
        refine ⟨.finishDrain p g, ?_⟩
        rw [step, exec_finishDrain_of_guard cfg commit s p g hg]
        dsimp only
        have hg' : Callbacks.FinishDrainGuard (projectCallbacks s) p g := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_finishDrain_of_guard hg']
        simp [projectCallbacks]
        rfl
      · left
        simp [step, exec_finishDrain_error cfg commit s p g hg, projectCallbacks]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · right
        refine ⟨.register p g r, ?_⟩
        rw [step, exec_register_of_guard cfg commit s p g r hg]
        dsimp only
        have hg' : Callbacks.RegisterGuard (projectCallbacks s) p g r := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_register_of_guard hg']
        simp [projectCallbacks, updateOwner]
        constructor
        · simp [Callbacks.updateOwner]
        · rfl
      · left
        simp [step, exec_register_error cfg commit s p g r hg, projectCallbacks]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · right
        refine ⟨.unregister p g r, ?_⟩
        rw [step, exec_unregister_of_guard cfg commit s p g r hg]
        dsimp only
        have hg' : Callbacks.UnregisterGuard (projectCallbacks s) p g r := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_unregister_of_guard hg']
        simp [projectCallbacks, updateOwner]
        constructor
        · simp [Callbacks.updateOwner]
        · rfl
      · left
        simp [step, exec_unregister_error cfg commit s p g r hg, projectCallbacks]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · right
        refine ⟨.bind slot, ?_⟩
        rw [step, exec_bind_of_guard cfg commit s slot hg]
        dsimp only
        have hg' : Callbacks.BindGuard (toCallbacksConfig cfg commit) (projectCallbacks s) slot := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_bind_of_guard hg']
        simp [projectCallbacks]
        rfl
      · left
        simp [step, exec_bind_error cfg commit s slot hg, projectCallbacks]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · right
        refine ⟨.detachHandle slot g, ?_⟩
        rw [step, exec_detachHandle_of_guard cfg commit s slot g hg]
        dsimp only
        have hg' : Callbacks.DetachHandleGuard (projectCallbacks s) slot g := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_detachHandle_of_guard hg']
        simp [projectCallbacks]
        rfl
      · left
        simp [step, exec_detachHandle_error cfg commit s slot g hg, projectCallbacks]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · right
        refine ⟨.newEpoch, ?_⟩
        rw [step, exec_newEpoch_of_guard cfg commit s hg]
        dsimp only
        have hg' : Callbacks.NewEpochGuard (toCallbacksConfig cfg commit) (projectCallbacks s) := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_newEpoch_of_guard hg']
        simp [projectCallbacks]
        rfl
      · left
        simp [step, exec_newEpoch_error cfg commit s hg, projectCallbacks]
  | submit p g h j =>
      by_cases hg : SubmitGuard cfg s p g h j
      · rcases hg with ⟨hgpos, hgact, hgplug, hgidle, hgvalid, hgticket⟩
        right
        refine ⟨.submit p g h j, ?_⟩
        rw [step, exec_submit_of_guard cfg commit s p g h j
          ⟨hgpos, hgact, hgplug, hgidle, hgvalid, hgticket⟩]
        dsimp only
        have hg' : Callbacks.SubmitGuard (toCallbacksConfig cfg commit) (projectCallbacks s) p g h j :=
          ⟨hgpos, hgact, hgidle, hgvalid, hgticket⟩
        simp only [Callbacks.step]
        rw [Callbacks.exec_submit_of_guard hg']
        simp [projectCallbacks]
        funext q
        by_cases hq : q = j
        · subst hq
          simp [cbJobOwner, Function.update, hgplug]
        · simp [cbJobOwner, Function.update, hq]
      · left
        simp [step, exec_submit_error cfg commit s p g h j hg, projectCallbacks]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · right
        refine ⟨.complete j ticket payload, ?_⟩
        rw [step, exec_complete_of_guard cfg commit s j ticket payload hg]
        dsimp only
        have hg' : Callbacks.CompleteGuard (projectCallbacks s) j ticket := hg
        simp only [Callbacks.step]
        rw [Callbacks.exec_complete_of_guard hg']
        simp [projectCallbacks]
        funext q
        by_cases hq : q = j
        · subst hq
          have hpending : s.jobState q = pending := hg.1
          simp [cbJobOwner, Function.update, hpending]
        · simp [cbJobOwner, Function.update, hq]
      · left
        simp [step, exec_complete_error cfg commit s j ticket payload hg, projectCallbacks]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · rcases hg with ⟨hgpos, hgdone, hgplug, hgown⟩
        right
        refine ⟨.reclaimDone p g j, ?_⟩
        rw [step, exec_reclaimDone_of_guard cfg commit s p g j
          ⟨hgpos, hgdone, hgplug, hgown⟩]
        dsimp only
        have hg' : Callbacks.ReclaimGuard (projectCallbacks s) p g j :=
          reclaimGuard_to_callbacks ⟨hgpos, hgdone, hgplug, hgown⟩
        simp only [Callbacks.step]
        rw [Callbacks.exec_reclaimDone_of_guard hg']
        simp [projectCallbacks]
        funext q
        by_cases hq : q = j
        · subst hq
          simp [cbJobOwner, Function.update]
        · simp [cbJobOwner, Function.update, hq]
      · left
        simp [step, exec_reclaimDone_error cfg commit s p g j hg, projectCallbacks]
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op =>
            rcases hg with ⟨hgpos, hgact, hgdone, hgplug, hgown, hgvalid, hghas⟩
            right
            refine ⟨.tryCommit p g j, ?_⟩
            rw [step, exec_tryCommit_of_guard cfg commit s p g j
              ⟨hgpos, hgact, hgdone, hgplug, hgown, hgvalid, hghas⟩ hp]
            dsimp only
            have hg' : Callbacks.TryCommitGuard (projectCallbacks s) p g j :=
              tryCommitGuard_to_callbacks
                ⟨hgpos, hgact, hgdone, hgplug, hgown, hgvalid, hghas⟩ hp
            have hne : s.jobState j ≠ idle := by rw [hgdone]; decide
            have ho : (projectCallbacks s).jobOwner j = some (p, g, s.jobHandle j) := by
              simp [projectCallbacks, cbJobOwner, hne, hgplug, hgown]
            have hv : Callbacks.ValidHandle (s.jobHandle j) (projectCallbacks s) :=
              validHandle_projectCallbacks.mpr hgvalid
            have hp' : (projectCallbacks s).jobPayload j = some op := by
              simpa [projectCallbacks] using hp
            have hsact : 0 < g ∧ (projectCallbacks s).active p = g :=
              ⟨hgpos, hgact⟩
            have hd : (projectCallbacks s).jobState j = done := hgdone
            simp only [Callbacks.step]
            rw [Callbacks.exec_tryCommit_of_parts hsact hd ho hv hp']
            simp [projectCallbacks, toCallbacksConfig]
            funext q
            by_cases hq : q = j
            · subst hq
              simp [cbJobOwner, Function.update]
            · simp [cbJobOwner, Function.update, hq]
      · left
        simp [step, exec_tryCommit_error cfg commit s p g j hg, projectCallbacks]
  | tryWrite p g h op =>
      have hgfalse : ¬ TryWriteGuard cfg s p g h := by
        intro hg
        unfold TryWriteGuard at hg
        rw [hdis] at hg
        exact absurd hg.1 (by decide)
      left
      simp [step, exec_tryWrite_error cfg commit s p g h op hgfalse, projectCallbacks]

/-! ## Finite executions project to old runs -/

theorem run_projection_hot (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (cmds : List (Cmd P R S J Op)) :
    ∃ acts : List (HotReload.Act P R J Op),
      projectHotReload (run cfg commit s cmds) =
        HotReload.run cfg.allowOverlap commit (projectHotReload s) acts := by
  induction cmds generalizing s with
  | nil => exact ⟨[], rfl⟩
  | cons c cs ih =>
      obtain ⟨acts, hacts⟩ := ih (step cfg commit s c)
      rcases step_sim_hot cfg commit s c with hst | ⟨a, ha⟩
      · refine ⟨acts, ?_⟩
        have hrun : run cfg commit s (c :: cs) =
            run cfg commit (step cfg commit s c) cs := rfl
        rw [hrun, hacts, hst]
      · refine ⟨a :: acts, ?_⟩
        have hrun : run cfg commit s (c :: cs) =
            run cfg commit (step cfg commit s c) cs := rfl
        rw [hrun, hacts, ha]
        rfl

theorem run_projection_handles (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (cmds : List (Cmd P R S J Op)) :
    ∃ acts : List (Handles.Act S Op),
      projectHandles (run cfg commit s cmds) =
        Handles.run commit (projectHandles s) acts := by
  induction cmds generalizing s with
  | nil => exact ⟨[], rfl⟩
  | cons c cs ih =>
      obtain ⟨acts, hacts⟩ := ih (step cfg commit s c)
      rcases step_sim_handles cfg commit s c with hst | ⟨a, ha⟩
      · refine ⟨acts, ?_⟩
        have hrun : run cfg commit s (c :: cs) =
            run cfg commit (step cfg commit s c) cs := rfl
        rw [hrun, hacts, hst]
      · refine ⟨a :: acts, ?_⟩
        have hrun : run cfg commit s (c :: cs) =
            run cfg commit (step cfg commit s c) cs := rfl
        rw [hrun, hacts, ha]
        rfl

theorem run_projection_callbacks (cfg : Config) (commit : Op → Sigma → Sigma)
    (hdis : cfg.enableDirectWrite = false)
    (s : State P R S J Op Sigma) (cmds : List (Cmd P R S J Op)) :
    ∃ acts : List (Callbacks.Cmd P R S J Op),
      projectCallbacks (run cfg commit s cmds) =
        Callbacks.run (toCallbacksConfig cfg commit) (projectCallbacks s) acts := by
  induction cmds generalizing s with
  | nil => exact ⟨[], rfl⟩
  | cons c cs ih =>
      obtain ⟨acts, hacts⟩ := ih (step cfg commit s c)
      rcases step_sim_callbacks cfg commit s c hdis with hst | ⟨a, ha⟩
      · refine ⟨acts, ?_⟩
        have hrun : run cfg commit s (c :: cs) =
            run cfg commit (step cfg commit s c) cs := rfl
        rw [hrun, hacts, hst]
      · refine ⟨a :: acts, ?_⟩
        have hrun : run cfg commit s (c :: cs) =
            run cfg commit (step cfg commit s c) cs := rfl
        rw [hrun, hacts, ha]
        rfl

/-! ## CSLib `MTr` simulation -/

theorem project_mtr_simulation_hot (cfg : Config) (commit : Op → Sigma → Sigma)
    {s t : State P R S J Op Sigma} {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg commit).MTr s cmds t) :
    ∃ acts : List (HotReload.Act P R J Op),
      (HotReload.lts (P := P) (S := R) (J := J) (Op := Op) (Sigma := Sigma)
        cfg.allowOverlap commit).MTr (projectHotReload s) acts (projectHotReload t) := by
  have ht : t = run cfg commit s cmds := mtr_eq_run cfg commit h
  subst ht
  obtain ⟨acts, hacts⟩ := run_projection_hot cfg commit s cmds
  refine ⟨acts, ?_⟩
  have hm := HotReload.mtr_run (P := P) (S := R) (J := J) (Op := Op) (Sigma := Sigma)
    cfg.allowOverlap commit (projectHotReload s) acts
  rw [← hacts] at hm
  exact hm

theorem project_mtr_simulation_handles (cfg : Config) (commit : Op → Sigma → Sigma)
    {s t : State P R S J Op Sigma} {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg commit).MTr s cmds t) :
    ∃ acts : List (Handles.Act S Op),
      (Handles.lts (Slot := S) (Sigma := Sigma) (Op := Op) commit).MTr
        (projectHandles s) acts (projectHandles t) := by
  have ht : t = run cfg commit s cmds := mtr_eq_run cfg commit h
  subst ht
  obtain ⟨acts, hacts⟩ := run_projection_handles cfg commit s cmds
  refine ⟨acts, ?_⟩
  have hm := Handles.mtr_run (Slot := S) (Sigma := Sigma) (Op := Op)
    commit (projectHandles s) acts
  rw [← hacts] at hm
  exact hm

theorem project_mtr_simulation_callbacks (cfg : Config) (commit : Op → Sigma → Sigma)
    (hdis : cfg.enableDirectWrite = false)
    {s t : State P R S J Op Sigma} {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg commit).MTr s cmds t) :
    ∃ acts : List (Callbacks.Cmd P R S J Op),
      (Callbacks.lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        (toCallbacksConfig cfg commit)).MTr (projectCallbacks s) acts (projectCallbacks t) := by
  have ht : t = run cfg commit s cmds := mtr_eq_run cfg commit h
  subst ht
  obtain ⟨acts, hacts⟩ := run_projection_callbacks cfg commit hdis s cmds
  refine ⟨acts, ?_⟩
  have hm := Callbacks.mtr_run (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
    (toCallbacksConfig cfg commit) (projectCallbacks s) acts
  rw [← hacts] at hm
  exact hm

/-! ## Direct transfer of old safety invariants -/

theorem projected_hot_inv (cfg : Config) {s : State P R S J Op Sigma} (hi : Inv cfg s) :
    HotReload.Inv (projectHotReload s) := by
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro p; exact hi.session.active_accounting p
  · intro p slot hn; exact hi.session.owner_active p slot hn
  · intro p; exact hi.lastWriter_eq_zero_or_active p
  · intro j hidle
    exact (hi.jobs.idle_iff_ownerGen_zero j).mp ((toHotJobState_eq_idle_iff (s.jobState j)).mp hidle)
  · intro j hne h0
    exact hne ((toHotJobState_eq_idle_iff (s.jobState j)).mpr
      ((hi.jobs.idle_iff_ownerGen_zero j).mpr h0))
  · intro j hne
    have hj : s.jobState j ≠ idle := by
      intro h
      exact hne ((hi.jobs.idle_iff_ownerGen_zero j).mp h)
    exact (hi.jobs.nonidle_owner_bound j hj).2
  · intro p g hmem; exact hi.session.draining_bound p g hmem
  · intro p g hmem; exact hi.session.dead_bound p g hmem
  · intro p g hmem hEq
    change g ∈ s.draining p at hmem
    change s.active p = g at hEq
    by_cases h0 : s.active p = 0
    · have hb := hi.session.draining_bound p g hmem
      omega
    · exact hi.session.active_not_draining p h0 (by rw [hEq]; exact hmem)
  · intro p g hmem hEq
    change g ∈ s.dead p at hmem
    change s.active p = g at hEq
    by_cases h0 : s.active p = 0
    · have hb := hi.session.dead_bound p g hmem
      omega
    · exact hi.session.active_not_dead p h0 (by rw [hEq]; exact hmem)
  · intro p g hmem; exact hi.session.draining_dead_disjoint p g hmem
  · intro p g hg hle; exact hi.session.accounted p g hg hle

theorem projected_handles_inv (cfg : Config) {s : State P R S J Op Sigma} (hi : Inv cfg s) :
    Handles.Inv (projectHandles s) := by
  refine ⟨?_, ?_⟩
  · intro slot hl; exact hi.handle.live_pos slot hl
  · intro hd hw
    cases hw' : s.handleLastWrite with
    | none =>
        simp [projectHandles, hw'] at hw
    | some h =>
        have h1 : some (toHandlesHandle h) = some hd := by
          simpa [projectHandles, hw'] using hw
        injection h1 with h2
        rw [← h2]
        exact valid_handles_project.mpr (hi.handle.handleLastWrite_valid h hw')

theorem projected_callbacks_inv (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) :
    Callbacks.Inv (toCallbacksConfig cfg commit) (projectCallbacks s) := by
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.sessGen_le
    · exact hi.session.active_accounting
    · exact hi.session.owner_active
    · exact hi.session.draining_bound
    · exact hi.session.dead_bound
    · exact hi.session.draining_dead_disjoint
    · exact hi.session.active_not_draining
    · exact hi.session.active_not_dead
  · refine ⟨?_, ?_, ?_⟩
    · exact hi.handle.gen_le
    · exact hi.handle.epoch_le
    · exact hi.handle.live_pos
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
    · exact hi.jobs.ticket_le
    · exact hi.jobs.ticket_pos_of_ne_idle
    · intro j
      constructor
      · intro h
        change s.jobState j = idle at h
        change cbJobOwner s j = none
        simp [cbJobOwner, h]
      · intro h
        change cbJobOwner s j = none at h
        change s.jobState j = idle
        by_contra hne
        have hsome := cbJobOwner_nonidle (s := s) (j := j) hne
        rw [hsome] at h
        simp at h
    · exact hi.jobs.payload_none_of_not_done
    · exact hi.jobs.done_payload_exists
    · intro j p g h howner
      by_cases hidle : s.jobState j = idle
      · have hcb : cbJobOwner s j = none := cbJobOwner_idle hidle
        have howner' : cbJobOwner s j = some (p, g, h) := howner
        rw [hcb] at howner'
        simp at howner'
      · have howner' : cbJobOwner s j = some (p, g, h) := howner
        rw [cbJobOwner_nonidle hidle] at howner'
        simp only [Option.some.injEq, Prod.mk.injEq] at howner'
        rcases howner' with ⟨hp, hg, _hh⟩
        subst hp
        subst hg
        exact hi.jobs.nonidle_owner_bound j hidle
  · refine ⟨?_, ?_⟩
    · intro j hd; exact hi.ghosts.done_ghost j hd
    · intro j hne; exact hi.ghosts.not_done_ghost j hne
  · refine ⟨?_⟩
    intro p g h hw
    have hv := hi.commit.lastCommit_valid p g h hw
    exact ⟨hv.1, hv.2.1, validHandle_projectCallbacks.mp hv.2.2⟩

theorem projected_callbacks_completionSound (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) :
    Callbacks.CompletionSound (projectCallbacks s) :=
  (projected_callbacks_inv cfg commit hi).completionSound

/-! ## Old preservation theorems transfer invariant across whole runs -/

theorem projection_invariant_hot (cfg : Config) (commit : Op → Sigma → Sigma)
    (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) (cmds : List (Cmd P R S J Op)) :
    HotReload.Inv (projectHotReload (run cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) cmds)) := by
  obtain ⟨acts, hacts⟩ := run_projection_hot cfg commit
    (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      mem jobPlugin h₀) cmds
  rw [hacts, project_init_hot]
  exact HotReload.execution_inv (P := P) (S := R) (J := J) (Op := Op) (Sigma := Sigma)
    cfg.allowOverlap commit
    (HotReload.mtr_run (P := P) (S := R) (J := J) (Op := Op) (Sigma := Sigma)
      cfg.allowOverlap commit (HotReload.State.init mem jobPlugin) acts)
    (HotReload.Inv.init_inv (P := P) (S := R) (J := J) (Sigma := Sigma) mem jobPlugin)

theorem projection_invariant_handles (cfg : Config) (commit : Op → Sigma → Sigma)
    (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) (cmds : List (Cmd P R S J Op)) :
    Handles.Inv (projectHandles (run cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) cmds)) := by
  obtain ⟨acts, hacts⟩ := run_projection_handles cfg commit
    (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      mem jobPlugin h₀) cmds
  rw [hacts, project_init_handles]
  exact Handles.run_inv (Slot := S) (Sigma := Sigma) (Op := Op) commit mem acts

theorem projection_invariant_callbacks (cfg : Config) (commit : Op → Sigma → Sigma)
    (hdis : cfg.enableDirectWrite = false)
    (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) (cmds : List (Cmd P R S J Op)) :
    Callbacks.Inv (toCallbacksConfig cfg commit) (projectCallbacks (run cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) cmds)) := by
  obtain ⟨acts, hacts⟩ := run_projection_callbacks cfg commit hdis
    (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      mem jobPlugin h₀) cmds
  rw [hacts, project_init_callbacks]
  exact Callbacks.run_inv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
    (toCallbacksConfig cfg commit) mem acts

theorem project_reachable_hot_inv (cfg : Config) (commit : Op → Sigma → Sigma)
    {mem : Sigma} {jobPlugin : J → P} {h₀ : Handle S} {t : State P R S J Op Sigma}
    (hr : Reachable cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) t) :
    HotReload.Inv (projectHotReload t) := by
  obtain ⟨cmds, rfl⟩ := (reachable_iff_exists_run cfg commit).mp hr
  exact projection_invariant_hot cfg commit mem jobPlugin h₀ cmds

theorem project_reachable_handles_inv (cfg : Config) (commit : Op → Sigma → Sigma)
    {mem : Sigma} {jobPlugin : J → P} {h₀ : Handle S} {t : State P R S J Op Sigma}
    (hr : Reachable cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) t) :
    Handles.Inv (projectHandles t) := by
  obtain ⟨cmds, rfl⟩ := (reachable_iff_exists_run cfg commit).mp hr
  exact projection_invariant_handles cfg commit mem jobPlugin h₀ cmds

theorem project_reachable_callbacks_inv (cfg : Config) (commit : Op → Sigma → Sigma)
    (hdis : cfg.enableDirectWrite = false)
    {mem : Sigma} {jobPlugin : J → P} {h₀ : Handle S} {t : State P R S J Op Sigma}
    (hr : Reachable cfg commit
      (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
        mem jobPlugin h₀) t) :
    Callbacks.Inv (toCallbacksConfig cfg commit) (projectCallbacks t) := by
  obtain ⟨cmds, rfl⟩ := (reachable_iff_exists_run cfg commit).mp hr
  exact projection_invariant_callbacks cfg commit hdis mem jobPlugin h₀ cmds

end Unified
