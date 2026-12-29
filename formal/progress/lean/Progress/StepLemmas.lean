import Progress.Basic

set_option linter.unusedSectionVars false

/-!
# Progress.StepLemmas: enabledness, one-step frames and pending-job invariants

All statements here are about the **real** `Callbacks` guards, `exec`, `step` and
`Reply`.  The lemmas are the bridge between the config-independent progress vocabulary
of `Progress.Basic` and the concrete command semantics of `Callbacks.Core`:

* `enabled_*_iff`: for each of the twelve real commands, `Enabled` (its real `Reply` is
  `Ok`) is exactly the real success guard.
* Frames: a job that is `done` before and after a step keeps its owner/payload/ticket
  (`job_fields_frame_of_done_to_done`); along an execution it keeps them as long as it
  stays done (`job_fields_eq_of_done_all`).
* Pending job: no command changes its ticket or removes it from `pending` except an
  accepted matching `Complete`, which makes it `done`; this is
  `pending_step_eq_done_iff`, `jobState_step_of_pending` and
  `jobTicket_step_of_pending`.
* `TryCommit`: exact frame, exact successful effect given `TryCommitGate`, and the fact
  that after a successful commit the immediate repeat is rejected (`jobNotDone`).
* Draining: while `active p = 0` every step can only shrink `draining p`
  (`draining_step_subset_of_active_zero`); a step that keeps `active p = 0` at both ends
  cannot change `sessGen p`.
-/

namespace Progress

open Callbacks
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## `Enabled` coincides with the real success guards -/

theorem enabled_attach_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma) (p : P) :
    Enabled cfg s (.attach p) ↔ AttachGuard cfg s p := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨r, hr⟩
    by_contra hg
    have h : reply cfg s (.attach p) = .Error (attachError cfg s p) := by
      simp only [reply, exec_attach_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨some (s.sessGen p + 1), by simp only [reply, exec_attach_of_guard (cfg := cfg) hg]⟩

theorem enabled_detachSession_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) :
    Enabled cfg s (.detachSession p g) ↔ DetachSessionGuard s p g := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨r, hr⟩
    by_contra hg
    have h : reply cfg s (.detachSession p g) = .Error .sessionInactive := by
      simp only [reply, exec_detachSession_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_detachSession_of_guard (cfg := cfg) hg]⟩

theorem enabled_finishDrain_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) :
    Enabled cfg s (.finishDrain p g) ↔ FinishDrainGuard s p g := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨r, hr⟩
    by_contra hg
    have h : reply cfg s (.finishDrain p g) = .Error .notDraining := by
      simp only [reply, exec_finishDrain_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_finishDrain_of_guard (cfg := cfg) hg]⟩

theorem enabled_register_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (r : R) :
    Enabled cfg s (.register p g r) ↔ RegisterGuard s p g r := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.register p g r) = .Error (registerError s p g r) := by
      simp only [reply, exec_register_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_register_of_guard (cfg := cfg) hg]⟩

theorem enabled_unregister_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (r : R) :
    Enabled cfg s (.unregister p g r) ↔ UnregisterGuard s p g r := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.unregister p g r) = .Error (unregisterError s p g r) := by
      simp only [reply, exec_unregister_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_unregister_of_guard (cfg := cfg) hg]⟩

theorem enabled_bind_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma) (slot : S) :
    Enabled cfg s (.bind slot) ↔ BindGuard cfg s slot := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.bind slot) = .Error (bindError cfg s slot) := by
      simp only [reply, exec_bind_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_bind_of_guard (cfg := cfg) hg]⟩

theorem enabled_detachHandle_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (slot : S) (g : Nat) :
    Enabled cfg s (.detachHandle slot g) ↔ DetachHandleGuard s slot g := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.detachHandle slot g) = .Error .staleHandle := by
      simp only [reply, exec_detachHandle_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_detachHandle_of_guard (cfg := cfg) hg]⟩

theorem enabled_newEpoch_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma) :
    Enabled cfg s .newEpoch ↔ NewEpochGuard cfg s := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s .newEpoch = .Error .counterExhausted := by
      simp only [reply, exec_newEpoch_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_newEpoch_of_guard (cfg := cfg) hg]⟩

theorem enabled_submit_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) :
    Enabled cfg s (.submit p g h j) ↔ SubmitGuard cfg s p g h j := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.submit p g h j) = .Error (submitError cfg s p g h j) := by
      simp only [reply, exec_submit_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨some (s.jobTicket j + 1), by simp only [reply, exec_submit_of_guard (cfg := cfg) hg]⟩

theorem enabled_complete_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (j : J) (ticket : Nat) (payload : Op) :
    Enabled cfg s (.complete j ticket payload) ↔ CompleteGuard s j ticket := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.complete j ticket payload) = .Error (completeError s j ticket) := by
      simp only [reply, exec_complete_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_complete_of_guard (cfg := cfg) hg]⟩

theorem enabled_reclaimDone_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (j : J) :
    Enabled cfg s (.reclaimDone p g j) ↔ ReclaimGuard s p g j := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.reclaimDone p g j) = .Error (reclaimError s p g j) := by
      simp only [reply, exec_reclaimDone_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    exact ⟨none, by simp only [reply, exec_reclaimDone_of_guard (cfg := cfg) hg]⟩

theorem enabled_tryCommit_iff (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (j : J) :
    Enabled cfg s (.tryCommit p g j) ↔ TryCommitGuard s p g j := by
  rw [enabled_iff_reply_ok]
  constructor
  · rintro ⟨v, hr⟩
    by_contra hg
    have h : reply cfg s (.tryCommit p g j) = .Error (tryCommitError s p g j) := by
      simp only [reply, exec_tryCommit_error (cfg := cfg) hg]
    rw [h] at hr
    cases hr
  · intro hg
    obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
    exact ⟨none, by simp only [reply, heq]⟩

/-- Every enabled real command changes the real state.  This follows from the concrete
success effects: an enabled command cannot stutter. -/
theorem step_ne_self_of_enabled (cfg : Config Op Sigma) {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} (h : Enabled cfg s c) : step cfg s c ≠ s := by
  intro heq
  cases c with
  | attach p =>
      have hg : AttachGuard cfg s p := enabled_attach_iff cfg s p |>.mp h
      have hs : step cfg s (.attach p) =
          { s with
              active := Function.update s.active p (s.sessGen p + 1)
              sessGen := Function.update s.sessGen p (s.sessGen p + 1)
              lastCommit := none } := by
        simp only [step, exec_attach_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.active p) heq
      simp only [Function.update_self] at h2
      omega
  | detachSession p g =>
      have hg : DetachSessionGuard s p g := enabled_detachSession_iff cfg s p g |>.mp h
      have hs : step cfg s (.detachSession p g) =
          { s with
              active := Function.update s.active p 0
              owner := Function.update s.owner p
                (fun r => if s.owner p r = g then 0 else s.owner p r)
              draining := Function.update s.draining p (insert g (s.draining p))
              lastCommit := none } := by
        simp only [step, exec_detachSession_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.active p) heq
      simp only [Function.update_self] at h2
      omega
  | finishDrain p g =>
      have hg : FinishDrainGuard s p g := enabled_finishDrain_iff cfg s p g |>.mp h
      have hs : step cfg s (.finishDrain p g) =
          { s with
              draining := Function.update s.draining p ((s.draining p).erase g)
              dead := Function.update s.dead p (insert g (s.dead p)) } := by
        simp only [step, exec_finishDrain_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.draining p) heq
      simp only [Function.update_self] at h2
      have hmem : g ∈ (s.draining p).erase g := by
        rw [h2]; exact hg.2
      simp at hmem
  | register p g r =>
      have hg : RegisterGuard s p g r := enabled_register_iff cfg s p g r |>.mp h
      have hs : step cfg s (.register p g r) =
          { s with owner := updateOwner s.owner p r g } := by
        simp only [step, exec_register_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.owner p r) heq
      simp only [updateOwner_apply_self] at h2
      omega
  | unregister p g r =>
      have hg : UnregisterGuard s p g r := enabled_unregister_iff cfg s p g r |>.mp h
      have hs : step cfg s (.unregister p g r) =
          { s with owner := updateOwner s.owner p r 0 } := by
        simp only [step, exec_unregister_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.owner p r) heq
      simp only [updateOwner_apply_self] at h2
      omega
  | bind slot =>
      have hg : BindGuard cfg s slot := enabled_bind_iff cfg s slot |>.mp h
      have hs : step cfg s (.bind slot) =
          { s with
              live := Function.update s.live slot true
              gen := Function.update s.gen slot (s.gen slot + 1)
              lastCommit := none } := by
        simp only [step, exec_bind_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.live slot) heq
      simp only [Function.update_self] at h2
      rw [hg.1] at h2
      cases h2
  | detachHandle slot g =>
      have hg : DetachHandleGuard s slot g := enabled_detachHandle_iff cfg s slot g |>.mp h
      have hs : step cfg s (.detachHandle slot g) =
          { s with live := Function.update s.live slot false, lastCommit := none } := by
        simp only [step, exec_detachHandle_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.live slot) heq
      simp only [Function.update_self] at h2
      rw [hg.1] at h2
      cases h2
  | newEpoch =>
      have hg : NewEpochGuard cfg s := enabled_newEpoch_iff cfg s |>.mp h
      have hs : step cfg s .newEpoch = { s with epoch := s.epoch + 1, lastCommit := none } := by
        simp only [step, exec_newEpoch_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.epoch) heq
      simp only at h2
      omega
  | submit p g hd j =>
      have hg : SubmitGuard cfg s p g hd j := enabled_submit_iff cfg s p g hd j |>.mp h
      have hs : step cfg s (.submit p g hd j) =
          { s with
              jobTicket := Function.update s.jobTicket j (s.jobTicket j + 1)
              jobState := Function.update s.jobState j pending
              jobOwner := Function.update s.jobOwner j (some (p, g, hd))
              jobPayload := Function.update s.jobPayload j none
              confirmedTicket := Function.update s.confirmedTicket j 0
              sealedPayload := Function.update s.sealedPayload j none } := by
        simp only [step, exec_submit_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.jobTicket j) heq
      simp only [Function.update_self] at h2
      omega
  | complete j ticket payload =>
      have hg : CompleteGuard s j ticket := enabled_complete_iff cfg s j ticket payload |>.mp h
      have hs : step cfg s (.complete j ticket payload) =
          { s with
              jobState := Function.update s.jobState j done
              jobPayload := Function.update s.jobPayload j (some payload)
              confirmedTicket := Function.update s.confirmedTicket j ticket
              sealedPayload := Function.update s.sealedPayload j (some payload) } := by
        simp only [step, exec_complete_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.jobState j) heq
      simp only [Function.update_self] at h2
      rw [hg.1] at h2
      cases h2
  | reclaimDone p g j =>
      have hg : ReclaimGuard s p g j := enabled_reclaimDone_iff cfg s p g j |>.mp h
      have hs : step cfg s (.reclaimDone p g j) =
          { s with
              jobState := Function.update s.jobState j idle
              jobOwner := Function.update s.jobOwner j none
              jobPayload := Function.update s.jobPayload j none
              confirmedTicket := Function.update s.confirmedTicket j 0
              sealedPayload := Function.update s.sealedPayload j none } := by
        simp only [step, exec_reclaimDone_of_guard (cfg := cfg) hg]
      rw [hs] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.jobState j) heq
      simp only [Function.update_self] at h2
      rw [hg.2.1] at h2
      cases h2
  | tryCommit p g j =>
      have hg : TryCommitGuard s p g j := enabled_tryCommit_iff cfg s p g j |>.mp h
      obtain ⟨hh, op, ho, hp, hstep⟩ := tryCommit_of_guard (cfg := cfg) hg
      rw [step, hstep] at heq
      have h2 := congrArg (fun st : State P R S J Op Sigma => st.jobState j) heq
      simp only [Function.update_self] at h2
      rw [hg.2.2.1] at h2
      cases h2

/-! ## Frames for a job that is done before and after a step -/

/-- From a `done` state to a `done` state, one real command step preserves the job's
owner, accepted payload and ticket.  (No other command can write those fields while
keeping the job done; `Complete` needs `pending`, `Submit` needs `idle`, and a
successful `ReclaimDone`/`TryCommit` makes the job `idle`.) -/
theorem job_fields_frame_of_done_to_done (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {c : Cmd P R S J Op} {j : J}
    (hs : s.jobState j = done) (hs' : (step cfg s c).jobState j = done) :
    (step cfg s c).jobOwner j = s.jobOwner j ∧
      (step cfg s c).jobPayload j = s.jobPayload j ∧
      (step cfg s c).jobTicket j = s.jobTicket j := by
  cases c with
  | attach p =>
      simp only [step, exec, execAttach]
      split_ifs <;> simp_all
  | detachSession p g =>
      simp only [step, exec, execDetachSession]
      split_ifs <;> simp_all
  | finishDrain p g =>
      simp only [step, exec, execFinishDrain]
      split_ifs <;> simp_all
  | register p g r =>
      simp only [step, exec, execRegister]
      split_ifs <;> simp_all
  | unregister p g r =>
      simp only [step, exec, execUnregister]
      split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]
      split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]
      split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]
      split_ifs <;> simp_all
  | submit p g hd j' =>
      by_cases hg : SubmitGuard cfg s p g hd j'
      · have heq : step cfg s (.submit p g hd j') =
            { s with
                jobTicket := Function.update s.jobTicket j' (s.jobTicket j' + 1)
                jobState := Function.update s.jobState j' pending
                jobOwner := Function.update s.jobOwner j' (some (p, g, hd))
                jobPayload := Function.update s.jobPayload j' none
                confirmedTicket := Function.update s.confirmedTicket j' 0
                sealedPayload := Function.update s.sealedPayload j' none } := by
          simp only [step, exec_submit_of_guard (cfg := cfg) hg]
        by_cases h : j' = j
        · subst j'
          have hidle : s.jobState j = idle := hg.2.2.1
          rw [hs] at hidle
          cases hidle
        · rw [heq]; simp [Function.update, Ne.symm h]
      · rw [step, exec_submit_error hg]; simp
  | complete j' ticket payload =>
      by_cases hg : CompleteGuard s j' ticket
      · have heq : step cfg s (.complete j' ticket payload) =
            { s with
                jobState := Function.update s.jobState j' done
                jobPayload := Function.update s.jobPayload j' (some payload)
                confirmedTicket := Function.update s.confirmedTicket j' ticket
                sealedPayload := Function.update s.sealedPayload j' (some payload) } := by
          simp only [step, exec_complete_of_guard (cfg := cfg) hg]
        by_cases h : j' = j
        · subst j'
          have hpending : s.jobState j = pending := hg.1
          rw [hs] at hpending
          cases hpending
        · rw [heq]; simp [Function.update, Ne.symm h]
      · rw [step, exec_complete_error hg]; simp
  | reclaimDone p g j' =>
      by_cases hg : ReclaimGuard s p g j'
      · have heq : step cfg s (.reclaimDone p g j') =
            { s with
                jobState := Function.update s.jobState j' idle
                jobOwner := Function.update s.jobOwner j' none
                jobPayload := Function.update s.jobPayload j' none
                confirmedTicket := Function.update s.confirmedTicket j' 0
                sealedPayload := Function.update s.sealedPayload j' none } := by
          simp only [step, exec_reclaimDone_of_guard (cfg := cfg) hg]
        rw [heq] at hs' ⊢
        by_cases h : j' = j
        · subst j'
          simp only [Function.update_self] at hs'
          cases hs'
        · simp [Function.update, Ne.symm h]
      · rw [step, exec_reclaimDone_error hg]; simp
  | tryCommit p g j' =>
      by_cases hg : TryCommitGuard s p g j'
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq] at hs' ⊢
        by_cases h : j' = j
        · subst j'
          simp only [Function.update_self] at hs'
          cases hs'
        · simp [Function.update, Ne.symm h]
      · rw [step, exec_tryCommit_error hg]; simp

/-- While a job stays `done` along an execution, its owner, payload and ticket are
constant from `n0` onwards. -/
theorem job_fields_eq_of_done_all (cfg : Config Op Sigma)
    {st : Nat → State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op} {n0 : Nat} {j : J}
    (hstep : ∀ n : Nat, st (n + 1) = step cfg (st n) (cmd n))
    (hdone : ∀ n : Nat, n0 ≤ n → (st n).jobState j = done) :
    ∀ n : Nat, n0 ≤ n →
      (st n).jobOwner j = (st n0).jobOwner j ∧
        (st n).jobPayload j = (st n0).jobPayload j ∧
        (st n).jobTicket j = (st n0).jobTicket j := by
  intro n hn
  induction n, hn using Nat.le_induction with
  | base => exact ⟨rfl, rfl, rfl⟩
  | succ k hk ih =>
      have hk0 : n0 ≤ k := hk
      have hframe := job_fields_frame_of_done_to_done (cfg := cfg) (s := st k) (c := cmd k)
        (hdone k hk0) (by rw [← hstep k]; exact hdone (k + 1) (by omega))
      rw [hstep k]
      exact ⟨hframe.1.trans ih.1, hframe.2.1.trans ih.2.1, hframe.2.2.trans ih.2.2⟩

/-! ## Pending jobs: ticket stability and the only exit -/

/-- No command changes the ticket of a job that is `pending`: `Submit` increments a
ticket only when the job is `idle`, and no other command writes `jobTicket`. -/
theorem jobTicket_step_of_pending (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {c : Cmd P R S J Op} {j : J}
    (hp : s.jobState j = pending) :
    (step cfg s c).jobTicket j = s.jobTicket j := by
  cases c with
  | attach p =>
      exact ticket_step_of_not_submit cfg s (.attach p) (fun _ _ _ _ hc => by cases hc) j
  | detachSession p g =>
      exact ticket_step_of_not_submit cfg s (.detachSession p g) (fun _ _ _ _ hc => by cases hc) j
  | finishDrain p g =>
      exact ticket_step_of_not_submit cfg s (.finishDrain p g) (fun _ _ _ _ hc => by cases hc) j
  | register p g r =>
      exact ticket_step_of_not_submit cfg s (.register p g r) (fun _ _ _ _ hc => by cases hc) j
  | unregister p g r =>
      exact ticket_step_of_not_submit cfg s (.unregister p g r) (fun _ _ _ _ hc => by cases hc) j
  | bind slot =>
      exact ticket_step_of_not_submit cfg s (.bind slot) (fun _ _ _ _ hc => by cases hc) j
  | detachHandle slot g =>
      exact ticket_step_of_not_submit cfg s (.detachHandle slot g) (fun _ _ _ _ hc => by cases hc) j
  | newEpoch =>
      exact ticket_step_of_not_submit cfg s .newEpoch (fun _ _ _ _ hc => by cases hc) j
  | submit p g hd j' =>
      by_cases hg : SubmitGuard cfg s p g hd j'
      · have heq : step cfg s (.submit p g hd j') =
            { s with
                jobTicket := Function.update s.jobTicket j' (s.jobTicket j' + 1)
                jobState := Function.update s.jobState j' pending
                jobOwner := Function.update s.jobOwner j' (some (p, g, hd))
                jobPayload := Function.update s.jobPayload j' none
                confirmedTicket := Function.update s.confirmedTicket j' 0
                sealedPayload := Function.update s.sealedPayload j' none } := by
          simp only [step, exec_submit_of_guard (cfg := cfg) hg]
        rw [heq]
        by_cases h : j' = j
        · subst j'
          have hidle : s.jobState j = idle := hg.2.2.1
          rw [hp] at hidle
          cases hidle
        · simp [Function.update, Ne.symm h]
      · rw [step, exec_submit_error hg]
  | complete j' ticket payload =>
      exact ticket_step_of_not_submit cfg s (.complete j' ticket payload) (fun _ _ _ _ hc => by cases hc) j
  | reclaimDone p g j' =>
      exact ticket_step_of_not_submit cfg s (.reclaimDone p g j') (fun _ _ _ _ hc => by cases hc) j
  | tryCommit p g j' =>
      exact ticket_step_of_not_submit cfg s (.tryCommit p g j') (fun _ _ _ _ hc => by cases hc) j

/-- From a `pending` job, one step either keeps it `pending` or makes it `done`
(never `idle`). -/
theorem jobState_step_of_pending (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {c : Cmd P R S J Op} {j : J}
    (hp : s.jobState j = pending) :
    (step cfg s c).jobState j = pending ∨ (step cfg s c).jobState j = done := by
  cases c with
  | attach p =>
      left; simp only [step, exec, execAttach]; split_ifs <;> simp_all
  | detachSession p g =>
      left; simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p g =>
      left; simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p g r =>
      left; simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p g r =>
      left; simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot =>
      left; simp only [step, exec, execBind]; split_ifs <;> simp_all
  | detachHandle slot g =>
      left; simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      left; simp only [step, exec, execNewEpoch]; split_ifs <;> simp_all
  | submit p g hd j' =>
      left
      by_cases hg : SubmitGuard cfg s p g hd j'
      · have heq : step cfg s (.submit p g hd j') =
            { s with
                jobTicket := Function.update s.jobTicket j' (s.jobTicket j' + 1)
                jobState := Function.update s.jobState j' pending
                jobOwner := Function.update s.jobOwner j' (some (p, g, hd))
                jobPayload := Function.update s.jobPayload j' none
                confirmedTicket := Function.update s.confirmedTicket j' 0
                sealedPayload := Function.update s.sealedPayload j' none } := by
          simp only [step, exec_submit_of_guard (cfg := cfg) hg]
        rw [heq]
        by_cases h : j' = j
        · subst j'; simp [Function.update]
        · simp [Function.update, Ne.symm h, hp]
      · rw [step, exec_submit_error hg]; exact hp
  | complete j' ticket payload =>
      by_cases hg : CompleteGuard s j' ticket
      · have heq : step cfg s (.complete j' ticket payload) =
            { s with
                jobState := Function.update s.jobState j' done
                jobPayload := Function.update s.jobPayload j' (some payload)
                confirmedTicket := Function.update s.confirmedTicket j' ticket
                sealedPayload := Function.update s.sealedPayload j' (some payload) } := by
          simp only [step, exec_complete_of_guard (cfg := cfg) hg]
        rw [heq]
        by_cases h : j' = j
        · subst j'; right; simp [Function.update]
        · left; simp [Function.update, Ne.symm h, hp]
      · rw [step, exec_complete_error hg]; exact Or.inl hp
  | reclaimDone p g j' =>
      by_cases hg : ReclaimGuard s p g j'
      · have heq : step cfg s (.reclaimDone p g j') =
            { s with
                jobState := Function.update s.jobState j' idle
                jobOwner := Function.update s.jobOwner j' none
                jobPayload := Function.update s.jobPayload j' none
                confirmedTicket := Function.update s.confirmedTicket j' 0
                sealedPayload := Function.update s.sealedPayload j' none } := by
          simp only [step, exec_reclaimDone_of_guard (cfg := cfg) hg]
        by_cases h : j' = j
        · subst j'
          have hd : s.jobState j = done := hg.2.1
          rw [hp] at hd
          cases hd
        · left; rw [heq]; simp [Function.update, Ne.symm h, hp]
      · rw [step, exec_reclaimDone_error hg]; exact Or.inl hp
  | tryCommit p g j' =>
      by_cases hg : TryCommitGuard s p g j'
      · obtain ⟨hh, op, ho, hpay, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        by_cases h : j' = j
        · subst j'
          have hd : s.jobState j = done := hg.2.2.1
          rw [hp] at hd
          cases hd
        · left; rw [step, heq]; simp [Function.update, Ne.symm h, hp]
      · rw [step, exec_tryCommit_error hg]; exact Or.inl hp

/-- `pending` can leave the pending state only through an accepted `Complete` carrying
the current ticket of that job; the resulting state is `done`. -/
theorem pending_step_eq_done_iff (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {c : Cmd P R S J Op} {j : J}
    (hp : s.jobState j = pending) :
    (step cfg s c).jobState j = done ↔
      ∃ payload : Op, c = .complete j (s.jobTicket j) payload := by
  constructor
  · intro hd
    cases c with
    | attach p =>
        simp only [step, exec, execAttach] at hd
        split_ifs at hd <;> simp_all
    | detachSession p g =>
        simp only [step, exec, execDetachSession] at hd
        split_ifs at hd <;> simp_all
    | finishDrain p g =>
        simp only [step, exec, execFinishDrain] at hd
        split_ifs at hd <;> simp_all
    | register p g r =>
        simp only [step, exec, execRegister] at hd
        split_ifs at hd <;> simp_all
    | unregister p g r =>
        simp only [step, exec, execUnregister] at hd
        split_ifs at hd <;> simp_all
    | bind slot =>
        simp only [step, exec, execBind] at hd
        split_ifs at hd <;> simp_all
    | detachHandle slot g =>
        simp only [step, exec, execDetachHandle] at hd
        split_ifs at hd <;> simp_all
    | newEpoch =>
        simp only [step, exec, execNewEpoch] at hd
        split_ifs at hd <;> simp_all
    | submit p g hd' j' =>
        by_cases hg : SubmitGuard cfg s p g hd' j'
        · have heq : step cfg s (.submit p g hd' j') =
              { s with
                  jobTicket := Function.update s.jobTicket j' (s.jobTicket j' + 1)
                  jobState := Function.update s.jobState j' pending
                  jobOwner := Function.update s.jobOwner j' (some (p, g, hd'))
                  jobPayload := Function.update s.jobPayload j' none
                  confirmedTicket := Function.update s.confirmedTicket j' 0
                  sealedPayload := Function.update s.sealedPayload j' none } := by
            simp only [step, exec_submit_of_guard (cfg := cfg) hg]
          rw [heq] at hd
          by_cases h : j' = j
          · subst j'; simp [Function.update] at hd
          · simp [Function.update, Ne.symm h, hp] at hd
        · rw [step, exec_submit_error hg] at hd
          rw [hp] at hd
          cases hd
    | complete j' ticket payload =>
        by_cases h : j' = j
        · subst j'
          by_cases hg : CompleteGuard s j ticket
          · refine ⟨payload, ?_⟩
            have htk : s.jobTicket j = ticket := hg.2
            rw [htk]
          · rw [step, exec_complete_error hg] at hd
            rw [hp] at hd
            cases hd
        · have hstep : (step cfg s (.complete j' ticket payload)).jobState j = s.jobState j := by
            by_cases hg : CompleteGuard s j' ticket
            · have heq : step cfg s (.complete j' ticket payload) =
                  { s with
                      jobState := Function.update s.jobState j' done
                      jobPayload := Function.update s.jobPayload j' (some payload)
                      confirmedTicket := Function.update s.confirmedTicket j' ticket
                      sealedPayload := Function.update s.sealedPayload j' (some payload) } := by
                simp only [step, exec_complete_of_guard (cfg := cfg) hg]
              rw [heq]
              simp [Function.update, Ne.symm h]
            · rw [step, exec_complete_error hg]
          rw [hstep, hp] at hd
          cases hd
    | reclaimDone p g j' =>
        by_cases hg : ReclaimGuard s p g j'
        · by_cases h : j' = j
          · subst j'
            have hdone : s.jobState j = done := hg.2.1
            rw [hp] at hdone
            cases hdone
          · have heq : step cfg s (.reclaimDone p g j') =
                { s with
                    jobState := Function.update s.jobState j' idle
                    jobOwner := Function.update s.jobOwner j' none
                    jobPayload := Function.update s.jobPayload j' none
                    confirmedTicket := Function.update s.confirmedTicket j' 0
                    sealedPayload := Function.update s.sealedPayload j' none } := by
              simp only [step, exec_reclaimDone_of_guard (cfg := cfg) hg]
            rw [heq] at hd
            simp [Function.update, Ne.symm h, hp] at hd
        · rw [step, exec_reclaimDone_error hg] at hd
          rw [hp] at hd
          cases hd
    | tryCommit p g j' =>
        by_cases hg : TryCommitGuard s p g j'
        · by_cases h : j' = j
          · subst j'
            have hdone : s.jobState j = done := hg.2.2.1
            rw [hp] at hdone
            cases hdone
          · obtain ⟨hh, op, ho, hpay, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
            rw [step, heq] at hd
            simp [Function.update, Ne.symm h, hp] at hd
        · rw [step, exec_tryCommit_error hg] at hd
          rw [hp] at hd
          cases hd
  · rintro ⟨payload, rfl⟩
    have hg : CompleteGuard s j (s.jobTicket j) := ⟨hp, rfl⟩
    rw [step, exec_complete_of_guard (cfg := cfg) hg]
    simp

/-- A matching `Complete` on a pending job makes it `done` in the next state. -/
theorem complete_step_jobState_done (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {j : J} {payload : Op}
    (hp : s.jobState j = pending) :
    (step cfg s (.complete j (s.jobTicket j) payload)).jobState j = done := by
  have hg : CompleteGuard s j (s.jobTicket j) := ⟨hp, rfl⟩
  rw [step, exec_complete_of_guard (cfg := cfg) hg]
  simp

/-! ## Draining and session-generation facts for `Attach` -/

/-- A successful `Attach` (the real guard) sets the active generation to a positive
value. -/
theorem active_attach_step_pos (cfg : Config Op Sigma) {s : State P R S J Op Sigma} {p : P}
    (hg : AttachGuard cfg s p) : 0 < (step cfg s (.attach p)).active p := by
  have hs : step cfg s (.attach p) =
      { s with
          active := Function.update s.active p (s.sessGen p + 1)
          sessGen := Function.update s.sessGen p (s.sessGen p + 1)
          lastCommit := none } := by
    simp only [step, exec_attach_of_guard (cfg := cfg) hg]
  rw [hs]
  simp

/-- With `active p = 0`, every enabled step can only shrink `draining p`.  The only
command that inserts into a draining set is `DetachSession p g`, which requires
`active p = g > 0`; every other command leaves the set unchanged or (for
`FinishDrain p g`) erases one element. -/
theorem draining_step_subset_of_active_zero (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {p : P} {c : Cmd P R S J Op}
    (ha : s.active p = 0) :
    (step cfg s c).draining p ⊆ s.draining p := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]
      split_ifs <;> simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]
      split_ifs with hg
      · by_cases h : p' = p
        · subst p'
          have hact : s.active p = g := hg.2
          rw [ha] at hact
          omega
        · simp [Function.update, Ne.symm h]
      · simp
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]
      split_ifs with hg
      · by_cases h : p' = p
        · subst p'
          simp only [Function.update_self]
          exact Finset.erase_subset g (s.draining p)
        · simp [Function.update, Ne.symm h]
      · simp
  | register p' g r =>
      simp only [step, exec, execRegister]
      split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]
      split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]
      split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]
      split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]
      split_ifs <;> simp_all
  | submit p' g hd j =>
      simp only [step, exec, execSubmit]
      split_ifs <;> simp_all
  | complete j ticket payload =>
      simp only [step, exec, execComplete]
      split_ifs <;> simp_all
  | reclaimDone p' g j =>
      simp only [step, exec, execReclaimDone]
      split_ifs <;> simp_all
  | tryCommit p' g j =>
      by_cases hg : TryCommitGuard s p' g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

/-- If `active p = 0` before and after a step, `sessGen p` did not change: the only
command writing `sessGen` is `Attach p`, and a successful `Attach p` would make
`active p` positive. -/
theorem sessGen_step_eq_of_active_zero_next_zero (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {p : P} {c : Cmd P R S J Op}
    (_ha : s.active p = 0) (ha' : (step cfg s c).active p = 0) :
    (step cfg s c).sessGen p = s.sessGen p := by
  cases c with
  | attach p' =>
      by_cases hg : AttachGuard cfg s p'
      · have hs : step cfg s (.attach p') =
            { s with
                active := Function.update s.active p' (s.sessGen p' + 1)
                sessGen := Function.update s.sessGen p' (s.sessGen p' + 1)
                lastCommit := none } := by
          simp only [step, exec_attach_of_guard (cfg := cfg) hg]
        by_cases h : p' = p
        · subst p'
          rw [hs] at ha'
          simp only [Function.update_self] at ha'
          omega
        · rw [hs]
          simp [Function.update, Ne.symm h]
      · rw [step, exec_attach_error hg]
  | detachSession p' g =>
      exact sessGen_step_of_not_attach cfg s (.detachSession p' g)
        (fun _ hc => by cases hc) p
  | finishDrain p' g =>
      exact sessGen_step_of_not_attach cfg s (.finishDrain p' g)
        (fun _ hc => by cases hc) p
  | register p' g r =>
      exact sessGen_step_of_not_attach cfg s (.register p' g r)
        (fun _ hc => by cases hc) p
  | unregister p' g r =>
      exact sessGen_step_of_not_attach cfg s (.unregister p' g r)
        (fun _ hc => by cases hc) p
  | bind slot =>
      exact sessGen_step_of_not_attach cfg s (.bind slot)
        (fun _ hc => by cases hc) p
  | detachHandle slot g =>
      exact sessGen_step_of_not_attach cfg s (.detachHandle slot g)
        (fun _ hc => by cases hc) p
  | newEpoch =>
      exact sessGen_step_of_not_attach cfg s .newEpoch
        (fun _ hc => by cases hc) p
  | submit p' g hd j =>
      exact sessGen_step_of_not_attach cfg s (.submit p' g hd j)
        (fun _ hc => by cases hc) p
  | complete j ticket payload =>
      exact sessGen_step_of_not_attach cfg s (.complete j ticket payload)
        (fun _ hc => by cases hc) p
  | reclaimDone p' g j =>
      exact sessGen_step_of_not_attach cfg s (.reclaimDone p' g j)
        (fun _ hc => by cases hc) p
  | tryCommit p' g j =>
      exact sessGen_step_of_not_attach cfg s (.tryCommit p' g j)
        (fun _ hc => by cases hc) p

/-! ## `TryCommit`: stable gate, exact effect and immediate post-commit rejection -/

/-- A concrete witness making the real `TryCommitGuard` true: positive captured
generation, active matching session, done job, captured owner `(p,g,h)`, valid handle
`h`, and accepted payload `some op`. -/
def TryCommitGate (_cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (j : J) (h : Handle S) (op : Op) : Prop :=
  0 < g ∧ s.active p = g ∧ s.jobState j = done ∧
    s.jobOwner j = some (p, g, h) ∧ ValidHandle h s ∧ s.jobPayload j = some op

/-- The gate holds at every time from `N` onwards (with fixed `p, g, j, h, op`). -/
def StableTryCommitGate (cfg : Config Op Sigma) (st : Nat → State P R S J Op Sigma)
    (p : P) (g : Nat) (j : J) (h : Handle S) (op : Op) (N : Nat) : Prop :=
  ∀ n : Nat, N ≤ n → TryCommitGate cfg (st n) p g j h op

theorem tryCommitGate_imp_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op}
    (hg : TryCommitGate cfg s p g j h op) : TryCommitGuard s p g j := by
  rcases hg with ⟨hg0, hact, hdone, howner, hvalid, hpayload⟩
  refine ⟨hg0, hact, hdone, ?_⟩
  rw [howner, hpayload]
  simpa using hvalid

theorem enabled_tryCommit_of_gate {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op}
    (hg : TryCommitGate cfg s p g j h op) :
    Enabled cfg s (.tryCommit p g j) :=
  (enabled_tryCommit_iff cfg s p g j).mpr (tryCommitGate_imp_guard hg)

theorem enabled_tryCommit_of_stableGate {cfg : Config Op Sigma}
    {st : Nat → State P R S J Op Sigma} {p : P} {g : Nat} {j : J} {h : Handle S}
    {op : Op} {N : Nat} (h : StableTryCommitGate cfg st p g j h op N) :
    ∀ n : Nat, N ≤ n → Enabled cfg (st n) (.tryCommit p g j) :=
  fun n hn => enabled_tryCommit_of_gate (h n hn)

/-- Exact components untouched by a successful `TryCommit`: sessions, resources,
handles, epochs, tickets and every other job are framed; only `mem`, `lastCommit`,
the target job's state/owner/payload and the diagnostic ghosts change. -/
theorem tryCommit_step_frame (cfg : Config Op Sigma) {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J} (hg : TryCommitGuard s p g j) :
    (step cfg s (.tryCommit p g j)).active = s.active ∧
      (step cfg s (.tryCommit p g j)).sessGen = s.sessGen ∧
      (step cfg s (.tryCommit p g j)).draining = s.draining ∧
      (step cfg s (.tryCommit p g j)).dead = s.dead ∧
      (step cfg s (.tryCommit p g j)).owner = s.owner ∧
      (step cfg s (.tryCommit p g j)).live = s.live ∧
      (step cfg s (.tryCommit p g j)).gen = s.gen ∧
      (step cfg s (.tryCommit p g j)).epoch = s.epoch ∧
      (step cfg s (.tryCommit p g j)).jobTicket = s.jobTicket ∧
      (∀ x : J, x ≠ j → (step cfg s (.tryCommit p g j)).jobState x = s.jobState x) ∧
      (∀ x : J, x ≠ j → (step cfg s (.tryCommit p g j)).jobOwner x = s.jobOwner x) ∧
      (∀ x : J, x ≠ j → (step cfg s (.tryCommit p g j)).jobPayload x = s.jobPayload x) := by
  obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
  rw [step, heq]
  refine ⟨rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl, ?_, ?_, ?_⟩
  · intro x hx; simp [Function.update, hx]
  · intro x hx; simp [Function.update, hx]
  · intro x hx; simp [Function.update, hx]

/-- Exact post-state of an enabled `TryCommit` at time `n` of an execution, in terms of
the concrete gate data at that same time. -/
theorem tryCommit_effect_of_gate (cfg : Config Op Sigma) {s0 : State P R S J Op Sigma}
    {cmd : Nat → Cmd P R S J Op} {st : Nat → State P R S J Op Sigma}
    (hexec : Executes cfg s0 cmd st) {n : Nat} {p : P} {g : Nat} {j : J}
    {h : Handle S} {op : Op}
    (hcmd : cmd n = .tryCommit p g j)
    (hgate : TryCommitGate cfg (st n) p g j h op) :
    (st (n + 1)).mem = cfg.commit op (st n).mem ∧
      (st (n + 1)).lastCommit = some (p, g, h) ∧
      (st (n + 1)).jobState j = idle ∧
      (st (n + 1)).jobOwner j = none ∧
      (st (n + 1)).jobPayload j = none ∧
      (st (n + 1)).jobTicket j = (st n).jobTicket j ∧
      (st (n + 1)).active p = (st n).active p ∧
      (st (n + 1)).epoch = (st n).epoch ∧
      (st (n + 1)).sessGen = (st n).sessGen ∧
      (st (n + 1)).draining = (st n).draining ∧
      (st (n + 1)).live = (st n).live ∧
      (st (n + 1)).gen = (st n).gen ∧
      (st (n + 1)).owner = (st n).owner ∧
      (∀ x : J, x ≠ j → (st (n + 1)).jobState x = (st n).jobState x ∧
        (st (n + 1)).jobOwner x = (st n).jobOwner x ∧
        (st (n + 1)).jobPayload x = (st n).jobPayload x) := by
  rcases hgate with ⟨hg0, hact, hdone, howner, hvalid, hpayload⟩
  have hguard : TryCommitGuard (st n) p g j :=
    tryCommitGate_imp_guard (cfg := cfg) ⟨hg0, hact, hdone, howner, hvalid, hpayload⟩
  have heq := exec_tryCommit_of_parts (cfg := cfg) (s := st n) ⟨hg0, hact⟩ hdone howner hvalid hpayload
  have hst : st (n + 1) =
      { (st n) with
          mem := cfg.commit op (st n).mem
          lastCommit := some (p, g, h)
          jobState := Function.update (st n).jobState j idle
          jobOwner := Function.update (st n).jobOwner j none
          jobPayload := Function.update (st n).jobPayload j none
          confirmedTicket := Function.update (st n).confirmedTicket j 0
          sealedPayload := Function.update (st n).sealedPayload j none } := by
    rw [executes_step hexec, hcmd, step, heq]
  rw [hst]
  refine ⟨rfl, rfl, ?_, ?_, ?_, rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl, ?_⟩
  · simp
  · simp
  · simp
  · intro x hx
    simp [Function.update, hx]

/-- Immediately after a successful `TryCommit`, the same command is disabled and its
real reply is the explicit error `jobNotDone`: the job was moved to `idle` and its
owner/payload cleared, so no second commit can consume the same job ticket. -/
theorem tryCommit_after_commit_error (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {n : Nat} {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op}
    (hcmd : cmd n = .tryCommit p g j)
    (hgate : TryCommitGate cfg (st n) p g j h op) :
    (st (n + 1)).jobState j = idle ∧
      ¬ Enabled cfg (st (n + 1)) (.tryCommit p g j) ∧
      exec cfg (.tryCommit p g j) (st (n + 1)) =
        (st (n + 1), .Error .jobNotDone) := by
  have heff := tryCommit_effect_of_gate cfg hexec hcmd hgate
  rcases hgate with ⟨hg0, hact, hdone, howner, hvalid, hpayload⟩
  obtain ⟨hmem, hlast, hjob, hown, hpay, htk, hact_step, hepoch, hsess, hdrain, hlive,
    hgen, howner_step, hframe⟩ := heff
  have hidle : (st (n + 1)).jobState j = idle := hjob
  have hact' : 0 < g ∧ (st (n + 1)).active p = g := by
    refine ⟨hg0, ?_⟩
    rw [hact_step]
    exact hact
  refine ⟨hidle, ?_, ?_⟩
  · intro hen
    have hd : (st (n + 1)).jobState j = done :=
      (enabled_tryCommit_iff cfg (st (n + 1)) p g j).mp hen |>.2.2.1
    rw [hidle] at hd
    cases hd
  · exact tryCommit_error_jobNotDone (cfg := cfg) (s := st (n + 1)) hact'
      (by rw [hidle]; decide)

end Progress
