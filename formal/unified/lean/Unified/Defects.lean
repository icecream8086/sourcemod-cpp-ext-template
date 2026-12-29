import Unified.Refinement

set_option linter.unusedSectionVars false

/-!
# Three defects and reachable counterexamples

Each defect replaces exactly one command guard/implementation in the concrete
instance `P = R = S = J = Unit`, `Op = Bool`, `Sigma = Nat`, with bounds 2,
`commit true n = n + 1`, `commit false n = n + 2`:

* `IgnoreTicket`: `Complete` ignores the job ticket while still requiring
  `pending` (it confirms the caller's stale ticket).
* `DirectWriteSkipHandle`: `TryWrite` drops the `ValidHandle` gate.
* `DirectWriteSkipSession`: `TryWrite` drops the active-session gate `p,g`.

All traces below are real CSLib `MTr` runs of the corresponding LTS; the
endpoint facts are closed computations proved with `by decide` (kernel
reduction, no `native_decide`).  On every trace the correct model either keeps
the state unchanged or reaches a safe state, while the defective model reaches
a state violating the corresponding safety invariant.
-/

namespace Unified

open Composition
open Composition.JobState

/-! ## Generic LTS helpers for defective steps -/

def ltsOfStep {σ α : Type*} (stepFn : σ → α → σ) : Cslib.LTS σ α :=
  { Tr := fun s a t => t = stepFn s a }

theorem mtr_run_of_step {σ α : Type*} (stepFn : σ → α → σ) (s : σ) (acts : List α) :
    (ltsOfStep stepFn).MTr s acts (acts.foldl stepFn s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL (lts := ltsOfStep stepFn)
        (s2 := stepFn s a) rfl (ih (stepFn s a))

/-! ## Concrete demo instance -/

abbrev D := State Unit Unit Unit Unit Bool Nat

def demoCfg : Config where
  allowOverlap := true
  enableDirectWrite := true
  maxSessGen := 2
  maxSlotGen := 2
  maxEpoch := 2
  maxTicket := 2

def demoCommit : Bool → Nat → Nat
  | true, n => n + 1
  | false, n => n + 2

def demoH1 : Handle Unit := { slot := (), gen := 1, epoch := 0 }

def demoInit : D := State.init (P := Unit) (R := Unit) (S := Unit) (J := Unit)
  (Op := Bool) (Sigma := Nat) 0 (fun _ => ()) demoH1

/-! ## Defect 1: Complete ignores the ticket -/

def execCompleteIgnoreTicket (s : D) (j : Unit) (ticket : Nat) (payload : Bool) :
    D × Reply :=
  if s.jobState j = pending then
    ({ s with
        jobState := Function.update s.jobState j done
        jobPayload := Function.update s.jobPayload j (some payload)
        confirmedTicket := Function.update s.confirmedTicket j ticket
        sealedPayload := Function.update s.sealedPayload j (some payload) }, .Ok none)
  else (s, .Error .jobNotPending)

def execIgnoreTicket : Cmd Unit Unit Unit Unit Bool → D → D × Reply
  | .complete j ticket payload, s => execCompleteIgnoreTicket s j ticket payload
  | c, s => exec demoCfg demoCommit c s

def stepIgnoreTicket (s : D) (c : Cmd Unit Unit Unit Unit Bool) : D :=
  (execIgnoreTicket c s).1

def ltsIgnoreTicket : Cslib.LTS D (Cmd Unit Unit Unit Unit Bool) :=
  ltsOfStep stepIgnoreTicket

def runIgnoreTicket (s : D) (cmds : List (Cmd Unit Unit Unit Unit Bool)) : D :=
  cmds.foldl stepIgnoreTicket s

/-! ## Defect 2: TryWrite skips the handle-validity gate -/

def execTryWriteSkipHandle (s : D) (p : Unit) (g : Nat) (h : Handle Unit) (op : Bool) :
    D × Reply :=
  if demoCfg.enableDirectWrite = true ∧ 0 < g ∧ s.active p = g then
    ({ s with
        mem := demoCommit op s.mem
        lastCommit := some (p, g, h)
        lastWriter := Function.update s.lastWriter p g
        handleLastWrite := some h }, .Ok none)
  else (s, .Error (tryWriteError demoCfg s p g h))

def execSkipHandle : Cmd Unit Unit Unit Unit Bool → D → D × Reply
  | .tryWrite p g h op, s => execTryWriteSkipHandle s p g h op
  | c, s => exec demoCfg demoCommit c s

def stepSkipHandle (s : D) (c : Cmd Unit Unit Unit Unit Bool) : D :=
  (execSkipHandle c s).1

def ltsSkipHandle : Cslib.LTS D (Cmd Unit Unit Unit Unit Bool) :=
  ltsOfStep stepSkipHandle

def runSkipHandle (s : D) (cmds : List (Cmd Unit Unit Unit Unit Bool)) : D :=
  cmds.foldl stepSkipHandle s

/-! ## Defect 3: TryWrite skips the active-session gate -/

def execTryWriteSkipSession (s : D) (p : Unit) (g : Nat) (h : Handle Unit) (op : Bool) :
    D × Reply :=
  if demoCfg.enableDirectWrite = true ∧ 0 < g ∧ ValidHandle h s then
    ({ s with
        mem := demoCommit op s.mem
        lastCommit := some (p, g, h)
        lastWriter := Function.update s.lastWriter p g
        handleLastWrite := some h }, .Ok none)
  else (s, .Error (tryWriteError demoCfg s p g h))

def execSkipSession : Cmd Unit Unit Unit Unit Bool → D → D × Reply
  | .tryWrite p g h op, s => execTryWriteSkipSession s p g h op
  | c, s => exec demoCfg demoCommit c s

def stepSkipSession (s : D) (c : Cmd Unit Unit Unit Unit Bool) : D :=
  (execSkipSession c s).1

def ltsSkipSession : Cslib.LTS D (Cmd Unit Unit Unit Unit Bool) :=
  ltsOfStep stepSkipSession

def runSkipSession (s : D) (cmds : List (Cmd Unit Unit Unit Unit Bool)) : D :=
  cmds.foldl stepSkipSession s

/-! ## Concrete traces -/

/-- `Attach → Bind → Submit(1) → Complete(1,true) → TryCommit` succeeds. -/
def firstCommitCmds : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .submit () 1 demoH1 (), .complete () 1 true, .tryCommit () 1 ()]

def ignorePrefix : List (Cmd Unit Unit Unit Unit Bool) :=
  firstCommitCmds ++ [.submit () 1 demoH1 (), .complete () 1 false]

def traceIgnore : List (Cmd Unit Unit Unit Unit Bool) :=
  ignorePrefix ++ [.tryCommit () 1 ()]

/-- Detach the handle (invalidating it) and then attempt a direct write with the
dead handle. -/
def traceSkipHandle : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .detachHandle () 1, .tryWrite () 1 demoH1 true]

/-- Advance the epoch (invalidating every old-epoch handle) and then attempt a
direct write with the old-epoch handle. -/
def traceSkipHandleEpoch : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .newEpoch, .tryWrite () 1 demoH1 true]

/-- Write directly, detach the session (leaving the handle live), then attempt
another direct write with the old session generation. -/
def traceSkipSession : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .tryWrite () 1 demoH1 true, .detachSession () 1,
    .tryWrite () 1 demoH1 false]

/-! ## Reachability (real CSLib `MTr`, correct and defective LTS) -/

theorem ignoreTicket_correct_mtr :
    (lts demoCfg demoCommit).MTr demoInit traceIgnore
      (run demoCfg demoCommit demoInit traceIgnore) :=
  mtr_run demoCfg demoCommit demoInit traceIgnore

theorem ignoreTicket_buggy_mtr :
    ltsIgnoreTicket.MTr demoInit traceIgnore (runIgnoreTicket demoInit traceIgnore) :=
  mtr_run_of_step stepIgnoreTicket demoInit traceIgnore

theorem skipHandle_correct_mtr :
    (lts demoCfg demoCommit).MTr demoInit traceSkipHandle
      (run demoCfg demoCommit demoInit traceSkipHandle) :=
  mtr_run demoCfg demoCommit demoInit traceSkipHandle

theorem skipHandle_buggy_mtr :
    ltsSkipHandle.MTr demoInit traceSkipHandle (runSkipHandle demoInit traceSkipHandle) :=
  mtr_run_of_step stepSkipHandle demoInit traceSkipHandle

theorem skipHandleEpoch_correct_mtr :
    (lts demoCfg demoCommit).MTr demoInit traceSkipHandleEpoch
      (run demoCfg demoCommit demoInit traceSkipHandleEpoch) :=
  mtr_run demoCfg demoCommit demoInit traceSkipHandleEpoch

theorem skipHandleEpoch_buggy_mtr :
    ltsSkipHandle.MTr demoInit traceSkipHandleEpoch (runSkipHandle demoInit traceSkipHandleEpoch) :=
  mtr_run_of_step stepSkipHandle demoInit traceSkipHandleEpoch

theorem skipSession_correct_mtr :
    (lts demoCfg demoCommit).MTr demoInit traceSkipSession
      (run demoCfg demoCommit demoInit traceSkipSession) :=
  mtr_run demoCfg demoCommit demoInit traceSkipSession

theorem skipSession_buggy_mtr :
    ltsSkipSession.MTr demoInit traceSkipSession (runSkipSession demoInit traceSkipSession) :=
  mtr_run_of_step stepSkipSession demoInit traceSkipSession

/-! ### Defect 1 endpoint facts and U4 violation -/

theorem ignoreTicket_correct_prefix :
    (run demoCfg demoCommit demoInit ignorePrefix).jobState () = pending ∧
      (run demoCfg demoCommit demoInit ignorePrefix).jobPayload () = none ∧
      (run demoCfg demoCommit demoInit ignorePrefix).confirmedTicket () = 0 ∧
      (run demoCfg demoCommit demoInit ignorePrefix).sealedPayload () = none ∧
      (run demoCfg demoCommit demoInit ignorePrefix).jobTicket () = 2 := by
  decide

theorem ignoreTicket_buggy_prefix :
    (runIgnoreTicket demoInit ignorePrefix).jobState () = done ∧
      (runIgnoreTicket demoInit ignorePrefix).jobPayload () = some false ∧
      (runIgnoreTicket demoInit ignorePrefix).sealedPayload () = some false ∧
      (runIgnoreTicket demoInit ignorePrefix).confirmedTicket () = 1 ∧
      (runIgnoreTicket demoInit ignorePrefix).jobTicket () = 2 := by
  decide

/-- The buggy prefix violates U4 completion soundness: on a done job,
`confirmedTicket = 1` but the current ticket is `2`. -/
theorem ignoreTicket_buggy_not_completionSound :
    ¬ CompletionSound (runIgnoreTicket demoInit ignorePrefix) := by
  intro h
  have hd : (runIgnoreTicket demoInit ignorePrefix).jobState () = done := by decide
  have hc := h.1 () hd
  have h1 : (runIgnoreTicket demoInit ignorePrefix).confirmedTicket () = 1 := by decide
  have h2 : (runIgnoreTicket demoInit ignorePrefix).jobTicket () = 2 := by decide
  rw [h1, h2] at hc
  exact absurd hc.1 (by decide)

theorem ignoreTicket_correct_final :
    (run demoCfg demoCommit demoInit traceIgnore).mem = 1 ∧
      (run demoCfg demoCommit demoInit traceIgnore).jobState () = pending ∧
      (run demoCfg demoCommit demoInit traceIgnore).jobPayload () = none ∧
      (run demoCfg demoCommit demoInit traceIgnore).jobTicket () = 2 := by
  decide

theorem ignoreTicket_buggy_final :
    (runIgnoreTicket demoInit traceIgnore).mem = 3 ∧
      (runIgnoreTicket demoInit traceIgnore).jobState () = idle ∧
      (runIgnoreTicket demoInit traceIgnore).jobTicket () = 2 := by
  decide

/-! ### Defect 2 endpoint facts and U2/U5 violation (dead handle) -/

theorem skipHandle_correct_final :
    (run demoCfg demoCommit demoInit traceSkipHandle).mem = 0 ∧
      (run demoCfg demoCommit demoInit traceSkipHandle).lastCommit = none ∧
      (run demoCfg demoCommit demoInit traceSkipHandle).handleLastWrite = none ∧
      (run demoCfg demoCommit demoInit traceSkipHandle).live () = false := by
  decide

theorem skipHandle_buggy_final :
    (runSkipHandle demoInit traceSkipHandle).mem = 1 ∧
      (runSkipHandle demoInit traceSkipHandle).lastCommit = some ((), 1, demoH1) ∧
      (runSkipHandle demoInit traceSkipHandle).handleLastWrite = some demoH1 := by
  decide

theorem skipHandle_buggy_lastWrite_invalid :
    (runSkipHandle demoInit traceSkipHandle).handleLastWrite = some demoH1 ∧
      ¬ ValidHandle demoH1 (runSkipHandle demoInit traceSkipHandle) := by
  constructor <;> decide

/-- The dead-handle direct write violates the handle ghost invariant and U5
commit guard (`lastCommit` names an invalid handle). -/
theorem skipHandle_buggy_not_handleInv :
    ¬ HandleInv demoCfg (runSkipHandle demoInit traceSkipHandle) := by
  intro h
  have hw : (runSkipHandle demoInit traceSkipHandle).handleLastWrite = some demoH1 := by
    decide
  have hv := h.handleLastWrite_valid demoH1 hw
  have hbad : ¬ ValidHandle demoH1 (runSkipHandle demoInit traceSkipHandle) := by
    decide
  exact hbad hv

theorem skipHandle_buggy_not_inv :
    ¬ Inv demoCfg (runSkipHandle demoInit traceSkipHandle) := fun hi =>
  skipHandle_buggy_not_handleInv hi.handle

theorem skipHandle_buggy_not_commitInv :
    ¬ CommitInv (runSkipHandle demoInit traceSkipHandle) := by
  intro h
  have hw : (runSkipHandle demoInit traceSkipHandle).lastCommit = some ((), 1, demoH1) := by
    decide
  have hv := h.lastCommit_valid () 1 demoH1 hw
  have hbad : ¬ ValidHandle demoH1 (runSkipHandle demoInit traceSkipHandle) := by
    decide
  exact hbad hv.2.2

/-! ### Defect 2b: old-epoch handle path -/

theorem skipHandleEpoch_correct_final :
    (run demoCfg demoCommit demoInit traceSkipHandleEpoch).mem = 0 ∧
      (run demoCfg demoCommit demoInit traceSkipHandleEpoch).lastCommit = none ∧
      (run demoCfg demoCommit demoInit traceSkipHandleEpoch).handleLastWrite = none ∧
      (run demoCfg demoCommit demoInit traceSkipHandleEpoch).epoch = 1 := by
  decide

theorem skipHandleEpoch_buggy_final :
    (runSkipHandle demoInit traceSkipHandleEpoch).mem = 1 ∧
      (runSkipHandle demoInit traceSkipHandleEpoch).lastCommit = some ((), 1, demoH1) ∧
      (runSkipHandle demoInit traceSkipHandleEpoch).handleLastWrite = some demoH1 ∧
      (runSkipHandle demoInit traceSkipHandleEpoch).epoch = 1 := by
  decide

theorem skipHandleEpoch_buggy_not_handleInv :
    ¬ HandleInv demoCfg (runSkipHandle demoInit traceSkipHandleEpoch) := by
  intro h
  have hw : (runSkipHandle demoInit traceSkipHandleEpoch).handleLastWrite = some demoH1 := by
    decide
  have hv := h.handleLastWrite_valid demoH1 hw
  have hbad : ¬ ValidHandle demoH1 (runSkipHandle demoInit traceSkipHandleEpoch) := by
    decide
  exact hbad hv

theorem skipHandleEpoch_buggy_not_inv :
    ¬ Inv demoCfg (runSkipHandle demoInit traceSkipHandleEpoch) := fun hi =>
  skipHandleEpoch_buggy_not_handleInv hi.handle

/-! ### Defect 3 endpoint facts and U1/U5 violation (old session token) -/

theorem skipSession_correct_final :
    (run demoCfg demoCommit demoInit traceSkipSession).mem = 1 ∧
      (run demoCfg demoCommit demoInit traceSkipSession).lastCommit = none ∧
      (run demoCfg demoCommit demoInit traceSkipSession).lastWriter () = 0 ∧
      (run demoCfg demoCommit demoInit traceSkipSession).active () = 0 ∧
      (run demoCfg demoCommit demoInit traceSkipSession).draining () = {1} := by
  decide

theorem skipSession_buggy_final :
    (runSkipSession demoInit traceSkipSession).mem = 3 ∧
      (runSkipSession demoInit traceSkipSession).lastCommit = some ((), 1, demoH1) ∧
      (runSkipSession demoInit traceSkipSession).lastWriter () = 1 ∧
      (runSkipSession demoInit traceSkipSession).active () = 0 := by
  decide

/-- The old-session direct write violates U1 (`lastWriter` names a generation
that is no longer active) and U5 (`lastCommit` names an inactive session). -/
theorem skipSession_buggy_not_sessionInv :
    ¬ SessionInv demoCfg (runSkipSession demoInit traceSkipSession) := by
  intro h
  have hlw : (runSkipSession demoInit traceSkipSession).lastWriter () = 1 := by decide
  have hact : (runSkipSession demoInit traceSkipSession).active () = 0 := by decide
  have hcur := h.lastWriter_current () (by rw [hlw]; decide)
  rw [hlw, hact] at hcur
  exact absurd hcur (by decide)

theorem skipSession_buggy_not_inv :
    ¬ Inv demoCfg (runSkipSession demoInit traceSkipSession) := fun hi =>
  skipSession_buggy_not_sessionInv hi.session

theorem skipSession_buggy_not_commitInv :
    ¬ CommitInv (runSkipSession demoInit traceSkipSession) := by
  intro h
  have hw : (runSkipSession demoInit traceSkipSession).lastCommit = some ((), 1, demoH1) := by
    decide
  have hv := h.lastCommit_valid () 1 demoH1 hw
  have hact : (runSkipSession demoInit traceSkipSession).active () = 0 := by decide
  rw [hact] at hv
  exact absurd hv.2.1 (by decide)

/-! ### Correct-side invariant on all three traces -/

theorem ignoreTicket_correct_inv :
    Inv demoCfg (run demoCfg demoCommit demoInit traceIgnore) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceIgnore

theorem skipHandle_correct_inv :
    Inv demoCfg (run demoCfg demoCommit demoInit traceSkipHandle) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceSkipHandle

theorem skipHandleEpoch_correct_inv :
    Inv demoCfg (run demoCfg demoCommit demoInit traceSkipHandleEpoch) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceSkipHandleEpoch

theorem skipSession_correct_inv :
    Inv demoCfg (run demoCfg demoCommit demoInit traceSkipSession) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceSkipSession

end Unified
