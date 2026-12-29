import Unified.Refinement
import Handles.Invalidation

set_option linter.unusedSectionVars false

/-!
# U2 (收尾): invalidation of a once-valid handle is permanent for all finite futures

`ValidHandle h s` is definitionally `Handles.Valid (toHandlesHandle h)
(projectHandles s)` (`valid_handles_project`).  Every finite unified
`MTr` execution projects to a finite `Handles.MTr` execution with the same
projected endpoints (`project_mtr_simulation_handles`).  Applying the already
proved Handles H8 (`Handles.once_invalid_never_valid`) to two consecutive
projected runs gives the arbitrary-future permanence theorem
`invalidHandle_permanent`: if `h` is valid at `s`, the unified execution reaches
`u` with `h` invalid and then continues to any finite future `t`, then `h` is
invalid at `t`.  No `Inv` or reachability hypothesis is needed: the argument is
structural and holds for arbitrary states.

The second part records that a write / commit / submit that uses an invalid
handle is rejected with the whole state unchanged (`*_no_effect`), so an
invalidated handle can neither become valid again through any action (including
`Bind` rebinding, `NewEpoch`, ...) nor take effect in a write or commit.

Boundary: the hypothesis "was valid at `s`" is essential.  A never-valid
"future generation" handle can become valid after a legal `Bind`; see
`Unified.demo_forged_handle_becomes_valid` in `Unified.Nonvacuity`.
-/

namespace Unified

open Composition
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Single-step `MTr` helper -/

/-- A single unified command is the one-action CSLib `MTr` to `step`. -/
theorem mtr_single_step (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op) :
    (lts cfg commit).MTr s [c] (step cfg commit s c) :=
  Cslib.LTS.MTr.stepL (lts := lts cfg commit) rfl Cslib.LTS.MTr.refl

/-! ## Main theorem: once valid, then invalid, never valid again -/

/-- **U2 arbitrary-future permanence.**  If a handle `h` was valid at `s`, the
unified execution reaches `u` (after any finite command list) with `h` invalid,
and then continues for any finite command list to `t`, then `h` is invalid at
`t`.  Proved by projecting both `MTr` segments to the real imported `Handles`
LTS (`project_mtr_simulation_handles`) and applying Handles H8
(`Handles.once_invalid_never_valid`). -/
theorem invalidHandle_permanent (cfg : Config) (commit : Op → Sigma → Sigma)
    {s u t : State P R S J Op Sigma}
    {cmds₁ cmds₂ : List (Cmd P R S J Op)}
    (h1 : (lts cfg commit).MTr s cmds₁ u)
    (h2 : (lts cfg commit).MTr u cmds₂ t)
    {h : Handle S} (hs : ValidHandle h s) (hu : ¬ ValidHandle h u) :
    ¬ ValidHandle h t := by
  obtain ⟨acts₁, hm₁⟩ := project_mtr_simulation_handles cfg commit h1
  obtain ⟨acts₂, hm₂⟩ := project_mtr_simulation_handles cfg commit h2
  have hsH : Handles.Valid (toHandlesHandle h) (projectHandles s) :=
    valid_handles_project.mpr hs
  have huH : ¬ Handles.Valid (toHandlesHandle h) (projectHandles u) :=
    fun hv => hu (valid_handles_project.mp hv)
  have htH : ¬ Handles.Valid (toHandlesHandle h) (projectHandles t) :=
    Handles.once_invalid_never_valid commit hm₁ hm₂ hsH huH
  intro ht
  exact htH (valid_handles_project.mpr ht)

/-- The same permanence result for a handle that becomes invalid in one concrete
step `s → step s c` and is then followed by any finite execution. -/
theorem invalidHandle_after_step_permanent (cfg : Config) (commit : Op → Sigma → Sigma)
    {s t : State P R S J Op Sigma} {c : Cmd P R S J Op}
    {cmds : List (Cmd P R S J Op)} {h : Handle S}
    (hs : ValidHandle h s) (hstep : ¬ ValidHandle h (step cfg commit s c))
    (hrest : (lts cfg commit).MTr (step cfg commit s c) cmds t) :
    ¬ ValidHandle h t :=
  invalidHandle_permanent cfg commit (mtr_single_step cfg commit s c) hrest hs hstep

/-! ## Three concrete invalidating steps and all finite futures -/

/-- A handle on a detached slot (which was valid at `s`) never becomes valid
again in any finite future execution. -/
theorem after_detachHandle_never_valid (cfg : Config) (commit : Op → Sigma → Sigma)
    {s t : State P R S J Op Sigma} {slot : S} {g : Nat}
    {cmds : List (Cmd P R S J Op)}
    (hg : DetachHandleGuard s slot g) {h : Handle S} (hs : ValidHandle h s)
    (hslot : h.slot = slot)
    (hrest : (lts cfg commit).MTr (step cfg commit s (.detachHandle slot g)) cmds t) :
    ¬ ValidHandle h t :=
  invalidHandle_after_step_permanent cfg commit hs
    (detachHandle_invalidates_slot cfg commit hg hslot) hrest

/-- A handle at the old epoch (which was valid at `s`) never becomes valid
again in any finite future execution after a successful `NewEpoch`. -/
theorem after_newEpoch_never_valid (cfg : Config) (commit : Op → Sigma → Sigma)
    {s t : State P R S J Op Sigma} {cmds : List (Cmd P R S J Op)}
    (hg : NewEpochGuard cfg s) {h : Handle S} (hs : ValidHandle h s)
    (hrest : (lts cfg commit).MTr (step cfg commit s .newEpoch) cmds t) :
    ¬ ValidHandle h t :=
  invalidHandle_after_step_permanent cfg commit hs
    (newEpoch_invalidates_old_epoch cfg commit hg hs.2.2.2.symm) hrest

/-! ## Using an invalid handle has no effect -/

/-- `TryWrite p g h op` with an invalid handle leaves the entire state
unchanged (it returns an `Error`; the log's exact error tag depends on earlier
guards, e.g. `directWriteDisabled` or `invalidHandle`). -/
theorem invalidHandle_tryWrite_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) {h : Handle S} (hinv : ¬ ValidHandle h s)
    (p : P) (g : Nat) (op : Op) :
    step cfg commit s (.tryWrite p g h op) = s := by
  have hg : ¬ TryWriteGuard cfg s p g h := fun hguard => hinv hguard.2.2.2
  rw [step, exec_tryWrite_error cfg commit s p g h op hg]

/-- `TryCommit p g j` whose captured handle `jobHandle j` is the invalid handle
leaves the entire state unchanged.  `TryCommit` never rebuilds a handle from
the caller arguments. -/
theorem invalidHandle_tryCommit_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) {h : Handle S} (hinv : ¬ ValidHandle h s)
    (p : P) (g : Nat) (j : J) (hj : s.jobHandle j = h) :
    step cfg commit s (.tryCommit p g j) = s := by
  have hg : ¬ TryCommitGuard s p g j := by
    intro hguard
    apply hinv
    rw [← hj]
    exact hguard.2.2.2.2.2.1
  rw [step, exec_tryCommit_error cfg commit s p g j hg]

/-- `Submit p g h j` with an invalid handle leaves the entire state unchanged. -/
theorem invalidHandle_submit_no_effect (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) {h : Handle S} (hinv : ¬ ValidHandle h s)
    (p : P) (g : Nat) (j : J) :
    step cfg commit s (.submit p g h j) = s := by
  have hg : ¬ SubmitGuard cfg s p g h j := fun hguard => hinv hguard.2.2.2.2.1
  rw [step, exec_submit_error cfg commit s p g h j hg]

/-- **Bundled U2 consequence.**  After a once-valid handle is invalid at `t`, it
stays invalid at `t`, and every direct write / captured-handle commit / submit
that uses it is rejected without changing any state component.  Since the
permanence theorem quantifies over every finite continuation, this holds at
every future state. -/
theorem invalidHandle_permanent_and_use_no_effect
    (cfg : Config) (commit : Op → Sigma → Sigma)
    {s u t : State P R S J Op Sigma}
    {cmds₁ cmds₂ : List (Cmd P R S J Op)}
    (h1 : (lts cfg commit).MTr s cmds₁ u)
    (h2 : (lts cfg commit).MTr u cmds₂ t)
    {h : Handle S} (hs : ValidHandle h s) (hu : ¬ ValidHandle h u) :
    (¬ ValidHandle h t) ∧
      (∀ (p : P) (g : Nat) (op : Op),
        step cfg commit t (.tryWrite p g h op) = t) ∧
      (∀ (p : P) (g : Nat) (j : J), t.jobHandle j = h →
        step cfg commit t (.tryCommit p g j) = t) ∧
      (∀ (p : P) (g : Nat) (j : J),
        step cfg commit t (.submit p g h j) = t) := by
  have ht : ¬ ValidHandle h t := invalidHandle_permanent cfg commit h1 h2 hs hu
  exact ⟨ht,
    fun p g op => invalidHandle_tryWrite_no_effect cfg commit t ht p g op,
    fun p g j hj => invalidHandle_tryCommit_no_effect cfg commit t ht p g j hj,
    fun p g j => invalidHandle_submit_no_effect cfg commit t ht p g j⟩

end Unified
