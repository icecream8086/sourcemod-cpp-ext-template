import Cslib.Foundations.Semantics.LTS.Basic
import Composition.Core

/-!
# Unified abstract model: sessions, resources, handles, tickets and direct write

This is the Lean 4 + CSLib model of `formal/unified/SPEC.md` sections 2 and 3.
It is an abstract transition system only: there is no C++ implementation, no
machine integer wrap-around, no thread/memory model and no engine binding.

The model is parameterized by arbitrary plugin, resource, handle-slot and job
identities `P R S J` (only `DecidableEq`), arbitrary operations `Op`, arbitrary
domain state `Sigma`, an arbitrary pure total `commit : Op → Sigma → Sigma`,
the overlap/direct-write policy flags and four explicit `Nat` bounds.

Handles and job states are the real imported `Composition.Handle` and
`Composition.JobState`.  The unified state is a strict extension of the three
old models (`HotReload`, `Handles`, `Callbacks`); each public command returns an
explicit `Result`, and every failed/rejected command returns the input state
unchanged (all fields, including all diagnostic ghosts).
-/

namespace Unified

open Composition
open Composition.JobState

abbrev Handle (S : Type*) := Composition.Handle S
abbrev JobState := Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-- Public error constructors.  They distinguish invalid sessions, exhausted
counters, overlap/drain policy, busy resources, invalid handles, busy jobs,
stale tickets, missing payloads, owner mismatches and disabled direct write. -/
inductive Error where
  | sessionActive
  | counterExhausted
  | mustDrain
  | sessionInactive
  | resourceBusy
  | ownerMismatch
  | notDraining
  | slotLive
  | staleHandle
  | jobBusy
  | invalidHandle
  | jobNotPending
  | staleTicket
  | jobNotDone
  | missingPayload
  | directWriteDisabled
  deriving DecidableEq, Repr

/-- Explicit result of a command. -/
inductive Result (α : Type) where
  | Ok (value : α)
  | Error (err : Error)
  deriving DecidableEq, Repr

/-- Command reply: `Ok (some g)` for a successful `Attach` returning the newly
issued session generation; `Ok (some t)` for a successful `Submit` returning the
newly issued ticket; `Ok none` for every other successful command; `Error e` for
failure. -/
abbrev Reply := Result (Option Nat)

/-- Configuration flags and bounds (the commit function is a separate parameter). -/
structure Config where
  allowOverlap : Bool
  enableDirectWrite : Bool
  maxSessGen : Nat
  maxSlotGen : Nat
  maxEpoch : Nat
  maxTicket : Nat
  deriving DecidableEq, Repr

/-- Unified state: sessions/resources/draining, handle table, static job-plugin
ownership, tickets/payloads/captured owners, domain memory and diagnostic ghosts.

The ghosts `lastWriter`, `handleLastWrite`, `lastCommit`, `confirmedTicket` and
`sealedPayload` never occur in any guard.  They are recorded only for safety
statements and validation. -/
structure State (P R S J Op Sigma : Type*) where
  active : P → Nat
  sessGen : P → Nat
  draining : P → Finset Nat
  dead : P → Finset Nat
  owner : P → R → Nat
  live : S → Bool
  gen : S → Nat
  epoch : Nat
  jobPlugin : J → P
  jobState : J → JobState
  jobOwnerGen : J → Nat
  jobHandle : J → Handle S
  jobTicket : J → Nat
  jobPayload : J → Option Op
  mem : Sigma
  lastWriter : P → Nat
  handleLastWrite : Option (Handle S)
  lastCommit : Option (P × Nat × Handle S)
  confirmedTicket : J → Nat
  sealedPayload : J → Option Op

/-- Initial state: every table empty/zero/false, all jobs idle, no ghost commit
or completion ghost, caller-provided memory and static job-plugin map.  The
`jobHandle` field is ignored on idle jobs; `h₀` is an arbitrary filler (it can
be any handle and does not influence any projection or transition). -/
def State.init (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) :
    State P R S J Op Sigma where
  active := fun _ => 0
  sessGen := fun _ => 0
  draining := fun _ => ∅
  dead := fun _ => ∅
  owner := fun _ _ => 0
  live := fun _ => false
  gen := fun _ => 0
  epoch := 0
  jobPlugin := jobPlugin
  jobState := fun _ => idle
  jobOwnerGen := fun _ => 0
  jobHandle := fun _ => h₀
  jobTicket := fun _ => 0
  jobPayload := fun _ => none
  mem := mem
  lastWriter := fun _ => 0
  handleLastWrite := none
  lastCommit := none
  confirmedTicket := fun _ => 0
  sealedPayload := fun _ => none

/-! ## Gates and predicates -/

/-- Session gate: positive generation and it is the current active one. -/
abbrev SessionActive (s : State P R S J Op Sigma) (p : P) (g : Nat) : Prop :=
  0 < g ∧ s.active p = g

instance decidableSessionActive (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    Decidable (SessionActive s p g) := by
  unfold SessionActive
  infer_instance

/-- Handle validity: live slot, equal generation, positive generation and equal
round epoch. -/
abbrev ValidHandle (h : Handle S) (s : State P R S J Op Sigma) : Prop :=
  s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen ∧ s.epoch = h.epoch

instance decidableValidHandle (h : Handle S) (s : State P R S J Op Sigma) :
    Decidable (ValidHandle h s) := by
  unfold ValidHandle
  infer_instance

/-- The accepted-payload pattern used by `TryCommit`: the payload exists. -/
abbrev HasPayload (s : State P R S J Op Sigma) (j : J) : Prop :=
  match s.jobPayload j with
  | some _ => True
  | none => False

instance decidableHasPayload (s : State P R S J Op Sigma) (j : J) :
    Decidable (HasPayload s j) := by
  unfold HasPayload
  cases s.jobPayload j <;> infer_instance

/-! ## Guards (exact success conditions of SPEC section 3) -/

abbrev AttachGuard (cfg : Config) (s : State P R S J Op Sigma) (p : P) : Prop :=
  s.active p = 0 ∧ s.sessGen p < cfg.maxSessGen ∧
    (cfg.allowOverlap = true ∨ s.draining p = ∅)

abbrev DetachSessionGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) : Prop :=
  0 < g ∧ s.active p = g

abbrev FinishDrainGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) : Prop :=
  0 < g ∧ g ∈ s.draining p

abbrev RegisterGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R) : Prop :=
  0 < g ∧ s.active p = g ∧ s.owner p r = 0

abbrev UnregisterGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R) : Prop :=
  0 < g ∧ s.active p = g ∧ s.owner p r = g

abbrev BindGuard (cfg : Config) (s : State P R S J Op Sigma) (slot : S) : Prop :=
  s.live slot = false ∧ s.gen slot < cfg.maxSlotGen

abbrev DetachHandleGuard (s : State P R S J Op Sigma) (slot : S) (g : Nat) : Prop :=
  s.live slot = true ∧ s.gen slot = g ∧ 0 < g

abbrev NewEpochGuard (cfg : Config) (s : State P R S J Op Sigma) : Prop :=
  s.epoch < cfg.maxEpoch

abbrev SubmitGuard (cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) : Prop :=
  0 < g ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = idle ∧
    ValidHandle h s ∧ s.jobTicket j < cfg.maxTicket

abbrev CompleteGuard (s : State P R S J Op Sigma) (j : J) (ticket : Nat) : Prop :=
  s.jobState j = pending ∧ s.jobTicket j = ticket

abbrev ReclaimGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Prop :=
  0 < g ∧ s.jobState j = done ∧ s.jobPlugin j = p ∧ s.jobOwnerGen j = g

/-- Exact `TryCommit` gate: positive current session generation, done job,
static plugin and captured owner generation matching, the captured handle still
valid, and an accepted payload present.  The handle comes from the job row, not
from any caller-provided slot tuple. -/
abbrev TryCommitGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Prop :=
  0 < g ∧ s.active p = g ∧ s.jobState j = done ∧ s.jobPlugin j = p ∧
    s.jobOwnerGen j = g ∧ ValidHandle (s.jobHandle j) s ∧ HasPayload s j

/-- Exact `TryWrite` gate: direct write enabled, positive current session
generation and a currently valid handle. -/
abbrev TryWriteGuard (cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) : Prop :=
  cfg.enableDirectWrite = true ∧ 0 < g ∧ s.active p = g ∧ ValidHandle h s

instance decidableAttachGuard (cfg : Config) (s : State P R S J Op Sigma) (p : P) :
    Decidable (AttachGuard cfg s p) := by
  unfold AttachGuard; infer_instance
instance decidableDetachSessionGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    Decidable (DetachSessionGuard s p g) := by
  unfold DetachSessionGuard; infer_instance
instance decidableFinishDrainGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    Decidable (FinishDrainGuard s p g) := by
  unfold FinishDrainGuard; infer_instance
instance decidableRegisterGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R) :
    Decidable (RegisterGuard s p g r) := by
  unfold RegisterGuard; infer_instance
instance decidableUnregisterGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R) :
    Decidable (UnregisterGuard s p g r) := by
  unfold UnregisterGuard; infer_instance
instance decidableBindGuard (cfg : Config) (s : State P R S J Op Sigma) (slot : S) :
    Decidable (BindGuard cfg s slot) := by
  unfold BindGuard; infer_instance
instance decidableDetachHandleGuard (s : State P R S J Op Sigma) (slot : S) (g : Nat) :
    Decidable (DetachHandleGuard s slot g) := by
  unfold DetachHandleGuard; infer_instance
instance decidableNewEpochGuard (cfg : Config) (s : State P R S J Op Sigma) :
    Decidable (NewEpochGuard cfg s) := by
  unfold NewEpochGuard; infer_instance
instance decidableSubmitGuard (cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) : Decidable (SubmitGuard cfg s p g h j) := by
  unfold SubmitGuard; infer_instance
instance decidableCompleteGuard (s : State P R S J Op Sigma) (j : J) (ticket : Nat) :
    Decidable (CompleteGuard s j ticket) := by
  unfold CompleteGuard; infer_instance
instance decidableReclaimGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) :
    Decidable (ReclaimGuard s p g j) := by
  unfold ReclaimGuard; infer_instance
instance decidableTryCommitGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) :
    Decidable (TryCommitGuard s p g j) := by
  unfold TryCommitGuard; infer_instance
instance decidableTryWriteGuard (cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) : Decidable (TryWriteGuard cfg s p g h) := by
  unfold TryWriteGuard; infer_instance

/-! ## Error classification (failure priority is an implementation choice) -/

def attachError (cfg : Config) (s : State P R S J Op Sigma) (p : P) : Error :=
  if s.active p ≠ 0 then .sessionActive
  else if ¬ s.sessGen p < cfg.maxSessGen then .counterExhausted
  else .mustDrain

def registerError (s : State P R S J Op Sigma) (p : P) (g : Nat) (_r : R) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive else .resourceBusy

def unregisterError (s : State P R S J Op Sigma) (p : P) (g : Nat) (_r : R) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive else .ownerMismatch

def bindError (_cfg : Config) (s : State P R S J Op Sigma) (slot : S) : Error :=
  if s.live slot = true then .slotLive else .counterExhausted

def submitError (_cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive
  else if s.jobPlugin j ≠ p then .ownerMismatch
  else if s.jobState j ≠ idle then .jobBusy
  else if ¬ ValidHandle h s then .invalidHandle
  else .counterExhausted

def completeError (s : State P R S J Op Sigma) (j : J) (_ticket : Nat) : Error :=
  if s.jobState j = pending then .staleTicket else .jobNotPending

def reclaimError (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Error :=
  if ¬ (0 < g) then .sessionInactive
  else if s.jobState j ≠ done then .jobNotDone
  else if s.jobPlugin j ≠ p then .ownerMismatch
  else if s.jobOwnerGen j ≠ g then .ownerMismatch
  else .jobNotDone

def tryCommitError (_cfg : Config) (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive
  else if s.jobState j ≠ done then .jobNotDone
  else if s.jobPlugin j ≠ p then .ownerMismatch
  else if s.jobOwnerGen j ≠ g then .ownerMismatch
  else if ¬ ValidHandle (s.jobHandle j) s then .invalidHandle
  else .missingPayload

def tryWriteError (cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) : Error :=
  if cfg.enableDirectWrite = false then .directWriteDisabled
  else if ¬ (0 < g ∧ s.active p = g) then .sessionInactive
  else if ¬ ValidHandle h s then .invalidHandle
  else .directWriteDisabled

/-! ## Total command implementations -/

/-- Update one entry of the two-dimensional resource owner table. -/
def updateOwner (owner : P → R → Nat) (p : P) (r : R) (v : Nat) : P → R → Nat :=
  Function.update owner p (Function.update (owner p) r v)

def execAttach (cfg : Config) (s : State P R S J Op Sigma) (p : P) :
    State P R S J Op Sigma × Reply :=
  if AttachGuard cfg s p then
    let g' := s.sessGen p + 1
    ({ s with
        active := Function.update s.active p g'
        sessGen := Function.update s.sessGen p g'
        lastCommit := none
        lastWriter := Function.update s.lastWriter p 0 }, .Ok (some g'))
  else (s, .Error (attachError cfg s p))

def execDetachSession (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    State P R S J Op Sigma × Reply :=
  if DetachSessionGuard s p g then
    ({ s with
        active := Function.update s.active p 0
        owner := Function.update s.owner p
          (fun r => if s.owner p r = g then 0 else s.owner p r)
        draining := Function.update s.draining p (insert g (s.draining p))
        lastCommit := none
        lastWriter := Function.update s.lastWriter p 0 }, .Ok none)
  else (s, .Error .sessionInactive)

def execFinishDrain (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    State P R S J Op Sigma × Reply :=
  if FinishDrainGuard s p g then
    ({ s with
        draining := Function.update s.draining p ((s.draining p).erase g)
        dead := Function.update s.dead p (insert g (s.dead p)) }, .Ok none)
  else (s, .Error .notDraining)

def execRegister (_cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (r : R) : State P R S J Op Sigma × Reply :=
  if RegisterGuard s p g r then
    ({ s with owner := updateOwner s.owner p r g }, .Ok none)
  else (s, .Error (registerError s p g r))

def execUnregister (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R) :
    State P R S J Op Sigma × Reply :=
  if UnregisterGuard s p g r then
    ({ s with owner := updateOwner s.owner p r 0 }, .Ok none)
  else (s, .Error (unregisterError s p g r))

def execBind (cfg : Config) (s : State P R S J Op Sigma) (slot : S) :
    State P R S J Op Sigma × Reply :=
  if BindGuard cfg s slot then
    ({ s with
        live := Function.update s.live slot true
        gen := Function.update s.gen slot (s.gen slot + 1)
        lastCommit := none
        handleLastWrite := none }, .Ok none)
  else (s, .Error (bindError cfg s slot))

def execDetachHandle (s : State P R S J Op Sigma) (slot : S) (g : Nat) :
    State P R S J Op Sigma × Reply :=
  if DetachHandleGuard s slot g then
    ({ s with
        live := Function.update s.live slot false
        lastCommit := none
        handleLastWrite := none }, .Ok none)
  else (s, .Error .staleHandle)

def execNewEpoch (cfg : Config) (s : State P R S J Op Sigma) :
    State P R S J Op Sigma × Reply :=
  if NewEpochGuard cfg s then
    ({ s with epoch := s.epoch + 1, lastCommit := none, handleLastWrite := none }, .Ok none)
  else (s, .Error .counterExhausted)

def execSubmit (cfg : Config) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) :
    State P R S J Op Sigma × Reply :=
  if SubmitGuard cfg s p g h j then
    let t' := s.jobTicket j + 1
    ({ s with
        jobTicket := Function.update s.jobTicket j t'
        jobState := Function.update s.jobState j pending
        jobOwnerGen := Function.update s.jobOwnerGen j g
        jobHandle := Function.update s.jobHandle j h
        jobPayload := Function.update s.jobPayload j none
        confirmedTicket := Function.update s.confirmedTicket j 0
        sealedPayload := Function.update s.sealedPayload j none }, .Ok (some t'))
  else (s, .Error (submitError cfg s p g h j))

def execComplete (s : State P R S J Op Sigma) (j : J) (ticket : Nat) (payload : Op) :
    State P R S J Op Sigma × Reply :=
  if CompleteGuard s j ticket then
    ({ s with
        jobState := Function.update s.jobState j done
        jobPayload := Function.update s.jobPayload j (some payload)
        confirmedTicket := Function.update s.confirmedTicket j ticket
        sealedPayload := Function.update s.sealedPayload j (some payload) }, .Ok none)
  else (s, .Error (completeError s j ticket))

def execReclaimDone (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) :
    State P R S J Op Sigma × Reply :=
  if ReclaimGuard s p g j then
    ({ s with
        jobState := Function.update s.jobState j idle
        jobOwnerGen := Function.update s.jobOwnerGen j 0
        jobPayload := Function.update s.jobPayload j none
        confirmedTicket := Function.update s.confirmedTicket j 0
        sealedPayload := Function.update s.sealedPayload j none }, .Ok none)
  else (s, .Error (reclaimError s p g j))

/-- `TryCommit(p,g,j)` extracts the captured handle and the accepted payload
from the job row.  No caller-provided operation or slot tuple exists. -/
def execTryCommit (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) :
    State P R S J Op Sigma × Reply :=
  if TryCommitGuard s p g j then
    match s.jobPayload j with
    | none => (s, .Error (tryCommitError cfg s p g j))
    | some op =>
        let h := s.jobHandle j
        ({ s with
            mem := commit op s.mem
            lastCommit := some (p, g, h)
            lastWriter := Function.update s.lastWriter p g
            handleLastWrite := some h
            jobState := Function.update s.jobState j idle
            jobOwnerGen := Function.update s.jobOwnerGen j 0
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none }, .Ok none)
  else (s, .Error (tryCommitError cfg s p g j))

/-- `TryWrite(p,g,h,op)`: direct synchronous write, enabled only by config and
gated by both the current positive session generation and a valid handle. -/
def execTryWrite (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (p : P) (g : Nat) (h : Handle S) (op : Op) :
    State P R S J Op Sigma × Reply :=
  if TryWriteGuard cfg s p g h then
    ({ s with
        mem := commit op s.mem
        lastCommit := some (p, g, h)
        lastWriter := Function.update s.lastWriter p g
        handleLastWrite := some h }, .Ok none)
  else (s, .Error (tryWriteError cfg s p g h))

/-! ## Commands, dispatcher, LTS and finite executions -/

/-- All public commands: the twelve callbacks commands plus `TryWrite`. -/
inductive Cmd (P R S J Op : Type*) where
  | attach (p : P)
  | detachSession (p : P) (g : Nat)
  | finishDrain (p : P) (g : Nat)
  | register (p : P) (g : Nat) (r : R)
  | unregister (p : P) (g : Nat) (r : R)
  | bind (slot : S)
  | detachHandle (slot : S) (g : Nat)
  | newEpoch
  | submit (p : P) (g : Nat) (h : Handle S) (j : J)
  | complete (j : J) (ticket : Nat) (payload : Op)
  | reclaimDone (p : P) (g : Nat) (j : J)
  | tryCommit (p : P) (g : Nat) (j : J)
  | tryWrite (p : P) (g : Nat) (h : Handle S) (op : Op)

/-- Total command dispatcher. -/
def exec (cfg : Config) (commit : Op → Sigma → Sigma) :
    Cmd P R S J Op → State P R S J Op Sigma → State P R S J Op Sigma × Reply
  | .attach p, s => execAttach cfg s p
  | .detachSession p g, s => execDetachSession s p g
  | .finishDrain p g, s => execFinishDrain s p g
  | .register p g r, s => execRegister cfg s p g r
  | .unregister p g r, s => execUnregister s p g r
  | .bind slot, s => execBind cfg s slot
  | .detachHandle slot g, s => execDetachHandle s slot g
  | .newEpoch, s => execNewEpoch cfg s
  | .submit p g h j, s => execSubmit cfg s p g h j
  | .complete j ticket payload, s => execComplete s j ticket payload
  | .reclaimDone p g j, s => execReclaimDone s p g j
  | .tryCommit p g j, s => execTryCommit cfg commit s p g j
  | .tryWrite p g h op, s => execTryWrite cfg commit s p g h op

/-- Post-state of a command. -/
def step (cfg : Config) (commit : Op → Sigma → Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : State P R S J Op Sigma :=
  (exec cfg commit c s).1

/-- Reply of a command. -/
def reply (cfg : Config) (commit : Op → Sigma → Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : Reply :=
  (exec cfg commit c s).2

/-- Fold a finite command list from a state. -/
def run (cfg : Config) (commit : Op → Sigma → Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) : State P R S J Op Sigma :=
  cmds.foldl (fun st c => step cfg commit st c) s

/-- The LTS of the total command dispatcher. -/
def lts (cfg : Config) (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State P R S J Op Sigma) (Cmd P R S J Op) :=
  { Tr := fun s c t => t = step cfg commit s c }

/-- Finite reachability through CSLib's multi-step transition relation. -/
def Reachable (cfg : Config) (commit : Op → Sigma → Sigma)
    (s0 t : State P R S J Op Sigma) : Prop :=
  ∃ cmds : List (Cmd P R S J Op), (lts cfg commit).MTr s0 cmds t

/-- Any finite command list gives a CSLib `MTr` path to its fold. -/
theorem mtr_run (cfg : Config) (commit : Op → Sigma → Sigma)
    (s : State P R S J Op Sigma) (cmds : List (Cmd P R S J Op)) :
    (lts cfg commit).MTr s cmds (run cfg commit s cmds) := by
  induction cmds generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons c cs ih =>
      exact Cslib.LTS.MTr.stepL (lts := lts cfg commit)
        (s2 := step cfg commit s c) rfl (ih (step cfg commit s c))

/-- End state of an `MTr` is the deterministic fold. -/
theorem mtr_eq_run (cfg : Config) (commit : Op → Sigma → Sigma)
    {s t : State P R S J Op Sigma} {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg commit).MTr s cmds t) : t = run cfg commit s cmds := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [run] using ih

/-- Finite reachability is exactly existence of a fold. -/
theorem reachable_iff_exists_run (cfg : Config) (commit : Op → Sigma → Sigma)
    {s0 t : State P R S J Op Sigma} :
    Reachable cfg commit s0 t ↔
      ∃ cmds : List (Cmd P R S J Op), t = run cfg commit s0 cmds := by
  constructor
  · rintro ⟨cmds, h⟩
    exact ⟨cmds, mtr_eq_run cfg commit h⟩
  · rintro ⟨cmds, rfl⟩
    exact ⟨cmds, mtr_run cfg commit s0 cmds⟩

end Unified
