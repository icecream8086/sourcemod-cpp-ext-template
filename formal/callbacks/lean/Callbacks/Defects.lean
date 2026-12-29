import Callbacks.Nonvacuity

set_option linter.unusedSectionVars false

/-!
# Three defects and their reachable counterexamples

Each defect replaces exactly one command implementation; every other command is the
correct `exec`.  The concrete instance is `P = R = S = J = Unit`, `Op = Bool`,
`Sigma = Nat`, `maxSessGen = maxSlotGen = maxEpoch = maxTicket = 2`, memory starts
at 0, and `commit true n = n + 1`, `commit false n = n + 2`.  Traces are real CSLib
`MTr` runs of the corresponding (correct or buggy) LTS, and all endpoint facts are
proved with `by decide` (kernel reduction, no `native_decide`).

* `DefectIgnoreTicket`: `Complete` ignores the ticket while still requiring
  `pending`.
* `DefectCompleteOverwriteDone`: `Complete` accepts a matching ticket on a `done`
  job and overwrites the payload, without resealing the ghost.
* `DefectIgnoreCounterBound`: `Submit` drops the `jobTicket < maxTicket` guard (all
  other bounds remain).
-/

namespace Callbacks

open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Generic helper for defect transition systems -/

def ltsOfStep (stepFn : State P R S J Op Sigma → Cmd P R S J Op → State P R S J Op Sigma) :
    Cslib.LTS (State P R S J Op Sigma) (Cmd P R S J Op) :=
  { Tr := fun s c t => t = stepFn s c }

theorem mtr_run_of_step (stepFn : State P R S J Op Sigma → Cmd P R S J Op → State P R S J Op Sigma)
    (s : State P R S J Op Sigma) (cmds : List (Cmd P R S J Op)) :
    (ltsOfStep stepFn).MTr s cmds (cmds.foldl stepFn s) := by
  induction cmds generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons c cs ih =>
      exact Cslib.LTS.MTr.stepL (lts := ltsOfStep stepFn)
        (s2 := stepFn s c) rfl (ih (stepFn s c))

/-! ## Defect 1: `Complete` ignores the ticket (still requires pending) -/

def execCompleteIgnoreTicket (s : State P R S J Op Sigma) (j : J) (ticket : Nat)
    (payload : Op) : State P R S J Op Sigma × Reply :=
  if s.jobState j = pending then
    ({ s with
        jobState := Function.update s.jobState j done
        jobPayload := Function.update s.jobPayload j (some payload)
        confirmedTicket := Function.update s.confirmedTicket j ticket
        sealedPayload := Function.update s.sealedPayload j (some payload) }, .Ok none)
  else (s, .Error .jobNotPending)

def execIgnoreTicket (cfg : Config Op Sigma) :
    Cmd P R S J Op → State P R S J Op Sigma → State P R S J Op Sigma × Reply
  | .complete j ticket payload, s => execCompleteIgnoreTicket s j ticket payload
  | c, s => exec cfg c s

def stepIgnoreTicket (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : State P R S J Op Sigma :=
  (execIgnoreTicket cfg c s).1

def ltsIgnoreTicket (cfg : Config Op Sigma) :
    Cslib.LTS (State P R S J Op Sigma) (Cmd P R S J Op) :=
  ltsOfStep (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
    (stepIgnoreTicket cfg)

def runIgnoreTicket (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) : State P R S J Op Sigma :=
  cmds.foldl (stepIgnoreTicket cfg) s

/-! ## Defect 2: `Complete` overwrites a done payload when the ticket matches -/

def execCompleteOverwrite (s : State P R S J Op Sigma) (j : J) (ticket : Nat)
    (payload : Op) : State P R S J Op Sigma × Reply :=
  if s.jobState j = pending then
    if s.jobTicket j = ticket then
      ({ s with
          jobState := Function.update s.jobState j done
          jobPayload := Function.update s.jobPayload j (some payload)
          confirmedTicket := Function.update s.confirmedTicket j ticket
          sealedPayload := Function.update s.sealedPayload j (some payload) }, .Ok none)
    else (s, .Error .staleTicket)
  else if s.jobState j = done then
    if s.jobTicket j = ticket then
      ({ s with jobPayload := Function.update s.jobPayload j (some payload) }, .Ok none)
    else (s, .Error .staleTicket)
  else (s, .Error .jobNotPending)

def execOverwrite (cfg : Config Op Sigma) :
    Cmd P R S J Op → State P R S J Op Sigma → State P R S J Op Sigma × Reply
  | .complete j ticket payload, s => execCompleteOverwrite s j ticket payload
  | c, s => exec cfg c s

def stepOverwrite (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : State P R S J Op Sigma :=
  (execOverwrite cfg c s).1

def ltsOverwrite (cfg : Config Op Sigma) :
    Cslib.LTS (State P R S J Op Sigma) (Cmd P R S J Op) :=
  ltsOfStep (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
    (stepOverwrite cfg)

def runOverwrite (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) : State P R S J Op Sigma :=
  cmds.foldl (stepOverwrite cfg) s

/-! ## Defect 3: `Submit` drops the job-ticket upper-bound guard -/

def execSubmitUnbounded (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) :
    State P R S J Op Sigma × Reply :=
  if 0 < g ∧ s.active p = g ∧ s.jobState j = idle ∧ ValidHandle h s then
    let t' := s.jobTicket j + 1
    ({ s with
        jobTicket := Function.update s.jobTicket j t'
        jobState := Function.update s.jobState j pending
        jobOwner := Function.update s.jobOwner j (some (p, g, h))
        jobPayload := Function.update s.jobPayload j none
        confirmedTicket := Function.update s.confirmedTicket j 0
        sealedPayload := Function.update s.sealedPayload j none }, .Ok (some t'))
  else (s, .Error (submitError cfg s p g h j))

def execIgnoreBound (cfg : Config Op Sigma) :
    Cmd P R S J Op → State P R S J Op Sigma → State P R S J Op Sigma × Reply
  | .submit p g h j, s => execSubmitUnbounded cfg s p g h j
  | c, s => exec cfg c s

def stepIgnoreBound (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : State P R S J Op Sigma :=
  (execIgnoreBound cfg c s).1

def ltsIgnoreBound (cfg : Config Op Sigma) :
    Cslib.LTS (State P R S J Op Sigma) (Cmd P R S J Op) :=
  ltsOfStep (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
    (stepIgnoreBound cfg)

def runIgnoreBound (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) : State P R S J Op Sigma :=
  cmds.foldl (stepIgnoreBound cfg) s

/-! ## Concrete traces -/

/-- First five commands: a complete successful commit of `true`, leaving ticket 1. -/
def firstCommitCmds : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .submit () 1 demoH1 (), .complete () 1 true, .tryCommit () 1 ()]

/-- Prefix of the ignore-ticket counterexample: resubmit (ticket 2) then deliver the
stale ticket-1 event with payload `false`. -/
def ignorePrefix : List (Cmd Unit Unit Unit Unit Bool) :=
  firstCommitCmds ++ [.submit () 1 demoH1 (), .complete () 1 false]

/-- Full ignore-ticket trace adds a `TryCommit`. -/
def traceIgnore : List (Cmd Unit Unit Unit Unit Bool) :=
  ignorePrefix ++ [.tryCommit () 1 ()]

/-- A single completion without the final commit. -/
def firstCompletionCmds : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .submit () 1 demoH1 (), .complete () 1 true]

/-- Prefix of the overwrite counterexample: first accepted `true`, then a repeated
same-ticket `false` completion (the job is still `done` here). -/
def overwritePrefix : List (Cmd Unit Unit Unit Unit Bool) :=
  firstCompletionCmds ++ [.complete () 1 false]

/-- Full overwrite trace adds a `TryCommit`. -/
def traceOverwrite : List (Cmd Unit Unit Unit Unit Bool) :=
  overwritePrefix ++ [.tryCommit () 1 ()]

/-- Push the ticket to its maximum 2 and return the job to idle twice. -/
def boundPre : List (Cmd Unit Unit Unit Unit Bool) :=
  firstCommitCmds ++
    [.submit () 1 demoH1 (), .complete () 2 true, .tryCommit () 1 ()]

/-- Full no-ticket-bound trace: a third `Submit` while the ticket is at 2. -/
def traceIgnoreBound : List (Cmd Unit Unit Unit Unit Bool) :=
  boundPre ++ [.submit () 1 demoH1 ()]

/-! ### Reachability (real CSLib `MTr`, correct and defective LTS) -/

theorem ignoreTicket_correct_mtr :
    (lts demoCfg).MTr demoInit traceIgnore (run demoCfg demoInit traceIgnore) :=
  mtr_run demoCfg demoInit traceIgnore

theorem ignoreTicket_buggy_mtr :
    (ltsIgnoreTicket demoCfg).MTr demoInit traceIgnore
      (runIgnoreTicket demoCfg demoInit traceIgnore) :=
  mtr_run_of_step (stepIgnoreTicket demoCfg) demoInit traceIgnore

theorem overwrite_correct_mtr :
    (lts demoCfg).MTr demoInit traceOverwrite (run demoCfg demoInit traceOverwrite) :=
  mtr_run demoCfg demoInit traceOverwrite

theorem overwrite_buggy_mtr :
    (ltsOverwrite demoCfg).MTr demoInit traceOverwrite
      (runOverwrite demoCfg demoInit traceOverwrite) :=
  mtr_run_of_step (stepOverwrite demoCfg) demoInit traceOverwrite

theorem ignoreBound_correct_mtr :
    (lts demoCfg).MTr demoInit traceIgnoreBound (run demoCfg demoInit traceIgnoreBound) :=
  mtr_run demoCfg demoInit traceIgnoreBound

theorem ignoreBound_buggy_mtr :
    (ltsIgnoreBound demoCfg).MTr demoInit traceIgnoreBound
      (runIgnoreBound demoCfg demoInit traceIgnoreBound) :=
  mtr_run_of_step (stepIgnoreBound demoCfg) demoInit traceIgnoreBound

/-! ### Defect 1 endpoint facts and invariant violation -/

theorem ignoreTicket_correct_prefix :
    (run demoCfg demoInit ignorePrefix).jobState () = pending ∧
      (run demoCfg demoInit ignorePrefix).jobOwner () = some ((), 1, demoH1) ∧
      (run demoCfg demoInit ignorePrefix).jobPayload () = none ∧
      (run demoCfg demoInit ignorePrefix).jobTicket () = 2 ∧
      (run demoCfg demoInit ignorePrefix).confirmedTicket () = 0 := by
  decide

theorem ignoreTicket_buggy_prefix :
    (runIgnoreTicket demoCfg demoInit ignorePrefix).jobState () = done ∧
      (runIgnoreTicket demoCfg demoInit ignorePrefix).jobPayload () = some false ∧
      (runIgnoreTicket demoCfg demoInit ignorePrefix).sealedPayload () = some false ∧
      (runIgnoreTicket demoCfg demoInit ignorePrefix).confirmedTicket () = 1 ∧
      (runIgnoreTicket demoCfg demoInit ignorePrefix).jobTicket () = 2 := by
  decide

/-- The buggy prefix violates K4: a done job has `confirmedTicket = 1` while its
current ticket is 2. -/
theorem ignoreTicket_buggy_not_completionSound :
    ¬ CompletionSound (runIgnoreTicket demoCfg demoInit ignorePrefix) := by
  intro h
  have hd : (runIgnoreTicket demoCfg demoInit ignorePrefix).jobState () = done := by
    decide
  have hc := h.1 () hd
  have h1 : (runIgnoreTicket demoCfg demoInit ignorePrefix).confirmedTicket () = 1 := by
    decide
  have h2 : (runIgnoreTicket demoCfg demoInit ignorePrefix).jobTicket () = 2 := by
    decide
  rw [h1, h2] at hc
  exact absurd hc.1 (by decide)

/-- Correct full trace: memory is still `commit true 0 = 1`, job remains pending. -/
theorem ignoreTicket_correct_final :
    (run demoCfg demoInit traceIgnore).mem = 1 ∧
      (run demoCfg demoInit traceIgnore).jobState () = pending ∧
      (run demoCfg demoInit traceIgnore).jobPayload () = none ∧
      (run demoCfg demoInit traceIgnore).jobTicket () = 2 := by
  decide

/-- Defective full trace: the stale ticket-1 event marked the new job done with
payload `false`, so `TryCommit` commits `false` on top of memory 1, giving 3. -/
theorem ignoreTicket_buggy_final :
    (runIgnoreTicket demoCfg demoInit traceIgnore).mem = 3 ∧
      (runIgnoreTicket demoCfg demoInit traceIgnore).jobState () = idle ∧
      (runIgnoreTicket demoCfg demoInit traceIgnore).jobTicket () = 2 := by
  decide

/-! ### Defect 2 endpoint facts, overwrite and ghost violation -/

theorem overwrite_correct_prefix :
    (run demoCfg demoInit overwritePrefix).jobState () = done ∧
      (run demoCfg demoInit overwritePrefix).jobPayload () = some true ∧
      (run demoCfg demoInit overwritePrefix).sealedPayload () = some true ∧
      (run demoCfg demoInit overwritePrefix).confirmedTicket () = 1 := by
  decide

theorem overwrite_buggy_prefix :
    (runOverwrite demoCfg demoInit overwritePrefix).jobState () = done ∧
      (runOverwrite demoCfg demoInit overwritePrefix).jobPayload () = some false ∧
      (runOverwrite demoCfg demoInit overwritePrefix).sealedPayload () = some true ∧
      (runOverwrite demoCfg demoInit overwritePrefix).confirmedTicket () = 1 := by
  decide

/-- The buggy repeated completion resealed nothing: the payload is `false` while
the first-sealed payload is still `true`, violating K4 `CompletionSound`. -/
theorem overwrite_buggy_not_completionSound :
    ¬ CompletionSound (runOverwrite demoCfg demoInit overwritePrefix) := by
  intro h
  have hd : (runOverwrite demoCfg demoInit overwritePrefix).jobState () = done := by
    decide
  have hc := h.1 () hd
  have h1 : (runOverwrite demoCfg demoInit overwritePrefix).jobPayload () = some false := by
    decide
  have h2 : (runOverwrite demoCfg demoInit overwritePrefix).sealedPayload () = some true := by
    decide
  rw [h1, h2] at hc
  exact absurd hc.2 (by decide)

theorem overwrite_correct_final :
    (run demoCfg demoInit traceOverwrite).mem = 1 ∧
      (run demoCfg demoInit traceOverwrite).jobState () = idle ∧
      (run demoCfg demoInit traceOverwrite).jobTicket () = 1 := by
  decide

theorem overwrite_buggy_final :
    (runOverwrite demoCfg demoInit traceOverwrite).mem = 2 ∧
      (runOverwrite demoCfg demoInit traceOverwrite).jobState () = idle ∧
      (runOverwrite demoCfg demoInit traceOverwrite).jobTicket () = 1 := by
  decide

/-! ### Defect 3 endpoint facts and bound violation -/

theorem ignoreBound_correct_pre :
    (run demoCfg demoInit boundPre).jobState () = idle ∧
      (run demoCfg demoInit boundPre).jobOwner () = none ∧
      (run demoCfg demoInit boundPre).jobTicket () = 2 ∧
      (run demoCfg demoInit boundPre).mem = 2 := by
  decide

/-- Correct model: the third `Submit` at ticket 2 returns `CounterExhausted` and the
whole state is unchanged (the theorem `submit_error_counterExhausted`). -/
theorem ignoreBound_correct_error :
    exec demoCfg (.submit () 1 demoH1 ()) (run demoCfg demoInit boundPre) =
      (run demoCfg demoInit boundPre, .Error .counterExhausted) := by
  apply submit_error_counterExhausted
  · decide
  · decide
  · decide
  · decide

theorem ignoreBound_correct_final :
    (run demoCfg demoInit traceIgnoreBound).jobState () = idle ∧
      (run demoCfg demoInit traceIgnoreBound).jobOwner () = none ∧
      (run demoCfg demoInit traceIgnoreBound).jobTicket () = 2 ∧
      (run demoCfg demoInit traceIgnoreBound).mem = 2 := by
  decide

theorem ignoreBound_buggy_final :
    (runIgnoreBound demoCfg demoInit traceIgnoreBound).jobState () = pending ∧
      (runIgnoreBound demoCfg demoInit traceIgnoreBound).jobOwner () =
        some ((), 1, demoH1) ∧
      (runIgnoreBound demoCfg demoInit traceIgnoreBound).jobTicket () = 3 ∧
      (runIgnoreBound demoCfg demoInit traceIgnoreBound).mem = 2 := by
  decide

/-- The buggy final state violates the K3 ticket bound (`3 > maxTicket = 2`). -/
theorem ignoreBound_buggy_not_jobInv :
    ¬ JobInv demoCfg (runIgnoreBound demoCfg demoInit traceIgnoreBound) := by
  intro h
  have hle := h.ticket_le ()
  have h3 : (runIgnoreBound demoCfg demoInit traceIgnoreBound).jobTicket () = 3 := by
    decide
  rw [h3] at hle
  exact absurd hle (by decide)

theorem ignoreBound_buggy_not_inv :
    ¬ Inv demoCfg (runIgnoreBound demoCfg demoInit traceIgnoreBound) :=
  fun h => ignoreBound_buggy_not_jobInv h.jobs

#eval (runIgnoreTicket demoCfg demoInit ignorePrefix).jobPayload ()
#eval (runIgnoreTicket demoCfg demoInit ignorePrefix).confirmedTicket ()
#eval (runIgnoreTicket demoCfg demoInit traceIgnore).mem
#eval (runOverwrite demoCfg demoInit overwritePrefix).jobPayload ()
#eval (runOverwrite demoCfg demoInit traceOverwrite).mem
#eval (runIgnoreBound demoCfg demoInit traceIgnoreBound).jobTicket ()

end Callbacks
