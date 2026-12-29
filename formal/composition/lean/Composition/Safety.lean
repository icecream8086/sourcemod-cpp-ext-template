import Composition.Invariant

set_option linter.unusedSectionVars false

/-!
# C1--C8: named safety, frame and non-backdoor theorems

This file states the acceptance-facing aliases for SPEC section 4.  The reusable
action equations live in `ActionLemmas.lean`; the arbitrary-finite-execution
invariant lives in `Invariant.lean`.  C1--C4 hold on every state reachable from
`State.init`; C5/C6 are unconditional whole-state stutter equations for a stale
session or invalid captured handle; C7 shows only `TryCommit` can change `mem`;
C8 is the family of failed/stuttering and idempotence equations.
-/

namespace Composition

variable {P S J Sigma Op : Type*} [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-! ## Predicate expansions and accounting (C1--C4) -/

theorem sessionActive_iff (s : State P S J Sigma) (p : P) (g : Nat) :
    SessionActive s p g ↔ 0 < g ∧ s.active p = g := Iff.rfl

theorem validHandle_iff (h : Handle S) (s : State P S J Sigma) :
    ValidHandle h s ↔
      s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen ∧ s.epoch = h.epoch :=
  Iff.rfl

theorem validHandle_live {h : Handle S} {s : State P S J Sigma}
    (hv : ValidHandle h s) : s.live h.slot = true := hv.1

theorem validHandle_gen {h : Handle S} {s : State P S J Sigma}
    (hv : ValidHandle h s) : s.gen h.slot = h.gen := hv.2.1

theorem validHandle_gen_pos {h : Handle S} {s : State P S J Sigma}
    (hv : ValidHandle h s) : 0 < h.gen := hv.2.2.1

theorem validHandle_epoch {h : Handle S} {s : State P S J Sigma}
    (hv : ValidHandle h s) : s.epoch = h.epoch := hv.2.2.2

theorem not_validHandle_of_live_false {h : Handle S} {s : State P S J Sigma}
    (hl : s.live h.slot = false) : ¬ ValidHandle h s := by
  intro hv
  unfold ValidHandle at hv
  rw [hl] at hv
  cases hv.1

theorem not_validHandle_of_gen_ne {h : Handle S} {s : State P S J Sigma}
    (hg : s.gen h.slot ≠ h.gen) : ¬ ValidHandle h s := by
  intro hv
  exact hg hv.2.1

theorem not_validHandle_of_gen_zero {h : Handle S} {s : State P S J Sigma}
    (hz : h.gen = 0) : ¬ ValidHandle h s := by
  intro hv
  have hp := hv.2.2.1
  omega

theorem not_validHandle_of_epoch_ne {h : Handle S} {s : State P S J Sigma}
    (he : s.epoch ≠ h.epoch) : ¬ ValidHandle h s := by
  intro hv
  exact he hv.2.2.2

/-- C1, state part: every active value is either absent (`0`) or the issued
`sessGen`; an active session is positive. -/
theorem session_accounting {s : State P S J Sigma} (hi : Inv s) (p : P) :
    s.active p = 0 ∨ s.active p = s.sessGen p :=
  hi.active_accounting p

/-- C1: the session-active predicate is exactly positive and current. -/
theorem session_accounting_of_sessionActive {s : State P S J Sigma} {p : P} {g : Nat}
    (hs : SessionActive s p g) : 0 < g ∧ s.active p = g := hs

/-- C2: live slots have positive generation on reachable states. -/
theorem handle_accounting_live_pos {s : State P S J Sigma} (hi : Inv s) {slot : S}
    (hl : s.live slot = true) : 0 < s.gen slot :=
  hi.live_pos slot hl

/-- C3: idle exactly when the owner is absent. -/
theorem job_accounting_idle_iff_owner_none {s : State P S J Sigma} (hi : Inv s) (j : J) :
    s.jobState j = JobState.idle ↔ s.owner j = none :=
  hi.idle_iff_owner_none j

/-- C3: every non-idle job has a concrete owner triple. -/
theorem job_accounting_owner_exists {s : State P S J Sigma} (hi : Inv s) {j : J}
    (hj : s.jobState j ≠ JobState.idle) :
    ∃ p g h, s.owner j = some (p, g, h) :=
  hi.owner_exists_of_ne_idle hj

/-- C3: the captured session generation is positive and was issued for its plugin. -/
theorem job_accounting_owner_generation_bound {s : State P S J Sigma} (hi : Inv s)
    {j : J} {p : P} {g : Nat} {h : Handle S} (ho : s.owner j = some (p, g, h)) :
    0 < g ∧ g ≤ s.sessGen p :=
  hi.owner_bound j p g h ho

/-- C4 in named predicate form. -/
theorem commit_sound_of_inv {s : State P S J Sigma} (hi : Inv s) : CommitSound s :=
  hi.commitSound

theorem lastCommit_guard {s : State P S J Sigma} (hi : Inv s)
    {p : P} {g : Nat} {h : Handle S} (hw : s.lastCommit = some (p, g, h)) :
    SessionActive s p g ∧ ValidHandle h s :=
  hi.lastCommit_valid p g h hw

/-- C4 for every endpoint of every finite execution from `State.init`. -/
theorem reachable_commitSound (commit : Op → Sigma → Sigma) {mem : Sigma}
    {t : State P S J Sigma}
    (hr : Reachable commit (State.init mem) t) : CommitSound t :=
  (reachable_inv commit hr).commitSound

theorem reachable_lastCommit_guard (commit : Op → Sigma → Sigma) {mem : Sigma}
    {t : State P S J Sigma}
    (hr : Reachable commit (State.init mem) t)
    {p : P} {g : Nat} {h : Handle S} (hw : t.lastCommit = some (p, g, h)) :
    SessionActive t p g ∧ ValidHandle h t :=
  (reachable_inv commit hr).lastCommit_valid p g h hw

/-! ## C5: stale session is a whole-state no-op -/

/-- C5 (`SessionStaleNoEffect`).  No premise on handle validity or owner is needed:
when the session gate fails, `TryCommit` is the entire-state identity for every
captured token and every job state. -/
theorem sessionStaleNoEffect (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (hns : ¬ SessionActive s p g) :
    tryCommit commit s p g j op = s :=
  tryCommit_eq_self_of_not_session commit s p g j op hns

/-- C5 in terms of an unequal current active generation. -/
theorem sessionStaleNoEffect_of_active_ne (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (hne : s.active p ≠ g) : tryCommit commit s p g j op = s := by
  apply sessionStaleNoEffect
  intro hs
  exact hne hs.2

/-- C5 for generation zero, including the vacuous `active = 0 = g` case. -/
theorem sessionStaleNoEffect_of_g_zero (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (j : J) (op : Op) :
    tryCommit commit s p 0 j op = s :=
  tryCommit_eq_self_of_g_zero commit s p j op

/-- C5: an active generation that is already detached cannot commit. -/
theorem sessionStaleNoEffect_of_active_zero (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op)
    (ha : s.active p = 0) : tryCommit commit s p g j op = s :=
  tryCommit_eq_self_of_active_zero commit s p g j op ha

/-- C5 stress form: even with a valid handle, done job, and exact old owner, a
stale session token is a whole-state no-op. -/
theorem sessionStaleNoEffect_with_valid_handle (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hns : ¬ SessionActive s p g) (_hj : s.jobState j = JobState.done)
    (_ho : s.owner j = some (p, g, h)) (_hv : ValidHandle h s) :
    tryCommit commit s p g j op = s :=
  sessionStaleNoEffect commit s p g j op hns

/-! ## C6: invalid captured handle is a whole-state no-op -/

/-- C6 (`HandleStaleNoEffect`): with a current session and a done job owned by the
exact captured triple, failure of the valid-handle predicate makes `TryCommit` the
whole-state identity. -/
theorem handleStaleNoEffect (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ¬ ValidHandle h s) :
    tryCommit commit s p g j op = s :=
  tryCommit_eq_self_of_not_valid commit s p g j op h hs hj ho hv

/-- C6, one conjunct per handle-gate branch. -/
theorem handleStaleNoEffect_of_not_live (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hl : s.live h.slot = false) :
    tryCommit commit s p g j op = s :=
  tryCommit_eq_self_of_not_live commit s p g j op h hs hj ho hl

theorem handleStaleNoEffect_of_gen_ne (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hg : s.gen h.slot ≠ h.gen) :
    tryCommit commit s p g j op = s :=
  tryCommit_eq_self_of_gen_ne commit s p g j op h hs hj ho hg

theorem handleStaleNoEffect_of_gen_zero (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hz : h.gen = 0) :
    tryCommit commit s p g j op = s :=
  tryCommit_eq_self_of_gen_zero commit s p g j op h hs hj ho hz

theorem handleStaleNoEffect_of_epoch_ne (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (he : s.epoch ≠ h.epoch) :
    tryCommit commit s p g j op = s :=
  tryCommit_eq_self_of_epoch_ne commit s p g j op h hs hj ho he

/-! ## C7: no backdoor to memory; conditional commit effect -/

/-- C7 bundle: none of the eight non-commit actions changes `mem`; `Submit`,
`Complete` and `ReclaimDone` also leave `lastCommit` untouched. -/
theorem noBackdoorCommit (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : Handle S) (j : J) :
    (attach s p).mem = s.mem ∧
      (detachSession s p g).mem = s.mem ∧
      (bind s slot).mem = s.mem ∧
      (detachHandle s slot g).mem = s.mem ∧
      (newEpoch s).mem = s.mem ∧
      (submit s p g h j).mem = s.mem ∧
      (complete s j).mem = s.mem ∧
      (reclaimDone s p g j).mem = s.mem ∧
      (submit s p g h j).lastCommit = s.lastCommit ∧
      (complete s j).lastCommit = s.lastCommit ∧
      (reclaimDone s p g j).lastCommit = s.lastCommit := by
  refine ⟨attach_mem s p, detachSession_mem s p g, bind_mem s slot,
    detachHandle_mem s slot g, newEpoch_mem s, submit_mem s p g h j,
    complete_mem s j, reclaimDone_mem s p g j, submit_lastCommit s p g h j,
    complete_lastCommit s j, reclaimDone_lastCommit s p g j⟩

/-- Only a successful `TryCommit` invokes the domain `commit` and can change `mem`.
The first disjunct is every non-commit action as well as a rejected `TryCommit`; the
second is exactly a guarded `TryCommit`, whose new memory is `commit op s.mem`. -/
theorem only_tryCommit_may_change_mem (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (a : Act P S J Op) :
    (step commit s a).mem = s.mem ∨
      ∃ p g j op, a = .tryCommit p g j op ∧ CommitGuard s p g j ∧
        (step commit s a).mem = commit op s.mem := by
  cases a with
  | attach p =>
      left
      simpa [step] using attach_mem s p
  | detachSession p g =>
      left
      simpa [step] using detachSession_mem s p g
  | bind slot =>
      left
      simpa [step] using bind_mem s slot
  | detachHandle slot g =>
      left
      simpa [step] using detachHandle_mem s slot g
  | newEpoch =>
      left
      simpa [step] using newEpoch_mem s
  | submit p g h j =>
      left
      simpa [step] using submit_mem s p g h j
  | complete j =>
      left
      simpa [step] using complete_mem s j
  | reclaimDone p g j =>
      left
      simpa [step] using reclaimDone_mem s p g j
  | tryCommit p g j op =>
      by_cases hg : CommitGuard s p g j
      · right
        obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
        refine ⟨p, g, j, op, rfl, hg, ?_⟩
        simp [step, heq]
      · left
        simp [step, tryCommit_eq_self_of_not_guard commit s p g j op hg]

/-- Any action other than `TryCommit` leaves memory unchanged. -/
theorem step_mem_of_not_tryCommit (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (a : Act P S J Op)
    (ha : ∀ p g j op, a ≠ .tryCommit p g j op) :
    (step commit s a).mem = s.mem := by
  cases a with
  | attach p => simpa [step] using attach_mem s p
  | detachSession p g => simpa [step] using detachSession_mem s p g
  | bind slot => simpa [step] using bind_mem s slot
  | detachHandle slot g => simpa [step] using detachHandle_mem s slot g
  | newEpoch => simpa [step] using newEpoch_mem s
  | submit p g h j => simpa [step] using submit_mem s p g h j
  | complete j => simpa [step] using complete_mem s j
  | reclaimDone p g j => simpa [step] using reclaimDone_mem s p g j
  | tryCommit p g j op => exact absurd rfl (ha p g j op)

/-! ## C3 owner frame for a completed job -/

/-- The owner of a done job is untouched by every action other than `ReclaimDone`
or `TryCommit` targeting that same job.  Those two clear the owner only when their
guards succeed (`reclaimDone_owner_self_of_guard`,
`tryCommit_owner_self_of_guard`); failed attempts are the identity and therefore
also preserve it. -/
theorem done_owner_frame_until_consumed (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (j : J) (hdone : s.jobState j = JobState.done)
    (a : Act P S J Op)
    (hrec : ∀ p g, a ≠ .reclaimDone p g j)
    (htry : ∀ p g op, a ≠ .tryCommit p g j op) :
    (step commit s a).owner j = s.owner j := by
  cases a with
  | attach p => simpa [step] using congrFun (attach_owner s p) j
  | detachSession p g => simpa [step] using congrFun (detachSession_owner s p g) j
  | bind slot => simpa [step] using congrFun (bind_owner s slot) j
  | detachHandle slot g => simpa [step] using congrFun (detachHandle_owner s slot g) j
  | newEpoch => simpa [step] using congrFun (newEpoch_owner s) j
  | submit p g h k =>
      by_cases hk : k = j
      · subst k
        have hnot : ¬ (SessionActive s p g ∧ s.jobState j = JobState.idle ∧
            ValidHandle h s) := by
          intro hg
          have hidle : s.jobState j = JobState.idle := hg.2.1
          rw [hdone] at hidle
          simp at hidle
        have heq : submit s p g h j = s := submit_eq_self_of_not_guard s p g h j hnot
        simp [step, heq]
      · have hne : j ≠ k := fun hh => hk hh.symm
        simpa [step] using submit_owner_of_ne s p g h k j hne
  | complete k => simpa [step] using congrFun (complete_owner s k) j
  | reclaimDone p g k =>
      by_cases hk : k = j
      · subst k
        exact absurd rfl (hrec p g)
      · have hne : j ≠ k := fun hh => hk hh.symm
        simpa [step] using reclaimDone_owner_of_ne s p g k j hne
  | tryCommit p g k op =>
      by_cases hk : k = j
      · subst k
        exact absurd rfl (htry p g op)
      · have hne : j ≠ k := fun hh => hk hh.symm
        simpa [step] using tryCommit_owner_of_ne commit s p g k j op hne

/-! ## C8: stutter, reset and idempotence facts -/

theorem attach_reset_lastCommit {s : State P S J Sigma} {p : P}
    (h : s.active p = 0) : (attach s p).lastCommit = none :=
  attach_lastCommit_of_active_zero s p h

theorem detachSession_reset_lastCommit {s : State P S J Sigma} {p : P} {g : Nat}
    (h : SessionActive s p g) : (detachSession s p g).lastCommit = none :=
  detachSession_lastCommit_of_active s p g h

theorem bind_reset_lastCommit {s : State P S J Sigma} {slot : S}
    (h : s.live slot = false) : (bind s slot).lastCommit = none :=
  bind_lastCommit_of_live_false s slot h

theorem detachHandle_reset_lastCommit {s : State P S J Sigma} {slot : S} {g : Nat}
    (h : s.live slot = true ∧ s.gen slot = g ∧ 0 < g) :
    (detachHandle s slot g).lastCommit = none :=
  detachHandle_lastCommit_of_guard s slot g h

theorem newEpoch_reset_lastCommit (s : State P S J Sigma) :
    (newEpoch s).lastCommit = none :=
  newEpoch_lastCommit s

/-- C8 idempotence of all gated actions.  `NewEpoch` is intentionally not included:
each call advances the unbounded epoch. -/
theorem gated_actions_idempotent (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : Handle S) (j : J) :
    attach (attach s p) p = attach s p ∧
      detachSession (detachSession s p g) p g = detachSession s p g ∧
      bind (bind s slot) slot = bind s slot ∧
      detachHandle (detachHandle s slot g) slot g = detachHandle s slot g ∧
      submit (submit s p g h j) p g h j = submit s p g h j ∧
      complete (complete s j) j = complete s j ∧
      reclaimDone (reclaimDone s p g j) p g j = reclaimDone s p g j := by
  refine ⟨attach_idempotent s p, detachSession_idempotent s p g,
    bind_idempotent s slot, detachHandle_idempotent s slot g,
    submit_idempotent s p g h j, complete_idempotent s j,
    reclaimDone_idempotent s p g j⟩

/-! ## C5 non-vacuity: exact conditional commit effect and an enabled path -/

/-- The gate is *exactly* the conjunction of SPEC's three conditions, with the
captured handle extracted from the owner. -/
theorem tryCommit_enabled_iff (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    CommitGuard s p g j ↔
      SessionActive s p g ∧ s.jobState j = JobState.done ∧
        ∃ h : Handle S, s.owner j = some (p, g, h) ∧ ValidHandle h s :=
  commitGuard_iff s p g j

/-- Exact conditional success effect, with every updated field listed. -/
theorem tryCommit_effect_of_guard (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) (h : Handle S)
    (hs : SessionActive s p g) (hj : s.jobState j = JobState.done)
    (ho : s.owner j = some (p, g, h)) (hv : ValidHandle h s) :
    tryCommit commit s p g j op =
      { s with
        mem := commit op s.mem
        lastCommit := some (p, g, h)
        jobState := Function.update s.jobState j JobState.idle
        owner := Function.update s.owner j none } :=
  tryCommit_eq_of_guard commit s p g j op h hs hj ho hv

theorem tryCommit_enabled_iff_changes (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) :
    tryCommit commit s p g j op ≠ s ↔ CommitGuard s p g j :=
  tryCommit_state_changes_iff_guard commit s p g j op

end Composition
