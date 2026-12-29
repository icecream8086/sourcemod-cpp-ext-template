import Unified.Defects
import Unified.Invalidation

set_option linter.unusedSectionVars false

/-!
# Non-vacuous positive executions

Concrete Unit/Bool/Nat instances, real CSLib `MTr` reachability from the
initial state and `by decide` endpoint facts for:

* a legal asynchronous `Attach → Bind → Submit(1) → Complete(1,true) →
  TryCommit` commit of accepted payload `true`;
* a legal direct `Attach → Bind → TryWrite` write with the double gate and all
  diagnostic ghosts updated;
* resource `Register`/`Unregister`;
* overlap-enabled draining and `FinishDrain`, and overlap-disabled refusal;
* disabled direct write and invalid-handle direct write both rejected without
  effect.

Every correct-side trace reaches a state satisfying the full invariant by
`Unified.run_inv`.
-/

namespace Unified

open Composition
open Composition.JobState

def traceDirect : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .tryWrite () 1 demoH1 true]

def traceBadHandle : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .tryWrite () 1 demoH1 true]

def resourcePrefix : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .bind (), .register () 1 ()]

def traceResource : List (Cmd Unit Unit Unit Unit Bool) :=
  resourcePrefix ++ [.unregister () 1 ()]

def overlapPrefix : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .detachSession () 1]

def traceOverlapTrue : List (Cmd Unit Unit Unit Unit Bool) :=
  overlapPrefix ++ [.attach (), .finishDrain () 1]

def traceOverlapFalse : List (Cmd Unit Unit Unit Unit Bool) :=
  overlapPrefix ++ [.attach ()]

def noOverlapCfg : Config := { demoCfg with allowOverlap := false }
def noDirectCfg : Config := { demoCfg with enableDirectWrite := false }

/-! ## Reachability of the positive traces (real CSLib `MTr`) -/

theorem async_reachable :
    Reachable demoCfg demoCommit demoInit
      (run demoCfg demoCommit demoInit firstCommitCmds) :=
  ⟨firstCommitCmds, mtr_run demoCfg demoCommit demoInit firstCommitCmds⟩

theorem direct_reachable :
    Reachable demoCfg demoCommit demoInit
      (run demoCfg demoCommit demoInit traceDirect) :=
  ⟨traceDirect, mtr_run demoCfg demoCommit demoInit traceDirect⟩

theorem resource_reachable :
    Reachable demoCfg demoCommit demoInit
      (run demoCfg demoCommit demoInit traceResource) :=
  ⟨traceResource, mtr_run demoCfg demoCommit demoInit traceResource⟩

theorem overlapTrue_reachable :
    Reachable demoCfg demoCommit demoInit
      (run demoCfg demoCommit demoInit traceOverlapTrue) :=
  ⟨traceOverlapTrue, mtr_run demoCfg demoCommit demoInit traceOverlapTrue⟩

theorem overlapFalse_reachable :
    Reachable noOverlapCfg demoCommit demoInit
      (run noOverlapCfg demoCommit demoInit traceOverlapFalse) :=
  ⟨traceOverlapFalse, mtr_run noOverlapCfg demoCommit demoInit traceOverlapFalse⟩

/-! ## Asynchronous commit, accepted payload sealed and committed -/

theorem async_final :
    (run demoCfg demoCommit demoInit firstCommitCmds).mem = 1 ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).jobState () = idle ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).jobTicket () = 1 ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).jobOwnerGen () = 0 ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).jobPayload () = none ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).confirmedTicket () = 0 ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).sealedPayload () = none ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).lastCommit = some ((), 1, demoH1) ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).lastWriter () = 1 ∧
      (run demoCfg demoCommit demoInit firstCommitCmds).handleLastWrite = some demoH1 := by
  decide

theorem async_inv : Inv demoCfg (run demoCfg demoCommit demoInit firstCommitCmds) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 firstCommitCmds

/-- After a completed but not yet committed job, the completion ghosts seal the
accepted ticket and payload (`pending → done`). -/
theorem completed_before_commit_seals :
    (run demoCfg demoCommit demoInit [.attach (), .bind (),
        .submit () 1 demoH1 (), .complete () 1 true]).jobState () = done ∧
      (run demoCfg demoCommit demoInit [.attach (), .bind (),
        .submit () 1 demoH1 (), .complete () 1 true]).confirmedTicket () = 1 ∧
      (run demoCfg demoCommit demoInit [.attach (), .bind (),
        .submit () 1 demoH1 (), .complete () 1 true]).sealedPayload () = some true ∧
      (run demoCfg demoCommit demoInit [.attach (), .bind (),
        .submit () 1 demoH1 (), .complete () 1 true]).mem = 0 := by
  decide

/-! ## Legal direct synchronous write -/

theorem direct_final :
    (run demoCfg demoCommit demoInit traceDirect).mem = 1 ∧
      (run demoCfg demoCommit demoInit traceDirect).lastCommit = some ((), 1, demoH1) ∧
      (run demoCfg demoCommit demoInit traceDirect).lastWriter () = 1 ∧
      (run demoCfg demoCommit demoInit traceDirect).handleLastWrite = some demoH1 ∧
      (run demoCfg demoCommit demoInit traceDirect).jobState () = idle ∧
      (run demoCfg demoCommit demoInit traceDirect).jobTicket () = 0 ∧
      (run demoCfg demoCommit demoInit traceDirect).jobOwnerGen () = 0 := by
  decide

theorem direct_inv : Inv demoCfg (run demoCfg demoCommit demoInit traceDirect) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceDirect

/-! ## Resource ownership lifecycle -/

theorem resource_registered :
    (run demoCfg demoCommit demoInit resourcePrefix).owner () () = 1 ∧
      (run demoCfg demoCommit demoInit resourcePrefix).live () = true ∧
      (run demoCfg demoCommit demoInit resourcePrefix).gen () = 1 := by
  decide

theorem resource_final :
    (run demoCfg demoCommit demoInit traceResource).owner () () = 0 ∧
      (run demoCfg demoCommit demoInit traceResource).mem = 0 ∧
      (run demoCfg demoCommit demoInit traceResource).lastCommit = none := by
  decide

theorem resource_inv : Inv demoCfg (run demoCfg demoCommit demoInit traceResource) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceResource

/-! ## Draining, overlap policy and FinishDrain -/

theorem overlap_true_second_attach :
    reply demoCfg demoCommit (run demoCfg demoCommit demoInit overlapPrefix) (.attach ()) =
      .Ok (some 2) := by
  decide

theorem overlap_true_final :
    (run demoCfg demoCommit demoInit traceOverlapTrue).active () = 2 ∧
      (run demoCfg demoCommit demoInit traceOverlapTrue).sessGen () = 2 ∧
      (run demoCfg demoCommit demoInit traceOverlapTrue).draining () = ∅ ∧
      (run demoCfg demoCommit demoInit traceOverlapTrue).dead () = {1} := by
  decide

theorem overlap_true_inv :
    Inv demoCfg (run demoCfg demoCommit demoInit traceOverlapTrue) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceOverlapTrue

theorem overlap_false_attach_refused :
    reply noOverlapCfg demoCommit (run noOverlapCfg demoCommit demoInit overlapPrefix) (.attach ()) =
      .Error .mustDrain := by
  decide

theorem overlap_false_final :
    (run noOverlapCfg demoCommit demoInit traceOverlapFalse).active () = 0 ∧
      (run noOverlapCfg demoCommit demoInit traceOverlapFalse).sessGen () = 1 ∧
      (run noOverlapCfg demoCommit demoInit traceOverlapFalse).draining () = {1} ∧
      (run noOverlapCfg demoCommit demoInit traceOverlapFalse).dead () = ∅ := by
  decide

theorem overlap_false_inv :
    Inv noOverlapCfg (run noOverlapCfg demoCommit demoInit traceOverlapFalse) :=
  run_inv noOverlapCfg demoCommit 0 (fun _ => ()) demoH1 traceOverlapFalse

/-! ## Rejected direct writes leave the state unchanged -/

theorem direct_disabled_reply :
    reply noDirectCfg demoCommit
        (run noDirectCfg demoCommit demoInit [.attach (), .bind ()])
        (.tryWrite () 1 demoH1 true) = .Error .directWriteDisabled := by
  decide

theorem direct_disabled_final :
    (run noDirectCfg demoCommit demoInit traceDirect).mem = 0 ∧
      (run noDirectCfg demoCommit demoInit traceDirect).lastCommit = none ∧
      (run noDirectCfg demoCommit demoInit traceDirect).lastWriter () = 0 ∧
      (run noDirectCfg demoCommit demoInit traceDirect).handleLastWrite = none := by
  decide

theorem direct_bad_handle_final :
    (run demoCfg demoCommit demoInit traceBadHandle).mem = 0 ∧
      (run demoCfg demoCommit demoInit traceBadHandle).lastCommit = none ∧
      (run demoCfg demoCommit demoInit traceBadHandle).lastWriter () = 0 ∧
      (run demoCfg demoCommit demoInit traceBadHandle).handleLastWrite = none := by
  decide

theorem direct_disabled_inv :
    Inv noDirectCfg (run noDirectCfg demoCommit demoInit traceDirect) :=
  run_inv noDirectCfg demoCommit 0 (fun _ => ()) demoH1 traceDirect

theorem direct_bad_handle_inv :
    Inv demoCfg (run demoCfg demoCommit demoInit traceBadHandle) :=
  run_inv demoCfg demoCommit 0 (fun _ => ()) demoH1 traceBadHandle

/-! ## U2 non-vacuity: a valid handle, an invalidation, and an arbitrary future -/

/-- Future commands after the handle has been detached: rebind the slot (new
generation 2), advance the epoch, attempt a direct write with the old handle,
attempt to submit it, and try another bind. -/
def traceAfterInvalidation : List (Cmd Unit Unit Unit Unit Bool) :=
  [.bind (), .newEpoch, .tryWrite () 1 demoH1 true, .submit () 1 demoH1 (), .bind ()]

/-- At `s = run traceDirect` the handle `demoH1` is valid; one successful
`DetachHandle` makes it invalid.  Both facts are concrete (`by decide`). -/
theorem demo_valid_then_invalid :
    ValidHandle demoH1 (run demoCfg demoCommit demoInit traceDirect) ∧
      ¬ ValidHandle demoH1
        (step demoCfg demoCommit (run demoCfg demoCommit demoInit traceDirect)
          (.detachHandle () 1)) := by
  decide

/-- Instantiating the arbitrary-future theorem on the concrete trajectory:
after `traceDirect` (valid) and `DetachHandle` (invalid), the future list above
leaves `demoH1` invalid.  This is a real CSLib `MTr` execution from `s` through
`u` to `t`, so the premises of `invalidHandle_permanent` are satisfiable. -/
theorem demo_after_invalidation_permanent :
    ¬ ValidHandle demoH1
      (run demoCfg demoCommit
        (step demoCfg demoCommit (run demoCfg demoCommit demoInit traceDirect)
          (.detachHandle () 1))
        traceAfterInvalidation) := by
  obtain ⟨hs, hu⟩ := demo_valid_then_invalid
  exact invalidHandle_permanent demoCfg demoCommit
    (mtr_single_step demoCfg demoCommit (run demoCfg demoCommit demoInit traceDirect)
      (.detachHandle () 1))
    (mtr_run demoCfg demoCommit
      (step demoCfg demoCommit (run demoCfg demoCommit demoInit traceDirect)
        (.detachHandle () 1))
      traceAfterInvalidation)
    hs hu

/-- Endpoint facts for the same future run: even after re-`Bind` (gen 2) and
`NewEpoch` (epoch 1), the old-handle `TryWrite` and `Submit` did not modify
`mem=1`, the job stayed idle and no commit ghost was written. -/
theorem demo_after_invalidation_final :
    let u := step demoCfg demoCommit (run demoCfg demoCommit demoInit traceDirect)
      (.detachHandle () 1)
    let t := run demoCfg demoCommit u traceAfterInvalidation
    t.mem = 1 ∧ t.gen () = 2 ∧ t.epoch = 1 ∧ t.jobState () = idle ∧
      t.lastCommit = none ∧ t.handleLastWrite = none := by
  decide

/-- Boundary: the hypothesis "was valid at `s`" cannot be dropped.  The
`demoH1` handle is invalid at the initial state (never valid before), yet a
single legal `Bind` makes it valid; this is why H8 / U2 only speaks about
handles that were valid at some state. -/
theorem demo_forged_handle_becomes_valid :
    ¬ ValidHandle demoH1 demoInit ∧
      ValidHandle demoH1 (step demoCfg demoCommit demoInit (.bind ())) := by
  decide

end Unified
