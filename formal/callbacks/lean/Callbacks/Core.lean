import Cslib.Foundations.Semantics.LTS.Basic
import Composition.Core

/-!
# Callbacks: asynchronous completion events, task tickets and execution interface

Lean 4 + CSLib model of `formal/callbacks/SPEC.md` sections 2 and 3.

The model is parameterized by arbitrary plugin, resource, handle-slot and job-slot
identities (`P`, `R`, `S`, `J`, each with `DecidableEq` only), arbitrary operation
payloads `Op`, arbitrary domain memory `Sigma`, an arbitrary pure total
`commit : Op → Sigma → Sigma`, the `allowOverlap : Bool` policy and four explicit
`Nat` bounds (`maxSessGen`, `maxSlotGen`, `maxEpoch`, `maxTicket`).

Every public command is a total function `Cmd → State → State × Reply`.  `Reply`
is `Result (Option Nat)` with the following per-command success contract:
successful `Attach` returns `Ok (some newGen)` (the newly issued session
generation); successful `Submit` returns `Ok (some ticket)` (the newly issued
ticket); every other successful command returns `Ok none`.  `Error e` is a failed
command.  On every `Error` the returned state is *definitionally* the input state:
all fields, including the diagnostic ghosts, are unchanged.

Handles and job states are the very types `Composition.Handle` and
`Composition.JobState` of the real imported `Composition` project; this makes the
projection in `Callbacks.Refinement` the identity on those components.  There is
no C++ implementation, scheduler, thread or integer-wrap model here.
-/

namespace Callbacks

open Composition.JobState

/-- A handle is exactly `Composition.Handle`: slot, generation and round epoch. -/
abbrev Handle (S : Type*) := Composition.Handle S

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-- Public error constructors.  They distinguish invalid sessions, exhausted
counters, overlap/drain policy, busy resources, invalid handles, wrong job states,
stale tickets, missing payloads and owner mismatches. -/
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
  deriving DecidableEq, Repr

/-- Explicit result of a command. -/
inductive Result (α : Type) where
  | Ok (value : α)
  | Error (err : Error)
  deriving DecidableEq, Repr

/-- Command reply: `Ok (some g)` for a successful `Attach` returning the new session
generation `g`; `Ok (some t)` for a successful `Submit` returning ticket `t`;
`Ok none` for every other successful command; `Error e` for failure. -/
abbrev Reply := Result (Option Nat)

/-- Whether a result is an error. -/
def Result.isError {α : Type} : Result α → Bool
  | .Error _ => true
  | .Ok _ => false

/-- Configuration parameters of the execution interface.  Field order:
`allowOverlap`, `maxSessGen`, `maxSlotGen`, `maxEpoch`, `maxTicket`, `commit`. -/
structure Config (Op Sigma : Type*) where
  allowOverlap : Bool
  maxSessGen : Nat
  maxSlotGen : Nat
  maxEpoch : Nat
  maxTicket : Nat
  commit : Op → Sigma → Sigma

/-- The joint state: session/resource accounting, handle generations and epoch,
ticket/payload job table, domain memory, ghost `lastCommit` and two diagnostic
completion ghosts (`confirmedTicket`, `sealedPayload`).

The ghosts never occur in a guard.  The correct model clears the completion ghosts
when a job leaves `done`, and seals them on the accepted `pending → done` step. -/
structure State (P R S J Op Sigma : Type*) where
  active : P → Nat
  sessGen : P → Nat
  draining : P → Finset Nat
  dead : P → Finset Nat
  owner : P → R → Nat
  live : S → Bool
  gen : S → Nat
  epoch : Nat
  jobState : J → Composition.JobState
  jobOwner : J → Option (P × Nat × Handle S)
  jobTicket : J → Nat
  jobPayload : J → Option Op
  mem : Sigma
  lastCommit : Option (P × Nat × Handle S)
  confirmedTicket : J → Nat
  sealedPayload : J → Option Op

/-- Initial state: every table empty/zero/false, jobs idle, no owners, no payload,
no ghost commit, caller-provided memory. -/
def State.init (mem : Sigma) : State P R S J Op Sigma where
  active := fun _ => 0
  sessGen := fun _ => 0
  draining := fun _ => ∅
  dead := fun _ => ∅
  owner := fun _ _ => 0
  live := fun _ => false
  gen := fun _ => 0
  epoch := 0
  jobState := fun _ => idle
  jobOwner := fun _ => none
  jobTicket := fun _ => 0
  jobPayload := fun _ => none
  mem := mem
  lastCommit := none
  confirmedTicket := fun _ => 0
  sealedPayload := fun _ => none

/-! ## Predicates -/

/-- Session gate: the generation is positive and is the current active one. -/
abbrev SessionActive (s : State P R S J Op Sigma) (p : P) (g : Nat) : Prop :=
  0 < g ∧ s.active p = g

instance decidableSessionActive (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    Decidable (SessionActive s p g) := by
  unfold SessionActive
  infer_instance

/-- Handle validity: live slot, equal generation, positive generation, equal epoch. -/
abbrev ValidHandle (h : Handle S) (s : State P R S J Op Sigma) : Prop :=
  s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen ∧ s.epoch = h.epoch

instance decidableValidHandle (h : Handle S) (s : State P R S J Op Sigma) :
    Decidable (ValidHandle h s) := by
  unfold ValidHandle
  infer_instance

/-- The owner token match used by `ReclaimDone`: plugin and captured generation
must match; the captured handle itself is not inspected. -/
abbrev OwnerMatches (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Prop :=
  match s.jobOwner j with
  | none => False
  | some (p', g', _) => p' = p ∧ g' = g

instance decidableOwnerMatches (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) :
    Decidable (OwnerMatches s p g j) := by
  unfold OwnerMatches
  cases s.jobOwner j with
  | none => infer_instance
  | some x =>
      rcases x with ⟨p', g', h⟩
      infer_instance

/-! ## Guards (the exact success conditions of SPEC section 3) -/

abbrev AttachGuard (cfg : Config Op Sigma) (s : State P R S J Op Sigma) (p : P) : Prop :=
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

abbrev BindGuard (cfg : Config Op Sigma) (s : State P R S J Op Sigma) (slot : S) : Prop :=
  s.live slot = false ∧ s.gen slot < cfg.maxSlotGen

abbrev DetachHandleGuard (s : State P R S J Op Sigma) (slot : S) (g : Nat) : Prop :=
  s.live slot = true ∧ s.gen slot = g ∧ 0 < g

abbrev NewEpochGuard (cfg : Config Op Sigma) (s : State P R S J Op Sigma) : Prop :=
  s.epoch < cfg.maxEpoch

abbrev SubmitGuard (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) : Prop :=
  0 < g ∧ s.active p = g ∧ s.jobState j = idle ∧ ValidHandle h s ∧
    s.jobTicket j < cfg.maxTicket

abbrev CompleteGuard (s : State P R S J Op Sigma) (j : J) (ticket : Nat) : Prop :=
  s.jobState j = pending ∧ s.jobTicket j = ticket

abbrev ReclaimGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Prop :=
  0 < g ∧ s.jobState j = done ∧ OwnerMatches s p g j

/-- Exact `TryCommit` gate: current session, done job, captured owner `(p,g,h)`
matching `p,g`, captured handle still valid, and an accepted payload present.
The last conjunct is a `match` (not an existential over `Op`), so the guard is
decidable without assuming `DecidableEq Op` and the dispatcher stays computable. -/
abbrev TryCommitGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Prop :=
  0 < g ∧ s.active p = g ∧ s.jobState j = done ∧
    match s.jobOwner j, s.jobPayload j with
    | some (p', g', h), some _ => p' = p ∧ g' = g ∧ ValidHandle h s
    | _, _ => False

instance decidableTryCommitGuard (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) :
    Decidable (TryCommitGuard s p g j) := by
  unfold TryCommitGuard
  cases s.jobOwner j with
  | none =>
      cases s.jobPayload j <;> infer_instance
  | some x =>
      rcases x with ⟨p', g', h⟩
      cases s.jobPayload j <;> infer_instance

/-! ## Error classification (failure priority is an implementation choice allowed by SPEC) -/

def attachError (cfg : Config Op Sigma) (s : State P R S J Op Sigma) (p : P) : Error :=
  if s.active p ≠ 0 then .sessionActive
  else if ¬ s.sessGen p < cfg.maxSessGen then .counterExhausted
  else .mustDrain

def finishDrainError : Error := .notDraining

def registerError (s : State P R S J Op Sigma) (p : P) (g : Nat) (_r : R) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive else .resourceBusy

def unregisterError (s : State P R S J Op Sigma) (p : P) (g : Nat) (_r : R) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive else .ownerMismatch

def bindError (_cfg : Config Op Sigma) (s : State P R S J Op Sigma) (slot : S) : Error :=
  if s.live slot = true then .slotLive else .counterExhausted

def submitError (_cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive
  else if s.jobState j ≠ idle then .jobBusy
  else if ¬ ValidHandle h s then .invalidHandle
  else .counterExhausted

def completeError (s : State P R S J Op Sigma) (j : J) (_ticket : Nat) : Error :=
  if s.jobState j = pending then .staleTicket else .jobNotPending

def reclaimError (s : State P R S J Op Sigma) (_p : P) (g : Nat) (j : J) : Error :=
  if ¬ (0 < g) then .sessionInactive
  else if s.jobState j ≠ done then .jobNotDone
  else .ownerMismatch

def tryCommitError (s : State P R S J Op Sigma) (p : P) (g : Nat) (j : J) : Error :=
  if ¬ (0 < g ∧ s.active p = g) then .sessionInactive
  else if s.jobState j ≠ done then .jobNotDone
  else match s.jobOwner j with
    | none => .ownerMismatch
    | some (p', g', h) =>
        if ¬ (p' = p ∧ g' = g) then .ownerMismatch
        else if ¬ ValidHandle h s then .invalidHandle
        else .missingPayload

/-! ## Total command implementations -/

/-- Update one entry of the two-dimensional resource owner table. -/
def updateOwner (owner : P → R → Nat) (p : P) (r : R) (v : Nat) : P → R → Nat :=
  Function.update owner p (Function.update (owner p) r v)

def execAttach (cfg : Config Op Sigma) (s : State P R S J Op Sigma) (p : P) :
    State P R S J Op Sigma × Reply :=
  if AttachGuard cfg s p then
    let g' := s.sessGen p + 1
    ({ s with
        active := Function.update s.active p g'
        sessGen := Function.update s.sessGen p g'
        lastCommit := none }, .Ok (some g'))
  else (s, .Error (attachError cfg s p))

def execDetachSession (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    State P R S J Op Sigma × Reply :=
  if DetachSessionGuard s p g then
    ({ s with
        active := Function.update s.active p 0
        owner := Function.update s.owner p
          (fun r => if s.owner p r = g then 0 else s.owner p r)
        draining := Function.update s.draining p (insert g (s.draining p))
        lastCommit := none }, .Ok none)
  else (s, .Error .sessionInactive)

def execFinishDrain (s : State P R S J Op Sigma) (p : P) (g : Nat) :
    State P R S J Op Sigma × Reply :=
  if FinishDrainGuard s p g then
    ({ s with
        draining := Function.update s.draining p ((s.draining p).erase g)
        dead := Function.update s.dead p (insert g (s.dead p)) }, .Ok none)
  else (s, .Error .notDraining)

def execRegister (_cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (r : R) : State P R S J Op Sigma × Reply :=
  if RegisterGuard s p g r then
    ({ s with owner := updateOwner s.owner p r g }, .Ok none)
  else (s, .Error (registerError s p g r))

def execUnregister (s : State P R S J Op Sigma) (p : P) (g : Nat) (r : R) :
    State P R S J Op Sigma × Reply :=
  if UnregisterGuard s p g r then
    ({ s with owner := updateOwner s.owner p r 0 }, .Ok none)
  else (s, .Error (unregisterError s p g r))

def execBind (cfg : Config Op Sigma) (s : State P R S J Op Sigma) (slot : S) :
    State P R S J Op Sigma × Reply :=
  if BindGuard cfg s slot then
    ({ s with
        live := Function.update s.live slot true
        gen := Function.update s.gen slot (s.gen slot + 1)
        lastCommit := none }, .Ok none)
  else (s, .Error (bindError cfg s slot))

def execDetachHandle (s : State P R S J Op Sigma) (slot : S) (g : Nat) :
    State P R S J Op Sigma × Reply :=
  if DetachHandleGuard s slot g then
    ({ s with live := Function.update s.live slot false, lastCommit := none }, .Ok none)
  else (s, .Error .staleHandle)

def execNewEpoch (cfg : Config Op Sigma) (s : State P R S J Op Sigma) :
    State P R S J Op Sigma × Reply :=
  if NewEpochGuard cfg s then
    ({ s with epoch := s.epoch + 1, lastCommit := none }, .Ok none)
  else (s, .Error .counterExhausted)

def execSubmit (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (h : Handle S) (j : J) :
    State P R S J Op Sigma × Reply :=
  if SubmitGuard cfg s p g h j then
    let t' := s.jobTicket j + 1
    ({ s with
        jobTicket := Function.update s.jobTicket j t'
        jobState := Function.update s.jobState j pending
        jobOwner := Function.update s.jobOwner j (some (p, g, h))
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
        jobOwner := Function.update s.jobOwner j none
        jobPayload := Function.update s.jobPayload j none
        confirmedTicket := Function.update s.confirmedTicket j 0
        sealedPayload := Function.update s.sealedPayload j none }, .Ok none)
  else (s, .Error (reclaimError s p g j))

/-- `TryCommit(p,g,j)` has no operation parameter.  It extracts the captured handle
`h` and the accepted payload `op` from the job table by pattern matching; the
committed memory is `cfg.commit op s.mem` and `lastCommit` is `some (p,g,h)`. -/
def execTryCommit (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (p : P) (g : Nat) (j : J) : State P R S J Op Sigma × Reply :=
  if TryCommitGuard s p g j then
    match s.jobOwner j with
    | none => (s, .Error (tryCommitError s p g j))
    | some (_, _, h) =>
        match s.jobPayload j with
        | none => (s, .Error (tryCommitError s p g j))
        | some op =>
            ({ s with
                mem := cfg.commit op s.mem
                lastCommit := some (p, g, h)
                jobState := Function.update s.jobState j idle
                jobOwner := Function.update s.jobOwner j none
                jobPayload := Function.update s.jobPayload j none
                confirmedTicket := Function.update s.confirmedTicket j 0
                sealedPayload := Function.update s.sealedPayload j none }, .Ok none)
  else (s, .Error (tryCommitError s p g j))

/-! ## Commands, dispatcher, LTS and finite executions -/

/-- All public commands, carrying all parameters (invalid values fail their guard). -/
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

/-- Total command dispatcher: `exec cfg c s` returns the new state and the reply. -/
def exec (cfg : Config Op Sigma) : Cmd P R S J Op → State P R S J Op Sigma →
    State P R S J Op Sigma × Reply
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
  | .tryCommit p g j, s => execTryCommit cfg s p g j

/-- Post-state of a command. -/
def step (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : State P R S J Op Sigma :=
  (exec cfg c s).1

/-- Reply of a command. -/
def reply (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (c : Cmd P R S J Op) : Reply :=
  (exec cfg c s).2

/-- Fold a finite command list from a state. -/
def run (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) : State P R S J Op Sigma :=
  cmds.foldl (fun st c => step cfg st c) s

/-- The LTS of the total command dispatcher. -/
def lts (cfg : Config Op Sigma) :
    Cslib.LTS (State P R S J Op Sigma) (Cmd P R S J Op) :=
  { Tr := fun s c t => t = step cfg s c }

/-- Finite reachability through CSLib's multi-step transition relation. -/
def Reachable (cfg : Config Op Sigma) (s0 t : State P R S J Op Sigma) : Prop :=
  ∃ cmds : List (Cmd P R S J Op), (lts cfg).MTr s0 cmds t

/-- Any finite command list gives a CSLib `MTr` path to its fold. -/
theorem mtr_run (cfg : Config Op Sigma) (s : State P R S J Op Sigma)
    (cmds : List (Cmd P R S J Op)) :
    (lts cfg).MTr s cmds (run cfg s cmds) := by
  induction cmds generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons c cs ih =>
      exact Cslib.LTS.MTr.stepL (lts := lts cfg)
        (s2 := step cfg s c) rfl (ih (step cfg s c))

/-- End state of an `MTr` is the deterministic fold. -/
theorem mtr_eq_run (cfg : Config Op Sigma)
    {s t : State P R S J Op Sigma} {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg).MTr s cmds t) : t = run cfg s cmds := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [run] using ih

/-- Finite reachability is exactly existence of a fold. -/
theorem reachable_iff_exists_run (cfg : Config Op Sigma)
    {s0 t : State P R S J Op Sigma} :
    Reachable cfg s0 t ↔ ∃ cmds : List (Cmd P R S J Op), t = run cfg s0 cmds := by
  constructor
  · rintro ⟨cmds, h⟩
    exact ⟨cmds, mtr_eq_run cfg h⟩
  · rintro ⟨cmds, rfl⟩
    exact ⟨cmds, mtr_run cfg s0 cmds⟩

end Callbacks
