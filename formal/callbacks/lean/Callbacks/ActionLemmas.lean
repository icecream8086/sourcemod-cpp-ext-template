import Callbacks.Core

set_option linter.unusedSectionVars false

/-!
# Action lemmas: guards, exact effects, error classification and failure hygiene

Every command has an explicit success guard.  `exec_*_of_guard` gives the exact
successful pair, `exec_*_error` gives the failure pair with the original state, and
`*_error_*` lemmas expose each individual error constructor.  The main hygiene
theorem `exec_fst_eq_self_of_error` says that *any* `Error` reply returns the
whole input state, including all ghosts.
-/

namespace Callbacks

open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Resource owner table helper -/

@[simp] theorem updateOwner_apply_self (o : P → R → Nat) (p : P) (r : R) (v : Nat) :
    updateOwner o p r v p r = v := by
  simp [updateOwner]

theorem updateOwner_apply_of_ne_p (o : P → R → Nat) {p p' : P} (h : p' ≠ p)
    (r : R) (v : Nat) : updateOwner o p r v p' r = o p' r := by
  simp [updateOwner, Function.update, h]

theorem updateOwner_apply_of_ne_r (o : P → R → Nat) (p : P) {r r' : R} (h : r' ≠ r)
    (v : Nat) : updateOwner o p r v p r' = o p r' := by
  simp [updateOwner, Function.update, h]

theorem updateOwner_apply_of_ne_p' (o : P → R → Nat) {p p' : P} (h : p' ≠ p)
    (r r' : R) (v : Nat) : updateOwner o p r v p' r' = o p' r' := by
  simp [updateOwner, Function.update, h]

/-! ## Attach -/

theorem exec_attach_of_guard {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {p : P}
    (hg : AttachGuard cfg s p) :
    exec cfg (.attach p) s =
      ({ s with
          active := Function.update s.active p (s.sessGen p + 1)
          sessGen := Function.update s.sessGen p (s.sessGen p + 1)
          lastCommit := none }, .Ok (some (s.sessGen p + 1))) := by
  simp only [exec, execAttach, ite_eq_left hg]

theorem exec_attach_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {p : P}
    (hg : ¬ AttachGuard cfg s p) :
    exec cfg (.attach p) s = (s, .Error (attachError cfg s p)) := by
  simp only [exec, execAttach, ite_eq_right hg]

theorem attach_error_sessionActive {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {p : P}
    (h : s.active p ≠ 0) :
    exec cfg (.attach p) s = (s, .Error .sessionActive) := by
  have hg : ¬ AttachGuard cfg s p := by simp [AttachGuard, h]
  rw [exec_attach_error hg]
  simp [attachError, h]

theorem attach_error_counterExhausted {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P}
    (ha : s.active p = 0) (hn : ¬ s.sessGen p < cfg.maxSessGen) :
    exec cfg (.attach p) s = (s, .Error .counterExhausted) := by
  have hg : ¬ AttachGuard cfg s p := by simp [AttachGuard, ha, hn]
  rw [exec_attach_error hg]
  simp [attachError, ha, hn]

theorem attach_error_mustDrain {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P}
    (ha : s.active p = 0) (hlt : s.sessGen p < cfg.maxSessGen)
    (ho : cfg.allowOverlap = false) (hd : s.draining p ≠ ∅) :
    exec cfg (.attach p) s = (s, .Error .mustDrain) := by
  have hg : ¬ AttachGuard cfg s p := by
    rintro ⟨_, _, hov | hemp⟩
    · rw [ho] at hov; cases hov
    · exact hd hemp
  rw [exec_attach_error hg]
  simp [attachError, ha, hlt]

/-! ## DetachSession -/

theorem exec_detachSession_of_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat}
    (hg : DetachSessionGuard s p g) :
    exec cfg (.detachSession p g) s =
      ({ s with
          active := Function.update s.active p 0
          owner := Function.update s.owner p
            (fun r => if s.owner p r = g then 0 else s.owner p r)
          draining := Function.update s.draining p (insert g (s.draining p))
          lastCommit := none }, .Ok none) := by
  simp only [exec, execDetachSession, ite_eq_left hg]

theorem exec_detachSession_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat}
    (hg : ¬ DetachSessionGuard s p g) :
    exec cfg (.detachSession p g) s = (s, .Error .sessionInactive) := by
  simp only [exec, execDetachSession, ite_eq_right hg]

/-! ## FinishDrain -/

theorem exec_finishDrain_of_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat}
    (hg : FinishDrainGuard s p g) :
    exec cfg (.finishDrain p g) s =
      ({ s with
          draining := Function.update s.draining p ((s.draining p).erase g)
          dead := Function.update s.dead p (insert g (s.dead p)) }, .Ok none) := by
  simp only [exec, execFinishDrain, ite_eq_left hg]

theorem exec_finishDrain_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat}
    (hg : ¬ FinishDrainGuard s p g) :
    exec cfg (.finishDrain p g) s = (s, .Error .notDraining) := by
  simp only [exec, execFinishDrain, ite_eq_right hg]

/-! ## Register -/

theorem exec_register_of_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hg : RegisterGuard s p g r) :
    exec cfg (.register p g r) s = ({ s with owner := updateOwner s.owner p r g }, .Ok none) := by
  simp only [exec, execRegister, ite_eq_left hg]

theorem exec_register_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hg : ¬ RegisterGuard s p g r) :
    exec cfg (.register p g r) s = (s, .Error (registerError s p g r)) := by
  simp only [exec, execRegister, ite_eq_right hg]

theorem register_error_sessionInactive {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (h : ¬ (0 < g ∧ s.active p = g)) :
    exec cfg (.register p g r) s = (s, .Error .sessionInactive) := by
  have hg : ¬ RegisterGuard s p g r := fun hg => h ⟨hg.1, hg.2.1⟩
  rw [exec_register_error hg]
  simp [registerError, h]

theorem register_error_resourceBusy {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hs : 0 < g ∧ s.active p = g) (ho : s.owner p r ≠ 0) :
    exec cfg (.register p g r) s = (s, .Error .resourceBusy) := by
  have hg : ¬ RegisterGuard s p g r := fun hg => ho hg.2.2
  rw [exec_register_error hg]
  simp [registerError, hs]

/-! ## Unregister -/

theorem exec_unregister_of_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hg : UnregisterGuard s p g r) :
    exec cfg (.unregister p g r) s = ({ s with owner := updateOwner s.owner p r 0 }, .Ok none) := by
  simp only [exec, execUnregister, ite_eq_left hg]

theorem exec_unregister_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hg : ¬ UnregisterGuard s p g r) :
    exec cfg (.unregister p g r) s = (s, .Error (unregisterError s p g r)) := by
  simp only [exec, execUnregister, ite_eq_right hg]

theorem unregister_error_sessionInactive {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (h : ¬ (0 < g ∧ s.active p = g)) :
    exec cfg (.unregister p g r) s = (s, .Error .sessionInactive) := by
  have hg : ¬ UnregisterGuard s p g r := fun hg => h ⟨hg.1, hg.2.1⟩
  rw [exec_unregister_error hg]
  simp [unregisterError, h]

theorem unregister_error_ownerMismatch {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hs : 0 < g ∧ s.active p = g) (ho : s.owner p r ≠ g) :
    exec cfg (.unregister p g r) s = (s, .Error .ownerMismatch) := by
  have hg : ¬ UnregisterGuard s p g r := fun hg => ho hg.2.2
  rw [exec_unregister_error hg]
  simp [unregisterError, hs]

/-! ## Bind -/

theorem exec_bind_of_guard {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {slot : S}
    (hg : BindGuard cfg s slot) :
    exec cfg (.bind slot) s =
      ({ s with
          live := Function.update s.live slot true
          gen := Function.update s.gen slot (s.gen slot + 1)
          lastCommit := none }, .Ok none) := by
  simp only [exec, execBind, ite_eq_left hg]

theorem exec_bind_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {slot : S}
    (hg : ¬ BindGuard cfg s slot) :
    exec cfg (.bind slot) s = (s, .Error (bindError cfg s slot)) := by
  simp only [exec, execBind, ite_eq_right hg]

theorem bind_error_slotLive {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {slot : S}
    (h : s.live slot = true) :
    exec cfg (.bind slot) s = (s, .Error .slotLive) := by
  have hg : ¬ BindGuard cfg s slot := fun hg => by rw [hg.1] at h; cases h
  rw [exec_bind_error hg]
  simp [bindError, h]

theorem bind_error_counterExhausted {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {slot : S}
    (hl : s.live slot = false) (hn : ¬ s.gen slot < cfg.maxSlotGen) :
    exec cfg (.bind slot) s = (s, .Error .counterExhausted) := by
  have hg : ¬ BindGuard cfg s slot := fun hg => hn hg.2
  rw [exec_bind_error hg]
  simp [bindError, hl]

/-! ## DetachHandle -/

theorem exec_detachHandle_of_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {slot : S} {g : Nat}
    (hg : DetachHandleGuard s slot g) :
    exec cfg (.detachHandle slot g) s =
      ({ s with
          live := Function.update s.live slot false
          lastCommit := none }, .Ok none) := by
  simp only [exec, execDetachHandle, ite_eq_left hg]

theorem exec_detachHandle_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {slot : S} {g : Nat}
    (hg : ¬ DetachHandleGuard s slot g) :
    exec cfg (.detachHandle slot g) s = (s, .Error .staleHandle) := by
  simp only [exec, execDetachHandle, ite_eq_right hg]

/-! ## NewEpoch -/

theorem exec_newEpoch_of_guard {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hg : NewEpochGuard cfg s) :
    exec cfg .newEpoch s = ({ s with epoch := s.epoch + 1, lastCommit := none }, .Ok none) := by
  simp only [exec, execNewEpoch, ite_eq_left hg]

theorem exec_newEpoch_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hg : ¬ NewEpochGuard cfg s) :
    exec cfg .newEpoch s = (s, .Error .counterExhausted) := by
  simp only [exec, execNewEpoch, ite_eq_right hg]

/-! ## Submit -/

theorem exec_submit_of_guard {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J}
    (hg : SubmitGuard cfg s p g h j) :
    exec cfg (.submit p g h j) s =
      ({ s with
          jobTicket := Function.update s.jobTicket j (s.jobTicket j + 1)
          jobState := Function.update s.jobState j pending
          jobOwner := Function.update s.jobOwner j (some (p, g, h))
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none },
        .Ok (some (s.jobTicket j + 1))) := by
  simp only [exec, execSubmit, ite_eq_left hg]

theorem exec_submit_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J}
    (hg : ¬ SubmitGuard cfg s p g h j) :
    exec cfg (.submit p g h j) s = (s, .Error (submitError cfg s p g h j)) := by
  simp only [exec, execSubmit, ite_eq_right hg]

theorem submit_error_sessionInactive {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J}
    (hns : ¬ (0 < g ∧ s.active p = g)) :
    exec cfg (.submit p g h j) s = (s, .Error .sessionInactive) := by
  have hg : ¬ SubmitGuard cfg s p g h j := fun hg => hns ⟨hg.1, hg.2.1⟩
  rw [exec_submit_error hg]
  simp [submitError, hns]

theorem submit_error_jobBusy {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J}
    (hs : 0 < g ∧ s.active p = g) (hjob : s.jobState j ≠ idle) :
    exec cfg (.submit p g h j) s = (s, .Error .jobBusy) := by
  have hg : ¬ SubmitGuard cfg s p g h j := fun hg => hjob hg.2.2.1
  rw [exec_submit_error hg]
  simp [submitError, hs, hjob]

theorem submit_error_invalidHandle {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J}
    (hs : 0 < g ∧ s.active p = g) (hidle : s.jobState j = idle)
    (hv : ¬ ValidHandle h s) :
    exec cfg (.submit p g h j) s = (s, .Error .invalidHandle) := by
  have hg : ¬ SubmitGuard cfg s p g h j := fun hg => hv hg.2.2.2.1
  rw [exec_submit_error hg]
  simp [submitError, hs, hidle, hv]

theorem submit_error_counterExhausted {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J}
    (hs : 0 < g ∧ s.active p = g) (hidle : s.jobState j = idle)
    (hv : ValidHandle h s) (hnt : ¬ s.jobTicket j < cfg.maxTicket) :
    exec cfg (.submit p g h j) s = (s, .Error .counterExhausted) := by
  have hg : ¬ SubmitGuard cfg s p g h j := fun hg => hnt hg.2.2.2.2
  rw [exec_submit_error hg]
  simp [submitError, hs, hidle, hv]

/-! ## Complete -/

theorem exec_complete_of_guard {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {j : J} {ticket : Nat} {payload : Op}
    (hg : CompleteGuard s j ticket) :
    exec cfg (.complete j ticket payload) s =
      ({ s with
          jobState := Function.update s.jobState j done
          jobPayload := Function.update s.jobPayload j (some payload)
          confirmedTicket := Function.update s.confirmedTicket j ticket
          sealedPayload := Function.update s.sealedPayload j (some payload) }, .Ok none) := by
  simp only [exec, execComplete, ite_eq_left hg]

theorem exec_complete_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {j : J} {ticket : Nat} {payload : Op}
    (hg : ¬ CompleteGuard s j ticket) :
    exec cfg (.complete j ticket payload) s = (s, .Error (completeError s j ticket)) := by
  simp only [exec, execComplete, ite_eq_right hg]

theorem complete_error_jobNotPending {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hjob : s.jobState j ≠ pending) :
    exec cfg (.complete j ticket payload) s = (s, .Error .jobNotPending) := by
  have hg : ¬ CompleteGuard s j ticket := fun hg => hjob hg.1
  rw [exec_complete_error hg]
  simp [completeError, hjob]

theorem complete_error_staleTicket {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hjob : s.jobState j = pending) (hne : s.jobTicket j ≠ ticket) :
    exec cfg (.complete j ticket payload) s = (s, .Error .staleTicket) := by
  have hg : ¬ CompleteGuard s j ticket := fun hg => hne hg.2
  rw [exec_complete_error hg]
  simp [completeError, hjob]

/-- A `done` job rejects every completion, even with its own ticket. -/
theorem complete_done_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {j : J} {ticket : Nat} {payload : Op} (hdone : s.jobState j = done) :
    exec cfg (.complete j ticket payload) s = (s, .Error .jobNotPending) :=
  complete_error_jobNotPending (by simp [hdone])

/-! ## ReclaimDone -/

theorem exec_reclaimDone_of_guard {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J}
    (hg : ReclaimGuard s p g j) :
    exec cfg (.reclaimDone p g j) s =
      ({ s with
          jobState := Function.update s.jobState j idle
          jobOwner := Function.update s.jobOwner j none
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none }, .Ok none) := by
  simp only [exec, execReclaimDone, ite_eq_left hg]

theorem exec_reclaimDone_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J}
    (hg : ¬ ReclaimGuard s p g j) :
    exec cfg (.reclaimDone p g j) s = (s, .Error (reclaimError s p g j)) := by
  simp only [exec, execReclaimDone, ite_eq_right hg]

theorem reclaim_error_sessionInactive {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : ¬ 0 < g) :
    exec cfg (.reclaimDone p g j) s = (s, .Error .sessionInactive) := by
  have hg' : ¬ ReclaimGuard s p g j := fun hg' => hg hg'.1
  rw [exec_reclaimDone_error hg']
  simp [reclaimError, hg]

theorem reclaim_error_jobNotDone {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : 0 < g) (hjob : s.jobState j ≠ done) :
    exec cfg (.reclaimDone p g j) s = (s, .Error .jobNotDone) := by
  have hg' : ¬ ReclaimGuard s p g j := fun hg' => hjob hg'.2.1
  rw [exec_reclaimDone_error hg']
  simp [reclaimError, hg, hjob]

theorem reclaim_error_ownerMismatch {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : 0 < g) (hjob : s.jobState j = done) (hom : ¬ OwnerMatches s p g j) :
    exec cfg (.reclaimDone p g j) s = (s, .Error .ownerMismatch) := by
  have hg' : ¬ ReclaimGuard s p g j := fun hg' => hom hg'.2.2
  rw [exec_reclaimDone_error hg']
  simp [reclaimError, hg, hjob]

/-! ## TryCommit -/

theorem exec_tryCommit_of_parts {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op}
    (hs : 0 < g ∧ s.active p = g) (hd : s.jobState j = done)
    (ho : s.jobOwner j = some (p, g, h)) (hv : ValidHandle h s)
    (hp : s.jobPayload j = some op) :
    exec cfg (.tryCommit p g j) s =
      ({ s with
          mem := cfg.commit op s.mem
          lastCommit := some (p, g, h)
          jobState := Function.update s.jobState j idle
          jobOwner := Function.update s.jobOwner j none
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none }, .Ok none) := by
  have hg : TryCommitGuard s p g j := by
    refine ⟨hs.1, hs.2, hd, ?_⟩
    simp [ho, hp]
    exact hv
  simp only [exec, execTryCommit, ite_eq_left hg, ho, hp]

theorem exec_tryCommit_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J}
    (hg : ¬ TryCommitGuard s p g j) :
    exec cfg (.tryCommit p g j) s = (s, .Error (tryCommitError s p g j)) := by
  simp only [exec, execTryCommit, ite_eq_right hg]

/-- Every enabled `TryCommit` commits the payload extracted from the job table and
records the captured handle in `lastCommit`. -/
theorem tryCommit_of_guard {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J} (hg : TryCommitGuard s p g j) :
    ∃ (h : Handle S) (op : Op),
      s.jobOwner j = some (p, g, h) ∧ s.jobPayload j = some op ∧
        exec cfg (.tryCommit p g j) s =
          ({ s with
              mem := cfg.commit op s.mem
              lastCommit := some (p, g, h)
              jobState := Function.update s.jobState j idle
              jobOwner := Function.update s.jobOwner j none
              jobPayload := Function.update s.jobPayload j none
              confirmedTicket := Function.update s.confirmedTicket j 0
              sealedPayload := Function.update s.sealedPayload j none }, .Ok none) := by
  rcases hg with ⟨hg0, hact, hd, hrest⟩
  cases ho : s.jobOwner j with
  | none => simp [ho] at hrest
  | some x =>
      rcases x with ⟨p', g', h⟩
      cases hp : s.jobPayload j with
      | none => simp [ho, hp] at hrest
      | some op =>
          simp only [ho, hp] at hrest
          rcases hrest with ⟨hpeq, hgeq, hv⟩
          have hoFull : s.jobOwner j = some (p, g, h) := by
            rw [ho]
            simp [hpeq, hgeq]
          have hpFull : s.jobPayload j = some op := hp
          have hoGoal : some (p', g', h) = some (p, g, h) := by
            simp [hpeq, hgeq]
          have hpGoal : some op = some op := rfl
          exact ⟨h, op, hoGoal, hpGoal,
            exec_tryCommit_of_parts ⟨hg0, hact⟩ hd hoFull hv hpFull⟩

theorem tryCommit_error_sessionInactive {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (h : ¬ (0 < g ∧ s.active p = g)) :
    exec cfg (.tryCommit p g j) s = (s, .Error .sessionInactive) := by
  have hg : ¬ TryCommitGuard s p g j := fun hg => h ⟨hg.1, hg.2.1⟩
  rw [exec_tryCommit_error hg]
  simp [tryCommitError, h]

theorem tryCommit_error_jobNotDone {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hs : 0 < g ∧ s.active p = g) (hd : s.jobState j ≠ done) :
    exec cfg (.tryCommit p g j) s = (s, .Error .jobNotDone) := by
  have hg : ¬ TryCommitGuard s p g j := fun hg => hd hg.2.2.1
  rw [exec_tryCommit_error hg]
  simp [tryCommitError, hs, hd]

theorem tryCommit_error_ownerMismatch_none {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hs : 0 < g ∧ s.active p = g) (hd : s.jobState j = done)
    (ho : s.jobOwner j = none) :
    exec cfg (.tryCommit p g j) s = (s, .Error .ownerMismatch) := by
  have hg : ¬ TryCommitGuard s p g j := by
    rintro ⟨_, _, _, h4⟩
    cases hp : s.jobPayload j <;> simp [ho, hp] at h4
  rw [exec_tryCommit_error hg]
  simp [tryCommitError, hs, hd, ho]

theorem tryCommit_error_ownerMismatch {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    {p' : P} {g' : Nat} {h : Handle S}
    (hs : 0 < g ∧ s.active p = g) (hd : s.jobState j = done)
    (ho : s.jobOwner j = some (p', g', h)) (hne : ¬ (p' = p ∧ g' = g)) :
    exec cfg (.tryCommit p g j) s = (s, .Error .ownerMismatch) := by
  have hg : ¬ TryCommitGuard s p g j := by
    rintro ⟨_, _, _, h4⟩
    cases hp : s.jobPayload j with
    | none => simp [ho, hp] at h4
    | some op =>
        simp only [ho, hp] at h4
        rcases h4 with ⟨h1, h2, _⟩
        exact hne ⟨h1, h2⟩
  rw [exec_tryCommit_error hg]
  simp [tryCommitError, hs, hd, ho, hne]

theorem tryCommit_error_invalidHandle {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} {h : Handle S}
    (hs : 0 < g ∧ s.active p = g) (hd : s.jobState j = done)
    (ho : s.jobOwner j = some (p, g, h)) (hv : ¬ ValidHandle h s) :
    exec cfg (.tryCommit p g j) s = (s, .Error .invalidHandle) := by
  have hg : ¬ TryCommitGuard s p g j := by
    rintro ⟨_, _, _, h4⟩
    cases hp : s.jobPayload j with
    | none => simp [ho, hp] at h4
    | some op =>
        simp only [ho, hp] at h4
        rcases h4 with ⟨_, _, hv'⟩
        exact hv hv'
  rw [exec_tryCommit_error hg]
  simp [tryCommitError, hs, hd, ho, hv]

theorem tryCommit_error_missingPayload {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} {h : Handle S}
    (hs : 0 < g ∧ s.active p = g) (hd : s.jobState j = done)
    (ho : s.jobOwner j = some (p, g, h)) (hv : ValidHandle h s)
    (hp : s.jobPayload j = none) :
    exec cfg (.tryCommit p g j) s = (s, .Error .missingPayload) := by
  have hg : ¬ TryCommitGuard s p g j := by
    rintro ⟨_, _, _, h4⟩
    simp [ho, hp] at h4
  rw [exec_tryCommit_error hg]
  simp [tryCommitError, hs, hd, ho, hv]

/-! ## Dispatcher-level failure hygiene -/

/-- **K6 core**: any `Error` reply returns the entire input state unchanged. -/
theorem exec_fst_eq_self_of_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} {s' : State P R S J Op Sigma} {e : Error}
    (h : exec cfg c s = (s', .Error e)) : s' = s := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · rw [exec_attach_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_attach_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · rw [exec_detachSession_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_detachSession_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · rw [exec_finishDrain_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_finishDrain_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · rw [exec_register_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_register_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · rw [exec_unregister_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_unregister_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · rw [exec_bind_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_bind_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · rw [exec_detachHandle_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_detachHandle_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · rw [exec_newEpoch_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_newEpoch_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | submit p g hd j =>
      by_cases hg : SubmitGuard cfg s p g hd j
      · rw [exec_submit_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_submit_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · rw [exec_complete_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_complete_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · rw [exec_reclaimDone_of_guard hg] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_reclaimDone_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · obtain ⟨hh, op, _, _, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [heq] at h
        have h2 := congrArg Prod.snd h; cases h2
      · rw [exec_tryCommit_error hg] at h
        have h1 := congrArg Prod.fst h; have h2 := congrArg Prod.snd h
        cases h2; exact h1.symm

/-- The same hygiene at the `step`/`reply` interface. -/
theorem step_eq_self_of_reply_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} {e : Error} (h : reply cfg s c = .Error e) :
    step cfg s c = s := by
  have hp : exec cfg c s = (step cfg s c, reply cfg s c) := rfl
  rw [h] at hp
  exact exec_fst_eq_self_of_error hp

end Callbacks
