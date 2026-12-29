import Composition.Safety

set_option linter.unusedSectionVars false

/-!
# Generation/epoch monotonicity and permanent handle invalidation

* `gen`, `epoch` and `sessGen` are monotone for every single step and every
  finite CSLib `MTr` execution;
* successful `Attach` strictly increments `sessGen` and makes the active session
  positive; successful `Bind` strictly increments the slot generation; every
  `NewEpoch` strictly increments the epoch;
* a handle that was once valid and later invalid can never become valid again
  (`once_invalid_never_valid`), in particular after `DetachHandle`, `NewEpoch`,
  or detach-then-rebind.

The last statement is about handles that were *once valid*.  A forged handle whose
`gen`/`epoch` lie in the future is not valid initially and may become valid after a
legitimate `Bind`/`Attach`; `TryCommit` still checks the captured handle against the
state at commit time, so that is harmless.
-/

namespace Composition

variable {P S J Sigma Op : Type*} [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-! ## Strict increments on successful lifecycle actions -/

theorem attach_sessGen_strict_of_active_zero (s : State P S J Sigma) (p : P)
    (h : s.active p = 0) : s.sessGen p < (attach s p).sessGen p := by
  rw [attach_sessGen_of_active_zero s p h]
  omega

theorem attach_active_pos_of_active_zero (s : State P S J Sigma) (p : P)
    (h : s.active p = 0) : 0 < (attach s p).active p := by
  rw [attach_active_of_active_zero s p h]
  omega

theorem attach_sessGen_mono (s : State P S J Sigma) (p x : P) :
    s.sessGen x ≤ (attach s p).sessGen x := by
  by_cases hx : x = p
  · subst hx
    by_cases h : s.active x = 0
    · rw [attach_sessGen_of_active_zero s x h]
      omega
    · rw [attach_eq_self_of_active_ne_zero s x h]
  · rw [attach_sessGen_of_ne s p x hx]

/-! ## Single-step monotonicity -/

theorem gen_step_mono (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (a : Act P S J Op) (x : S) : s.gen x ≤ (step commit s a).gen x := by
  cases a with
  | attach p => simp [step, attach_gen]
  | detachSession p g => simp [step, detachSession_gen]
  | bind slot => simpa [step] using bind_gen_mono s slot x
  | detachHandle slot g => simp [step, detachHandle_gen]
  | newEpoch => simp [step, newEpoch_gen]
  | submit p g h j => simp [step, submit_gen]
  | complete j => simp [step, complete_gen]
  | reclaimDone p g j => simp [step, reclaimDone_gen]
  | tryCommit p g j op => simp [step, tryCommit_gen]

theorem epoch_step_mono (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (a : Act P S J Op) : s.epoch ≤ (step commit s a).epoch := by
  cases a with
  | attach p => simp [step, attach_epoch]
  | detachSession p g => simp [step, detachSession_epoch]
  | bind slot => simp [step, bind_epoch]
  | detachHandle slot g => simp [step, detachHandle_epoch]
  | newEpoch =>
      rw [step, newEpoch_epoch]
      omega
  | submit p g h j => simp [step, submit_epoch]
  | complete j => simp [step, complete_epoch]
  | reclaimDone p g j => simp [step, reclaimDone_epoch]
  | tryCommit p g j op => simp [step, tryCommit_epoch]

theorem sessGen_step_mono (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (a : Act P S J Op) (x : P) :
    s.sessGen x ≤ (step commit s a).sessGen x := by
  cases a with
  | attach p => simpa [step] using attach_sessGen_mono s p x
  | detachSession p g => simp [step, detachSession_sessGen]
  | bind slot => simp [step, bind_sessGen]
  | detachHandle slot g => simp [step, detachHandle_sessGen]
  | newEpoch => simp [step, newEpoch_sessGen]
  | submit p g h j => simp [step, submit_sessGen]
  | complete j => simp [step, complete_sessGen]
  | reclaimDone p g j => simp [step, reclaimDone_sessGen]
  | tryCommit p g j op => simp [step, tryCommit_sessGen]

/-! ## Monotonicity over arbitrary finite `MTr` executions -/

theorem mtr_gen_mono (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts t) (x : S) : s.gen x ≤ t.gen x := by
  have htr : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).TrInv
      (fun u => s.gen x ≤ u.gen x) := by
    intro u a v huv hu
    have hv : v = step commit u a := huv
    rw [hv]
    exact le_trans hu (gen_step_mono commit u a x)
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h le_rfl

theorem mtr_epoch_mono (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts t) : s.epoch ≤ t.epoch := by
  have htr : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).TrInv
      (fun u => s.epoch ≤ u.epoch) := by
    intro u a v huv hu
    have hv : v = step commit u a := huv
    rw [hv]
    exact le_trans hu (epoch_step_mono commit u a)
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h le_rfl

theorem mtr_sessGen_mono (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts t) (x : P) : s.sessGen x ≤ t.sessGen x := by
  have htr : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).TrInv
      (fun u => s.sessGen x ≤ u.sessGen x) := by
    intro u a v huv hu
    have hv : v = step commit u a := huv
    rw [hv]
    exact le_trans hu (sessGen_step_mono commit u a x)
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h le_rfl

/-! ## Only `Bind` can make a slot live, and it strictly increments `gen` -/

theorem live_false_to_true_step_gen_lt (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (a : Act P S J Op) {x : S}
    (hfalse : s.live x = false) (htrue : (step commit s a).live x = true) :
    s.gen x < (step commit s a).gen x := by
  cases a with
  | attach p =>
      simp [step, attach_live, hfalse] at htrue
  | detachSession p g =>
      simp [step, detachSession_live, hfalse] at htrue
  | bind slot =>
      by_cases hxs : x = slot
      · subst hxs
        change s.gen x < (bind s x).gen x
        rw [bind_gen_self_of_live_false s x hfalse]
        omega
      · have htold : (bind s slot).live x = true := by simpa [step] using htrue
        rw [bind_live_of_ne s slot x hxs] at htold
        rw [hfalse] at htold
        cases htold
  | detachHandle slot g =>
      by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ 0 < g
      · have htold : (detachHandle s slot g).live x = true := by simpa [step] using htrue
        by_cases hxs : x = slot
        · subst hxs
          rw [detachHandle_live_self_of_guard s x g hg] at htold
          cases htold
        · rw [detachHandle_live_of_ne s slot x g hxs] at htold
          rw [hfalse] at htold
          cases htold
      · have htold : (detachHandle s slot g).live x = true := by simpa [step] using htrue
        rw [detachHandle_eq_self_of_not_guard s slot g hg] at htold
        rw [hfalse] at htold
        cases htold
  | newEpoch =>
      simp [step, newEpoch_live, hfalse] at htrue
  | submit p g h j =>
      simp [step, submit_live, hfalse] at htrue
  | complete j =>
      simp [step, complete_live, hfalse] at htrue
  | reclaimDone p g j =>
      simp [step, reclaimDone_live, hfalse] at htrue
  | tryCommit p g j op =>
      simp [step, tryCommit_live, hfalse] at htrue

/-- If a slot is empty at the start and live at the end of an arbitrary finite
execution, its final generation is strictly larger. -/
theorem live_false_to_true_mtr_gen_lt (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts t) {x : S} (hfalse : s.live x = false) (htrue : t.live x = true) :
    s.gen x < t.gen x := by
  have htr : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).TrInv
      (fun u => s.gen x ≤ u.gen x ∧ (u.live x = true → s.gen x < u.gen x)) := by
    intro u a v huv hprop
    obtain ⟨hle, hlt⟩ := hprop
    have hv : v = step commit u a := huv
    rw [hv]
    refine ⟨le_trans hle (gen_step_mono commit u a x), ?_⟩
    intro hvt
    by_cases hut : u.live x = true
    · exact lt_of_lt_of_le (hlt hut) (gen_step_mono commit u a x)
    · have huf : u.live x = false := by cases hu : u.live x <;> simp_all
      have hstep := live_false_to_true_step_gen_lt commit u a huf hvt
      omega
  have hbase : s.gen x ≤ s.gen x ∧ (s.live x = true → s.gen x < s.gen x) := by
    refine ⟨le_rfl, ?_⟩
    intro hs
    rw [hfalse] at hs
    cases hs
  have hres := Cslib.LTS.mtrInv_of_trInv htr s acts t h hbase
  exact hres.2 htrue

/-! ## Once valid, then invalid: permanently invalid -/

/-- Single-action `MTr`. -/
theorem mtr_single_step (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (a : Act P S J Op) :
    (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s [a] (step commit s a) :=
  Cslib.LTS.MTr.stepL
    (lts := lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit)
    rfl Cslib.LTS.MTr.refl

/-- Validity is convex along an execution for handles that were valid at both ends:
if `s ->* u ->* t` and `h` is valid at `s` and `t`, then it is valid at `u`. -/
theorem valid_of_valid_between_mtr (commit : Op → Sigma → Sigma)
    {s u t : State P S J Sigma} {acts₁ acts₂ : List (Act P S J Op)}
    (h1 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts₁ u)
    (h2 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      u acts₂ t)
    {hd : Handle S} (hs : ValidHandle hd s) (ht : ValidHandle hd t) :
    ValidHandle hd u := by
  have hgen1 : s.gen hd.slot ≤ u.gen hd.slot := mtr_gen_mono commit h1 hd.slot
  have hgen2 : u.gen hd.slot ≤ t.gen hd.slot := mtr_gen_mono commit h2 hd.slot
  have hep1 : s.epoch ≤ u.epoch := mtr_epoch_mono commit h1
  have hep2 : u.epoch ≤ t.epoch := mtr_epoch_mono commit h2
  have hgenu : u.gen hd.slot = hd.gen := by
    have h1' : hd.gen ≤ u.gen hd.slot := by rwa [hs.2.1] at hgen1
    have h2' : u.gen hd.slot ≤ hd.gen := by rwa [ht.2.1] at hgen2
    omega
  have hepu : u.epoch = hd.epoch := by
    have h1' : hd.epoch ≤ u.epoch := by rwa [hs.2.2.2] at hep1
    have h2' : u.epoch ≤ hd.epoch := by rwa [ht.2.2.2] at hep2
    omega
  have hliveu : u.live hd.slot = true := by
    by_cases hu : u.live hd.slot = true
    · exact hu
    · have huf : u.live hd.slot = false := by cases h' : u.live hd.slot <;> simp_all
      have hstrict : u.gen hd.slot < t.gen hd.slot :=
        live_false_to_true_mtr_gen_lt commit h2 huf ht.1
      rw [hgenu, ht.2.1] at hstrict
      omega
  exact ⟨hliveu, hgenu, hs.2.2.1, hepu⟩

/-- Once a previously valid handle has become invalid, no future finite execution
can make it valid again. -/
theorem once_invalid_never_valid (commit : Op → Sigma → Sigma)
    {s u t : State P S J Sigma} {acts₁ acts₂ : List (Act P S J Op)}
    (h1 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts₁ u)
    (h2 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      u acts₂ t)
    {hd : Handle S} (hs : ValidHandle hd s) (hu : ¬ ValidHandle hd u) :
    ¬ ValidHandle hd t := by
  intro ht
  exact hu (valid_of_valid_between_mtr commit h1 h2 hs ht)

theorem invalidation_permanent (commit : Op → Sigma → Sigma)
    {s u t : State P S J Sigma} {acts₁ acts₂ : List (Act P S J Op)}
    (h1 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts₁ u)
    (h2 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      u acts₂ t)
    {hd : Handle S} (hs : ValidHandle hd s) (hu : ¬ ValidHandle hd u) :
    ¬ ValidHandle hd t :=
  once_invalid_never_valid commit h1 h2 hs hu

/-! ## Concrete consequences: detach, new epoch, detach-then-rebind -/

theorem after_detachHandle_never_valid (commit : Op → Sigma → Sigma)
    {s : State P S J Sigma} {hd : Handle S} (hv : ValidHandle hd s)
    {acts : List (Act P S J Op)} {t : State P S J Sigma}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      (detachHandle s hd.slot hd.gen) acts t) : ¬ ValidHandle hd t := by
  have hg : s.live hd.slot = true ∧ s.gen hd.slot = hd.gen ∧ 0 < hd.gen :=
    ⟨hv.1, hv.2.1, hv.2.2.1⟩
  have hnot : ¬ ValidHandle hd (detachHandle s hd.slot hd.gen) := by
    intro hv'
    unfold ValidHandle at hv'
    rw [detachHandle_live_self_of_guard s hd.slot hd.gen hg] at hv'
    cases hv'.1
  exact once_invalid_never_valid commit
    (mtr_single_step commit s (.detachHandle hd.slot hd.gen)) h hv hnot

theorem after_newEpoch_never_valid (commit : Op → Sigma → Sigma)
    {s : State P S J Sigma} {hd : Handle S} (hv : ValidHandle hd s)
    {acts : List (Act P S J Op)} {t : State P S J Sigma}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      (newEpoch s) acts t) : ¬ ValidHandle hd t := by
  have hnot : ¬ ValidHandle hd (newEpoch s) := not_validHandle_newEpoch_of_valid s hv
  exact once_invalid_never_valid commit (mtr_single_step commit s .newEpoch) h hv hnot

theorem rebind_after_detach_invalid (s : State P S J Sigma) {hd : Handle S}
    (hv : ValidHandle hd s) :
    ¬ ValidHandle hd (bind (detachHandle s hd.slot hd.gen) hd.slot) := by
  have hg : s.live hd.slot = true ∧ s.gen hd.slot = hd.gen ∧ 0 < hd.gen :=
    ⟨hv.1, hv.2.1, hv.2.2.1⟩
  have hlive : (detachHandle s hd.slot hd.gen).live hd.slot = false :=
    detachHandle_live_self_of_guard s hd.slot hd.gen hg
  intro hv'
  unfold ValidHandle at hv'
  have hgen := hv'.2.1
  have hgnew : (bind (detachHandle s hd.slot hd.gen) hd.slot).gen hd.slot = hd.gen + 1 := by
    rw [bind_gen_self_of_live_false _ _ hlive, detachHandle_gen, hv.2.1]
  rw [hgnew] at hgen
  omega

theorem after_rebind_never_valid (commit : Op → Sigma → Sigma)
    {s : State P S J Sigma} {hd : Handle S} (hv : ValidHandle hd s)
    {acts : List (Act P S J Op)} {t : State P S J Sigma}
    (h : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      (bind (detachHandle s hd.slot hd.gen) hd.slot) acts t) :
    ¬ ValidHandle hd t := by
  have hnot : ¬ ValidHandle hd (bind (detachHandle s hd.slot hd.gen) hd.slot) :=
    rebind_after_detach_invalid s hv
  have hd1 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s [Act.detachHandle hd.slot hd.gen] (detachHandle s hd.slot hd.gen) :=
    mtr_single_step commit s (.detachHandle hd.slot hd.gen)
  have hb1 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      (detachHandle s hd.slot hd.gen) [Act.bind hd.slot]
      (bind (detachHandle s hd.slot hd.gen) hd.slot) :=
    mtr_single_step commit (detachHandle s hd.slot hd.gen) (.bind hd.slot)
  have h12 : (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s [Act.detachHandle hd.slot hd.gen, Act.bind hd.slot]
      (bind (detachHandle s hd.slot hd.gen) hd.slot) := by
    have hc := Cslib.LTS.MTr.comp
      (lts := lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit)
      hd1 hb1
    simpa using hc
  exact once_invalid_never_valid commit h12 h hv hnot

end Composition
