import Callbacks.Invariant

set_option linter.unusedSectionVars false

/-!
# K2/K3 lifecycle: monotone counters, strict increments and permanent invalidation

* `sessGen`, `gen`, `epoch` and `jobTicket` are monotone on every single step, every
  finite `run`, and every CSLib `MTr` execution.
* A successful `Attach`, `Bind`, `NewEpoch`, `Submit` strictly increments its
  counter; all other commands do not.
* `DeadHandle` (`gen ≥ hd.gen` and `live → hd.gen < gen`) is preserved by every
  command; once a valid handle is detached, it can never become valid again.
  Similarly `hd.epoch < s.epoch` is permanent; after a successful `NewEpoch` it
  holds forever for an old handle.
-/

namespace Callbacks

open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Single-step monotonicity -/

theorem sessGen_step_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) (p : P) :
    s.sessGen p ≤ (step cfg s c).sessGen p := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]
      split_ifs with hg
      · simp only [Function.update]
        by_cases h : p = p'
        · subst h; simp
        · simp [h]
      · simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]; split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]; split_ifs <;> simp_all
  | submit p' g h j =>
      simp only [step, exec, execSubmit]; split_ifs <;> simp_all
  | complete j ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j =>
      by_cases hg : TryCommitGuard s p' g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

theorem gen_step_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) (slot : S) :
    s.gen slot ≤ (step cfg s c).gen slot := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]; split_ifs <;> simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot' =>
      simp only [step, exec, execBind]
      split_ifs with hg
      · simp only [Function.update]
        by_cases h : slot = slot'
        · subst h; simp
        · simp [h]
      · simp_all
  | detachHandle slot' g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]; split_ifs <;> simp_all
  | submit p' g h j =>
      simp only [step, exec, execSubmit]; split_ifs <;> simp_all
  | complete j ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j =>
      by_cases hg : TryCommitGuard s p' g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

theorem epoch_step_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : s.epoch ≤ (step cfg s c).epoch := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]; split_ifs <;> simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]; split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]
      split_ifs with hg
      · simp only; omega
      · simp_all
  | submit p' g h j =>
      simp only [step, exec, execSubmit]; split_ifs <;> simp_all
  | complete j ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j =>
      by_cases hg : TryCommitGuard s p' g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

theorem ticket_step_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) (j : J) :
    s.jobTicket j ≤ (step cfg s c).jobTicket j := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]; split_ifs <;> simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]; split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]; split_ifs <;> simp_all
  | submit p' g h j' =>
      simp only [step, exec, execSubmit]
      split_ifs with hg
      · simp only [Function.update]
        by_cases h : j = j'
        · subst h; simp
        · simp [h]
      · simp_all
  | complete j' ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j' =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j' =>
      by_cases hg : TryCommitGuard s p' g j'
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

/-! ## Non-incrementing commands leave the counter unchanged -/

theorem sessGen_step_of_not_attach (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) (hc : ∀ p : P, c ≠ .attach p) (p : P) :
    (step cfg s c).sessGen p = s.sessGen p := by
  cases c with
  | attach p' => exact absurd rfl (hc p')
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]; split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]; split_ifs <;> simp_all
  | submit p' g h j =>
      simp only [step, exec, execSubmit]; split_ifs <;> simp_all
  | complete j ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j =>
      by_cases hg : TryCommitGuard s p' g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

theorem gen_step_of_not_bind (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) (hc : ∀ slot : S, c ≠ .bind slot) (slot : S) :
    (step cfg s c).gen slot = s.gen slot := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]; split_ifs <;> simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot' => exact absurd rfl (hc slot')
  | detachHandle slot' g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]; split_ifs <;> simp_all
  | submit p' g h j =>
      simp only [step, exec, execSubmit]; split_ifs <;> simp_all
  | complete j ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j =>
      by_cases hg : TryCommitGuard s p' g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

theorem epoch_step_of_not_newEpoch (cfg : Config Op Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op) (hc : c ≠ .newEpoch) :
    (step cfg s c).epoch = s.epoch := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]; split_ifs <;> simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]; split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch => exact absurd rfl hc
  | submit p' g h j =>
      simp only [step, exec, execSubmit]; split_ifs <;> simp_all
  | complete j ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j =>
      by_cases hg : TryCommitGuard s p' g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

theorem ticket_step_of_not_submit (cfg : Config Op Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op)
    (hc : ∀ (p : P) (g : Nat) (h : Handle S) (j : J), c ≠ .submit p g h j) (j : J) :
    (step cfg s c).jobTicket j = s.jobTicket j := by
  cases c with
  | attach p' =>
      simp only [step, exec, execAttach]; split_ifs <;> simp_all
  | detachSession p' g =>
      simp only [step, exec, execDetachSession]; split_ifs <;> simp_all
  | finishDrain p' g =>
      simp only [step, exec, execFinishDrain]; split_ifs <;> simp_all
  | register p' g r =>
      simp only [step, exec, execRegister]; split_ifs <;> simp_all
  | unregister p' g r =>
      simp only [step, exec, execUnregister]; split_ifs <;> simp_all
  | bind slot =>
      simp only [step, exec, execBind]; split_ifs <;> simp_all
  | detachHandle slot g =>
      simp only [step, exec, execDetachHandle]; split_ifs <;> simp_all
  | newEpoch =>
      simp only [step, exec, execNewEpoch]; split_ifs <;> simp_all
  | submit p' g h j' => exact absurd rfl (hc p' g h j')
  | complete j' ticket payload =>
      simp only [step, exec, execComplete]; split_ifs <;> simp_all
  | reclaimDone p' g j' =>
      simp only [step, exec, execReclaimDone]; split_ifs <;> simp_all
  | tryCommit p' g j' =>
      by_cases hg : TryCommitGuard s p' g j'
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        rw [step, heq]
      · rw [step, exec_tryCommit_error hg]

/-! ## Strict increments -/

theorem attach_sessGen_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {p : P}
    (hg : AttachGuard cfg s p) :
    (step cfg s (.attach p)).sessGen p = s.sessGen p + 1 := by
  have hs : step cfg s (.attach p) =
      { s with
          active := Function.update s.active p (s.sessGen p + 1)
          sessGen := Function.update s.sessGen p (s.sessGen p + 1)
          lastCommit := none } := by
    simp only [step, exec_attach_of_guard hg]
  rw [hs]
  simp

theorem bind_gen_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {slot : S}
    (hg : BindGuard cfg s slot) :
    (step cfg s (.bind slot)).gen slot = s.gen slot + 1 := by
  have hs : step cfg s (.bind slot) =
      { s with
          live := Function.update s.live slot true
          gen := Function.update s.gen slot (s.gen slot + 1)
          lastCommit := none } := by
    simp only [step, exec_bind_of_guard hg]
  rw [hs]
  simp

theorem newEpoch_epoch_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hg : NewEpochGuard cfg s) :
    (step cfg s .newEpoch).epoch = s.epoch + 1 := by
  have hs : step cfg s .newEpoch =
      { s with epoch := s.epoch + 1, lastCommit := none } := by
    simp only [step, exec_newEpoch_of_guard hg]
  rw [hs]

theorem submit_ticket_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J} (hg : SubmitGuard cfg s p g h j) :
    (step cfg s (.submit p g h j)).jobTicket j = s.jobTicket j + 1 := by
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
  simp

theorem submit_reply_ticket {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J} (hg : SubmitGuard cfg s p g h j) :
    reply cfg s (.submit p g h j) = .Ok (some (s.jobTicket j + 1)) := by
  simp only [reply, exec_submit_of_guard hg]

/-! ## Monotonicity on `run` and CSLib `MTr` -/

theorem sessGen_run_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) (p : P) :
    s.sessGen p ≤ (run cfg s cmds).sessGen p := by
  induction cmds generalizing s with
  | nil => simp [run]
  | cons c cs ih =>
      have h1 := sessGen_step_mono cfg s c p
      have h2 := ih (step cfg s c)
      simpa [run] using le_trans h1 h2

theorem gen_run_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) (slot : S) :
    s.gen slot ≤ (run cfg s cmds).gen slot := by
  induction cmds generalizing s with
  | nil => simp [run]
  | cons c cs ih =>
      have h1 := gen_step_mono cfg s c slot
      have h2 := ih (step cfg s c)
      simpa [run] using le_trans h1 h2

theorem epoch_run_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) :
    s.epoch ≤ (run cfg s cmds).epoch := by
  induction cmds generalizing s with
  | nil => simp [run]
  | cons c cs ih =>
      have h1 := epoch_step_mono cfg s c
      have h2 := ih (step cfg s c)
      simpa [run] using le_trans h1 h2

theorem ticket_run_mono (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) (j : J) :
    s.jobTicket j ≤ (run cfg s cmds).jobTicket j := by
  induction cmds generalizing s with
  | nil => simp [run]
  | cons c cs ih =>
      have h1 := ticket_step_mono cfg s c j
      have h2 := ih (step cfg s c)
      simpa [run] using le_trans h1 h2

theorem sessGen_mtr_mono (cfg : Config Op Sigma) {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) (p : P) :
    s.sessGen p ≤ t.sessGen p := by
  have ht : t = run cfg s cmds := mtr_eq_run cfg h
  subst ht
  exact sessGen_run_mono cfg s cmds p

theorem gen_mtr_mono (cfg : Config Op Sigma) {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) (slot : S) :
    s.gen slot ≤ t.gen slot := by
  have ht : t = run cfg s cmds := mtr_eq_run cfg h
  subst ht
  exact gen_run_mono cfg s cmds slot

theorem epoch_mtr_mono (cfg : Config Op Sigma) {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) :
    s.epoch ≤ t.epoch := by
  have ht : t = run cfg s cmds := mtr_eq_run cfg h
  subst ht
  exact epoch_run_mono cfg s cmds

theorem ticket_mtr_mono (cfg : Config Op Sigma) {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) (j : J) :
    s.jobTicket j ≤ t.jobTicket j := by
  have ht : t = run cfg s cmds := mtr_eq_run cfg h
  subst ht
  exact ticket_run_mono cfg s cmds j

/-! ## Permanent handle invalidation -/

/-- Once this predicate holds, the handle can never be valid again. -/
def DeadHandle (hd : Handle S) (s : State P R S J Op Sigma) : Prop :=
  hd.gen ≤ s.gen hd.slot ∧ (s.live hd.slot = true → hd.gen < s.gen hd.slot)

theorem not_validHandle_of_dead {hd : Handle S} {s : State P R S J Op Sigma}
    (h : DeadHandle hd s) : ¬ ValidHandle hd s := by
  intro hv
  have hlt := h.2 hv.1
  have heq := hv.2.1
  omega

theorem deadHandle_congr {hd : Handle S} {s t : State P R S J Op Sigma}
    (h : DeadHandle hd s) (hlive : t.live hd.slot = s.live hd.slot)
    (hgen : t.gen hd.slot = s.gen hd.slot) : DeadHandle hd t := by
  unfold DeadHandle at h ⊢
  rw [hlive, hgen]
  exact h

theorem deadHandle_step {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {hd : Handle S} (h : DeadHandle hd s) (c : Cmd P R S J Op) :
    DeadHandle hd (step cfg s c) := by
  cases c with
  | attach p =>
      by_cases hg : AttachGuard cfg s p
      · have hs : step cfg s (.attach p) =
            { s with
                active := Function.update s.active p (s.sessGen p + 1)
                sessGen := Function.update s.sessGen p (s.sessGen p + 1)
                lastCommit := none } := by
          simp only [step, exec_attach_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_attach_error hg]
        exact h
  | detachSession p g =>
      by_cases hg : DetachSessionGuard s p g
      · have hs : step cfg s (.detachSession p g) =
            { s with
                active := Function.update s.active p 0
                owner := Function.update s.owner p
                  (fun r => if s.owner p r = g then 0 else s.owner p r)
                draining := Function.update s.draining p (insert g (s.draining p))
                lastCommit := none } := by
          simp only [step, exec_detachSession_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_detachSession_error hg]
        exact h
  | finishDrain p g =>
      by_cases hg : FinishDrainGuard s p g
      · have hs : step cfg s (.finishDrain p g) =
            { s with
                draining := Function.update s.draining p ((s.draining p).erase g)
                dead := Function.update s.dead p (insert g (s.dead p)) } := by
          simp only [step, exec_finishDrain_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_finishDrain_error hg]
        exact h
  | register p g r =>
      by_cases hg : RegisterGuard s p g r
      · have hs : step cfg s (.register p g r) =
            { s with owner := updateOwner s.owner p r g } := by
          simp only [step, exec_register_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_register_error hg]
        exact h
  | unregister p g r =>
      by_cases hg : UnregisterGuard s p g r
      · have hs : step cfg s (.unregister p g r) =
            { s with owner := updateOwner s.owner p r 0 } := by
          simp only [step, exec_unregister_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_unregister_error hg]
        exact h
  | bind slot =>
      by_cases hg : BindGuard cfg s slot
      · have hs : step cfg s (.bind slot) =
            { s with
                live := Function.update s.live slot true
                gen := Function.update s.gen slot (s.gen slot + 1)
                lastCommit := none } := by
          simp only [step, exec_bind_of_guard hg]
        rw [hs]
        unfold DeadHandle at h ⊢
        by_cases hx : hd.slot = slot
        · rw [hx] at h ⊢
          refine ⟨?_, ?_⟩
          · simp only [Function.update_self]; omega
          · intro _; simp only [Function.update_self]; omega
        · simpa [Function.update, hx] using h
      · rw [step, exec_bind_error hg]
        exact h
  | detachHandle slot g =>
      by_cases hg : DetachHandleGuard s slot g
      · have hs : step cfg s (.detachHandle slot g) =
            { s with
                live := Function.update s.live slot false
                lastCommit := none } := by
          simp only [step, exec_detachHandle_of_guard hg]
        rw [hs]
        unfold DeadHandle at h ⊢
        by_cases hx : hd.slot = slot
        · rw [hx] at h ⊢
          refine ⟨h.1, ?_⟩
          intro hl
          simp only [Function.update_self] at hl
          cases hl
        · simpa [Function.update, hx] using h
      · rw [step, exec_detachHandle_error hg]
        exact h
  | newEpoch =>
      by_cases hg : NewEpochGuard cfg s
      · have hs : step cfg s .newEpoch =
            { s with epoch := s.epoch + 1, lastCommit := none } := by
          simp only [step, exec_newEpoch_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_newEpoch_error hg]
        exact h
  | submit p g hsub j =>
      by_cases hg : SubmitGuard cfg s p g hsub j
      · have hs : step cfg s (.submit p g hsub j) =
            { s with
                jobTicket := Function.update s.jobTicket j (s.jobTicket j + 1)
                jobState := Function.update s.jobState j pending
                jobOwner := Function.update s.jobOwner j (some (p, g, hsub))
                jobPayload := Function.update s.jobPayload j none
                confirmedTicket := Function.update s.confirmedTicket j 0
                sealedPayload := Function.update s.sealedPayload j none } := by
          simp only [step, exec_submit_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_submit_error hg]
        exact h
  | complete j ticket payload =>
      by_cases hg : CompleteGuard s j ticket
      · have hs : step cfg s (.complete j ticket payload) =
            { s with
                jobState := Function.update s.jobState j done
                jobPayload := Function.update s.jobPayload j (some payload)
                confirmedTicket := Function.update s.confirmedTicket j ticket
                sealedPayload := Function.update s.sealedPayload j (some payload) } := by
          simp only [step, exec_complete_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_complete_error hg]
        exact h
  | reclaimDone p g j =>
      by_cases hg : ReclaimGuard s p g j
      · have hs : step cfg s (.reclaimDone p g j) =
            { s with
                jobState := Function.update s.jobState j idle
                jobOwner := Function.update s.jobOwner j none
                jobPayload := Function.update s.jobPayload j none
                confirmedTicket := Function.update s.confirmedTicket j 0
                sealedPayload := Function.update s.sealedPayload j none } := by
          simp only [step, exec_reclaimDone_of_guard hg]
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_reclaimDone_error hg]
        exact h
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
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
        rw [hs]
        exact deadHandle_congr h rfl rfl
      · rw [step, exec_tryCommit_error hg]
        exact h

theorem deadHandle_run {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {hd : Handle S} (h : DeadHandle hd s) (cmds : List (Cmd P R S J Op)) :
    DeadHandle hd (run cfg s cmds) := by
  induction cmds generalizing s with
  | nil => simpa [run] using h
  | cons c cs ih =>
      have h1 := deadHandle_step (cfg := cfg) h c
      have h2 := ih h1
      simpa [run] using h2

theorem deadHandle_mtr {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) {hd : Handle S}
    (hh : DeadHandle hd s) : DeadHandle hd t := by
  have ht : t = run cfg s cmds := mtr_eq_run cfg h
  subst ht
  exact deadHandle_run hh cmds

/-- After detaching a currently valid handle, it can never become valid again
(arbitrary finite executions from the post-detach state). -/
theorem deadHandle_after_detach {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {hd : Handle S} (hv : ValidHandle hd s) :
    DeadHandle hd (step cfg s (.detachHandle hd.slot hd.gen)) := by
  have hg : DetachHandleGuard s hd.slot hd.gen := ⟨hv.1, hv.2.1, hv.2.2.1⟩
  have hs : step cfg s (.detachHandle hd.slot hd.gen) =
      { s with
          live := Function.update s.live hd.slot false
          lastCommit := none } := by
    simp only [step, exec_detachHandle_of_guard hg]
  rw [hs]
  unfold DeadHandle
  constructor
  · exact le_of_eq hv.2.1.symm
  · intro hl
    simp only [Function.update_self] at hl
    cases hl

theorem after_detachHandle_never_valid {cfg : Config Op Sigma}
    {s t : State P R S J Op Sigma} {hd : Handle S} (hv : ValidHandle hd s)
    {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg).MTr (step cfg s (.detachHandle hd.slot hd.gen)) cmds t) :
    ¬ ValidHandle hd t :=
  not_validHandle_of_dead (deadHandle_mtr h (deadHandle_after_detach hv))

/-- Once the epoch is strictly above a handle's captured epoch it stays there and the
handle is invalid. -/
theorem epochAbove_step {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {hd : Handle S} (h : hd.epoch < s.epoch) (c : Cmd P R S J Op) :
    hd.epoch < (step cfg s c).epoch :=
  lt_of_lt_of_le h (epoch_step_mono cfg s c)

theorem epochAbove_run {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {hd : Handle S} (h : hd.epoch < s.epoch) (cmds : List (Cmd P R S J Op)) :
    hd.epoch < (run cfg s cmds).epoch := by
  induction cmds generalizing s with
  | nil => simpa [run] using h
  | cons c cs ih =>
      exact ih (epochAbove_step h c)

theorem epochAbove_mtr {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) {hd : Handle S}
    (he : hd.epoch < s.epoch) : hd.epoch < t.epoch := by
  have ht : t = run cfg s cmds := mtr_eq_run cfg h
  subst ht
  exact epochAbove_run he cmds

theorem not_validHandle_of_epochAbove {hd : Handle S} {s : State P R S J Op Sigma}
    (h : hd.epoch < s.epoch) : ¬ ValidHandle hd s := by
  intro hv
  have := hv.2.2.2
  omega

theorem epochAbove_after_newEpoch {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {hd : Handle S} (hg : NewEpochGuard cfg s) (hv : ValidHandle hd s) :
    hd.epoch < (step cfg s .newEpoch).epoch := by
  have hs : step cfg s .newEpoch =
      { s with epoch := s.epoch + 1, lastCommit := none } := by
    simp only [step, exec_newEpoch_of_guard hg]
  rw [hs]
  show hd.epoch < s.epoch + 1
  have := hv.2.2.2
  omega

theorem after_newEpoch_never_valid {cfg : Config Op Sigma}
    {s t : State P R S J Op Sigma} {hd : Handle S} (hg : NewEpochGuard cfg s)
    (hv : ValidHandle hd s) {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg).MTr (step cfg s .newEpoch) cmds t) :
    ¬ ValidHandle hd t :=
  not_validHandle_of_epochAbove (epochAbove_mtr h (epochAbove_after_newEpoch hg hv))

/-- An old session token below the current high-water generation can never become
active again on any continuation. -/
theorem stale_session_never_active {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (hi : Inv cfg s) (h : (lts cfg).MTr s cmds t)
    {p : P} {g : Nat} (hgt : g < s.sessGen p) : ¬ SessionActive t p g := by
  intro hs
  have hinv := execution_inv cfg h hi
  have hmono := sessGen_mtr_mono cfg h p
  have hpos : 0 < t.active p := by omega
  have hact := hinv.active_eq_sessGen_of_pos hpos
  omega

end Callbacks
