import Callbacks.Core
import Callbacks.ActionLemmas
import Callbacks.Lifecycle
import Callbacks.Safety

set_option linter.unusedSectionVars false

/-!
# Progress.Basic: infinite executions, enabledness, fairness and liveness

This module is the shared vocabulary of the progress layer.  It does **not** define a
new state machine: every state, command, guard, reply and transition is the real one
from the imported `smcpp-callbacks-lean` project (`Callbacks.Core` / `Callbacks.Safety`).

The model is deliberately an abstract, untimed one:

* `Executes cfg s0 cmd st` is an infinite command stream `cmd : Nat → Cmd` together with
  the state stream `st : Nat → State` produced by the real total dispatcher
  `Callbacks.exec`.
* `Enabled cfg s c` is the semantic success of a command: its real `Reply` is `Ok _`.
  Every `Error _` is disabled; failed commands stutter in the state machine and are not
  enabled.  `Enabled` is about the reply, not about a state change (successful
  `Complete`, `Submit`, `Attach`, ... do change the state, several successful commands
  such as `FinishDrain` need not change every component).
* `WeakFair cfg st cmd a` is standard weak fairness (justice) for one concrete command:
  if `a` is enabled at every state from some `N` onwards, then some `n ≥ N` selects
  exactly `a`.
* `WorkerFair cfg st cmd` is the worker-delivery assumption: whenever a job is
  `pending` at time `n` with ticket `t`, some later `m ≥ n` selects the matching
  `complete j t payload`.
* `EventuallyFrom st n Q` is the untimed "eventually from n" modality.

There is no physical time, tick, timeout, scheduler implementation or machine integer in
these definitions.  All liveness results built on them are conditional on the explicit
fairness hypotheses; see `Progress.Liveness` and `RESULTS.md`.
-/

namespace Progress

open Callbacks
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-- An infinite execution of the real `Callbacks` total dispatcher, starting from an
arbitrary state `s0` (not necessarily `State.init`).  For every `n`, the next state is
the first component of `Callbacks.exec cfg (cmd n) (st n)`; equivalently
`st (n+1) = Callbacks.step cfg (st n) (cmd n)` (`executes_step`). -/
def Executes (cfg : Config Op Sigma) (s0 : State P R S J Op Sigma)
    (cmd : Nat → Cmd P R S J Op) (st : Nat → State P R S J Op Sigma) : Prop :=
  st 0 = s0 ∧ ∀ n : Nat, st (n + 1) = (Callbacks.exec cfg (cmd n) (st n)).1

/-- A command is enabled in a state exactly when its real `Callbacks.Reply` is
`Ok _` (for any `Option Nat` value).  Every `Error` reply is disabled.  This is a
predicate on the reply, not on whether the state changes. -/
def Enabled (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : Prop :=
  ∃ r : Option Nat, Callbacks.reply cfg s c = Callbacks.Result.Ok r

/-- Standard weak fairness (justice) for a concrete command `a`: if `a` is enabled at
every state from some `N` onwards, then some `n ≥ N` selects exactly `a`. -/
def WeakFair (cfg : Config Op Sigma) (st : Nat → State P R S J Op Sigma)
    (cmd : Nat → Cmd P R S J Op) (a : Cmd P R S J Op) : Prop :=
  ∀ N : Nat, (∀ n : Nat, N ≤ n → Enabled cfg (st n) a) →
    ∃ n : Nat, N ≤ n ∧ cmd n = a

/-- Worker completion fairness: whenever job `j` is `pending` at time `n` with ticket
`t`, some later `m ≥ n` selects `complete j t payload` for some payload.  The payload is
arbitrary; no latency bound and no ordering between different jobs are assumed. -/
def WorkerFair (_cfg : Config Op Sigma) (st : Nat → State P R S J Op Sigma)
    (cmd : Nat → Cmd P R S J Op) : Prop :=
  ∀ (n : Nat) (j : J) (t : Nat),
    (st n).jobState j = pending ∧ t = (st n).jobTicket j →
      ∃ m : Nat, n ≤ m ∧ ∃ payload : Op, cmd m = .complete j t payload

/-- Untimed eventual reachability from a time `n`. -/
def EventuallyFrom (st : Nat → State P R S J Op Sigma) (n : Nat)
    (Q : State P R S J Op Sigma → Prop) : Prop :=
  ∃ m : Nat, n ≤ m ∧ Q (st m)

/-! ## Elementary unfolding lemmas -/

theorem executes_zero {cfg : Config Op Sigma} {s0 : State P R S J Op Sigma}
    {cmd : Nat → Cmd P R S J Op} {st : Nat → State P R S J Op Sigma}
    (h : Executes cfg s0 cmd st) : st 0 = s0 :=
  h.1

/-- The `exec`-based definition is the real `Callbacks.step` transition. -/
theorem executes_step {cfg : Config Op Sigma} {s0 : State P R S J Op Sigma}
    {cmd : Nat → Cmd P R S J Op} {st : Nat → State P R S J Op Sigma}
    (h : Executes cfg s0 cmd st) (n : Nat) :
    st (n + 1) = step cfg (st n) (cmd n) :=
  h.2 n

theorem eventuallyFrom_iff {st : Nat → State P R S J Op Sigma} {n : Nat}
    {Q : State P R S J Op Sigma → Prop} :
    EventuallyFrom st n Q ↔ ∃ m : Nat, n ≤ m ∧ Q (st m) :=
  Iff.rfl

theorem enabled_iff_reply_ok {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} :
    Enabled cfg s c ↔ ∃ r : Option Nat, reply cfg s c = .Ok r :=
  Iff.rfl

/-- `Enabled` in terms of the full `exec` pair: the reply component is `Ok`. -/
theorem enabled_iff_exists_exec_ok {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} :
    Enabled cfg s c ↔ ∃ s' : State P R S J Op Sigma, ∃ r : Option Nat,
      exec cfg c s = (s', .Ok r) := by
  constructor
  · rintro ⟨r, hr⟩
    refine ⟨step cfg s c, r, ?_⟩
    simp only [step, reply] at hr ⊢
    exact Prod.ext rfl hr
  · rintro ⟨s', r, he⟩
    exact ⟨r, by simpa [reply] using congrArg Prod.snd he⟩

theorem enabled_of_reply_ok {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} {r : Option Nat} (h : reply cfg s c = .Ok r) :
    Enabled cfg s c :=
  ⟨r, h⟩

theorem not_enabled_of_reply_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} {e : Callbacks.Error} (h : reply cfg s c = .Error e) :
    ¬ Enabled cfg s c := by
  rintro ⟨r, hr⟩
  rw [h] at hr
  cases hr

/-- `Enabled` is decidable: inspect the real `Reply` (`Ok`/`Error`). -/
instance decidableEnabled (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : Decidable (Enabled cfg s c) :=
  match hr : reply cfg s c with
  | .Ok r => isTrue ⟨r, hr⟩
  | .Error e => isFalse (by rintro ⟨r, h⟩; rw [hr] at h; cases h)

/-- A non-enabled command's real reply is an explicit `Error`. -/
theorem exists_error_of_not_enabled {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {c : Cmd P R S J Op} (h : ¬ Enabled cfg s c) :
    ∃ e : Callbacks.Error, reply cfg s c = .Error e := by
  cases hr : reply cfg s c with
  | Ok r => exact absurd ⟨r, hr⟩ h
  | Error e => exact ⟨e, rfl⟩

/-- A failed (disabled) command leaves the whole real state unchanged. -/
theorem step_eq_self_of_not_enabled {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {c : Cmd P R S J Op} (h : ¬ Enabled cfg s c) :
    step cfg s c = s := by
  obtain ⟨e, he⟩ := exists_error_of_not_enabled h
  exact step_eq_self_of_reply_error he

theorem weakFair_apply {cfg : Config Op Sigma} {st : Nat → State P R S J Op Sigma}
    {cmd : Nat → Cmd P R S J Op} {a : Cmd P R S J Op}
    (h : WeakFair cfg st cmd a) {N : Nat}
    (hen : ∀ n : Nat, N ≤ n → Enabled cfg (st n) a) :
    ∃ n : Nat, N ≤ n ∧ cmd n = a :=
  h N hen

end Progress
