import Callbacks.Invariant

set_option linter.unusedSectionVars false

/-!
# K7 non-vacuity: successful five-step commit, resource/drain and overlap paths

The generic five-step theorem proves that whenever the three positive bounds are at
least one, `Attach → Bind → Submit → Complete(ticket,payload) → TryCommit` succeeds
for arbitrary parameters `p`, `slot`, `j`, `op`, `mem`, `commit`, and computes the
specified final state.  Concrete `Unit`/`Bool`/`Nat` instances below exercise the
same path with kernel reduction (`decide`) and print values with `#eval`.
-/

namespace Callbacks

open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-- The handle issued by a successful `Bind` starting from `State.init`. -/
def firstHandle (slot : S) : Handle S := { slot := slot, gen := 1, epoch := 0 }

/-- The canonical five-command successful path. -/
def fiveCmds (p : P) (slot : S) (j : J) (op : Op) : List (Cmd P R S J Op) :=
  [.attach p, .bind slot, .submit p 1 (firstHandle slot) j, .complete j 1 op,
    .tryCommit p 1 j]

/-- K7: generic five-step commit is non-vacuous; the final memory is
`commit op init.mem`, `lastCommit` is the captured handle and the job is idle with
its ticket high-water retained. -/
theorem five_step_run (cfg : Config Op Sigma)
    (hS : 1 ≤ cfg.maxSessGen) (hG : 1 ≤ cfg.maxSlotGen) (hT : 1 ≤ cfg.maxTicket)
    (p : P) (slot : S) (j : J) (op : Op) (mem : Sigma) :
    let st : State P R S J Op Sigma :=
      run cfg (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) mem)
        (fiveCmds p slot j op)
    st.mem = cfg.commit op mem ∧
      st.lastCommit = some (p, 1, firstHandle slot) ∧
      st.jobState j = idle ∧ st.jobOwner j = none ∧ st.jobPayload j = none ∧
      st.jobTicket j = 1 ∧ st.active p = 1 ∧ st.gen slot = 1 ∧ st.live slot = true := by
  dsimp only
  have hS0 : 0 < cfg.maxSessGen := by omega
  have hG0 : 0 < cfg.maxSlotGen := by omega
  have hT0 : 0 < cfg.maxTicket := by omega
  simp [fiveCmds, firstHandle, run, step, exec, execAttach, execBind, execSubmit,
    execComplete, execTryCommit, State.init, ValidHandle, AttachGuard, BindGuard,
    SubmitGuard, CompleteGuard, TryCommitGuard, Function.update, hS0, hG0, hT0]

/-- The same path is a genuine CSLib `MTr` finite execution. -/
theorem five_step_reachable (cfg : Config Op Sigma)
    (p : P) (slot : S) (j : J) (op : Op) (mem : Sigma) :
    Reachable (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg
      (State.init mem) (run cfg (State.init mem) (fiveCmds p slot j op)) :=
  ⟨fiveCmds p slot j op, mtr_run cfg (State.init mem) (fiveCmds p slot j op)⟩

/-- A successful `Attach` with overlap enabled is allowed even with old draining
generations present. -/
theorem attachGuard_of_overlap {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} (ho : cfg.allowOverlap = true) (h0 : s.active p = 0)
    (hlt : s.sessGen p < cfg.maxSessGen) : AttachGuard cfg s p :=
  ⟨h0, hlt, Or.inl ho⟩

/-- The non-overlap policy refuses to attach while some generation is draining. -/
theorem attach_mustDrain_of_not_overlap {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} (ho : cfg.allowOverlap = false)
    (h0 : s.active p = 0) (hlt : s.sessGen p < cfg.maxSessGen)
    (hd : s.draining p ≠ ∅) :
    exec cfg (.attach p) s = (s, .Error .mustDrain) :=
  attach_error_mustDrain h0 hlt ho hd

/-! ## Concrete Unit / Bool / Nat instance -/

/-- Concrete domain commit: `true` adds 1, `false` adds 2. -/
def commitBool : Bool → Nat → Nat := fun b n => if b then n + 1 else n + 2

/-- Concrete configuration: all bounds 2, overlap disabled. -/
def demoCfg : Config Bool Nat :=
  { allowOverlap := false, maxSessGen := 2, maxSlotGen := 2, maxEpoch := 2,
    maxTicket := 2, commit := commitBool }

abbrev DemoSt := State Unit Unit Unit Unit Bool Nat

/-- Concrete initial state with memory 0. -/
def demoInit : DemoSt := State.init 0

/-- The unit slot's generation-1, epoch-0 handle. -/
def demoH1 : Handle Unit := firstHandle ()

def demoCmds : List (Cmd Unit Unit Unit Unit Bool) := fiveCmds () () () true

theorem demo_five_step_final :
    (run demoCfg demoInit demoCmds).mem = 1 ∧
      (run demoCfg demoInit demoCmds).lastCommit = some ((), 1, demoH1) ∧
      (run demoCfg demoInit demoCmds).jobState () = idle ∧
      (run demoCfg demoInit demoCmds).jobOwner () = none ∧
      (run demoCfg demoInit demoCmds).jobPayload () = none ∧
      (run demoCfg demoInit demoCmds).jobTicket () = 1 ∧
      (run demoCfg demoInit demoCmds).active () = 1 ∧
      (run demoCfg demoInit demoCmds).gen () = 1 ∧
      (run demoCfg demoInit demoCmds).live () = true := by
  decide

/-- Legal resource/session lifecycle path: attach, register, unregister, detach,
finish drain. -/
def demoResourceCmds : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .register () 1 (), .unregister () 1 (), .detachSession () 1,
    .finishDrain () 1]

theorem demo_resource_path :
    (run demoCfg demoInit demoResourceCmds).active () = 0 ∧
      (run demoCfg demoInit demoResourceCmds).owner () () = 0 ∧
      (run demoCfg demoInit demoResourceCmds).draining () = ∅ ∧
      (run demoCfg demoInit demoResourceCmds).dead () = {1} ∧
      (run demoCfg demoInit demoResourceCmds).mem = 0 ∧
      (run demoCfg demoInit demoResourceCmds).lastCommit = none := by
  decide

/-- Overlap-enabled variant: after draining generation 1, `Attach` issues generation 2
while generation 1 remains in `draining`. -/
def overlapCfg : Config Bool Nat := { demoCfg with allowOverlap := true }

def demoOverlapCmds : List (Cmd Unit Unit Unit Unit Bool) :=
  [.attach (), .detachSession () 1, .attach ()]

theorem demo_overlap_path :
    (run overlapCfg demoInit demoOverlapCmds).active () = 2 ∧
      (run overlapCfg demoInit demoOverlapCmds).sessGen () = 2 ∧
      (run overlapCfg demoInit demoOverlapCmds).draining () = {1} ∧
      (run overlapCfg demoInit demoOverlapCmds).lastCommit = none := by
  decide

/-- Without overlap the same third `Attach` is refused: the active generation stays
absent, generation 1 stays draining, and the new generation is not issued. -/
theorem demo_mustDrain_path :
    (run demoCfg demoInit demoOverlapCmds).active () = 0 ∧
      (run demoCfg demoInit demoOverlapCmds).sessGen () = 1 ∧
      (run demoCfg demoInit demoOverlapCmds).draining () = {1} := by
  decide

#eval (run demoCfg demoInit demoCmds).mem
#eval (run demoCfg demoInit demoCmds).jobTicket ()
#eval (run overlapCfg demoInit demoOverlapCmds).active ()
#eval ((run demoCfg demoInit demoResourceCmds).dead ()).card

end Callbacks
