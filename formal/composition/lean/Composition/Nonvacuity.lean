import Composition.Lifecycle

set_option linter.unusedSectionVars false

/-!
# Non-vacuity: a generic legal successful commit path

For every choice of plugin `p`, slot `s`, job `j`, operation `op`, initial memory,
and pure `commit`, the five-action list
`Attach p -> Bind s -> Submit p 1 h(s,1,0) j -> Complete j -> TryCommit p 1 j op`
is a CSLib `MTr` execution from `State.init`.  Its endpoint has
`mem = commit op init.mem`, `lastCommit = some (p,1,h(s,1,0))`, the job idle
with no owner, the session at generation 1, and the slot live at generation 1.

This is a theorem for arbitrary type parameters, stronger than checking a single
finite instance.  A small concrete instance is included at the end for readable
computed values.
-/

namespace Composition

variable {P S J Sigma Op : Type*} [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-- The handle obtained from the legitimate first bind of an initially empty slot. -/
def firstHandle (slot : S) : Handle S :=
  { slot := slot, gen := 1, epoch := 0 }

/-- The canonical five-step successful commit trace. -/
def successTrace (p : P) (slot : S) (j : J) (op : Op) : List (Act P S J Op) :=
  [.attach p, .bind slot, .submit p 1 (firstHandle slot) j, .complete j,
    .tryCommit p 1 j op]

/-- End state of the canonical successful trace. -/
def successRun (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) : State P S J Sigma :=
  run commit (State.init mem0) (successTrace p slot j op)

/-- After the first legitimate `Attach` and `Bind`, the captured handle is valid in
the current state, so the next `Submit` is enabled by the handle gate. -/
theorem firstHandle_valid_after_attach_bind (mem0 : Sigma) (p : P) (slot : S) :
    ValidHandle (firstHandle slot)
      (bind (attach (State.init (J := J) mem0) p) slot) := by
  simp [firstHandle, State.init, attach, bind, ValidHandle, Function.update]

/-- The canonical path is a real CSLib multi-step execution from `State.init`. -/
theorem successRun_reachable (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
      (State.init mem0) (successTrace p slot j op)
      (successRun commit mem0 p slot j op) :=
  mtr_run commit (State.init mem0) (successTrace p slot j op)

theorem successRun_reachable_exists (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    Reachable commit (State.init mem0) (successRun commit mem0 p slot j op) :=
  ⟨successTrace p slot j op, successRun_reachable commit mem0 p slot j op⟩

theorem successRun_mem (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).mem = commit op mem0 := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_lastCommit (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).lastCommit =
      some (p, 1, firstHandle slot) := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_jobState (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).jobState j = JobState.idle := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_owner (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).owner j = none := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_active (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).active p = 1 := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_sessGen (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).sessGen p = 1 := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_live (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).live slot = true := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_gen (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).gen slot = 1 := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

theorem successRun_epoch (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (successRun commit mem0 p slot j op).epoch = 0 := by
  simp [successRun, successTrace, firstHandle, run, step, State.init,
    attach, bind, submit, complete, tryCommit, SessionActive, ValidHandle,
    Function.update]

/-- The endpoint of the canonical path is reachable, invariant-preserving, and has
the exact post-state required by SPEC C5. -/
theorem exists_successful_commit (commit : Op → Sigma → Sigma) (mem0 : Sigma)
    (p : P) (slot : S) (j : J) (op : Op) :
    (lts (P := P) (S := S) (J := J) (Sigma := Sigma) (Op := Op) commit).MTr
        (State.init mem0) (successTrace p slot j op)
        (successRun commit mem0 p slot j op) ∧
      Inv (successRun commit mem0 p slot j op) ∧
      (successRun commit mem0 p slot j op).mem = commit op mem0 ∧
      (successRun commit mem0 p slot j op).lastCommit =
        some (p, 1, firstHandle slot) ∧
      (successRun commit mem0 p slot j op).jobState j = JobState.idle ∧
      (successRun commit mem0 p slot j op).owner j = none := by
  refine ⟨successRun_reachable commit mem0 p slot j op, ?_,
    successRun_mem commit mem0 p slot j op,
    successRun_lastCommit commit mem0 p slot j op,
    successRun_jobState commit mem0 p slot j op,
    successRun_owner commit mem0 p slot j op⟩
  exact run_inv commit mem0 (successTrace p slot j op)

/-! ## One concrete Unit/Nat instance -/

abbrev ConcreteState := State Unit Unit Unit Nat

def commitSucc : Unit → Nat → Nat := fun _ n => n + 1

def concreteSuccessRun : ConcreteState :=
  successRun (P := Unit) (S := Unit) (J := Unit) (Sigma := Nat) (Op := Unit)
    commitSucc 0 () () () ()

theorem concreteSuccessRun_mem : concreteSuccessRun.mem = 1 := by decide

theorem concreteSuccessRun_lastCommit :
    concreteSuccessRun.lastCommit = some ((), 1, firstHandle ()) := by decide

theorem concreteSuccessRun_job_idle : concreteSuccessRun.jobState () = JobState.idle := by
  decide

theorem concreteSuccessRun_owner_none : concreteSuccessRun.owner () = none := by decide

end Composition
