import Cslib.Foundations.Semantics.LTS.Basic

/-!
# Composition of session generations, handle generations and epochs

Lean 4 + CSLib model of `formal/composition/SPEC.md` sections 2 and 3.

The model is parameterized by arbitrary plugin, slot and job identities (`P`, `S`, `J`),
arbitrary submit operations `Op`, arbitrary domain states `Sigma`, and an arbitrary
pure total function `commit : Op -> Sigma -> Sigma`.  The only assumptions on `P`, `S`,
`J` are decidable equality, used for function-table updates.

Every action is a total function `State -> State`.  When its guard fails, it returns
the whole state unchanged.  There is no C++ implementation, scheduler, thread or
integer-wrap model here: `gen`, `epoch`, `sessGen`, `active` and `g` are unbounded
`Nat`s, and liveness/fairness are not modeled.
-/

namespace Composition

/-- A handle captures its slot, the slot generation at issue time, and the round epoch. -/
structure Handle (S : Type*) where
  slot : S
  gen : Nat
  epoch : Nat
  deriving DecidableEq, Repr

/-- Job lifecycle.  `owner` is meaningful only for non-idle jobs. -/
inductive JobState where
  | idle
  | pending
  | done
  deriving DecidableEq, Repr

/-- The combined state.  `lastCommit` is a ghost field used only for validation and
observability; it never occurs in an action guard. -/
structure State (P S J Sigma : Type*) where
  active : P → Nat
  sessGen : P → Nat
  live : S → Bool
  gen : S → Nat
  epoch : Nat
  jobState : J → JobState
  owner : J → Option (P × Nat × Handle S)
  mem : Sigma
  lastCommit : Option (P × Nat × Handle S)

/-- Initial state: no active session, no live handle, generation and epoch zero,
all jobs idle with no owner, empty ghost commit, and caller-provided domain memory. -/
def State.init {P S J Sigma : Type*} (mem : Sigma) : State P S J Sigma where
  active := fun _ => 0
  sessGen := fun _ => 0
  live := fun _ => false
  gen := fun _ => 0
  epoch := 0
  jobState := fun _ => JobState.idle
  owner := fun _ => none
  mem := mem
  lastCommit := none

variable {P S J Sigma Op : Type*} [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-- Session gate: the generation is positive and is the current active one. -/
def SessionActive (s : State P S J Sigma) (p : P) (g : Nat) : Prop :=
  0 < g ∧ s.active p = g

/-- Handle gate from SPEC section 2. -/
def ValidHandle (h : Handle S) (s : State P S J Sigma) : Prop :=
  s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen ∧ s.epoch = h.epoch

instance decidableSessionActive (s : State P S J Sigma) (p : P) (g : Nat) :
    Decidable (SessionActive s p g) := by
  unfold SessionActive
  infer_instance

instance decidableValidHandle (h : Handle S) (s : State P S J Sigma) :
    Decidable (ValidHandle h s) := by
  unfold ValidHandle
  infer_instance

/-! ## Session lifecycle -/

/-- `Attach(p)`: if no session is active for `p`, issue the next generation, make it
active and clear the ghost `lastCommit`; otherwise stutter. -/
def attach (s : State P S J Sigma) (p : P) : State P S J Sigma :=
  if s.active p = 0 then
    let g' := s.sessGen p + 1
    { s with
        active := Function.update s.active p g'
        sessGen := Function.update s.sessGen p g'
        lastCommit := none }
  else s

/-- `DetachSession(p,g)`: only the current positive generation of `p` can detach.
An old, zero or wrong-plugin token stutters. -/
def detachSession (s : State P S J Sigma) (p : P) (g : Nat) : State P S J Sigma :=
  if SessionActive s p g then
    { s with
        active := Function.update s.active p 0
        lastCommit := none }
  else s

/-! ## Handle/round lifecycle -/

/-- `Bind(slot)`: only an empty slot; increments its generation, makes it live, and
clears the ghost commit.  Rebinding a live slot stutters. -/
def bind (s : State P S J Sigma) (slot : S) : State P S J Sigma :=
  if s.live slot = false then
    { s with
        live := Function.update s.live slot true
        gen := Function.update s.gen slot (s.gen slot + 1)
        lastCommit := none }
  else s

/-- `DetachHandle(slot,g)`: detach the live slot only at its current generation.
The explicit `0 < g` is implied by `live -> 0 < gen` on reachable states; keeping it
makes zero-generation detach a stutter even on unreachable states.  The generation is
retained. -/
def detachHandle (s : State P S J Sigma) (slot : S) (g : Nat) : State P S J Sigma :=
  if s.live slot = true ∧ s.gen slot = g ∧ 0 < g then
    { s with
        live := Function.update s.live slot false
        lastCommit := none }
  else s

/-- `NewEpoch()`: always increments the unbounded epoch and clears the ghost commit. -/
def newEpoch (s : State P S J Sigma) : State P S J Sigma :=
  { s with epoch := s.epoch + 1, lastCommit := none }

/-! ## Jobs and commit -/

/-- `Submit(p,g,h,j)`: requires the active session, an idle job slot, and a valid
captured handle.  It only fills the job's state and owner. -/
def submit (s : State P S J Sigma) (p : P) (g : Nat) (h : Handle S) (j : J) :
    State P S J Sigma :=
  if SessionActive s p g ∧ s.jobState j = JobState.idle ∧ ValidHandle h s then
    { s with
        jobState := Function.update s.jobState j JobState.pending
        owner := Function.update s.owner j (some (p, g, h)) }
  else s

/-- `Complete(j)`: a pending job becomes done; its captured owner is retained.
Completion may be arbitrarily late and does not call `commit`. -/
def complete (s : State P S J Sigma) (j : J) : State P S J Sigma :=
  if s.jobState j = JobState.pending then
    { s with jobState := Function.update s.jobState j JobState.done }
  else s

/-- The owner token match used by `ReclaimDone` and (together with the handle gate)
by `tryCommit`. -/
def ownerMatches (s : State P S J Sigma) (p : P) (g : Nat) (j : J) : Prop :=
  match s.owner j with
  | some (p', g', _) => p' = p ∧ g' = g
  | none => False

instance decidableOwnerMatches (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    Decidable (ownerMatches s p g j) := by
  unfold ownerMatches
  cases s.owner j with
  | none => infer_instance
  | some x =>
      rcases x with ⟨p', g', h⟩
      infer_instance

/-- `ReclaimDone(p,g,j)`: only a done job whose owner matches `(p,g,some h)` is
reclaimed, independently of whether the session or handle is still current. -/
def reclaimDone (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    State P S J Sigma :=
  if s.jobState j = JobState.done ∧ ownerMatches s p g j then
    { s with
        jobState := Function.update s.jobState j JobState.idle
        owner := Function.update s.owner j none }
  else s

/-- The complete commit gate of SPEC section 3.3: current session, done job, captured
owner matching `(p,g)`, and the handle captured in that owner valid in the current
state. -/
def CommitGuard (s : State P S J Sigma) (p : P) (g : Nat) (j : J) : Prop :=
  SessionActive s p g ∧ s.jobState j = JobState.done ∧
    match s.owner j with
    | none => False
    | some (p', g', h) => p' = p ∧ g' = g ∧ ValidHandle h s

instance decidableCommitGuard (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    Decidable (CommitGuard s p g j) := by
  unfold CommitGuard
  cases s.owner j with
  | none => infer_instance
  | some x =>
      rcases x with ⟨p', g', h⟩
      infer_instance

/-- `TryCommit(p,g,j,op)`: the sole action that may mutate `mem`.  On success it
invokes `commit op` on the old memory, records the captured token in `lastCommit`,
sets that job idle, and clears its owner.  On any guard failure the entire state is
returned unchanged.  No current slot tuple is reconstructed here: the handle is the
one stored in `owner[j]`. -/
def tryCommit (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) : State P S J Sigma :=
  match s.owner j with
  | none => s
  | some (p', g', h) =>
      if _hg : SessionActive s p g ∧ s.jobState j = JobState.done ∧
          p' = p ∧ g' = g ∧ ValidHandle h s then
        { s with
            mem := commit op s.mem
            lastCommit := some (p, g, h)
            jobState := Function.update s.jobState j JobState.idle
            owner := Function.update s.owner j none }
      else s

/-! ## Action labels, deterministic step relation and finite executions -/

/-- All actions, including invalid calls (represented by parameters that fail a guard). -/
inductive Act (P S J Op : Type*) where
  | attach (p : P)
  | detachSession (p : P) (g : Nat)
  | bind (slot : S)
  | detachHandle (slot : S) (g : Nat)
  | newEpoch
  | submit (p : P) (g : Nat) (h : Handle S) (j : J)
  | complete (j : J)
  | reclaimDone (p : P) (g : Nat) (j : J)
  | tryCommit (p : P) (g : Nat) (j : J) (op : Op)

/-- Total single-step dispatcher. -/
def step (commit : Op → Sigma → Sigma) (s : State P S J Sigma) :
    Act P S J Op → State P S J Sigma
  | .attach p => attach s p
  | .detachSession p g => detachSession s p g
  | .bind slot => bind s slot
  | .detachHandle slot g => detachHandle s slot g
  | .newEpoch => newEpoch s
  | .submit p g h j => submit s p g h j
  | .complete j => complete s j
  | .reclaimDone p g j => reclaimDone s p g j
  | .tryCommit p g j op => tryCommit commit s p g j op

/-- The labeled transition system for the total step function. -/
def lts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State P S J Sigma) (Act P S J Op) :=
  { Tr := fun s a t => t = step commit s a }

/-- Fold a finite action list from a state. -/
def run (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (acts : List (Act P S J Op)) : State P S J Sigma :=
  acts.foldl (step commit) s

/-- Finite reachability through CSLib's multi-step transition relation. -/
def Reachable (commit : Op → Sigma → Sigma) (s0 t : State P S J Sigma) : Prop :=
  ∃ acts : List (Act P S J Op), (lts commit).MTr s0 acts t

/-- Any finite action list gives a CSLib `MTr` path to its fold. -/
theorem mtr_run (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (acts : List (Act P S J Op)) :
    (lts commit).MTr s acts (run commit s acts) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL (lts := lts commit)
        (s2 := step commit s a) rfl (ih (step commit s a))

/-- End state of an `MTr` is the deterministic fold. -/
theorem mtr_eq_run (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts commit).MTr s acts t) : t = run commit s acts := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [run] using ih

/-- Finite reachability is exactly existence of a fold. -/
theorem reachable_iff_exists_run (commit : Op → Sigma → Sigma)
    {s0 t : State P S J Sigma} :
    Reachable commit s0 t ↔ ∃ acts : List (Act P S J Op), t = run commit s0 acts := by
  constructor
  · rintro ⟨acts, h⟩
    exact ⟨acts, mtr_eq_run commit h⟩
  · rintro ⟨acts, rfl⟩
    exact ⟨acts, mtr_run commit s0 acts⟩

end Composition
