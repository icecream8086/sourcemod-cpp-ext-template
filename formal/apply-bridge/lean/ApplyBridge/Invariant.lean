import ApplyBridge.Core

/-!
# Reachable-state invariant for the hot protocol subset

`Inv` is deliberately small and only asserts properties needed for the bridge:
every idle job row has its owner generation, owner handle, payload and confirmed
ticket cleared.  It is preserved by both hot transitions (write leaves all job
fields untouched; commit resets only its target job and retains its ticket),
and lifted to arbitrary finite executions through CSLib's `MTr`.
-/

namespace ApplyBridge

variable {P S J Op Mem : Type*} [DecidableEq P] [DecidableEq J]

/-- An idle job has no captured owner/handle, no payload and no confirmation. -/
def IdleShape (s : State P S J Op Mem) (j : J) : Prop :=
  s.jobState j = .idle →
    s.jobOwnerGen j = 0 ∧ s.jobHandle j = none ∧
      s.jobPayload j = none ∧ s.confirmed j = 0

/-- Reachable-state invariant of the modelled hot subset. -/
def Inv (s : State P S J Op Mem) : Prop :=
  ∀ j, IdleShape s j

theorem Inv.applyMem (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) (a : Accepted D s cmd) (h : Inv s) :
    Inv (applyMem D s cmd a) := by
  intro j
  exact h j

theorem Inv.recordWrite (s : State P S J Op Mem) (p : P) (g : Nat)
    (h : Handle S) (op : Op) (hinv : Inv s) :
    Inv (recordSideEffects s (.write p g h op) op) := by
  intro j
  exact hinv j

theorem Inv.recordCommit (s : State P S J Op Mem) (p : P) (g : Nat)
    (j : J) (op : Op) (hinv : Inv s) :
    Inv (recordSideEffects s (.commit p g j) op) := by
  intro k
  unfold IdleShape
  by_cases hkj : k = j
  · subst k
    simp [recordSideEffects, Function.update]
  · have hk := hinv k
    unfold IdleShape at hk
    simpa [recordSideEffects, Function.update, hkj] using hk

theorem Inv.recordSideEffects (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) (op : Op) (hinv : Inv s) :
    Inv (recordSideEffects s cmd op) := by
  cases cmd with
  | write p g h _ => exact hinv.recordWrite s p g h op
  | commit p g j => exact hinv.recordCommit s p g j op

theorem init_inv (enableDirectWrite : Bool) (knownP : P → Bool)
    (knownS : S → Bool) (knownJ : J → Bool) (jobPlugin : J → P) (mem : Mem) :
    Inv (State.init (Op := Op) enableDirectWrite knownP knownS knownJ jobPlugin mem) := by
  intro j
  unfold IdleShape
  simp [State.init]

theorem inv_stepNew (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) (h : Inv s) : Inv (stepNew D s cmd).1 := by
  unfold stepNew
  cases validate D s cmd with
  | rejected out => exact h
  | accepted a =>
      dsimp
      exact Inv.recordSideEffects _ cmd a.op (Inv.applyMem D s cmd a h)

theorem runNew_inv (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmds : List (HotCmd P S J Op)) (h : Inv s) : Inv (runNew D s cmds) := by
  induction cmds generalizing s with
  | nil => simpa [runNew] using h
  | cons c cs ih =>
      simpa [runNew] using ih (stepNew D s c).1 (inv_stepNew D s c h)

theorem reachable_inv (D : Domain Op Mem) {s t : State P S J Op Mem}
    (hreach : ReachableNew D s t) (h : Inv s) : Inv t := by
  rcases hreach with ⟨cmds, hmtr⟩
  have ht : t = runNew D s cmds := mtr_eq_run_new D hmtr
  rw [ht]
  exact runNew_inv D s cmds h

end ApplyBridge
