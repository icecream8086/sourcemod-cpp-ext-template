import Composition.ActionLemmas

set_option linter.unusedSectionVars false

/-!
# Reachable-state invariant C1--C4 and CSLib finite-execution induction

`Inv` bundles the state accounting parts of SPEC section 4:

* `active_accounting` (C1): every active value is either `0` or the issued
  `sessGen` for the same plugin;
* `live_pos` (C2): every live slot has positive generation;
* `idle_iff_owner_none` and `owner_bound` (C3): idle exactly when there is no
  owner, and every owner generation is positive and not beyond `sessGen`;
* `lastCommit_valid` (C4): the ghost last commit always names an active session
  and a currently valid captured handle.

Monotonicity and permanent invalidation are proved in `Lifecycle.lean`; the action
safety statements C5--C8 are in `Safety.lean`.
-/

namespace Composition

variable {P S J Sigma Op : Type*} [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-- State safety invariant for the composition model. -/
structure Inv (s : State P S J Sigma) : Prop where
  active_accounting : ∀ p : P, s.active p = 0 ∨ s.active p = s.sessGen p
  live_pos : ∀ slot : S, s.live slot = true → 0 < s.gen slot
  idle_iff_owner_none : ∀ j : J, s.jobState j = JobState.idle ↔ s.owner j = none
  owner_bound : ∀ (j : J) (p : P) (g : Nat) (h : Handle S),
    s.owner j = some (p, g, h) → 0 < g ∧ g ≤ s.sessGen p
  lastCommit_valid : ∀ (p : P) (g : Nat) (h : Handle S),
    s.lastCommit = some (p, g, h) → SessionActive s p g ∧ ValidHandle h s

namespace Inv

theorem active_eq_sessGen_of_pos {s : State P S J Sigma} (h : Inv s) {p : P}
    (hp : 0 < s.active p) : s.active p = s.sessGen p := by
  rcases h.active_accounting p with hzero | heq
  · omega
  · exact heq

theorem sessGen_pos_of_active {s : State P S J Sigma} (h : Inv s) {p : P}
    (hp : 0 < s.active p) : 0 < s.sessGen p := by
  have heq := h.active_eq_sessGen_of_pos hp
  omega

theorem owner_ne_none_of_ne_idle {s : State P S J Sigma} (h : Inv s) {j : J}
    (hj : s.jobState j ≠ JobState.idle) : s.owner j ≠ none := by
  intro ho
  exact hj ((h.idle_iff_owner_none j).2 ho)

theorem owner_some_job_ne_idle {s : State P S J Sigma} (h : Inv s) {j : J}
    {p : P} {g : Nat} {hd : Handle S} (ho : s.owner j = some (p, g, hd)) :
    s.jobState j ≠ JobState.idle := by
  intro hj
  have hnone : s.owner j = none := (h.idle_iff_owner_none j).1 hj
  rw [ho] at hnone
  cases hnone

theorem owner_exists_of_ne_idle {s : State P S J Sigma} (h : Inv s) {j : J}
    (hj : s.jobState j ≠ JobState.idle) :
    ∃ p g hd, s.owner j = some (p, g, hd) := by
  cases ho : s.owner j with
  | none =>
      exact absurd ((h.idle_iff_owner_none j).2 ho) hj
  | some x =>
      rcases x with ⟨p, g, hd⟩
      exact ⟨p, g, hd, rfl⟩

theorem owner_bound_of_some {s : State P S J Sigma} (h : Inv s) {j : J}
    {p : P} {g : Nat} {hd : Handle S} (ho : s.owner j = some (p, g, hd)) :
    0 < g ∧ g ≤ s.sessGen p :=
  h.owner_bound j p g hd ho

theorem lastCommit_sessionActive {s : State P S J Sigma} (h : Inv s)
    {p : P} {g : Nat} {hd : Handle S} (hw : s.lastCommit = some (p, g, hd)) :
    SessionActive s p g :=
  (h.lastCommit_valid p g hd hw).1

theorem lastCommit_validHandle {s : State P S J Sigma} (h : Inv s)
    {p : P} {g : Nat} {hd : Handle S} (hw : s.lastCommit = some (p, g, hd)) :
    ValidHandle hd s :=
  (h.lastCommit_valid p g hd hw).2

end Inv

/-- C4 in named predicate form, independent of the bundled invariant. -/
def CommitSound (s : State P S J Sigma) : Prop :=
  ∀ (p : P) (g : Nat) (h : Handle S),
    s.lastCommit = some (p, g, h) → SessionActive s p g ∧ ValidHandle h s

theorem Inv.commitSound {s : State P S J Sigma} (h : Inv s) : CommitSound s :=
  h.lastCommit_valid

/-- Initial state satisfies all accounting invariants. -/
theorem init_inv (mem : Sigma) : Inv (State.init (P := P) (S := S) (J := J) mem) := by
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · intro p
    exact Or.inl rfl
  · intro slot hl
    simp [State.init] at hl
  · intro j
    simp [State.init]
  · intro j p g h ho
    simp [State.init] at ho
  · intro p g h hw
    simp [State.init] at hw

/-! ## Single-step preservation -/

theorem inv_attach {s : State P S J Sigma} (hi : Inv s) (p : P) :
    Inv (attach s p) := by
  by_cases hzero : s.active p = 0
  · rw [attach_eq_of_active_zero s p hzero]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · intro x
      by_cases hx : x = p
      · subst hx
        right
        simp [Function.update]
      · rcases hi.active_accounting x with h0 | heq
        · left
          simpa [Function.update, hx] using h0
        · right
          simpa [Function.update, hx] using heq
    · intro slot hl
      exact hi.live_pos slot hl
    · intro j
      exact hi.idle_iff_owner_none j
    · intro j p' g h ho
      have hb := hi.owner_bound j p' g h ho
      by_cases hp : p' = p
      · subst hp
        simp only [Function.update_self]
        omega
      · simpa [Function.update, hp] using hb
    · intro p' g h hw
      simp at hw
  · rw [attach_eq_self_of_active_ne_zero s p hzero]
    exact hi

theorem inv_detachSession {s : State P S J Sigma} (hi : Inv s) (p : P) (g : Nat) :
    Inv (detachSession s p g) := by
  by_cases hg : SessionActive s p g
  · rw [detachSession_eq_of_active s p g hg]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · intro x
      by_cases hx : x = p
      · subst hx
        left
        simp [Function.update]
      · rcases hi.active_accounting x with h0 | heq
        · left
          simpa [Function.update, hx] using h0
        · right
          simpa [Function.update, hx] using heq
    · intro slot hl
      exact hi.live_pos slot hl
    · intro j
      exact hi.idle_iff_owner_none j
    · intro j p' g' h ho
      exact hi.owner_bound j p' g' h ho
    · intro p' g' h hw
      simp at hw
  · rw [detachSession_eq_self_of_not_active s p g hg]
    exact hi

theorem inv_bind {s : State P S J Sigma} (hi : Inv s) (slot : S) :
    Inv (bind s slot) := by
  by_cases hlive : s.live slot = false
  · rw [bind_eq_of_live_false s slot hlive]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.active_accounting
    · intro x hx
      by_cases hxs : x = slot
      · subst hxs
        simp [Function.update]
      · have hxold : s.live x = true := by
          simpa [Function.update, hxs] using hx
        have hpos := hi.live_pos x hxold
        simpa [Function.update, hxs] using hpos
    · intro j
      exact hi.idle_iff_owner_none j
    · intro j p g h ho
      exact hi.owner_bound j p g h ho
    · intro p g h hw
      simp at hw
  · have ht : s.live slot = true := by
      cases hb : s.live slot with
      | false => exact absurd hb hlive
      | true => rfl
    rw [bind_eq_self_of_live s slot ht]
    exact hi

theorem inv_detachHandle {s : State P S J Sigma} (hi : Inv s) (slot : S) (g : Nat) :
    Inv (detachHandle s slot g) := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ 0 < g
  · rw [detachHandle_eq_of_guard s slot g hg]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.active_accounting
    · intro x hx
      by_cases hxs : x = slot
      · subst hxs
        simp [Function.update] at hx
      · have hxold : s.live x = true := by
          simpa [Function.update, hxs] using hx
        have hpos := hi.live_pos x hxold
        simpa using hpos
    · intro j
      exact hi.idle_iff_owner_none j
    · intro j p g' h ho
      exact hi.owner_bound j p g' h ho
    · intro p g' h hw
      simp at hw
  · rw [detachHandle_eq_self_of_not_guard s slot g hg]
    exact hi

theorem inv_newEpoch {s : State P S J Sigma} (hi : Inv s) : Inv (newEpoch s) := by
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · simpa [newEpoch_active, newEpoch_sessGen] using hi.active_accounting
  · simpa [newEpoch_live, newEpoch_gen] using hi.live_pos
  · simpa [newEpoch_jobState, newEpoch_owner] using hi.idle_iff_owner_none
  · simpa [newEpoch_owner, newEpoch_sessGen] using hi.owner_bound
  · intro p g h hw
    simp [newEpoch_lastCommit] at hw

theorem inv_submit {s : State P S J Sigma} (hi : Inv s) (p : P) (g : Nat)
    (h : Handle S) (j : J) : Inv (submit s p g h j) := by
  by_cases hg : SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s
  · rw [submit_eq_of_guard s p g h j hg]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.active_accounting
    · simpa using hi.live_pos
    · intro x
      by_cases hx : x = j
      · subst hx
        simp [Function.update]
      · simpa [Function.update, hx] using hi.idle_iff_owner_none x
    · intro x p' g' h' ho
      by_cases hx : x = j
      · subst hx
        simp only [Function.update_self] at ho
        cases ho
        have hgpos : 0 < g := hg.1.1
        have heq : s.active p = s.sessGen p :=
          hi.active_eq_sessGen_of_pos (by rw [hg.1.2]; exact hgpos)
        refine ⟨hgpos, ?_⟩
        rw [← heq, hg.1.2]
      · simp only [Function.update_of_ne hx] at ho
        exact hi.owner_bound x p' g' h' ho
    · intro p' g' h' hw
      simpa only [SessionActive, ValidHandle] using hi.lastCommit_valid p' g' h' hw
  · rw [submit_eq_self_of_not_guard s p g h j hg]
    exact hi

theorem inv_complete {s : State P S J Sigma} (hi : Inv s) (j : J) :
    Inv (complete s j) := by
  by_cases hp : s.jobState j = JobState.pending
  · rw [complete_eq_of_pending s j hp]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.active_accounting
    · exact hi.live_pos
    · intro x
      by_cases hx : x = j
      · subst x
        have hown : s.owner j ≠ none :=
          hi.owner_ne_none_of_ne_idle (by rw [hp]; simp)
        simp [Function.update, hown]
      · simpa [Function.update, hx] using hi.idle_iff_owner_none x
    · exact hi.owner_bound
    · intro p' g' h' hw
      simpa only [SessionActive, ValidHandle] using hi.lastCommit_valid p' g' h' hw
  · rw [complete_eq_self_of_not_pending s j hp]
    exact hi

theorem inv_reclaimDone {s : State P S J Sigma} (hi : Inv s) (p : P) (g : Nat)
    (j : J) : Inv (reclaimDone s p g j) := by
  by_cases hg : s.jobState j = JobState.done ∧ ownerMatches s p g j
  · rw [reclaimDone_eq_of_guard s p g j hg]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.active_accounting
    · exact hi.live_pos
    · intro x
      by_cases hx : x = j
      · subst hx
        simp [Function.update]
      · simpa [Function.update, hx] using hi.idle_iff_owner_none x
    · intro x p' g' h' ho
      by_cases hx : x = j
      · subst hx
        simp at ho
      · simp only [Function.update_of_ne hx] at ho
        exact hi.owner_bound x p' g' h' ho
    · intro p' g' h' hw
      simpa only [SessionActive, ValidHandle] using hi.lastCommit_valid p' g' h' hw
  · rw [reclaimDone_eq_self_of_not_guard s p g j hg]
    exact hi

theorem inv_tryCommit {s : State P S J Sigma} (hi : Inv s)
    (commit : Op → Sigma → Sigma) (p : P) (g : Nat) (j : J) (op : Op) :
    Inv (tryCommit commit s p g j op) := by
  by_cases hg : CommitGuard s p g j
  · obtain ⟨h, ho, hv, heq⟩ := tryCommit_eq_of_commitGuard commit s p g j op hg
    rw [heq]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.active_accounting
    · simpa using hi.live_pos
    · intro x
      by_cases hx : x = j
      · subst hx
        simp [Function.update]
      · simpa [Function.update, hx] using hi.idle_iff_owner_none x
    · intro x p' g' h' ho'
      by_cases hx : x = j
      · subst hx
        simp at ho'
      · simp only [Function.update_of_ne hx] at ho'
        exact hi.owner_bound x p' g' h' ho'
    · intro p' g' h' hw
      simp only [Option.some.injEq, Prod.mk.injEq] at hw
      rcases hw with ⟨rfl, rfl, rfl⟩
      have hsess : SessionActive s p g := commitGuard_session hg
      have hval : ValidHandle h s := commitGuard_valid_of_owner hg ho
      exact ⟨by simpa only [SessionActive] using hsess,
        by simpa only [ValidHandle] using hval⟩
  · rw [tryCommit_eq_self_of_not_guard commit s p g j op hg]
    exact hi

/-- Every action, including an invalid call's stutter, preserves `Inv`. -/
theorem inv_step {s : State P S J Sigma} (hi : Inv s)
    (commit : Op → Sigma → Sigma) (a : Act P S J Op) :
    Inv (step commit s a) := by
  cases a with
  | attach p => exact inv_attach hi p
  | detachSession p g => exact inv_detachSession hi p g
  | bind slot => exact inv_bind hi slot
  | detachHandle slot g => exact inv_detachHandle hi slot g
  | newEpoch => exact inv_newEpoch hi
  | submit p g h j => exact inv_submit hi p g h j
  | complete j => exact inv_complete hi j
  | reclaimDone p g j => exact inv_reclaimDone hi p g j
  | tryCommit p g j op => exact inv_tryCommit hi commit p g j op

/-! ## CSLib `TrInv`, `MTrInv`, and arbitrary finite executions -/

/-- One transition preserves the invariant (CSLib `LTS.TrInv`). -/
theorem trInv (commit : Op → Sigma → Sigma) :
    (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).TrInv
      (Inv (P := P) (S := S) (J := J) (Sigma := Sigma)) := by
  intro s1 a s2 htr hs
  have hs2 : s2 = step commit s1 a := htr
  rw [hs2]
  exact inv_step hs commit a

/-- Arbitrary finite executions preserve `Inv` (CSLib `LTS.MTrInv`). -/
theorem mtrInv (commit : Op → Sigma → Sigma) :
    (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTrInv
      (Inv (P := P) (S := S) (J := J) (Sigma := Sigma)) :=
  Cslib.LTS.mtrInv_of_trInv
    (trInv (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit)

/-- From any invariant state, every finite `MTr` endpoint satisfies `Inv`. -/
theorem execution_inv (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts t)
    (hs : Inv s) : Inv t :=
  mtrInv (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit s acts t h hs

/-- Any finite action list from `State.init` ends in an invariant state. -/
theorem run_inv (commit : Op → Sigma → Sigma) (mem : Sigma)
    (acts : List (Act P S J Op)) :
    Inv (run (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit
      (State.init mem) acts) :=
  execution_inv (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit
    (mtr_run (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit
      (State.init mem) acts) (init_inv mem)

/-- Every state reachable from `State.init` satisfies `Inv` (C1--C4 for all finite
executions, not a bounded enumeration). -/
theorem reachable_inv (commit : Op → Sigma → Sigma) {mem : Sigma}
    {t : State P S J Sigma}
    (h : Reachable (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op)
      commit (State.init mem) t) : Inv t := by
  obtain ⟨acts, hmtr⟩ := h
  exact execution_inv commit hmtr (init_inv mem)

end Composition
