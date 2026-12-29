import Unified.Core

/-!
# Command action lemmas

Exact success/error equations for every command, reply values on success, and
the general error-identity theorem: whenever a command returns `Error e`, the
returned state is the input state.
-/

namespace Unified

open Composition
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Attach -/

theorem exec_attach_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (hg : AttachGuard cfg s p) :
    exec cfg commit (.attach p) s =
      ({ s with
          active := Function.update s.active p (s.sessGen p + 1)
          sessGen := Function.update s.sessGen p (s.sessGen p + 1)
          lastCommit := none
          lastWriter := Function.update s.lastWriter p 0 },
        .Ok (some (s.sessGen p + 1))) := by
  simp [exec, execAttach, hg]

theorem exec_attach_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (hg : ¬ AttachGuard cfg s p) :
    exec cfg commit (.attach p) s = (s, .Error (attachError cfg s p)) := by
  simp [exec, execAttach, hg]

theorem reply_attach_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (hg : AttachGuard cfg s p) :
    reply cfg commit s (.attach p) = .Ok (some (s.sessGen p + 1)) := by
  rw [reply, exec_attach_of_guard cfg commit s p hg]

/-! ## DetachSession -/

theorem exec_detachSession_of_guard (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (hg : DetachSessionGuard s p g) :
    exec cfg commit (.detachSession p g) s =
      ({ s with
          active := Function.update s.active p 0
          owner := Function.update s.owner p
            (fun r => if s.owner p r = g then 0 else s.owner p r)
          draining := Function.update s.draining p (insert g (s.draining p))
          lastCommit := none
          lastWriter := Function.update s.lastWriter p 0 }, .Ok none) := by
  simp [exec, execDetachSession, hg]

theorem exec_detachSession_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat)
    (hg : ¬ DetachSessionGuard s p g) :
    exec cfg commit (.detachSession p g) s = (s, .Error .sessionInactive) := by
  simp [exec, execDetachSession, hg]

theorem reply_detachSession_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (hg : DetachSessionGuard s p g) :
    reply cfg commit s (.detachSession p g) = .Ok none := by
  rw [reply, exec_detachSession_of_guard commit s p g hg]

/-! ## FinishDrain -/

theorem exec_finishDrain_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (hg : FinishDrainGuard s p g) :
    exec cfg commit (.finishDrain p g) s =
      ({ s with
          draining := Function.update s.draining p ((s.draining p).erase g)
          dead := Function.update s.dead p (insert g (s.dead p)) }, .Ok none) := by
  simp [exec, execFinishDrain, hg]

theorem exec_finishDrain_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat)
    (hg : ¬ FinishDrainGuard s p g) :
    exec cfg commit (.finishDrain p g) s = (s, .Error .notDraining) := by
  simp [exec, execFinishDrain, hg]

theorem reply_finishDrain_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (hg : FinishDrainGuard s p g) :
    reply cfg commit s (.finishDrain p g) = .Ok none := by
  rw [reply, exec_finishDrain_of_guard cfg commit s p g hg]

/-! ## Register / Unregister -/

theorem exec_register_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : RegisterGuard s p g r) :
    exec cfg commit (.register p g r) s =
      ({ s with owner := updateOwner s.owner p r g }, .Ok none) := by
  simp [exec, execRegister, hg]

theorem exec_register_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : ¬ RegisterGuard s p g r) :
    exec cfg commit (.register p g r) s = (s, .Error (registerError s p g r)) := by
  simp [exec, execRegister, hg]

theorem reply_register_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : RegisterGuard s p g r) :
    reply cfg commit s (.register p g r) = .Ok none := by
  rw [reply, exec_register_of_guard cfg commit s p g r hg]

theorem exec_unregister_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : UnregisterGuard s p g r) :
    exec cfg commit (.unregister p g r) s =
      ({ s with owner := updateOwner s.owner p r 0 }, .Ok none) := by
  simp [exec, execUnregister, hg]

theorem exec_unregister_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : ¬ UnregisterGuard s p g r) :
    exec cfg commit (.unregister p g r) s = (s, .Error (unregisterError s p g r)) := by
  simp [exec, execUnregister, hg]

theorem reply_unregister_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R)
    (hg : UnregisterGuard s p g r) :
    reply cfg commit s (.unregister p g r) = .Ok none := by
  rw [reply, exec_unregister_of_guard cfg commit s p g r hg]

/-! ## Bind -/

theorem exec_bind_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S) (hg : BindGuard cfg s slot) :
    exec cfg commit (.bind slot) s =
      ({ s with
          live := Function.update s.live slot true
          gen := Function.update s.gen slot (s.gen slot + 1)
          lastCommit := none
          handleLastWrite := none }, .Ok none) := by
  simp [exec, execBind, hg]

theorem exec_bind_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S) (hg : ¬ BindGuard cfg s slot) :
    exec cfg commit (.bind slot) s = (s, .Error (bindError cfg s slot)) := by
  simp [exec, execBind, hg]

theorem reply_bind_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S) (hg : BindGuard cfg s slot) :
    reply cfg commit s (.bind slot) = .Ok none := by
  rw [reply, exec_bind_of_guard cfg commit s slot hg]

/-! ## DetachHandle -/

theorem exec_detachHandle_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S) (g : Nat)
    (hg : DetachHandleGuard s slot g) :
    exec cfg commit (.detachHandle slot g) s =
      ({ s with
          live := Function.update s.live slot false
          lastCommit := none
          handleLastWrite := none }, .Ok none) := by
  simp [exec, execDetachHandle, hg]

theorem exec_detachHandle_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S) (g : Nat)
    (hg : ¬ DetachHandleGuard s slot g) :
    exec cfg commit (.detachHandle slot g) s = (s, .Error .staleHandle) := by
  simp [exec, execDetachHandle, hg]

theorem reply_detachHandle_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (slot : S) (g : Nat)
    (hg : DetachHandleGuard s slot g) :
    reply cfg commit s (.detachHandle slot g) = .Ok none := by
  rw [reply, exec_detachHandle_of_guard cfg commit s slot g hg]

/-! ## NewEpoch -/

theorem exec_newEpoch_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (hg : NewEpochGuard cfg s) :
    exec cfg commit .newEpoch s =
      ({ s with epoch := s.epoch + 1, lastCommit := none, handleLastWrite := none },
        .Ok none) := by
  simp [exec, execNewEpoch, hg]

theorem exec_newEpoch_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (hg : ¬ NewEpochGuard cfg s) :
    exec cfg commit .newEpoch s = (s, .Error .counterExhausted) := by
  simp [exec, execNewEpoch, hg]

theorem reply_newEpoch_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (hg : NewEpochGuard cfg s) :
    reply cfg commit s .newEpoch = .Ok none := by
  rw [reply, exec_newEpoch_of_guard cfg commit s hg]

/-! ## Submit -/

theorem exec_submit_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (j : J)
    (hg : SubmitGuard cfg s p g h j) :
    exec cfg commit (.submit p g h j) s =
      ({ s with
          jobTicket := Function.update s.jobTicket j (s.jobTicket j + 1)
          jobState := Function.update s.jobState j pending
          jobOwnerGen := Function.update s.jobOwnerGen j g
          jobHandle := Function.update s.jobHandle j h
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none },
        .Ok (some (s.jobTicket j + 1))) := by
  simp [exec, execSubmit, hg]

theorem exec_submit_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (j : J)
    (hg : ¬ SubmitGuard cfg s p g h j) :
    exec cfg commit (.submit p g h j) s = (s, .Error (submitError cfg s p g h j)) := by
  simp [exec, execSubmit, hg]

theorem reply_submit_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (j : J)
    (hg : SubmitGuard cfg s p g h j) :
    reply cfg commit s (.submit p g h j) = .Ok (some (s.jobTicket j + 1)) := by
  rw [reply, exec_submit_of_guard cfg commit s p g h j hg]

/-! ## Complete -/

theorem exec_complete_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (j : J) (ticket : Nat) (payload : Op)
    (hg : CompleteGuard s j ticket) :
    exec cfg commit (.complete j ticket payload) s =
      ({ s with
          jobState := Function.update s.jobState j done
          jobPayload := Function.update s.jobPayload j (some payload)
          confirmedTicket := Function.update s.confirmedTicket j ticket
          sealedPayload := Function.update s.sealedPayload j (some payload) }, .Ok none) := by
  simp [exec, execComplete, hg]

theorem exec_complete_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (j : J) (ticket : Nat) (payload : Op)
    (hg : ¬ CompleteGuard s j ticket) :
    exec cfg commit (.complete j ticket payload) s = (s, .Error (completeError s j ticket)) := by
  simp [exec, execComplete, hg]

theorem reply_complete_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (j : J) (ticket : Nat) (payload : Op)
    (hg : CompleteGuard s j ticket) :
    reply cfg commit s (.complete j ticket payload) = .Ok none := by
  rw [reply, exec_complete_of_guard cfg commit s j ticket payload hg]

/-! ## ReclaimDone -/

theorem exec_reclaimDone_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hg : ReclaimGuard s p g j) :
    exec cfg commit (.reclaimDone p g j) s =
      ({ s with
          jobState := Function.update s.jobState j idle
          jobOwnerGen := Function.update s.jobOwnerGen j 0
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none }, .Ok none) := by
  simp [exec, execReclaimDone, hg]

theorem exec_reclaimDone_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hg : ¬ ReclaimGuard s p g j) :
    exec cfg commit (.reclaimDone p g j) s = (s, .Error (reclaimError s p g j)) := by
  simp [exec, execReclaimDone, hg]

theorem reply_reclaimDone_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hg : ReclaimGuard s p g j) :
    reply cfg commit s (.reclaimDone p g j) = .Ok none := by
  rw [reply, exec_reclaimDone_of_guard cfg commit s p g j hg]

/-! ## TryCommit -/

theorem exec_tryCommit_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hg : TryCommitGuard s p g j) {op : Op} (hp : s.jobPayload j = some op) :
    exec cfg commit (.tryCommit p g j) s =
      ({ s with
          mem := commit op s.mem
          lastCommit := some (p, g, s.jobHandle j)
          lastWriter := Function.update s.lastWriter p g
          handleLastWrite := some (s.jobHandle j)
          jobState := Function.update s.jobState j idle
          jobOwnerGen := Function.update s.jobOwnerGen j 0
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none }, .Ok none) := by
  simp [exec, execTryCommit, hg, hp]

theorem exec_tryCommit_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hg : ¬ TryCommitGuard s p g j) :
    exec cfg commit (.tryCommit p g j) s = (s, .Error (tryCommitError cfg s p g j)) := by
  simp [exec, execTryCommit, hg]

theorem reply_tryCommit_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J)
    (hg : TryCommitGuard s p g j) {op : Op} (hp : s.jobPayload j = some op) :
    reply cfg commit s (.tryCommit p g j) = .Ok none := by
  rw [reply, exec_tryCommit_of_guard cfg commit s p g j hg hp]

/-! ## TryWrite -/

theorem exec_tryWrite_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (op : Op)
    (hg : TryWriteGuard cfg s p g h) :
    exec cfg commit (.tryWrite p g h op) s =
      ({ s with
          mem := commit op s.mem
          lastCommit := some (p, g, h)
          lastWriter := Function.update s.lastWriter p g
          handleLastWrite := some h }, .Ok none) := by
  simp [exec, execTryWrite, hg]

theorem exec_tryWrite_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (op : Op)
    (hg : ¬ TryWriteGuard cfg s p g h) :
    exec cfg commit (.tryWrite p g h op) s = (s, .Error (tryWriteError cfg s p g h)) := by
  simp [exec, execTryWrite, hg]

theorem reply_tryWrite_of_guard (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (op : Op)
    (hg : TryWriteGuard cfg s p g h) :
    reply cfg commit s (.tryWrite p g h op) = .Ok none := by
  rw [reply, exec_tryWrite_of_guard cfg commit s p g h op hg]

/-! ## General error identity -/

/-- U6: every command that returns an `Error` leaves the entire state unchanged
(including all diagnostic ghosts and payloads). -/
theorem exec_fst_eq_self_of_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (c : Cmd P R S J Op) (s : State P R S J Op Sigma) {e : Error}
    (herr : (exec cfg commit c s).2 = .Error e) : (exec cfg commit c s).1 = s := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · rw [exec_attach_of_guard cfg commit s p hg] at herr; simp at herr
      · rw [exec_attach_error cfg commit s p hg]
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · rw [exec_detachSession_of_guard commit s p g hg] at herr; simp at herr
      · rw [exec_detachSession_error cfg commit s p g hg]
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · rw [exec_finishDrain_of_guard cfg commit s p g hg] at herr; simp at herr
      · rw [exec_finishDrain_error cfg commit s p g hg]
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · rw [exec_register_of_guard cfg commit s p g r hg] at herr; simp at herr
      · rw [exec_register_error cfg commit s p g r hg]
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · rw [exec_unregister_of_guard cfg commit s p g r hg] at herr; simp at herr
      · rw [exec_unregister_error cfg commit s p g r hg]
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · rw [exec_bind_of_guard cfg commit s slot hg] at herr; simp at herr
      · rw [exec_bind_error cfg commit s slot hg]
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · rw [exec_detachHandle_of_guard cfg commit s slot g hg] at herr; simp at herr
      · rw [exec_detachHandle_error cfg commit s slot g hg]
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · rw [exec_newEpoch_of_guard cfg commit s hg] at herr; simp at herr
      · rw [exec_newEpoch_error cfg commit s hg]
  | submit p g h j =>
      by_cases hg : SubmitGuard cfg s p g h j
      · rw [exec_submit_of_guard cfg commit s p g h j hg] at herr; simp at herr
      · rw [exec_submit_error cfg commit s p g h j hg]
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · rw [exec_complete_of_guard cfg commit s j ticket payload hg] at herr; simp at herr
      · rw [exec_complete_error cfg commit s j ticket payload hg]
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · rw [exec_reclaimDone_of_guard cfg commit s p g j hg] at herr; simp at herr
      · rw [exec_reclaimDone_error cfg commit s p g j hg]
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · cases hp : s.jobPayload j with
        | none =>
            have hn : ¬ HasPayload s j := by simp [HasPayload, hp]
            exact absurd hg.2.2.2.2.2.2 hn
        | some op =>
            rw [exec_tryCommit_of_guard cfg commit s p g j hg hp] at herr; simp at herr
      · rw [exec_tryCommit_error cfg commit s p g j hg]
  | tryWrite p g h op =>
      by_cases hg : TryWriteGuard cfg s p g h
      · rw [exec_tryWrite_of_guard cfg commit s p g h op hg] at herr; simp at herr
      · rw [exec_tryWrite_error cfg commit s p g h op hg]

/-- Error state identity in `step` form. -/
theorem step_eq_self_of_error (cfg : Config) (commit : Op → Sigma → Sigma)
    (c : Cmd P R S J Op) (s : State P R S J Op Sigma) {e : Error}
    (h : (exec cfg commit c s).2 = .Error e) : step cfg commit s c = s := by
  have h1 := exec_fst_eq_self_of_error cfg commit c s h
  simpa [step] using h1

end Unified
