import ApplyBridge.Examples

/-!
# Reachable defect counterexamples

The defective variants below are separate functions, not changes to the main
model or its proofs.  Both are exercised on a reachable pre-state (`wWrite`,
one successful direct write after `demoInit`) with a stale session generation.
The correct transition rejects with identity; the defects violate zero-change
(directly writing `mem`, or updating ghosts before rejecting).
-/

namespace ApplyBridge

variable {P S J Op Mem : Type*} [DecidableEq P] [DecidableEq J]

/-- Defect A: apply the domain operation to `mem` before validation, then still
return the validation error on rejection. -/
def defectApplyBeforeValidate (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) : State P S J Op Mem × ReplyNew :=
  match cmd with
  | .write p g h op =>
      let touched := { s with mem := D.apply op s.mem }
      match validate D s cmd with
      | .accepted _ => stepNew D s cmd
      | .rejected out => (touched, .error out)
  | .commit _ _ _ => stepNew D s cmd

/-- Defect B: update commit/last-writer ghosts before validation, then still
return the validation error on rejection. -/
def defectGhostBeforeValidate (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) : State P S J Op Mem × ReplyNew :=
  match cmd with
  | .write p g h _op =>
      let touched :=
        { s with
            lastCommit := some ⟨p, g, h⟩
            lastWriter := Function.update s.lastWriter p g }
      match validate D s cmd with
      | .accepted _ => stepNew D s cmd
      | .rejected out => (touched, .error out)
  | .commit _ _ _ => stepNew D s cmd

theorem defectApply_before_validate_write_reject {D : Domain Op Mem}
    {s : State P S J Op Mem} {p : P} {g : Nat} {h : Handle S} {op : Op}
    {e : LegacyError} (hg : gate s (.write p g h op) = .reject e) :
    defectApplyBeforeValidate D s (.write p g h op) =
      ({ s with mem := D.apply op s.mem },
        .error { status := gateStatus e, domain := 0 }) := by
  have hv := validate_of_gate_reject (D := D) hg
  simp [defectApplyBeforeValidate, hv]

theorem defectGhost_before_validate_write_reject {D : Domain Op Mem}
    {s : State P S J Op Mem} {p : P} {g : Nat} {h : Handle S} {op : Op}
    {e : LegacyError} (hg : gate s (.write p g h op) = .reject e) :
    defectGhostBeforeValidate D s (.write p g h op) =
      ({ s with
          lastCommit := some ⟨p, g, h⟩
          lastWriter := Function.update s.lastWriter p g },
        .error { status := gateStatus e, domain := 0 }) := by
  have hv := validate_of_gate_reject (D := D) hg
  simp [defectGhostBeforeValidate, hv]

theorem defectApply_stale_eval :
    defectApplyBeforeValidate demoDomain wWrite cmdStale =
      ({ wWrite with mem := demoDomain.apply 2 wWrite.mem },
        .error { status := .SessionInactive, domain := 0 }) := by
  have hg := gate_stale_after_write
  simpa [cmdStale, gateStatus] using
    (defectApply_before_validate_write_reject (D := demoDomain)
      (s := wWrite) (p := (0 : Fin 2)) (g := 6) (h := demoHandle) (op := 2)
      (e := .gate .SessionInactive) hg)

theorem defectGhost_stale_eval :
    defectGhostBeforeValidate demoDomain wWrite cmdStale =
      ({ wWrite with
          lastCommit := some ⟨(0 : Fin 2), 6, demoHandle⟩
          lastWriter := Function.update wWrite.lastWriter 0 6 },
        .error { status := .SessionInactive, domain := 0 }) := by
  have hg := gate_stale_after_write
  simpa [cmdStale, gateStatus] using
    (defectGhost_before_validate_write_reject (D := demoDomain)
      (s := wWrite) (p := (0 : Fin 2)) (g := 6) (h := demoHandle) (op := 2)
      (e := .gate .SessionInactive) hg)

theorem wWrite_lastCommit :
    wWrite.lastCommit = some ⟨(0 : Fin 2), 7, demoHandle⟩ :=
  wWrite_ghosts_jobs.2.1

theorem wWrite_lastWriter : wWrite.lastWriter 0 = 7 :=
  wWrite_ghosts_jobs.2.2.1

theorem defectApply_mem :
    (defectApplyBeforeValidate demoDomain wWrite cmdStale).1.mem = 14 := by
  rw [defectApply_stale_eval]
  simp [demoDomain, wWrite_mem]

theorem defectApply_not_identity :
    (defectApplyBeforeValidate demoDomain wWrite cmdStale).1 ≠ wWrite := by
  intro heq
  have hmem := congrArg State.mem heq
  rw [defectApply_mem, wWrite_mem] at hmem
  exact absurd hmem (by decide)

theorem defectGhost_lastCommit :
    (defectGhostBeforeValidate demoDomain wWrite cmdStale).1.lastCommit =
      some ⟨(0 : Fin 2), 6, demoHandle⟩ := by
  rw [defectGhost_stale_eval]

theorem defectGhost_lastWriter :
    (defectGhostBeforeValidate demoDomain wWrite cmdStale).1.lastWriter 0 = 6 := by
  rw [defectGhost_stale_eval]
  simp [Function.update]

theorem defectGhost_not_identity :
    (defectGhostBeforeValidate demoDomain wWrite cmdStale).1 ≠ wWrite := by
  intro heq
  have hlc := congrArg State.lastCommit heq
  rw [defectGhost_lastCommit, wWrite_lastCommit] at hlc
  simp at hlc

/-- Reachable, invariant-preserving pre-state and exact defect counterexample:
defect A changes `mem` even though the correct transition rejects with identity. -/
theorem defect_apply_before_validate_counterexample :
    ReachableNew demoDomain demoInit wWrite ∧ Inv wWrite ∧
      (stepNew demoDomain wWrite cmdStale).1 = wWrite ∧
      (stepNew demoDomain wWrite cmdStale).2 =
        .error { status := .SessionInactive, domain := 0 } ∧
      (defectApplyBeforeValidate demoDomain wWrite cmdStale).1.mem = 14 ∧
      (defectApplyBeforeValidate demoDomain wWrite cmdStale).1 ≠ wWrite := by
  exact ⟨wWrite_reachable, wWrite_inv, wReject_identity.1, wReject_identity.2,
    defectApply_mem, defectApply_not_identity⟩

/-- The main model rejects with exact zero-change; defect A violates that
zero-change property while returning the same error status. -/
theorem defect_apply_before_validate_violates_zero_change :
    (stepNew demoDomain wWrite cmdStale).1 = wWrite ∧
      (defectApplyBeforeValidate demoDomain wWrite cmdStale).2 =
        .error { status := .SessionInactive, domain := 0 } ∧
      (defectApplyBeforeValidate demoDomain wWrite cmdStale).1 ≠ wWrite := by
  refine ⟨wReject_identity.1, ?_, defectApply_not_identity⟩
  rw [defectApply_stale_eval]

/-- Reachable ghost-update defect counterexample: correct rejection leaves
`lastCommit`/`lastWriter` at the previous successful write; defect B changes
them despite rejecting. -/
theorem defect_ghost_before_validate_counterexample :
    ReachableNew demoDomain demoInit wWrite ∧ Inv wWrite ∧
      (stepNew demoDomain wWrite cmdStale).1 = wWrite ∧
      (stepNew demoDomain wWrite cmdStale).1.lastCommit =
        some ⟨(0 : Fin 2), 7, demoHandle⟩ ∧
      (stepNew demoDomain wWrite cmdStale).1.lastWriter 0 = 7 ∧
      (defectGhostBeforeValidate demoDomain wWrite cmdStale).1.lastCommit =
        some ⟨(0 : Fin 2), 6, demoHandle⟩ ∧
      (defectGhostBeforeValidate demoDomain wWrite cmdStale).1.lastWriter 0 = 6 ∧
      (defectGhostBeforeValidate demoDomain wWrite cmdStale).1 ≠ wWrite := by
  refine ⟨wWrite_reachable, wWrite_inv, wReject_identity.1, ?_, ?_,
    defectGhost_lastCommit, defectGhost_lastWriter, defectGhost_not_identity⟩
  · rw [wReject_identity.1]; exact wWrite_lastCommit
  · rw [wReject_identity.1]; exact wWrite_lastWriter

/-- The ghost defect also returns the right error yet violates zero-change of
protocol ghosts. -/
theorem defect_ghost_before_validate_violates_zero_change :
    (stepNew demoDomain wWrite cmdStale).1.lastCommit =
        some ⟨(0 : Fin 2), 7, demoHandle⟩ ∧
      (defectGhostBeforeValidate demoDomain wWrite cmdStale).1.lastCommit =
        some ⟨(0 : Fin 2), 6, demoHandle⟩ ∧
      (defectGhostBeforeValidate demoDomain wWrite cmdStale).1 ≠ wWrite := by
  refine ⟨?_, defectGhost_lastCommit, defectGhost_not_identity⟩
  rw [wReject_identity.1]
  exact wWrite_lastCommit

/-- The main model's general zero-change theorem applies to this reachable
rejection, so it cannot have either defect. -/
theorem main_model_reject_zero_change :
    (stepNew demoDomain wWrite cmdStale).1 = wWrite :=
  stepNew_reject_zero_change demoDomain wWrite cmdStale
    ⟨{ status := .SessionInactive, domain := 0 }, wReject_identity.2⟩

end ApplyBridge
