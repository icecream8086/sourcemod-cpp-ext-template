import Progress.Examples

set_option linter.unusedSectionVars false

/-!
# Progress.Counterexamples: necessity of fairness and stability premises

These are genuine runs of the real `Callbacks` dispatcher (built with `trajectory`).
Each one satisfies all but one of the premises of a liveness theorem while falsifying
its conclusion (or a premise of a stronger theorem):

1. `nf_*`: `Attach ()` is enabled forever, is never selected, `WeakFair (Attach ())`
   fails, and `active ()` stays `0` forever — weak fairness of `Attach` cannot be
   omitted.  Here the fairness implication antecedent is genuinely true at `N = 0`.
2. `fd_*`: after detaching generation 1, `FinishDrain () 1` is enabled forever but is
   never selected; `WeakFair (FinishDrain () 1)` fails while `WeakFair (Attach ())`
   holds, and `active ()` stays `0` forever — fairness of `FinishDrain` cannot be
   omitted.
3. `nw_*`: a job stays `pending` with ticket 1 forever, no matching `Complete` is ever
   selected, `WorkerFair` fails, and the job is never `done` — worker fairness cannot
   be omitted.
4. `br_*`: worker fairness holds and a job completes (`pending` at 3, `done` at 4),
   `TryCommit () 1 ()` is enabled at 4 and enabled nowhere after the environment
   chooses `DetachSession () 1` at time 4; weak fairness holds for every command
   (eventually all commands are disabled) and no commit ever occurs.  This shows that
   worker fairness + weak fairness of `TryCommit` alone do not imply a commit: the
   gate must stay enabled until the commit is taken.  At time 5 `TryCommit` is
   disabled, and the later `ReclaimDone` cleans the done job; `mem` and `lastCommit`
   stay untouched forever.
-/

namespace Progress

open Callbacks
open Composition.JobState

/-! ## 1. No weak fairness for `Attach`: an always-enabled action never taken -/

/-- Every bound exhausted except `maxSessGen = 1`: `Attach` is enabled forever at the
initial state, but the run only repeats `NewEpoch`, which is always disabled. -/
def nfCfg : Config Bool Nat :=
  { allowOverlap := false
    maxSessGen := 1
    maxSlotGen := 0
    maxEpoch := 0
    maxTicket := 0
    commit := demoCommit }

def nfCmd : Nat → Cmd Unit Unit Unit Unit Bool := fun _ => .newEpoch

def nfSt : Nat → DemoState := trajectory nfCfg demoInit nfCmd

theorem nf_init_newEpoch_disabled : ¬ Enabled nfCfg demoInit .newEpoch := by
  rw [enabled_newEpoch_iff]
  unfold NewEpochGuard
  simp [nfCfg, demoInit, State.init]

theorem nfSt_eq_init : ∀ n : Nat, nfSt n = demoInit := by
  intro n
  induction n with
  | zero => rfl
  | succ k ih =>
      rw [show nfSt (k + 1) = step nfCfg (nfSt k) (nfCmd k) from rfl, ih]
      exact step_eq_self_of_not_enabled nf_init_newEpoch_disabled

/-- `Attach ()` is genuinely enabled at every time of this run. -/
theorem nf_attach_enabled (n : Nat) : Enabled nfCfg (nfSt n) (.attach ()) := by
  rw [nfSt_eq_init n, enabled_attach_iff]
  unfold AttachGuard
  simp [nfCfg, demoInit, State.init]

/-- The standard weak-fairness implication antecedent is true at `N = 0`:
`Attach ()` is enabled at every state.  But it is never selected. -/
theorem nf_not_weakFair : ¬ WeakFair nfCfg nfSt nfCmd (.attach ()) := by
  intro hwf
  obtain ⟨n, _, hcmd⟩ := hwf 0 (fun n _ => nf_attach_enabled n)
  have hnew : nfCmd n = .newEpoch := rfl
  rw [hnew] at hcmd
  cases hcmd

theorem nf_active_zero (n : Nat) : (nfSt n).active () = 0 := by
  rw [nfSt_eq_init n]
  rfl

/-- The conclusion of `DrainAttachLiveness` fails from `n0 = 0` although its state
premises (`active () = 0`, `sessGen () < maxSessGen`) hold; only `WeakFair (Attach ())`
fails. -/
theorem nf_no_attach : ¬ ∃ m : Nat, 0 ≤ m ∧ 0 < (nfSt m).active () := by
  rintro ⟨m, -, hm⟩
  rw [nf_active_zero m] at hm
  omega

/-! ## 2. No weak fairness for `FinishDrain`: draining blocks `Attach` forever -/

/-- `maxSessGen = 2`; `Attach ()` succeeds once, then `DetachSession () 1` leaves
`draining () = {1}`.  Thereafter the run only selects the disabled `Attach ()`, so
`FinishDrain () 1` (which is enabled forever) is never taken. -/
def fdCfg : Config Bool Nat :=
  { allowOverlap := false
    maxSessGen := 2
    maxSlotGen := 0
    maxEpoch := 0
    maxTicket := 0
    commit := demoCommit }

def fdCmd : Nat → Cmd Unit Unit Unit Unit Bool
  | 0 => .attach ()
  | 1 => .detachSession () 1
  | _ => .attach ()

def fdSt : Nat → DemoState := trajectory fdCfg demoInit fdCmd

theorem fdSt2_active : (fdSt 2).active () = 0 := by decide
theorem fdSt2_sessGen : (fdSt 2).sessGen () = 1 := by decide
theorem fdSt2_draining : (fdSt 2).draining () = {1} := by decide

theorem fdSt2_attach_disabled : ¬ Enabled fdCfg (fdSt 2) (.attach ()) := by
  rw [enabled_attach_iff]
  decide

theorem fdCmd_eq_default {k : Nat} (hk : 2 ≤ k) : fdCmd k = .attach () := by
  unfold fdCmd
  split <;> first | rfl | omega

theorem fdSt_ge2 : ∀ n : Nat, 2 ≤ n → fdSt n = fdSt 2 := by
  intro n hn
  induction n, hn using Nat.le_induction with
  | base => rfl
  | succ k hk ih =>
      rw [show fdSt (k + 1) = step fdCfg (fdSt k) (fdCmd k) from rfl, ih,
        fdCmd_eq_default (by omega)]
      exact step_eq_self_of_not_enabled fdSt2_attach_disabled

/-- `FinishDrain () 1` is enabled at every state from time 2 on. -/
theorem fd_finishDrain_enabled {n : Nat} (hn : 2 ≤ n) :
    Enabled fdCfg (fdSt n) (.finishDrain () 1) := by
  rw [fdSt_ge2 n hn, enabled_finishDrain_iff]
  decide

theorem fd_not_weakFair_finish :
    ¬ WeakFair fdCfg fdSt fdCmd (.finishDrain () 1) := by
  intro hwf
  obtain ⟨n, hn2, hcmd⟩ := hwf 2 (fun n hn => fd_finishDrain_enabled hn)
  have hc : fdCmd n = .attach () := fdCmd_eq_default hn2
  rw [hc] at hcmd
  cases hcmd

/-- Weak fairness of `Attach ()` holds vacuously here (it is disabled at every state
from 2 on). -/
theorem fd_weakFair_attach : WeakFair fdCfg fdSt fdCmd (.attach ()) := by
  intro N hen
  by_cases hN : N ≤ 2
  · exact absurd (hen 2 hN) fdSt2_attach_disabled
  · have hN2 : 2 ≤ N := by omega
    have he := hen N le_rfl
    rw [fdSt_ge2 N hN2] at he
    exact absurd he fdSt2_attach_disabled

theorem fd_active_zero_forever {n : Nat} (hn : 2 ≤ n) :
    (fdSt n).active () = 0 := by
  rw [fdSt_ge2 n hn]
  exact fdSt2_active

/-- The `DrainAttachLiveness` conclusion fails from `n0 = 2`; the state premises hold,
`WeakFair (Attach ())` holds, and only `WeakFair (FinishDrain () 1)` fails. -/
theorem fd_no_attach : ¬ ∃ m : Nat, 2 ≤ m ∧ 0 < (fdSt m).active () := by
  rintro ⟨m, hm, hpos⟩
  rw [fd_active_zero_forever hm] at hpos
  omega

/-! ## 3. No worker fairness: a pending job stays pending forever -/

/-- `maxSessGen = maxSlotGen = maxTicket = 1`, `maxEpoch = 0`.  `Attach`, `Bind` and
`Submit` succeed, making the job pending with ticket 1; then the run only repeats the
disabled `NewEpoch`, so the job stays pending forever. -/
def nwCfg : Config Bool Nat :=
  { allowOverlap := false
    maxSessGen := 1
    maxSlotGen := 1
    maxEpoch := 0
    maxTicket := 1
    commit := demoCommit }

def nwH1 : Handle Unit := { slot := (), gen := 1, epoch := 0 }

def nwCmd : Nat → Cmd Unit Unit Unit Unit Bool
  | 0 => .attach ()
  | 1 => .bind ()
  | 2 => .submit () 1 nwH1 ()
  | _ => .newEpoch

def nwSt : Nat → DemoState := trajectory nwCfg demoInit nwCmd

theorem nwSt3_job : (nwSt 3).jobState () = pending := by decide
theorem nwSt3_ticket : (nwSt 3).jobTicket () = 1 := by decide

theorem nwSt3_newEpoch_disabled : ¬ Enabled nwCfg (nwSt 3) .newEpoch := by
  rw [enabled_newEpoch_iff]
  unfold NewEpochGuard
  decide

theorem nwCmd_eq_default {k : Nat} (hk : 3 ≤ k) : nwCmd k = .newEpoch := by
  unfold nwCmd
  split <;> first | rfl | omega

theorem nwSt_ge3 : ∀ n : Nat, 3 ≤ n → nwSt n = nwSt 3 := by
  intro n hn
  induction n, hn using Nat.le_induction with
  | base => rfl
  | succ k hk ih =>
      rw [show nwSt (k + 1) = step nwCfg (nwSt k) (nwCmd k) from rfl, ih,
        nwCmd_eq_default (by omega)]
      exact step_eq_self_of_not_enabled nwSt3_newEpoch_disabled

/-- The job is pending at every time from 3 on. -/
theorem nw_pending_forever {n : Nat} (hn : 3 ≤ n) :
    (nwSt n).jobState () = pending := by
  rw [nwSt_ge3 n hn]
  exact nwSt3_job

/-- No state of this run has the job `done`. -/
theorem nw_no_done : ¬ ∃ m : Nat, 3 ≤ m ∧ (nwSt m).jobState () = done := by
  rintro ⟨m, hm, hdone⟩
  rw [nw_pending_forever hm] at hdone
  cases hdone

/-- Worker fairness fails at `n = 3`: the job is pending with ticket 1, and from time
3 on the selected command is always `NewEpoch`, never `Complete () 1 payload`. -/
theorem nw_not_workerFair : ¬ WorkerFair nwCfg nwSt nwCmd := by
  intro hwf
  obtain ⟨m, hm, payload, hcmd⟩ :=
    hwf 3 () 1 ⟨nwSt3_job, by decide⟩
  have hc : nwCmd m = .newEpoch := nwCmd_eq_default hm
  rw [hc] at hcmd
  cases hcmd

/-! ## 4. Broken gate: worker completes, `TryCommit` enabled once, then disabled by
      the environment; no commit ever happens -/

/-- `Attach`, `Bind`, `Submit`, `Complete` make the job `done` at time 4 with the full
concrete gate; instead of `TryCommit` the environment selects `DetachSession () 1` at
time 4, killing the active session and hence the gate.  It then drains, reclaims the
done job, detaches the handle, and reaches an all-disabled state at time 8. -/
def brCfg : Config Bool Nat :=
  { allowOverlap := false
    maxSessGen := 1
    maxSlotGen := 1
    maxEpoch := 0
    maxTicket := 1
    commit := demoCommit }

def brH1 : Handle Unit := { slot := (), gen := 1, epoch := 0 }

def brCmd : Nat → Cmd Unit Unit Unit Unit Bool
  | 0 => .attach ()
  | 1 => .bind ()
  | 2 => .submit () 1 brH1 ()
  | 3 => .complete () 1 true
  | 4 => .detachSession () 1
  | 5 => .finishDrain () 1
  | 6 => .reclaimDone () 1 ()
  | 7 => .detachHandle () 1
  | _ => .attach ()

def brSt : Nat → DemoState := trajectory brCfg demoInit brCmd

theorem brSt8_active : (brSt 8).active () = 0 := by decide
theorem brSt8_sessGen : (brSt 8).sessGen () = 1 := by decide
theorem brSt8_draining : (brSt 8).draining () = ∅ := by decide
theorem brSt8_epoch : (brSt 8).epoch = 0 := by decide
theorem brSt8_live : (brSt 8).live () = false := by decide
theorem brSt8_gen : (brSt 8).gen () = 1 := by decide
theorem brSt8_job : (brSt 8).jobState () = idle := by decide

theorem brSt8_allDisabled :
    ∀ c : Cmd Unit Unit Unit Unit Bool, ¬ Enabled brCfg (brSt 8) c :=
  allDisabled_of_profile brSt8_active brSt8_sessGen brSt8_draining
    brSt8_epoch brSt8_live brSt8_gen brSt8_job

theorem brCmd_eq_default {k : Nat} (hk : 8 ≤ k) : brCmd k = .attach () := by
  unfold brCmd
  split <;> first | rfl | omega

theorem brSt_ge8 : ∀ n : Nat, 8 ≤ n → brSt n = brSt 8 := by
  intro n hn
  induction n, hn using Nat.le_induction with
  | base => rfl
  | succ k hk ih =>
      rw [show brSt (k + 1) = step brCfg (brSt k) (brCmd k) from rfl, ih,
        brCmd_eq_default (by omega)]
      exact step_eq_self_of_not_enabled (brSt8_allDisabled (.attach ()))

/-- The only pending state of the broken-gate run is time 3. -/
theorem br_pending_iff (n : Nat) :
    (brSt n).jobState () = pending ↔ n = 3 := by
  by_cases hn : n < 8
  · have hcases : n = 0 ∨ n = 1 ∨ n = 2 ∨ n = 3 ∨ n = 4 ∨ n = 5 ∨ n = 6 ∨ n = 7 := by omega
    rcases hcases with rfl | rfl | rfl | rfl | rfl | rfl | rfl | rfl <;> decide
  · have hge : 8 ≤ n := by omega
    rw [brSt_ge8 n hge]
    have hidle : (brSt 8).jobState () = idle := brSt8_job
    rw [hidle]
    constructor
    · intro h; cases h
    · intro h; omega

/-- Worker fairness holds in the broken-gate run: the job is pending only at 3, and
time 3 selects `Complete () 1 true`. -/
theorem br_workerFair : WorkerFair brCfg brSt brCmd := by
  intro n j t h
  obtain ⟨hp, ht⟩ := h
  cases j
  have hn3 : n = 3 := (br_pending_iff n).mp hp
  rw [hn3] at ht ⊢
  have htk : (brSt 3).jobTicket () = 1 := by decide
  rw [ht.trans htk]
  exact ⟨3, le_rfl, true, rfl⟩

/-- Weak fairness holds for every command: from time 8 on every command is disabled,
so no command is enabled at every state from any `N` onward. -/
theorem br_weakFair (a : Cmd Unit Unit Unit Unit Bool) :
    WeakFair brCfg brSt brCmd a := by
  intro N hen
  by_cases hN : N ≤ 8
  · exact absurd (hen 8 hN) (brSt8_allDisabled a)
  · have hN8 : 8 ≤ N := by omega
    have he := hen N le_rfl
    rw [brSt_ge8 N hN8] at he
    exact absurd he (brSt8_allDisabled a)

theorem brSt3_job : (brSt 3).jobState () = pending := by decide
theorem brSt4_done : (brSt 4).jobState () = done := by decide

/-- At time 4 the full concrete `TryCommit` gate is enabled. -/
theorem brSt4_try_enabled : Enabled brCfg (brSt 4) (.tryCommit () 1 ()) := by
  rw [enabled_tryCommit_iff]
  decide

/-- After `DetachSession () 1` at time 4, `TryCommit () 1 ()` is disabled at time 5
(active generation is 0, not 1). -/
theorem brSt5_try_disabled : ¬ Enabled brCfg (brSt 5) (.tryCommit () 1 ()) := by
  rw [enabled_tryCommit_iff]
  decide

/-- No commit ever happens in the broken-gate run: `lastCommit` stays `none` and
`mem` stays `0` forever. -/
theorem br_never_commit :
    ∀ m : Nat, (brSt m).lastCommit = none ∧ (brSt m).mem = 0 := by
  intro m
  by_cases hm : m < 8
  · have hcases : m = 0 ∨ m = 1 ∨ m = 2 ∨ m = 3 ∨ m = 4 ∨ m = 5 ∨ m = 6 ∨ m = 7 := by omega
    rcases hcases with rfl | rfl | rfl | rfl | rfl | rfl | rfl | rfl <;> decide
  · have hge : 8 ≤ m := by omega
    rw [brSt_ge8 m hge]
    decide

theorem br_no_commit : ¬ ∃ m : Nat, (brSt m).lastCommit ≠ none := by
  rintro ⟨m, hm⟩
  rw [(br_never_commit m).1] at hm
  exact hm rfl

/-- **The broken-gate counterexample, bundled.**  Worker fairness holds; a pending job
at time 3 completes at time 4 (`done`); `TryCommit () 1 ()` is enabled at time 4 and
disabled at time 5; weak fairness holds for every command (in particular for
`TryCommit () 1 ()`); yet no state ever records a commit or changes `mem`.  Thus
worker fairness plus weak fairness of `TryCommit` does not imply a commit without the
gate-stability promise used in `commitLiveness_until_taken` / `worker_then_commit`. -/
theorem broken_gate_counterexample :
    WorkerFair brCfg brSt brCmd ∧
      WeakFair brCfg brSt brCmd (.tryCommit () 1 ()) ∧
      (brSt 3).jobState () = pending ∧
      (brSt 4).jobState () = done ∧
      Enabled brCfg (brSt 4) (.tryCommit () 1 ()) ∧
      ¬ Enabled brCfg (brSt 5) (.tryCommit () 1 ()) ∧
      (∀ m : Nat, (brSt m).lastCommit = none ∧ (brSt m).mem = 0) :=
  ⟨br_workerFair, br_weakFair _, brSt3_job, brSt4_done, brSt4_try_enabled,
    brSt5_try_disabled, br_never_commit⟩

end Progress
