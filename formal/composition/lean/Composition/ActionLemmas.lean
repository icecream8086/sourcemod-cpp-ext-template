import Composition.Core

set_option linter.unusedSectionVars false

/-!
# Action guards, exact effects, frames and failure hygiene

This file proves the equations used by the C1--C8 coverage in `Safety.lean`.
Every action is total; `*_eq_self_of_not_guard` and its specializations are the
whole-state stutter theorem for invalid calls.  Guard-success equations describe
the exact updated structure.  Field lemmas state which parts are untouched.
-/

namespace Composition

variable {P S J Sigma Op : Type*} [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-! ## `Attach` -/

theorem attach_eq_self_of_active_ne_zero (s : State P S J Sigma) (p : P)
    (h : s.active p ≠ 0) : attach s p = s := by
  by_cases h0 : s.active p = 0
  · exact absurd h0 h
  · unfold attach
    rw [ite_eq_right h0]

theorem attach_eq_of_active_zero (s : State P S J Sigma) (p : P)
    (h : s.active p = 0) :
    attach s p =
      { s with
        active := Function.update s.active p (s.sessGen p + 1)
        sessGen := Function.update s.sessGen p (s.sessGen p + 1)
        lastCommit := none } := by
  simp [attach, h]

theorem attach_active_of_active_zero (s : State P S J Sigma) (p : P)
    (h : s.active p = 0) : (attach s p).active p = s.sessGen p + 1 := by
  simp [attach, h]

theorem attach_active_self (s : State P S J Sigma) (p : P) :
    (attach s p).active p = if s.active p = 0 then s.sessGen p + 1 else s.active p := by
  by_cases h : s.active p = 0 <;> simp [attach, h]

theorem attach_active_of_ne (s : State P S J Sigma) (p x : P) (hx : x ≠ p) :
    (attach s p).active x = s.active x := by
  by_cases h : s.active p = 0 <;> simp [attach, h, Function.update, hx]

theorem attach_sessGen_of_active_zero (s : State P S J Sigma) (p : P)
    (h : s.active p = 0) : (attach s p).sessGen p = s.sessGen p + 1 := by
  simp [attach, h]

theorem attach_sessGen_of_ne (s : State P S J Sigma) (p x : P) (hx : x ≠ p) :
    (attach s p).sessGen x = s.sessGen x := by
  by_cases h : s.active p = 0 <;> simp [attach, h, Function.update, hx]

theorem attach_live (s : State P S J Sigma) (p : P) :
    (attach s p).live = s.live := by
  by_cases h : s.active p = 0 <;> simp [attach, h]

theorem attach_gen (s : State P S J Sigma) (p : P) :
    (attach s p).gen = s.gen := by
  by_cases h : s.active p = 0 <;> simp [attach, h]

theorem attach_epoch (s : State P S J Sigma) (p : P) :
    (attach s p).epoch = s.epoch := by
  by_cases h : s.active p = 0 <;> simp [attach, h]

theorem attach_jobState (s : State P S J Sigma) (p : P) :
    (attach s p).jobState = s.jobState := by
  by_cases h : s.active p = 0 <;> simp [attach, h]

theorem attach_owner (s : State P S J Sigma) (p : P) :
    (attach s p).owner = s.owner := by
  by_cases h : s.active p = 0 <;> simp [attach, h]

theorem attach_mem (s : State P S J Sigma) (p : P) :
    (attach s p).mem = s.mem := by
  by_cases h : s.active p = 0 <;> simp [attach, h]

theorem attach_lastCommit_of_active_zero (s : State P S J Sigma) (p : P)
    (h : s.active p = 0) : (attach s p).lastCommit = none := by
  simp [attach, h]

theorem attach_lastCommit_of_active_ne_zero (s : State P S J Sigma) (p : P)
    (h : s.active p ≠ 0) : (attach s p).lastCommit = s.lastCommit := by
  rw [attach_eq_self_of_active_ne_zero s p h]

theorem attach_idempotent (s : State P S J Sigma) (p : P) :
    attach (attach s p) p = attach s p := by
  by_cases h : s.active p = 0
  · have hne : (attach s p).active p ≠ 0 := by
      rw [attach_active_of_active_zero s p h]
      omega
    exact attach_eq_self_of_active_ne_zero (attach s p) p hne
  · have hb : attach s p = s := attach_eq_self_of_active_ne_zero s p h
    rw [hb]
    exact hb

/-! ## `DetachSession` -/

theorem detachSession_eq_self_of_not_active (s : State P S J Sigma) (p : P) (g : Nat)
    (h : ¬ SessionActive s p g) : detachSession s p g = s := by
  by_cases hg : SessionActive s p g
  · exact absurd hg h
  · unfold detachSession
    rw [ite_eq_right hg]

theorem detachSession_eq_of_active (s : State P S J Sigma) (p : P) (g : Nat)
    (h : SessionActive s p g) :
    detachSession s p g =
      { s with
        active := Function.update s.active p 0
        lastCommit := none } := by
  simp [detachSession, h]

theorem detachSession_active_of_active (s : State P S J Sigma) (p : P) (g : Nat)
    (h : SessionActive s p g) : (detachSession s p g).active p = 0 := by
  simp [detachSession, h]

theorem detachSession_active_of_ne (s : State P S J Sigma) (p x : P) (g : Nat)
    (hx : x ≠ p) : (detachSession s p g).active x = s.active x := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h, Function.update, hx]

theorem detachSession_sessGen (s : State P S J Sigma) (p : P) (g : Nat) :
    (detachSession s p g).sessGen = s.sessGen := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h]

theorem detachSession_live (s : State P S J Sigma) (p : P) (g : Nat) :
    (detachSession s p g).live = s.live := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h]

theorem detachSession_gen (s : State P S J Sigma) (p : P) (g : Nat) :
    (detachSession s p g).gen = s.gen := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h]

theorem detachSession_epoch (s : State P S J Sigma) (p : P) (g : Nat) :
    (detachSession s p g).epoch = s.epoch := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h]

theorem detachSession_jobState (s : State P S J Sigma) (p : P) (g : Nat) :
    (detachSession s p g).jobState = s.jobState := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h]

theorem detachSession_owner (s : State P S J Sigma) (p : P) (g : Nat) :
    (detachSession s p g).owner = s.owner := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h]

theorem detachSession_mem (s : State P S J Sigma) (p : P) (g : Nat) :
    (detachSession s p g).mem = s.mem := by
  by_cases h : SessionActive s p g <;> simp [detachSession, h]

theorem detachSession_lastCommit_of_active (s : State P S J Sigma) (p : P) (g : Nat)
    (h : SessionActive s p g) : (detachSession s p g).lastCommit = none := by
  simp [detachSession, h]

theorem detachSession_lastCommit_of_not_active (s : State P S J Sigma) (p : P) (g : Nat)
    (h : ¬ SessionActive s p g) :
    (detachSession s p g).lastCommit = s.lastCommit := by
  rw [detachSession_eq_self_of_not_active s p g h]

theorem detachSession_idempotent (s : State P S J Sigma) (p : P) (g : Nat) :
    detachSession (detachSession s p g) p g = detachSession s p g := by
  by_cases h : SessionActive s p g
  · apply detachSession_eq_self_of_not_active
    intro hc
    have ha : (detachSession s p g).active p = 0 :=
      detachSession_active_of_active s p g h
    have hg : (detachSession s p g).active p = g := hc.2
    rw [ha] at hg
    have hpos : 0 < g := hc.1
    omega
  · have hb : detachSession s p g = s := detachSession_eq_self_of_not_active s p g h
    rw [hb]
    exact hb

/-! ## `Bind` -/

theorem bind_eq_self_of_live (s : State P S J Sigma) (slot : S)
    (h : s.live slot = true) : bind s slot = s := by
  simp [bind, h]

theorem bind_eq_of_live_false (s : State P S J Sigma) (slot : S)
    (h : s.live slot = false) :
    bind s slot =
      { s with
        live := Function.update s.live slot true
        gen := Function.update s.gen slot (s.gen slot + 1)
        lastCommit := none } := by
  simp [bind, h]

theorem bind_live_self_of_live_false (s : State P S J Sigma) (slot : S)
    (h : s.live slot = false) : (bind s slot).live slot = true := by
  simp [bind, h]

theorem bind_gen_self_of_live_false (s : State P S J Sigma) (slot : S)
    (h : s.live slot = false) : (bind s slot).gen slot = s.gen slot + 1 := by
  simp [bind, h]

theorem bind_gen_strict_of_live_false (s : State P S J Sigma) (slot : S)
    (h : s.live slot = false) : s.gen slot < (bind s slot).gen slot := by
  rw [bind_gen_self_of_live_false s slot h]
  omega

theorem bind_live_of_ne (s : State P S J Sigma) (slot x : S) (hx : x ≠ slot) :
    (bind s slot).live x = s.live x := by
  cases h : s.live slot <;> simp [bind, h, Function.update, hx]

theorem bind_gen_of_ne (s : State P S J Sigma) (slot x : S) (hx : x ≠ slot) :
    (bind s slot).gen x = s.gen x := by
  cases h : s.live slot <;> simp [bind, h, Function.update, hx]

theorem bind_active (s : State P S J Sigma) (slot : S) :
    (bind s slot).active = s.active := by
  cases h : s.live slot <;> simp [bind, h]

theorem bind_sessGen (s : State P S J Sigma) (slot : S) :
    (bind s slot).sessGen = s.sessGen := by
  cases h : s.live slot <;> simp [bind, h]

theorem bind_epoch (s : State P S J Sigma) (slot : S) :
    (bind s slot).epoch = s.epoch := by
  cases h : s.live slot <;> simp [bind, h]

theorem bind_jobState (s : State P S J Sigma) (slot : S) :
    (bind s slot).jobState = s.jobState := by
  cases h : s.live slot <;> simp [bind, h]

theorem bind_owner (s : State P S J Sigma) (slot : S) :
    (bind s slot).owner = s.owner := by
  cases h : s.live slot <;> simp [bind, h]

theorem bind_mem (s : State P S J Sigma) (slot : S) :
    (bind s slot).mem = s.mem := by
  cases h : s.live slot <;> simp [bind, h]

theorem bind_lastCommit_of_live_false (s : State P S J Sigma) (slot : S)
    (h : s.live slot = false) : (bind s slot).lastCommit = none := by
  simp [bind, h]

theorem bind_lastCommit_of_live (s : State P S J Sigma) (slot : S)
    (h : s.live slot = true) : (bind s slot).lastCommit = s.lastCommit := by
  rw [bind_eq_self_of_live s slot h]

theorem bind_gen_mono (s : State P S J Sigma) (slot x : S) :
    s.gen x ≤ (bind s slot).gen x := by
  by_cases hx : x = slot
  · subst hx
    cases h : s.live x
    · rw [bind_gen_self_of_live_false s x h]
      omega
    · rw [bind_eq_self_of_live s x h]
  · rw [bind_gen_of_ne s slot x hx]

theorem bind_idempotent (s : State P S J Sigma) (slot : S) :
    bind (bind s slot) slot = bind s slot := by
  by_cases h : s.live slot = false
  · exact bind_eq_self_of_live (bind s slot) slot
      (bind_live_self_of_live_false s slot h)
  · have ht : s.live slot = true := by
      cases hb : s.live slot with
      | false => exact absurd hb h
      | true => rfl
    have hb : bind s slot = s := bind_eq_self_of_live s slot ht
    rw [hb]
    exact hb

/-! ## `DetachHandle` -/

theorem detachHandle_eq_self_of_not_guard (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : ¬ (s.live slot = true ∧ s.gen slot = g ∧ 0 < g)) :
    detachHandle s slot g = s := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ 0 < g
  · exact absurd hg h
  · unfold detachHandle
    rw [ite_eq_right hg]

theorem detachHandle_eq_of_guard (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g) :
    detachHandle s slot g =
      { s with
        live := Function.update s.live slot false
        lastCommit := none } := by
  simp [detachHandle, h]

theorem detachHandle_eq_self_of_live_false (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : s.live slot = false) : detachHandle s slot g = s := by
  apply detachHandle_eq_self_of_not_guard
  simp [h]

theorem detachHandle_eq_self_of_gen_ne (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : s.gen slot ≠ g) : detachHandle s slot g = s := by
  apply detachHandle_eq_self_of_not_guard
  intro hg
  exact h hg.2.1

theorem detachHandle_eq_self_of_not_positive (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : ¬ 0 < g) : detachHandle s slot g = s := by
  apply detachHandle_eq_self_of_not_guard
  intro hg
  exact h hg.2.2

theorem detachHandle_live_self_of_guard (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g) :
    (detachHandle s slot g).live slot = false := by
  simp [detachHandle, h]

theorem detachHandle_live_of_ne (s : State P S J Sigma) (slot x : S) (g : Nat)
    (hx : x ≠ slot) : (detachHandle s slot g).live x = s.live x := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h, Function.update, hx]

theorem detachHandle_gen (s : State P S J Sigma) (slot : S) (g : Nat) :
    (detachHandle s slot g).gen = s.gen := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h]

theorem detachHandle_active (s : State P S J Sigma) (slot : S) (g : Nat) :
    (detachHandle s slot g).active = s.active := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h]

theorem detachHandle_sessGen (s : State P S J Sigma) (slot : S) (g : Nat) :
    (detachHandle s slot g).sessGen = s.sessGen := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h]

theorem detachHandle_epoch (s : State P S J Sigma) (slot : S) (g : Nat) :
    (detachHandle s slot g).epoch = s.epoch := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h]

theorem detachHandle_jobState (s : State P S J Sigma) (slot : S) (g : Nat) :
    (detachHandle s slot g).jobState = s.jobState := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h]

theorem detachHandle_owner (s : State P S J Sigma) (slot : S) (g : Nat) :
    (detachHandle s slot g).owner = s.owner := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h]

theorem detachHandle_mem (s : State P S J Sigma) (slot : S) (g : Nat) :
    (detachHandle s slot g).mem = s.mem := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g <;>
    simp [detachHandle, h]

theorem detachHandle_lastCommit_of_guard (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g) :
    (detachHandle s slot g).lastCommit = none := by
  simp [detachHandle, h]

theorem detachHandle_lastCommit_of_not_guard (s : State P S J Sigma) (slot : S) (g : Nat)
    (h : ¬ (s.live slot = true ∧ s.gen slot = g ∧ 0 < g)) :
    (detachHandle s slot g).lastCommit = s.lastCommit := by
  rw [detachHandle_eq_self_of_not_guard s slot g h]

theorem detachHandle_idempotent (s : State P S J Sigma) (slot : S) (g : Nat) :
    detachHandle (detachHandle s slot g) slot g = detachHandle s slot g := by
  by_cases h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g
  · exact detachHandle_eq_self_of_live_false (detachHandle s slot g) slot g
      (detachHandle_live_self_of_guard s slot g h)
  · have hb : detachHandle s slot g = s := detachHandle_eq_self_of_not_guard s slot g h
    rw [hb]
    exact hb

/-! ## `NewEpoch` -/

theorem newEpoch_live (s : State P S J Sigma) : (newEpoch s).live = s.live := rfl

theorem newEpoch_gen (s : State P S J Sigma) : (newEpoch s).gen = s.gen := rfl

theorem newEpoch_active (s : State P S J Sigma) : (newEpoch s).active = s.active := rfl

theorem newEpoch_sessGen (s : State P S J Sigma) : (newEpoch s).sessGen = s.sessGen := rfl

theorem newEpoch_epoch (s : State P S J Sigma) : (newEpoch s).epoch = s.epoch + 1 := rfl

theorem newEpoch_epoch_strict (s : State P S J Sigma) : s.epoch < (newEpoch s).epoch := by
  rw [newEpoch_epoch]
  omega

theorem newEpoch_jobState (s : State P S J Sigma) : (newEpoch s).jobState = s.jobState := rfl

theorem newEpoch_owner (s : State P S J Sigma) : (newEpoch s).owner = s.owner := rfl

theorem newEpoch_mem (s : State P S J Sigma) : (newEpoch s).mem = s.mem := rfl

theorem newEpoch_lastCommit (s : State P S J Sigma) : (newEpoch s).lastCommit = none := rfl

theorem not_validHandle_newEpoch_of_valid (s : State P S J Sigma) {h : Handle S}
    (hv : ValidHandle h s) : ¬ ValidHandle h (newEpoch s) := by
  intro hv'
  have he := hv'.2.2.2
  rw [newEpoch_epoch, hv.2.2.2] at he
  omega

/-! ## `Submit` -/

theorem submit_eq_self_of_not_guard (s : State P S J Sigma) (p : P) (g : Nat)
    (h : Handle S) (j : J)
    (hng : ¬ (SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s)) :
    submit s p g h j = s := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s
  · exact absurd hg hng
  · unfold submit
    rw [ite_eq_right hg]

theorem submit_eq_of_guard (s : State P S J Sigma) (p : P) (g : Nat)
    (h : Handle S) (j : J)
    (hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s) :
    submit s p g h j =
      { s with
        jobState := Function.update s.jobState j JobState.pending
        owner := Function.update s.owner j (some (p, g, h)) } := by
  simp [submit, hg]

theorem submit_jobState_self_of_guard (s : State P S J Sigma) (p : P) (g : Nat)
    (h : Handle S) (j : J)
    (hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s) :
    (submit s p g h j).jobState j = JobState.pending := by
  simp [submit, hg]

theorem submit_owner_self_of_guard (s : State P S J Sigma) (p : P) (g : Nat)
    (h : Handle S) (j : J)
    (hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s) :
    (submit s p g h j).owner j = some (p, g, h) := by
  simp [submit, hg]

theorem submit_jobState_of_ne (s : State P S J Sigma) (p : P) (g : Nat)
    (h : Handle S) (j x : J) (hx : x ≠ j) :
    (submit s p g h j).jobState x = s.jobState x := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg, Function.update, hx]

theorem submit_owner_of_ne (s : State P S J Sigma) (p : P) (g : Nat)
    (h : Handle S) (j x : J) (hx : x ≠ j) :
    (submit s p g h j).owner x = s.owner x := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg, Function.update, hx]

theorem submit_active (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    (submit s p g h j).active = s.active := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg]

theorem submit_sessGen (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    (submit s p g h j).sessGen = s.sessGen := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg]

theorem submit_live (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    (submit s p g h j).live = s.live := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg]

theorem submit_gen (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    (submit s p g h j).gen = s.gen := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg]

theorem submit_epoch (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    (submit s p g h j).epoch = s.epoch := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg]

theorem submit_mem (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    (submit s p g h j).mem = s.mem := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg]

theorem submit_lastCommit (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    (submit s p g h j).lastCommit = s.lastCommit := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s <;>
    simp [submit, hg]

theorem submit_idempotent (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    submit (submit s p g h j) p g h j = submit s p g h j := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s
  · apply submit_eq_self_of_not_guard
    intro h2
    have hpend : (submit s p g h j).jobState j = JobState.pending :=
      submit_jobState_self_of_guard s p g h j hg
    rw [hpend] at h2
    simp at h2
  · have hb : submit s p g h j = s := submit_eq_self_of_not_guard s p g h j hg
    rw [hb]
    exact hb

/-! ## `Complete` -/

theorem complete_eq_self_of_not_pending (s : State P S J Sigma) (j : J)
    (h : s.jobState j ≠ JobState.pending) : complete s j = s := by
  by_cases hg : s.jobState j = JobState.pending
  · exact absurd hg h
  · unfold complete
    rw [ite_eq_right hg]

theorem complete_eq_of_pending (s : State P S J Sigma) (j : J)
    (h : s.jobState j = JobState.pending) :
    complete s j = { s with jobState := Function.update s.jobState j JobState.done } := by
  simp [complete, h]

theorem complete_jobState_self_of_pending (s : State P S J Sigma) (j : J)
    (h : s.jobState j = JobState.pending) :
    (complete s j).jobState j = JobState.done := by
  simp [complete, h]

theorem complete_jobState_of_ne (s : State P S J Sigma) (j x : J) (hx : x ≠ j) :
    (complete s j).jobState x = s.jobState x := by
  by_cases h : s.jobState j = JobState.pending <;>
    simp [complete, h, Function.update, hx]

theorem complete_owner (s : State P S J Sigma) (j : J) :
    (complete s j).owner = s.owner := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_active (s : State P S J Sigma) (j : J) :
    (complete s j).active = s.active := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_sessGen (s : State P S J Sigma) (j : J) :
    (complete s j).sessGen = s.sessGen := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_live (s : State P S J Sigma) (j : J) :
    (complete s j).live = s.live := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_gen (s : State P S J Sigma) (j : J) :
    (complete s j).gen = s.gen := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_epoch (s : State P S J Sigma) (j : J) :
    (complete s j).epoch = s.epoch := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_mem (s : State P S J Sigma) (j : J) :
    (complete s j).mem = s.mem := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_lastCommit (s : State P S J Sigma) (j : J) :
    (complete s j).lastCommit = s.lastCommit := by
  by_cases h : s.jobState j = JobState.pending <;> simp [complete, h]

theorem complete_owner_self (s : State P S J Sigma) (j : J) :
    (complete s j).owner j = s.owner j := by
  rw [complete_owner]

theorem complete_idempotent (s : State P S J Sigma) (j : J) :
    complete (complete s j) j = complete s j := by
  by_cases h : s.jobState j = JobState.pending
  · apply complete_eq_self_of_not_pending
    have hdone : (complete s j).jobState j = JobState.done :=
      complete_jobState_self_of_pending s j h
    rw [hdone]
    simp
  · have hb : complete s j = s := complete_eq_self_of_not_pending s j h
    rw [hb]
    exact hb

/-! ## `ReclaimDone` -/

/-- The match predicate is exactly existence of an owner with the matching `(p,g)`. -/
theorem ownerMatches_iff (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    ownerMatches s p g j ↔ ∃ h : Handle S, s.owner j = some (p, g, h) := by
  unfold ownerMatches
  constructor
  · cases ho : s.owner j with
    | none => simp
    | some x =>
        rcases x with ⟨p', g', h⟩
        simp only [and_imp]
        rintro hp hg
        subst p'
        subst g'
        exact ⟨h, rfl⟩
  · rintro ⟨h, ho⟩
    rw [ho]
    exact ⟨rfl, rfl⟩

theorem reclaimDone_eq_self_of_not_guard (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : ¬ (s.jobState j = JobState.done ∧ ownerMatches s p g j)) :
    reclaimDone s p g j = s := by
  by_cases hg : s.jobState j = JobState.done ∧ ownerMatches s p g j
  · exact absurd hg h
  · unfold reclaimDone
    rw [ite_eq_right hg]

theorem reclaimDone_eq_of_guard (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j = JobState.done ∧ ownerMatches s p g j) :
    reclaimDone s p g j =
      { s with
        jobState := Function.update s.jobState j JobState.idle
        owner := Function.update s.owner j none } := by
  simp [reclaimDone, h]

theorem reclaimDone_jobState_self_of_guard (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j = JobState.done ∧ ownerMatches s p g j) :
    (reclaimDone s p g j).jobState j = JobState.idle := by
  simp [reclaimDone, h]

theorem reclaimDone_owner_self_of_guard (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j = JobState.done ∧ ownerMatches s p g j) :
    (reclaimDone s p g j).owner j = none := by
  simp [reclaimDone, h]

theorem reclaimDone_jobState_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (j x : J)
    (hx : x ≠ j) : (reclaimDone s p g j).jobState x = s.jobState x := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h, Function.update, hx]

theorem reclaimDone_owner_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (j x : J)
    (hx : x ≠ j) : (reclaimDone s p g j).owner x = s.owner x := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h, Function.update, hx]

theorem reclaimDone_eq_self_of_not_done (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j ≠ JobState.done) : reclaimDone s p g j = s := by
  apply reclaimDone_eq_self_of_not_guard
  intro hg
  exact h hg.1

theorem reclaimDone_eq_self_of_pending (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j = JobState.pending) : reclaimDone s p g j = s := by
  apply reclaimDone_eq_self_of_not_done
  rw [h]
  simp

theorem reclaimDone_eq_self_of_not_owner (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : ¬ ownerMatches s p g j) : reclaimDone s p g j = s := by
  apply reclaimDone_eq_self_of_not_guard
  intro hg
  exact h hg.2

theorem reclaimDone_active (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (reclaimDone s p g j).active = s.active := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h]

theorem reclaimDone_sessGen (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (reclaimDone s p g j).sessGen = s.sessGen := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h]

theorem reclaimDone_live (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (reclaimDone s p g j).live = s.live := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h]

theorem reclaimDone_gen (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (reclaimDone s p g j).gen = s.gen := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h]

theorem reclaimDone_epoch (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (reclaimDone s p g j).epoch = s.epoch := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h]

theorem reclaimDone_mem (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (reclaimDone s p g j).mem = s.mem := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h]

theorem reclaimDone_lastCommit (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (reclaimDone s p g j).lastCommit = s.lastCommit := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j <;>
    simp [reclaimDone, h]

theorem reclaimDone_idempotent (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    reclaimDone (reclaimDone s p g j) p g j = reclaimDone s p g j := by
  by_cases h : s.jobState j = JobState.done ∧ ownerMatches s p g j
  · apply reclaimDone_eq_self_of_not_done
    have hidle : (reclaimDone s p g j).jobState j = JobState.idle :=
      reclaimDone_jobState_self_of_guard s p g j h
    rw [hidle]
    simp
  · have hb : reclaimDone s p g j = s := reclaimDone_eq_self_of_not_guard s p g j h
    rw [hb]
    exact hb

/-! ## `TryCommit`: exact guard and conditional effect -/

/-- The complete gate expanded into the three SPEC conditions.  The owner supplies
the captured handle `h`; no current slot tuple is synthesized. -/
theorem commitGuard_iff (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    CommitGuard s p g j ↔
      SessionActive s p g ∧ s.jobState j = JobState.done ∧
        ∃ h : Handle S, s.owner j = some (p, g, h) ∧ ValidHandle h s := by
  unfold CommitGuard
  constructor
  · intro hgrd
    refine ⟨hgrd.1, hgrd.2.1, ?_⟩
    cases ho : s.owner j with
    | none => simp [ho] at hgrd
    | some x =>
        rcases x with ⟨p', g', h⟩
        simp only [ho] at hgrd
        rcases hgrd.2.2 with ⟨hp, hgg, hv⟩
        subst p'
        subst g'
        exact ⟨h, rfl, hv⟩
  · rintro ⟨hsess, hdone, h, ho, hv⟩
    refine ⟨hsess, hdone, ?_⟩
    rw [ho]
    exact ⟨rfl, rfl, hv⟩

/-- Build the gate from the explicit conditions and a captured owner. -/
theorem commitGuard_of_owner (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : Handle S) (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ValidHandle h s) :
    CommitGuard s p g j := by
  unfold CommitGuard
  rw [ho]
  exact ⟨hs, hj, rfl, rfl, hv⟩

theorem commitGuard_session {s : State P S J Sigma} {p : P} {g : Nat} {j : J}
    (hg : CommitGuard s p g j) : SessionActive s p g := hg.1

theorem commitGuard_job_done {s : State P S J Sigma} {p : P} {g : Nat} {j : J}
    (hg : CommitGuard s p g j) : s.jobState j = JobState.done := hg.2.1

theorem commitGuard_valid_of_owner {s : State P S J Sigma} {p : P} {g : Nat} {j : J}
    {h : Handle S} (hg : CommitGuard s p g j) (ho : s.owner j = some (p, g, h)) :
    ValidHandle h s := by
  unfold CommitGuard at hg
  rw [ho] at hg
  exact hg.2.2.2.2

/-- Successful `TryCommit`: exact whole-state effect.  The handle in `lastCommit`
is the one captured in the owner. -/
theorem tryCommit_eq_of_guard (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ValidHandle h s) :
    tryCommit commit s p g j op =
      { s with
        mem := commit op s.mem
        lastCommit := some (p, g, h)
        jobState := Function.update s.jobState j JobState.idle
        owner := Function.update s.owner j none } := by
  unfold tryCommit
  rw [ho]
  simp [hs, hj, hv]

theorem tryCommit_eq_of_commitGuard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (hg : CommitGuard s p g j) :
    ∃ h : Handle S, s.owner j = some (p, g, h) ∧ ValidHandle h s ∧
      tryCommit commit s p g j op =
        { s with
          mem := commit op s.mem
          lastCommit := some (p, g, h)
          jobState := Function.update s.jobState j JobState.idle
          owner := Function.update s.owner j none } := by
  obtain ⟨hs, hj, h, ho, hv⟩ := (commitGuard_iff s p g j).1 hg
  exact ⟨h, ho, hv, tryCommit_eq_of_guard commit s p g j op h hs hj ho hv⟩

theorem tryCommit_eq_self_of_not_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (hng : ¬ CommitGuard s p g j) : tryCommit commit s p g j op = s := by
  unfold tryCommit
  cases ho : s.owner j with
  | none => rfl
  | some x =>
      rcases x with ⟨p', g', h⟩
      by_cases hc : SessionActive s p g ∧ s.jobState j = JobState.done ∧
          p' = p ∧ g' = g ∧ ValidHandle h s
      · exfalso
        apply hng
        unfold CommitGuard
        rw [ho]
        exact ⟨hc.1, hc.2.1, hc.2.2.1, hc.2.2.2.1, hc.2.2.2.2⟩
      · simp [dite_eq_right hc]

theorem tryCommit_state_changes_iff_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) :
    tryCommit commit s p g j op ≠ s ↔ CommitGuard s p g j := by
  constructor
  · intro hne
    by_contra hng
    exact hne (tryCommit_eq_self_of_not_guard commit s p g j op hng)
  · intro hg
    obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    intro heqself
    have hjob := congrArg (fun st => st.jobState j) (heq.symm.trans heqself)
    have hdone : s.jobState j = JobState.done := (commitGuard_iff s p g j).1 hg |>.2.1
    rw [hdone] at hjob
    simp [Function.update] at hjob

theorem tryCommit_eq_self_iff_not_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) :
    tryCommit commit s p g j op = s ↔ ¬ CommitGuard s p g j := by
  constructor
  · intro heq hg
    exact (tryCommit_state_changes_iff_guard commit s p g j op).2 hg heq
  · intro hng
    exact tryCommit_eq_self_of_not_guard commit s p g j op hng

theorem tryCommit_eq_self_of_not_session (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (h : ¬ SessionActive s p g) : tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_guard
  intro hg
  exact h hg.1

theorem tryCommit_eq_self_of_g_zero (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (j : J) (op : Op) :
    tryCommit commit s p 0 j op = s := by
  apply tryCommit_eq_self_of_not_session
  intro hg
  have hpos : 0 < 0 := hg.1
  omega

theorem tryCommit_eq_self_of_active_zero (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (h : s.active p = 0) : tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_session
  intro hg
  have ha : s.active p = g := hg.2
  rw [h] at ha
  have hpos : 0 < g := hg.1
  omega

theorem tryCommit_eq_self_of_job_not_done (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (h : s.jobState j ≠ JobState.done) : tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_guard
  intro hg
  exact h hg.2.1

theorem tryCommit_eq_self_of_job_not_finished (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (h : s.jobState j = JobState.idle ∨ s.jobState j = JobState.pending) :
    tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_job_not_done
  rcases h with h | h <;> rw [h] <;> simp

theorem tryCommit_eq_self_of_owner_none (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (h : s.owner j = none) : tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_guard
  intro hg
  unfold CommitGuard at hg
  rw [h] at hg
  exact hg.2.2

/-- If the owner is captured as `(p',g',h')` but does not match `(p,g,ValidHandle h')`,
then `TryCommit(p,g,j,op)` is the whole-state identity. -/
theorem tryCommit_eq_self_of_owner_mismatch (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (p' : P) (g' : Nat) (h' : Handle S) (ho : s.owner j = some (p', g', h'))
    (hbad : ¬ (p' = p ∧ g' = g ∧ ValidHandle h' s)) :
    tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_guard
  intro hg
  unfold CommitGuard at hg
  rw [ho] at hg
  exact hbad ⟨hg.2.2.1, hg.2.2.2.1, hg.2.2.2.2⟩

theorem tryCommit_eq_self_of_not_valid (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (_hs : SessionActive s p g) (_hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ¬ ValidHandle h s) :
    tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_guard
  intro hg
  unfold CommitGuard at hg
  rw [ho] at hg
  exact hv hg.2.2.2.2

theorem tryCommit_eq_self_of_not_live (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hlive : s.live h.slot = false) :
    tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_valid commit s p g j op h hs hj ho
  intro hv
  unfold ValidHandle at hv
  rw [hlive] at hv
  cases hv.1

theorem tryCommit_eq_self_of_gen_ne (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hgen : s.gen h.slot ≠ h.gen) :
    tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_valid commit s p g j op h hs hj ho
  intro hv
  exact hgen hv.2.1

theorem tryCommit_eq_self_of_gen_zero (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hzero : h.gen = 0) :
    tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_valid commit s p g j op h hs hj ho
  intro hv
  unfold ValidHandle at hv
  rw [hzero] at hv
  omega

theorem tryCommit_eq_self_of_epoch_ne (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hep : s.epoch ≠ h.epoch) :
    tryCommit commit s p g j op = s := by
  apply tryCommit_eq_self_of_not_valid commit s p g j op h hs hj ho
  intro hv
  exact hep hv.2.2.2

theorem tryCommit_mem_of_guard (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ValidHandle h s) :
    (tryCommit commit s p g j op).mem = commit op s.mem := by
  rw [tryCommit_eq_of_guard commit s p g j op h hs hj ho hv]

theorem tryCommit_lastCommit_of_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ValidHandle h s) :
    (tryCommit commit s p g j op).lastCommit = some (p, g, h) := by
  rw [tryCommit_eq_of_guard commit s p g j op h hs hj ho hv]

theorem tryCommit_jobState_self_of_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ValidHandle h s) :
    (tryCommit commit s p g j op).jobState j = JobState.idle := by
  rw [tryCommit_eq_of_guard commit s p g j op h hs hj ho hv]
  simp [Function.update]

theorem tryCommit_owner_self_of_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ValidHandle h s) :
    (tryCommit commit s p g j op).owner j = none := by
  rw [tryCommit_eq_of_guard commit s p g j op h hs hj ho hv]
  simp [Function.update]

theorem tryCommit_mem_of_not_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (hng : ¬ CommitGuard s p g j) : (tryCommit commit s p g j op).mem = s.mem := by
  rw [tryCommit_eq_self_of_not_guard commit s p g j op hng]

theorem tryCommit_lastCommit_of_not_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (hng : ¬ CommitGuard s p g j) :
    (tryCommit commit s p g j op).lastCommit = s.lastCommit := by
  rw [tryCommit_eq_self_of_not_guard commit s p g j op hng]

theorem tryCommit_active (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    (tryCommit commit s p g j op).active = s.active := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]

theorem tryCommit_sessGen (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    (tryCommit commit s p g j op).sessGen = s.sessGen := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]

theorem tryCommit_live (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    (tryCommit commit s p g j op).live = s.live := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]

theorem tryCommit_gen (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    (tryCommit commit s p g j op).gen = s.gen := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]

theorem tryCommit_epoch (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    (tryCommit commit s p g j op).epoch = s.epoch := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]

theorem tryCommit_jobState_of_ne (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j x : J) (op : Op) (hx : x ≠ j) :
    (tryCommit commit s p g j op).jobState x = s.jobState x := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
    simp [Function.update, hx]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]

theorem tryCommit_owner_of_ne (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j x : J) (op : Op) (hx : x ≠ j) :
    (tryCommit commit s p g j op).owner x = s.owner x := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
    simp [Function.update, hx]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]

theorem tryCommit_idempotent (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    tryCommit commit (tryCommit commit s p g j op) p g j op =
      tryCommit commit s p g j op := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
    apply tryCommit_eq_self_of_owner_none
    simp [Function.update]
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]
    exact tryCommit_eq_self_of_not_guard commit s p g j op hg

end Composition
