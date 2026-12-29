import Composition.Nonvacuity

set_option linter.unusedSectionVars false

/-!
# Three weakened commit gates and concrete reachable counterexamples

Only `TryCommit` is weakened in each variant; `Submit`, `Complete`, lifecycle
actions and every other action use the correct `step`.  Each variant has a
generic buggy step/LTS and a concrete `Unit`/`Nat` trace from `State.init` that is
proved reachable with CSLib `MTr`.  In every trace the correct model rejects the
final commit (memory stays `0`, ghost commit stays `none`), whereas the buggy
model writes memory `1` and a stale `(p,g,h)` into `lastCommit`, falsifying C4
and therefore `Inv`.
-/

namespace Composition.Defects

open Composition

/-! ## Generic weakened gates -/

section Generic

variable {P S J Sigma Op : Type*} [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-- Handle validity with the epoch conjunct removed; used only by the epoch-gate
defect.  It still requires live, generation equality and positive generation. -/
def validNoEpoch (h : Handle S) (s : State P S J Sigma) : Prop :=
  s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen

instance decidableValidNoEpoch (h : Handle S) (s : State P S J Sigma) :
    Decidable (validNoEpoch h s) := by
  unfold validNoEpoch
  infer_instance

/-- Defect 1: `TryCommit` omits `SessionActive`; it still requires done job, exact
captured owner `(p,g,h)` and `ValidHandle h`. -/
def tryCommitSkipSession (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) : State P S J Sigma :=
  match s.owner j with
  | none => s
  | some (p', g', h) =>
      if _hg : s.jobState j = JobState.done ∧ p' = p ∧ g' = g ∧ ValidHandle h s then
        { s with
            mem := commit op s.mem
            lastCommit := some (p, g, h)
            jobState := Function.update s.jobState j JobState.idle
            owner := Function.update s.owner j none }
      else s

/-- Defect 2: `TryCommit` omits the entire `ValidHandle` check; it still requires
the active session and exact job/owner match. -/
def tryCommitSkipHandle (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) : State P S J Sigma :=
  match s.owner j with
  | none => s
  | some (p', g', h) =>
      if _hg : SessionActive s p g ∧ s.jobState j = JobState.done ∧
          p' = p ∧ g' = g then
        { s with
            mem := commit op s.mem
            lastCommit := some (p, g, h)
            jobState := Function.update s.jobState j JobState.idle
            owner := Function.update s.owner j none }
      else s

/-- Defect 3: `TryCommit` omits only the epoch equality, while retaining active
session, done job, captured owner, live slot, generation equality and `gen > 0`. -/
def tryCommitSkipEpoch (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) : State P S J Sigma :=
  match s.owner j with
  | none => s
  | some (p', g', h) =>
      if _hg : SessionActive s p g ∧ s.jobState j = JobState.done ∧
          p' = p ∧ g' = g ∧ validNoEpoch h s then
        { s with
            mem := commit op s.mem
            lastCommit := some (p, g, h)
            jobState := Function.update s.jobState j JobState.idle
            owner := Function.update s.owner j none }
      else s

/-- Buggy dispatcher 1: only the `tryCommit` branch is replaced. -/
def skipSessionStep (commit : Op → Sigma → Sigma) (s : State P S J Sigma) :
    Act P S J Op → State P S J Sigma
  | .tryCommit p g j op => tryCommitSkipSession commit s p g j op
  | a => step commit s a

def skipSessionLts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State P S J Sigma) (Act P S J Op) :=
  { Tr := fun s a t => t = skipSessionStep commit s a }

theorem skipSession_mtr_run (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (acts : List (Act P S J Op)) :
    (skipSessionLts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts (acts.foldl (skipSessionStep commit) s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL
        (lts := skipSessionLts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit)
        (s2 := skipSessionStep commit s a) rfl (ih (skipSessionStep commit s a))

/-- Buggy dispatcher 2: only the `tryCommit` branch is replaced. -/
def skipHandleStep (commit : Op → Sigma → Sigma) (s : State P S J Sigma) :
    Act P S J Op → State P S J Sigma
  | .tryCommit p g j op => tryCommitSkipHandle commit s p g j op
  | a => step commit s a

def skipHandleLts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State P S J Sigma) (Act P S J Op) :=
  { Tr := fun s a t => t = skipHandleStep commit s a }

theorem skipHandle_mtr_run (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (acts : List (Act P S J Op)) :
    (skipHandleLts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts (acts.foldl (skipHandleStep commit) s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL
        (lts := skipHandleLts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit)
        (s2 := skipHandleStep commit s a) rfl (ih (skipHandleStep commit s a))

/-- Buggy dispatcher 3: only the `tryCommit` branch is replaced. -/
def skipEpochStep (commit : Op → Sigma → Sigma) (s : State P S J Sigma) :
    Act P S J Op → State P S J Sigma
  | .tryCommit p g j op => tryCommitSkipEpoch commit s p g j op
  | a => step commit s a

def skipEpochLts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State P S J Sigma) (Act P S J Op) :=
  { Tr := fun s a t => t = skipEpochStep commit s a }

theorem skipEpoch_mtr_run (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (acts : List (Act P S J Op)) :
    (skipEpochLts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      s acts (acts.foldl (skipEpochStep commit) s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL
        (lts := skipEpochLts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit)
        (s2 := skipEpochStep commit s a) rfl (ih (skipEpochStep commit s a))

end Generic

/-! ## Concrete Unit/Nat instance -/

abbrev CState := State Unit Unit Unit Nat

def init0 : CState := State.init (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) 0

/-- Captured handle from the first legitimate bind: gen 1, epoch 0. -/
def h1 : Handle Unit := firstHandle ()

/-- The same handle shape at epoch 1, shown for comparison with the epoch defect. -/
def hEpoch1 : Handle Unit := { slot := (), gen := 1, epoch := 1 }

def traceSkipSession : List (Act Unit Unit Unit Unit) :=
  [.attach (), .bind (), .submit () 1 h1 (), .complete (),
    .detachSession () 1, .attach (), .tryCommit () 1 () ()]

def traceSkipHandle : List (Act Unit Unit Unit Unit) :=
  [.attach (), .bind (), .submit () 1 h1 (), .complete (),
    .detachHandle () 1, .bind (), .tryCommit () 1 () ()]

def traceSkipEpoch : List (Act Unit Unit Unit Unit) :=
  [.attach (), .bind (), .submit () 1 h1 (), .complete (),
    .newEpoch, .tryCommit () 1 () ()]

def correctSkipSessionRun : CState := run commitSucc init0 traceSkipSession

def buggySkipSessionRun : CState :=
  traceSkipSession.foldl (skipSessionStep commitSucc) init0

def correctSkipHandleRun : CState := run commitSucc init0 traceSkipHandle

def buggySkipHandleRun : CState :=
  traceSkipHandle.foldl (skipHandleStep commitSucc) init0

def correctSkipEpochRun : CState := run commitSucc init0 traceSkipEpoch

def buggySkipEpochRun : CState :=
  traceSkipEpoch.foldl (skipEpochStep commitSucc) init0

/-! ### Reachability in the correct and buggy LTSs -/

theorem correctSkipSessionRun_reachable :
    (lts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit) commitSucc).MTr
      init0 traceSkipSession correctSkipSessionRun :=
  mtr_run commitSucc init0 traceSkipSession

theorem buggySkipSessionRun_reachable :
    (skipSessionLts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
      commitSucc).MTr init0 traceSkipSession buggySkipSessionRun := by
  simpa [buggySkipSessionRun] using
    skipSession_mtr_run (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
      commitSucc init0 traceSkipSession

theorem correctSkipHandleRun_reachable :
    (lts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit) commitSucc).MTr
      init0 traceSkipHandle correctSkipHandleRun :=
  mtr_run commitSucc init0 traceSkipHandle

theorem buggySkipHandleRun_reachable :
    (skipHandleLts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
      commitSucc).MTr init0 traceSkipHandle buggySkipHandleRun := by
  simpa [buggySkipHandleRun] using
    skipHandle_mtr_run (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
      commitSucc init0 traceSkipHandle

theorem correctSkipEpochRun_reachable :
    (lts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit) commitSucc).MTr
      init0 traceSkipEpoch correctSkipEpochRun :=
  mtr_run commitSucc init0 traceSkipEpoch

theorem buggySkipEpochRun_reachable :
    (skipEpochLts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
      commitSucc).MTr init0 traceSkipEpoch buggySkipEpochRun := by
  simpa [buggySkipEpochRun] using
    skipEpoch_mtr_run (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
      commitSucc init0 traceSkipEpoch

/-! ### Correct runs remain invariant and reject -/

theorem correctSkipSessionRun_inv : Inv correctSkipSessionRun :=
  execution_inv commitSucc correctSkipSessionRun_reachable (init_inv 0)

theorem correctSkipHandleRun_inv : Inv correctSkipHandleRun :=
  execution_inv commitSucc correctSkipHandleRun_reachable (init_inv 0)

theorem correctSkipEpochRun_inv : Inv correctSkipEpochRun :=
  execution_inv commitSucc correctSkipEpochRun_reachable (init_inv 0)

theorem correctSkipSessionRun_mem : correctSkipSessionRun.mem = 0 := by decide

theorem correctSkipSessionRun_lastCommit : correctSkipSessionRun.lastCommit = none := by decide

theorem correctSkipSessionRun_jobState : correctSkipSessionRun.jobState () = JobState.done := by
  decide

theorem correctSkipSessionRun_owner :
    correctSkipSessionRun.owner () = some ((), 1, h1) := by decide

theorem correctSkipHandleRun_mem : correctSkipHandleRun.mem = 0 := by decide

theorem correctSkipHandleRun_lastCommit : correctSkipHandleRun.lastCommit = none := by decide

theorem correctSkipHandleRun_jobState : correctSkipHandleRun.jobState () = JobState.done := by
  decide

theorem correctSkipHandleRun_owner :
    correctSkipHandleRun.owner () = some ((), 1, h1) := by decide

theorem correctSkipEpochRun_mem : correctSkipEpochRun.mem = 0 := by decide

theorem correctSkipEpochRun_lastCommit : correctSkipEpochRun.lastCommit = none := by decide

theorem correctSkipEpochRun_jobState : correctSkipEpochRun.jobState () = JobState.done := by
  decide

theorem correctSkipEpochRun_owner :
    correctSkipEpochRun.owner () = some ((), 1, h1) := by decide

theorem correctSkipEpochRun_epoch : correctSkipEpochRun.epoch = 1 := by decide

/-! ### Defect 1: old session writes with a still-valid handle -/

theorem buggySkipSessionRun_mem : buggySkipSessionRun.mem = 1 := by decide

theorem buggySkipSessionRun_lastCommit :
    buggySkipSessionRun.lastCommit = some ((), 1, h1) := by decide

theorem buggySkipSessionRun_jobState : buggySkipSessionRun.jobState () = JobState.idle := by
  decide

theorem buggySkipSessionRun_owner : buggySkipSessionRun.owner () = none := by decide

theorem buggySkipSessionRun_active : buggySkipSessionRun.active () = 2 := by decide

theorem buggySkipSessionRun_live : buggySkipSessionRun.live () = true := by decide

theorem buggySkipSessionRun_gen : buggySkipSessionRun.gen () = 1 := by decide

theorem buggySkipSessionRun_epoch : buggySkipSessionRun.epoch = 0 := by decide

/-- In the session-gate defect a still-valid handle and done old owner bypass a
stale session: C4 fails because `active = 2` while `lastCommit.g = 1`. -/
theorem buggySkipSession_not_commitSound : ¬ CommitSound buggySkipSessionRun := by
  intro hsnd
  have hguard : buggySkipSessionRun.lastCommit = some ((), 1, h1) := by decide
  have hc := hsnd () 1 h1 hguard
  have hact : buggySkipSessionRun.active () = 2 := by decide
  have heq : buggySkipSessionRun.active () = 1 := hc.1.2
  rw [hact] at heq
  omega

theorem buggySkipSession_not_inv : ¬ Inv buggySkipSessionRun := by
  intro hi
  exact buggySkipSession_not_commitSound hi.commitSound

/-- Observed state after the session-gate defect: old owner consumed, memory and
stale `lastCommit` written even though the current active generation is 2. -/
theorem skipSession_counterexample :
    (skipSessionLts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
        commitSucc).MTr init0 traceSkipSession buggySkipSessionRun ∧
      buggySkipSessionRun.mem = 1 ∧ buggySkipSessionRun.lastCommit = some ((), 1, h1) ∧
      buggySkipSessionRun.jobState () = JobState.idle ∧
      buggySkipSessionRun.active () = 2 ∧
      buggySkipSessionRun.live () = true ∧ buggySkipSessionRun.gen () = 1 ∧
      ¬ CommitSound buggySkipSessionRun ∧ ¬ Inv buggySkipSessionRun ∧
      (lts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit) commitSucc).MTr
        init0 traceSkipSession correctSkipSessionRun ∧
      correctSkipSessionRun.mem = 0 ∧ correctSkipSessionRun.lastCommit = none ∧
      correctSkipSessionRun.jobState () = JobState.done ∧
      Inv correctSkipSessionRun := by
  exact ⟨buggySkipSessionRun_reachable, by decide, by decide, by decide, by decide,
    by decide, by decide, buggySkipSession_not_commitSound, buggySkipSession_not_inv,
    correctSkipSessionRun_reachable, by decide, by decide, by decide,
    correctSkipSessionRun_inv⟩

/-! ### Defect 2: old generation writes after detach and rebind -/

theorem buggySkipHandleRun_mem : buggySkipHandleRun.mem = 1 := by decide

theorem buggySkipHandleRun_lastCommit :
    buggySkipHandleRun.lastCommit = some ((), 1, h1) := by decide

theorem buggySkipHandleRun_jobState : buggySkipHandleRun.jobState () = JobState.idle := by
  decide

theorem buggySkipHandleRun_owner : buggySkipHandleRun.owner () = none := by decide

theorem buggySkipHandleRun_active : buggySkipHandleRun.active () = 1 := by decide

theorem buggySkipHandleRun_live : buggySkipHandleRun.live () = true := by decide

theorem buggySkipHandleRun_gen : buggySkipHandleRun.gen () = 2 := by decide

theorem buggySkipHandleRun_epoch : buggySkipHandleRun.epoch = 0 := by decide

/-- In the handle-gate defect the session is still active, but the captured
handle's generation 1 is stale against current slot generation 2. -/
theorem buggySkipHandle_not_commitSound : ¬ CommitSound buggySkipHandleRun := by
  intro hsnd
  have hguard : buggySkipHandleRun.lastCommit = some ((), 1, h1) := by decide
  have hc := hsnd () 1 h1 hguard
  have hv : ValidHandle h1 buggySkipHandleRun := hc.2
  have hgen : buggySkipHandleRun.gen () = 2 := by decide
  have hgenEq : buggySkipHandleRun.gen () = h1.gen := hv.2.1
  rw [hgen] at hgenEq
  have h1gen : h1.gen = 1 := rfl
  omega

theorem buggySkipHandle_not_inv : ¬ Inv buggySkipHandleRun := by
  intro hi
  exact buggySkipHandle_not_commitSound hi.commitSound

theorem skipHandle_counterexample :
    (skipHandleLts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
        commitSucc).MTr init0 traceSkipHandle buggySkipHandleRun ∧
      buggySkipHandleRun.mem = 1 ∧ buggySkipHandleRun.lastCommit = some ((), 1, h1) ∧
      buggySkipHandleRun.jobState () = JobState.idle ∧
      buggySkipHandleRun.active () = 1 ∧
      buggySkipHandleRun.live () = true ∧ buggySkipHandleRun.gen () = 2 ∧
      ¬ CommitSound buggySkipHandleRun ∧ ¬ Inv buggySkipHandleRun ∧
      (lts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit) commitSucc).MTr
        init0 traceSkipHandle correctSkipHandleRun ∧
      correctSkipHandleRun.mem = 0 ∧ correctSkipHandleRun.lastCommit = none ∧
      correctSkipHandleRun.jobState () = JobState.done ∧
      Inv correctSkipHandleRun := by
  exact ⟨buggySkipHandleRun_reachable, by decide, by decide, by decide, by decide,
    by decide, by decide, buggySkipHandle_not_commitSound, buggySkipHandle_not_inv,
    correctSkipHandleRun_reachable, by decide, by decide, by decide,
    correctSkipHandleRun_inv⟩

/-! ### Defect 3: old epoch writes with live slot and equal current generation -/

theorem buggySkipEpochRun_mem : buggySkipEpochRun.mem = 1 := by decide

theorem buggySkipEpochRun_lastCommit :
    buggySkipEpochRun.lastCommit = some ((), 1, h1) := by decide

theorem buggySkipEpochRun_jobState : buggySkipEpochRun.jobState () = JobState.idle := by
  decide

theorem buggySkipEpochRun_owner : buggySkipEpochRun.owner () = none := by decide

theorem buggySkipEpochRun_active : buggySkipEpochRun.active () = 1 := by decide

theorem buggySkipEpochRun_live : buggySkipEpochRun.live () = true := by decide

theorem buggySkipEpochRun_gen : buggySkipEpochRun.gen () = 1 := by decide

theorem buggySkipEpochRun_epoch : buggySkipEpochRun.epoch = 1 := by decide

/-- In the epoch-gate defect the slot is still live at generation 1, exactly equal
to the captured handle, but the current epoch is 1 while the handle's epoch is 0. -/
theorem buggySkipEpoch_not_commitSound : ¬ CommitSound buggySkipEpochRun := by
  intro hsnd
  have hguard : buggySkipEpochRun.lastCommit = some ((), 1, h1) := by decide
  have hc := hsnd () 1 h1 hguard
  have hv : ValidHandle h1 buggySkipEpochRun := hc.2
  have hep : buggySkipEpochRun.epoch = 1 := by decide
  have heq : buggySkipEpochRun.epoch = h1.epoch := hv.2.2.2
  rw [hep] at heq
  have h1e : h1.epoch = 0 := rfl
  omega

theorem buggySkipEpoch_not_inv : ¬ Inv buggySkipEpochRun := by
  intro hi
  exact buggySkipEpoch_not_commitSound hi.commitSound

theorem skipEpoch_counterexample :
    (skipEpochLts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
        commitSucc).MTr init0 traceSkipEpoch buggySkipEpochRun ∧
      buggySkipEpochRun.mem = 1 ∧ buggySkipEpochRun.lastCommit = some ((), 1, h1) ∧
      buggySkipEpochRun.jobState () = JobState.idle ∧
      buggySkipEpochRun.active () = 1 ∧
      buggySkipEpochRun.live () = true ∧ buggySkipEpochRun.gen () = 1 ∧
      buggySkipEpochRun.epoch = 1 ∧
      ¬ CommitSound buggySkipEpochRun ∧ ¬ Inv buggySkipEpochRun ∧
      (lts (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit) commitSucc).MTr
        init0 traceSkipEpoch correctSkipEpochRun ∧
      correctSkipEpochRun.mem = 0 ∧ correctSkipEpochRun.lastCommit = none ∧
      correctSkipEpochRun.jobState () = JobState.done ∧
      correctSkipEpochRun.epoch = 1 ∧ Inv correctSkipEpochRun := by
  exact ⟨buggySkipEpochRun_reachable, by decide, by decide, by decide, by decide,
    by decide, by decide, by decide, buggySkipEpoch_not_commitSound,
    buggySkipEpoch_not_inv, correctSkipEpochRun_reachable, by decide, by decide,
    by decide, by decide, correctSkipEpochRun_inv⟩

/-! ## Tiny computed values for the build log (proofs above use kernel `decide`) -/

#eval ("skipSession correct/buggy (mem,lastCommit,job,active,gen,epoch):",
  (correctSkipSessionRun.mem, correctSkipSessionRun.lastCommit,
    correctSkipSessionRun.jobState (), correctSkipSessionRun.active (),
    correctSkipSessionRun.gen (), correctSkipSessionRun.epoch),
  (buggySkipSessionRun.mem, buggySkipSessionRun.lastCommit,
    buggySkipSessionRun.jobState (), buggySkipSessionRun.active (),
    buggySkipSessionRun.gen (), buggySkipSessionRun.epoch))

#eval ("skipHandle correct/buggy (mem,lastCommit,job,active,live,gen,epoch):",
  (correctSkipHandleRun.mem, correctSkipHandleRun.lastCommit,
    correctSkipHandleRun.jobState (), correctSkipHandleRun.active (),
    correctSkipHandleRun.live (), correctSkipHandleRun.gen (),
    correctSkipHandleRun.epoch),
  (buggySkipHandleRun.mem, buggySkipHandleRun.lastCommit,
    buggySkipHandleRun.jobState (), buggySkipHandleRun.active (),
    buggySkipHandleRun.live (), buggySkipHandleRun.gen (),
    buggySkipHandleRun.epoch))

#eval ("skipEpoch correct/buggy (mem,lastCommit,job,active,live,gen,epoch):",
  (correctSkipEpochRun.mem, correctSkipEpochRun.lastCommit,
    correctSkipEpochRun.jobState (), correctSkipEpochRun.active (),
    correctSkipEpochRun.live (), correctSkipEpochRun.gen (),
    correctSkipEpochRun.epoch),
  (buggySkipEpochRun.mem, buggySkipEpochRun.lastCommit,
    buggySkipEpochRun.jobState (), buggySkipEpochRun.active (),
    buggySkipEpochRun.live (), buggySkipEpochRun.gen (),
    buggySkipEpochRun.epoch))

end Composition.Defects
