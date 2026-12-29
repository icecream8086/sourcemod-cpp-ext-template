import Cslib.Foundations.Semantics.LTS.Basic

/-!
# Validate→Apply equivalence bridge: abstract protocol hot path

This module is an independent Lean 4 + CSLib model of the two
hot protocol transitions (`try_write`, `try_commit`) of the existing
`BasicProtocolKernel` and the `Validate → Apply` replacement in
`InPlaceProtocolKernel`.

It is an abstract transition system, **not** a C++ refinement.  In particular
the state is parameterized by arbitrary identifiers, operation and memory
types; machine integer widths, allocation, exceptions, threads and cold
control commands are outside the model.
-/

namespace ApplyBridge

variable {P S J Op Mem : Type*} [DecidableEq P] [DecidableEq J]

/-! ## Error vocabulary and mapping -/

/-- The existing cold `template_ext::ErrorKind` vocabulary (relevant subset:
all nine enumerators are listed so gate mappings can be audited). -/
inductive ErrorKind where
  | other
  | invalidArgument
  | notFound
  | conflict
  | permission
  | timeout
  | cancelled
  | io
  | internal
  deriving DecidableEq, Repr

/-- `ProtocolStatus` from design section 4.3 (complete enumerator list). -/
inductive ProtocolStatus where
  | Ok
  | UnknownPlugin
  | UnknownResource
  | UnknownEntitySlot
  | UnknownJob
  | SessionAlreadyActive
  | SessionGenerationExhausted
  | SessionMustDrain
  | SessionInactive
  | ResourceBusy
  | ResourceOwnerMismatch
  | JobOwnerMismatch
  | NotDraining
  | SlotLive
  | StaleHandle
  | JobBusy
  | InvalidHandle
  | JobNotPending
  | StaleTicket
  | JobNotDone
  | MissingPayload
  | DirectWriteDisabled
  | EntityGenerationExhausted
  | EpochExhausted
  | JobTicketExhausted
  | DomainRejected
  | DomainCommitThrew
  | AllocationFailed
  | InvariantViolation
  deriving DecidableEq, Repr

/-- Compact 2-byte outcome shape: `domain` is meaningful only when
`status = DomainRejected`.  The model stores abstract `Nat` codes. -/
structure ProtocolOutcome where
  status : ProtocolStatus
  domain : Nat
  deriving DecidableEq, Repr

/-- Abstract old-path error.  Gate errors retain their protocol status; a
domain rejection abstracts old `commit = none` (throw/reject; old cold path
captures it as `Internal`). -/
inductive LegacyError where
  | gate (status : ProtocolStatus)
  | domainRejected
  deriving DecidableEq, Repr

/-- Status of a legacy error when lifted to the new hot-path enum. -/
def gateStatus : LegacyError → ProtocolStatus
  | .gate st => st
  | .domainRejected => .DomainRejected

/-- The eight statuses that can be produced by the two modelled hot gates. -/
def isHotGateStatus : ProtocolStatus → Bool
  | .UnknownPlugin | .UnknownJob | .DirectWriteDisabled
  | .SessionInactive | .InvalidHandle | .JobNotDone
  | .JobOwnerMismatch | .MissingPayload => true
  | _ => false

/-- Old `try_write`/`try_commit` gate errors mapped from the C++ table in
`include/template_ext/protocol.h` (the `Fail(...)` branches of both hot
functions).  Unmodelled statuses return `none`. -/
def oldGateErrorKind : ProtocolStatus → Option ErrorKind
  | .UnknownPlugin | .UnknownJob => some .invalidArgument
  | .DirectWriteDisabled => some .permission
  | .SessionInactive | .InvalidHandle | .JobNotDone => some .conflict
  | .JobOwnerMismatch => some .permission
  | .MissingPayload => some .notFound
  | _ => none

/-- New hot-path gate status → cold `ErrorKind` table from design section 4.3.
The domain rejection branch is intentionally *not* collapsed here: its cold
kind comes from the domain formatter (`Domain.format`). -/
def protocolStatusErrorKind : ProtocolStatus → Option ErrorKind
  | .UnknownPlugin | .UnknownJob => some .invalidArgument
  | .DirectWriteDisabled => some .permission
  | .SessionInactive | .InvalidHandle | .JobNotDone => some .conflict
  | .JobOwnerMismatch => some .permission
  | .MissingPayload => some .notFound
  | _ => none

/-- Abstract old cold mapping.  `domainRejected` is the old captured domain
failure (`ErrorKind::Internal`); see `Domain.format` for the new cold kind. -/
def LegacyError.toErrorKind : LegacyError → Option ErrorKind
  | .gate st => oldGateErrorKind st
  | .domainRejected => some .internal

/-- Coarse error category used for cross-path comparison.  Both abstract old
domain rejection and new `DomainRejected` fall into `domainRejected`, while
gate categories keep their exact identity. -/
inductive ErrorClass where
  | ok
  | unknownPlugin
  | unknownJob
  | directWriteDisabled
  | sessionInactive
  | invalidHandle
  | jobNotDone
  | jobOwnerMismatch
  | missingPayload
  | domainRejected
  | other
  deriving DecidableEq, Repr

def statusClass : ProtocolStatus → ErrorClass
  | .Ok => .ok
  | .UnknownPlugin => .unknownPlugin
  | .UnknownJob => .unknownJob
  | .DirectWriteDisabled => .directWriteDisabled
  | .SessionInactive => .sessionInactive
  | .InvalidHandle => .invalidHandle
  | .JobNotDone => .jobNotDone
  | .JobOwnerMismatch => .jobOwnerMismatch
  | .MissingPayload => .missingPayload
  | .DomainRejected | .DomainCommitThrew => .domainRejected
  | _ => .other

def outcomeClass (out : ProtocolOutcome) : ErrorClass :=
  statusClass out.status

def legacyErrorClass : LegacyError → ErrorClass
  | .gate st => statusClass st
  | .domainRejected => .domainRejected

/-! ## Handles, jobs, state and memory -/

structure Handle (S : Type*) where
  slot : S
  gen : Nat
  epoch : Nat
  deriving DecidableEq, Repr

inductive JobState where
  | idle
  | pending
  | done
  deriving DecidableEq, Repr

structure CommitRecord (P S : Type*) where
  plugin : P
  generation : Nat
  handle : Handle S
  deriving DecidableEq, Repr

/-- Abstract protocol hot state.  `knownP/knownS/knownJ` are the closed-world
layout tables, `enableDirectWrite` is the immutable switch, and the remaining
fields mirror the existing protocol rows and ghosts.

`jobHandle` is `Option` so a successful commit can model `owner_handle.reset()`;
`jobTicket` is retained by commit.  `mem` is the arbitrary domain memory.
Cold commands (`attach`, `bind`, `submit`, `complete`, ...) are not modelled;
a caller supplies a well-formed hot pre-state (see SPEC section 2). -/
structure State (P S J Op Mem : Type*) where
  enableDirectWrite : Bool
  knownP : P → Bool
  knownS : S → Bool
  knownJ : J → Bool
  active : P → Nat
  sessGen : P → Nat
  live : S → Bool
  gen : S → Nat
  epoch : Nat
  jobPlugin : J → P
  jobState : J → JobState
  jobOwnerGen : J → Nat
  jobHandle : J → Option (Handle S)
  jobTicket : J → Nat
  jobPayload : J → Option Op
  confirmed : J → Nat
  mem : Mem
  lastWriter : P → Nat
  handleLastWrite : Option (Handle S)
  lastCommit : Option (CommitRecord P S)

/-- Initial empty protocol state.  The hot pre-state in examples is obtained by
supplying the post-cold-setup fields; no cold transition is claimed here. -/
def State.init (enableDirectWrite : Bool) (knownP : P → Bool)
    (knownS : S → Bool) (knownJ : J → Bool) (jobPlugin : J → P) (mem : Mem) :
    State P S J Op Mem where
  enableDirectWrite := enableDirectWrite
  knownP := knownP
  knownS := knownS
  knownJ := knownJ
  active := fun _ => 0
  sessGen := fun _ => 0
  live := fun _ => false
  gen := fun _ => 0
  epoch := 0
  jobPlugin := jobPlugin
  jobState := fun _ => .idle
  jobOwnerGen := fun _ => 0
  jobHandle := fun _ => none
  jobTicket := fun _ => 0
  jobPayload := fun _ => none
  confirmed := fun _ => 0
  mem := mem
  lastWriter := fun _ => 0
  handleLastWrite := none
  lastCommit := none

/-- Exact `valid_handle` predicate from `protocol.h` (unknown slots never
validate, `h.gen > 0`, live, generation and epoch match). -/
def validHandleB (s : State P S J Op Mem) (h : Handle S) : Bool :=
  s.knownS h.slot && s.live h.slot && (s.gen h.slot == h.gen) &&
    decide (0 < h.gen) && (s.epoch == h.epoch)

/-! ## Hot commands and the shared protocol gate -/

inductive HotCmd (P S J Op : Type*) where
  | write (p : P) (g : Nat) (h : Handle S) (op : Op)
  | commit (p : P) (g : Nat) (j : J)

inductive GateResult (Op : Type*) where
  | pass (op : Op)
  | reject (err : LegacyError)
  deriving DecidableEq, Repr

/-- Protocol-only gate, in the exact branch order of the existing
`BasicProtocolKernel::try_write` and `try_commit`:
unknown plugin → (write: direct-write switch → session) / (commit: unknown job →
session → job done → job owner → captured handle → payload). -/
def gate (s : State P S J Op Mem) : HotCmd P S J Op → GateResult Op
  | .write p g h op =>
      if s.knownP p = false then .reject (.gate .UnknownPlugin)
      else if s.enableDirectWrite = false then .reject (.gate .DirectWriteDisabled)
      else if g = 0 ∨ s.active p ≠ g then .reject (.gate .SessionInactive)
      else if !validHandleB s h then .reject (.gate .InvalidHandle)
      else .pass op
  | .commit p g j =>
      if s.knownP p = false then .reject (.gate .UnknownPlugin)
      else if s.knownJ j = false then .reject (.gate .UnknownJob)
      else if g = 0 ∨ s.active p ≠ g then .reject (.gate .SessionInactive)
      else if s.jobState j ≠ .done then .reject (.gate .JobNotDone)
      else if s.jobPlugin j ≠ p ∨ s.jobOwnerGen j ≠ g then
        .reject (.gate .JobOwnerMismatch)
      else match s.jobHandle j with
        | none => .reject (.gate .InvalidHandle)
        | some h =>
            if !validHandleB s h then .reject (.gate .InvalidHandle)
            else match s.jobPayload j with
              | none => .reject (.gate .MissingPayload)
              | some op => .pass op

/-! ## Domain policy, validation token and transitions -/

/-- Domain policy from design section 4.3.  `validate` is read-only and returns
0 on pass; `apply` is total and must not fail; `format` is only used at the cold
boundary for `DomainRejected`. -/
structure Domain (Op Mem : Type*) where
  validate : Op → Mem → Nat
  apply : Op → Mem → Mem
  format : Nat → ErrorKind

/-- Explicit **domain-assumption/obligation**, not a theorem about C++:
old `commit` returns `none` exactly when `validate` is non-zero, and `apply`
equals every successful `commit` result. -/
structure DomainSpec (D : Domain Op Mem) (commit : Op → Mem → Option Mem) : Prop where
  validate_zero_iff :
    ∀ (op : Op) (m : Mem), D.validate op m = 0 ↔ ∃ m', commit op m = some m'
  apply_eq_of_commit :
    ∀ (op : Op) (m m' : Mem), commit op m = some m' → D.apply op m = m'

def ValidatePass (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) : Prop :=
  ∃ op, gate s cmd = .pass op ∧ D.validate op s.mem = 0

/-- Proof-carrying validation result.  Holding an `Accepted` implies both the
protocol gate and the domain validation passed; `applyMem` consumes it. -/
structure Accepted (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) where
  op : Op
  gate_pass : gate s cmd = .pass op
  validate_zero : D.validate op s.mem = 0

inductive ValidationResult (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) where
  | accepted (a : Accepted D s cmd)
  | rejected (out : ProtocolOutcome)

/-- Step 1 of `Validate → Apply`: protocol gate, then domain validation.
Malformed gates never call `Domain.validate`; a domain rejection carries its
own non-zero code and `DomainRejected`. -/
def validate (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) : ValidationResult D s cmd :=
  match h : gate s cmd with
  | .reject e => .rejected { status := gateStatus e, domain := 0 }
  | .pass op =>
      if hv : D.validate op s.mem = 0 then
        .accepted ⟨op, h, hv⟩
      else
        .rejected { status := .DomainRejected, domain := D.validate op s.mem }

def ValidationResult.outcome {P S J Op Mem : Type*} [DecidableEq P] [DecidableEq J]
    {D : Domain Op Mem}
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} :
    ValidationResult D s cmd → ProtocolOutcome
  | .accepted _ => { status := .Ok, domain := 0 }
  | .rejected out => out

/-- Step 3: apply the validated domain operation to `mem` only.  No protocol
field or ghost is written here. -/
def applyMem (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) (a : Accepted D s cmd) : State P S J Op Mem :=
  { s with mem := D.apply a.op s.mem }

/-- Step 4: protocol side effects (ghosts, `lastWriter`, `handleLastWrite`,
and job reset on commit).  It does not touch `mem`; for a commit the captured
handle is the submitted row's `jobHandle`, already checked by the gate. -/
def recordSideEffects (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (_op : Op) : State P S J Op Mem :=
  match cmd with
  | .write p g h _ =>
      { s with
          lastCommit := some ⟨p, g, h⟩
          lastWriter := Function.update s.lastWriter p g
          handleLastWrite := some h }
  | .commit p g j =>
      let captured := s.jobHandle j
      { s with
          lastCommit := captured.map (fun h => ⟨p, g, h⟩)
          lastWriter := Function.update s.lastWriter p g
          handleLastWrite := captured
          jobState := Function.update s.jobState j .idle
          jobOwnerGen := Function.update s.jobOwnerGen j 0
          jobHandle := Function.update s.jobHandle j none
          jobPayload := Function.update s.jobPayload j none
          confirmed := Function.update s.confirmed j 0 }

inductive ReplyNew where
  | ok
  | error (out : ProtocolOutcome)
  deriving DecidableEq, Repr

inductive ReplyOld where
  | ok
  | error (err : LegacyError)
  deriving DecidableEq, Repr

/-- New transition: validation failure returns the original state exactly;
otherwise `applyMem` then `recordSideEffects` run with an `Accepted` token. -/
def stepNew (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) : State P S J Op Mem × ReplyNew :=
  match validate D s cmd with
  | .rejected out => (s, .error out)
  | .accepted a =>
      let s1 := applyMem D s cmd a
      let s2 := recordSideEffects s1 cmd a.op
      (s2, .ok)

/-- Old copy-commit transition: shared gate, then `commit op mem`.  `none`
models the old caught/rejected domain commit and is an error with zero state
change; `some m` feeds the same side-effect writer. -/
def stepOld (commit : Op → Mem → Option Mem) (s : State P S J Op Mem)
    (cmd : HotCmd P S J Op) : State P S J Op Mem × ReplyOld :=
  match gate s cmd with
  | .reject e => (s, .error e)
  | .pass op =>
      match commit op s.mem with
      | none => (s, .error .domainRejected)
      | some m =>
          let s1 := { s with mem := m }
          let s2 := recordSideEffects s1 cmd op
          (s2, .ok)

/-- New cold-boundary `ProtocolStatus` → `ErrorKind` mapping.  `DomainRejected`
uses the domain formatter; `DomainCommitThrew` only occurs on the old path and
maps to `Internal`. -/
def coldErrorKind (D : Domain Op Mem) (out : ProtocolOutcome) : Option ErrorKind :=
  match out.status with
  | .Ok => none
  | .DomainRejected => some (D.format out.domain)
  | .DomainCommitThrew => some .internal
  | st => protocolStatusErrorKind st

/-! ## Finite execution (CSLib `LTS`/`MTr`) -/

def ltsNew (D : Domain Op Mem) :
    Cslib.LTS (State P S J Op Mem) (HotCmd P S J Op) :=
  { Tr := fun s cmd t => t = (stepNew D s cmd).1 }

def runNew (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmds : List (HotCmd P S J Op)) : State P S J Op Mem :=
  cmds.foldl (fun st c => (stepNew D st c).1) s

def ReachableNew (D : Domain Op Mem) (s t : State P S J Op Mem) : Prop :=
  ∃ cmds, (ltsNew D).MTr s cmds t

theorem mtr_run_new (D : Domain Op Mem) (s : State P S J Op Mem)
    (cmds : List (HotCmd P S J Op)) :
    (ltsNew D).MTr s cmds (runNew D s cmds) := by
  induction cmds generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons c cs ih =>
      exact Cslib.LTS.MTr.stepL (lts := ltsNew D)
        (s2 := (stepNew D s c).1) rfl (ih (stepNew D s c).1)

theorem mtr_eq_run_new (D : Domain Op Mem) {s t : State P S J Op Mem}
    {cmds : List (HotCmd P S J Op)}
    (h : (ltsNew D).MTr s cmds t) : t = runNew D s cmds := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [runNew] using ih

theorem reachable_iff_exists_run_new (D : Domain Op Mem)
    {s t : State P S J Op Mem} :
    ReachableNew D s t ↔ ∃ cmds, t = runNew D s cmds := by
  constructor
  · rintro ⟨cmds, h⟩
    exact ⟨cmds, mtr_eq_run_new D h⟩
  · rintro ⟨cmds, rfl⟩
    exact ⟨cmds, mtr_run_new D s cmds⟩

end ApplyBridge
