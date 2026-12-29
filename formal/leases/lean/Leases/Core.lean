import Cslib.Foundations.Semantics.LTS.Basic

/-!
# Lease / entry-level ingress and binding model

This module is an independent Lean 4 + CSLib abstract transition system for the
lease layer:

* `IngressInstallLease` / `Install` / `Uninstall` / `Release`;
* `IngressSubscription` / `Subscribe` / `UnsubscribeEntry` / raw aggregate
  `Unsubscribe` / `Release`;
* `EngineEventLease` / `WatchEvents` / `UnwatchEvents` / `Release`;
* runtime / binding teardown, re-creation and late-lease behaviour.

It is **not** a C++ refinement.  It models only observable registrations, lease
ownership state, monotone per-instance identifiers and owner-generation
isolation.  Memory, `weak_ptr`, reference counts, real destructor order,
threads, locks, reentrancy, ABI, machine integer overflow and callbacks are
outside the model.
-/

namespace Leases

/-- The model keeps three explicit lease slots per lease family.  A slot is an
abstract caller-owned variable, not a C++ container. -/
inductive Slot where
  | a
  | b
  | c
  deriving DecidableEq, Repr

/-- Observable replies/returns.  `okToken` is used by install `Release`,
`okEntry` by `Subscribe`, `okWatch` by `WatchEvents`.  The string/error payload
of the C++ `Result` is intentionally not modelled. -/
inductive Reply where
  | ok
  | okToken (token : Nat)
  | okEntry (entryId : Nat)
  | okWatch (watchId : Nat)
  | notFound
  | conflict
  | invalidArgument
  | unavailable
  deriving DecidableEq, Repr

/-- One active (or, after raw teardown, no) install record.  `active` is always
`true` while the record exists in this model; quarantine/inactive records are
not modelled. -/
structure Install where
  token : Nat
  caps : List Nat
  active : Bool
  deriving DecidableEq, Repr

/-- One subscription entry.  `entryId` is unique within a runtime generation,
`token` is the owning install token, `handler`/`cap` are opaque identifiers.
Sibling entries may share both `handler` and `cap`. -/
structure Entry where
  entryId : Nat
  token : Nat
  cap : Nat
  handler : Nat
  deriving DecidableEq, Repr

/-- Ingress runtime observable state.  `lastToken`/`lastEntry` are the last
allocated numbers in the current runtime generation; `Install`/`Subscribe`
allocate `+1`, so numbers are never reused inside one generation. -/
structure RuntimeState where
  alive : Bool
  gen : Nat
  installed : Option Install
  entries : List Entry
  lastToken : Nat
  lastEntry : Nat
  deriving DecidableEq, Repr

/-- One active binding watch. -/
structure Watch where
  watchId : Nat
  callback : Nat
  deriving DecidableEq, Repr

/-- Binding observable state.  `lastWatch` is per binding generation. -/
structure BindingState where
  alive : Bool
  gen : Nat
  current : Option Watch
  lastWatch : Nat
  deriving DecidableEq, Repr

/-- `IngressInstallLease` abstraction: ownership is local (`armed`), the lease
remembers its raw token and the runtime generation at issuance. -/
structure InstallLease where
  armed : Bool := false
  token : Nat := 0
  ownerGen : Nat := 0
  deriving DecidableEq, Repr

/-- `IngressSubscription` abstraction: one armed lease owns exactly one entry. -/
structure SubscriptionLease where
  armed : Bool := false
  token : Nat := 0
  entryId : Nat := 0
  ownerGen : Nat := 0
  deriving DecidableEq, Repr

/-- `EngineEventLease` abstraction: one armed lease owns one watch id. -/
structure WatchLease where
  armed : Bool := false
  watchId : Nat := 0
  ownerGen : Nat := 0
  deriving DecidableEq, Repr

/-- Complete abstract state: ingress runtime, binding, and three lease slots for
each lease family.  Lease slots are caller-side objects; the runtime/binding
does not store them. -/
structure State where
  rt : RuntimeState
  bd : BindingState
  installLeases : Slot → InstallLease
  subLeases : Slot → SubscriptionLease
  watchLeases : Slot → WatchLease

/-- Initial model state: one live runtime and one live binding, generation 1,
no install/entries/watch/lease. -/
def init : State where
  rt :=
    { alive := true
      gen := 1
      installed := none
      entries := []
      lastToken := 0
      lastEntry := 0 }
  bd :=
    { alive := true
      gen := 1
      current := none
      lastWatch := 0 }
  installLeases := fun _ => {}
  subLeases := fun _ => {}
  watchLeases := fun _ => {}

/-! ## List surgery -/

/-- Remove entries whose `(entryId, token)` matches exactly.  Because entry ids
are unique, a successful call removes at most one entry. -/
def removeEntry (l : List Entry) (tok eid : Nat) : List Entry :=
  l.filter (fun e => !(e.entryId == eid && e.token == tok))

/-- Aggregate raw `Unsubscribe(token, handler)`: remove all matching entries
under the current token. -/
def removeHandler (l : List Entry) (tok handler : Nat) : List Entry :=
  l.filter (fun e => !(e.handler == handler && e.token == tok))

/-! ## Raw runtime operations (no lease involvement) -/

/-- Raw `Uninstall(token)`: only the current active install with exactly that
token is removed; the whole entry table belongs to it and is cleared. -/
def rawUninstall (tok : Nat) (s : State) : State × Reply :=
  if s.rt.alive then
    match s.rt.installed with
    | some inst =>
        if inst.active && inst.token == tok then
          ({ s with rt := { s.rt with installed := none, entries := [] } }, .ok)
        else (s, .notFound)
    | none => (s, .notFound)
  else (s, .notFound)

/-- Raw `UnsubscribeEntry(token, entryId)`: removes exactly the single matching
entry under the token currently installed; otherwise `notFound` and no state
change. -/
def rawUnsubscribeEntry (tok eid : Nat) (s : State) : State × Reply :=
  if s.rt.alive then
    match s.rt.installed with
    | some inst =>
        if inst.active && inst.token == tok then
          if s.rt.entries.any (fun e => e.entryId == eid && e.token == tok) then
            ({ s with rt := { s.rt with entries := removeEntry s.rt.entries tok eid } }, .ok)
          else (s, .notFound)
        else (s, .notFound)
    | none => (s, .notFound)
  else (s, .notFound)

/-- Raw aggregate `Unsubscribe(token, handler)`: removes every matching handler
entry under the current token, leaving other handlers and other tokens alone. -/
def rawUnsubscribeAgg (tok handler : Nat) (s : State) : State × Reply :=
  if s.rt.alive then
    match s.rt.installed with
    | some inst =>
        if inst.active && inst.token == tok then
          if s.rt.entries.any (fun e => e.handler == handler && e.token == tok) then
            ({ s with rt := { s.rt with entries := removeHandler s.rt.entries tok handler } }, .ok)
          else (s, .notFound)
        else (s, .notFound)
    | none => (s, .notFound)
  else (s, .notFound)

/-- Raw `UnwatchEvents()`: idempotent, unconditional removal of the current
watch; no lease is disarmed. -/
def rawUnwatch (s : State) : State × Reply :=
  if s.bd.alive then
    match s.bd.current with
    | some _ => ({ s with bd := { s.bd with current := none } }, .ok)
    | none => (s, .ok)
  else (s, .ok)

/-! ## Install lease operations -/

/-- `Install(caps)` into caller slot `slot`.  A model slot must be empty to
receive the returned value; this is a modelling precondition, not a C++
`Install` error branch. -/
def installState (slot : Slot) (caps : List Nat) (s : State) : State × Reply :=
  if s.rt.alive then
    if caps.isEmpty then (s, .invalidArgument)
    else
      match s.rt.installed with
      | some _ => (s, .conflict)
      | none =>
          if (s.installLeases slot).armed then (s, .invalidArgument)
          else
            let tok := s.rt.lastToken + 1
            let inst : Install := { token := tok, caps := caps, active := true }
            ({ s with
                rt := { s.rt with installed := some inst, entries := [], lastToken := tok }
                installLeases :=
                  Function.update s.installLeases slot
                    { armed := true, token := tok, ownerGen := s.rt.gen } },
              .okToken tok)
  else (s, .unavailable)

/-- `IngressInstallLease::Unbind()` / destructor (in this model destructor
equals unbind because `Conflict`/exception/reentrancy branches are not modelled).
A stale owner generation or dead runtime only disarms the lease. -/
def installUnbindState (slot : Slot) (s : State) : State × Reply :=
  let l := s.installLeases slot
  if !l.armed then (s, .ok)
  else if s.rt.alive && l.ownerGen == s.rt.gen then
    let (s1, _) := rawUninstall l.token s
    ({ s1 with
        installLeases := Function.update s1.installLeases slot {} }, .ok)
  else
    ({ s with
        installLeases := Function.update s.installLeases slot {} }, .ok)

def installDestroyState (slot : Slot) (s : State) : State × Reply :=
  installUnbindState slot s

/-- `IngressInstallLease::Release()`: disarm and return the token if armed,
without uninstalling.  A disarmed lease returns `.ok` (no token). -/
def installReleaseState (slot : Slot) (s : State) : State × Reply :=
  let l := s.installLeases slot
  if l.armed then
    ({ s with installLeases := Function.update s.installLeases slot {} }, .okToken l.token)
  else (s, .ok)

/-- Move construction/assignment for an install lease.  Source becomes empty;
destination first unbinds its old value (as C++ move assignment does), then
receives the source ownership.  Self-move is a no-op. -/
def moveInstallState (src dst : Slot) (s : State) : State × Reply :=
  if src = dst then (s, .ok)
  else
    let (s1, _) := installUnbindState dst s
    let moved := s.installLeases src
    let s2 :=
      { s1 with
          installLeases :=
            Function.update (Function.update s1.installLeases src {}) dst moved }
    (s2, .ok)

/-! ## Subscription lease operations -/

/-- `Subscribe(token, cap, handler)` into caller slot `slot`; requires the
current active install token and a capability installed for it.  Allocates a
fresh entry id and returns an armed subscription lease. -/
def subscribeState (slot : Slot) (tok cap handler : Nat) (s : State) : State × Reply :=
  if s.rt.alive then
    match s.rt.installed with
    | some inst =>
        if inst.active && inst.token == tok && cap ∈ inst.caps then
          if (s.subLeases slot).armed then (s, .invalidArgument)
          else
            let eid := s.rt.lastEntry + 1
            let e : Entry :=
              { entryId := eid, token := tok, cap := cap, handler := handler }
            ({ s with
                rt := { s.rt with entries := s.rt.entries ++ [e], lastEntry := eid }
                subLeases :=
                  Function.update s.subLeases slot
                    { armed := true, token := tok, entryId := eid, ownerGen := s.rt.gen } },
              .okEntry eid)
        else (s, .notFound)
    | none => (s, .notFound)
  else (s, .unavailable)

/-- `IngressSubscription::Unbind()` / destructor: exact by `(token, entryId)`,
then disarm.  Owner mismatch/dead runtime/notFound all become safe `.ok`
no-ops (the lease is still disarmed). -/
def subUnbindState (slot : Slot) (s : State) : State × Reply :=
  let l := s.subLeases slot
  if !l.armed then (s, .ok)
  else if s.rt.alive && l.ownerGen == s.rt.gen then
    let (s1, _) := rawUnsubscribeEntry l.token l.entryId s
    ({ s1 with subLeases := Function.update s1.subLeases slot {} }, .ok)
  else
    ({ s with subLeases := Function.update s.subLeases slot {} }, .ok)

def subDestroyState (slot : Slot) (s : State) : State × Reply :=
  subUnbindState slot s

/-- `IngressSubscription::Release()`: disarm only; entry remains registered. -/
def subReleaseState (slot : Slot) (s : State) : State × Reply :=
  let l := s.subLeases slot
  if l.armed then
    ({ s with subLeases := Function.update s.subLeases slot {} }, .ok)
  else (s, .ok)

/-- Move construction/assignment for a subscription lease. -/
def moveSubState (src dst : Slot) (s : State) : State × Reply :=
  if src = dst then (s, .ok)
  else
    let (s1, _) := subUnbindState dst s
    let moved := s.subLeases src
    let s2 :=
      { s1 with
          subLeases :=
            Function.update (Function.update s1.subLeases src {}) dst moved }
    (s2, .ok)

/-! ## Binding / watch lease operations -/

/-- `WatchEvents(callback)` into caller slot `slot`.  A live binding allows at
most one active watch; a second call returns `Conflict` and preserves the old
watch and callback. -/
def watchState (slot : Slot) (callback : Nat) (s : State) : State × Reply :=
  if s.bd.alive then
    match s.bd.current with
    | some _ => (s, .conflict)
    | none =>
        if (s.watchLeases slot).armed then (s, .invalidArgument)
        else
          let wid := s.bd.lastWatch + 1
          ({ s with
              bd := { s.bd with current := some { watchId := wid, callback := callback }, lastWatch := wid }
              watchLeases :=
                Function.update s.watchLeases slot
                  { armed := true, watchId := wid, ownerGen := s.bd.gen } },
            .okWatch wid)
  else (s, .unavailable)

/-- `EngineEventLease::Unbind()` / destructor: only an armed lease whose owner
generation matches and whose watch id is still current clears the watch; the
lease is disarmed in every branch. -/
def watchUnbindState (slot : Slot) (s : State) : State × Reply :=
  let l := s.watchLeases slot
  if !l.armed then (s, .ok)
  else if s.bd.alive && l.ownerGen == s.bd.gen then
    let s1 :=
      match s.bd.current with
      | some w =>
          if w.watchId == l.watchId then { s with bd := { s.bd with current := none } } else s
      | none => s
    ({ s1 with watchLeases := Function.update s1.watchLeases slot {} }, .ok)
  else
    ({ s with watchLeases := Function.update s.watchLeases slot {} }, .ok)

def watchDestroyState (slot : Slot) (s : State) : State × Reply :=
  watchUnbindState slot s

/-- `EngineEventLease::Release()`: disarm only; the watch and callback remain. -/
def watchReleaseState (slot : Slot) (s : State) : State × Reply :=
  let l := s.watchLeases slot
  if l.armed then
    ({ s with watchLeases := Function.update s.watchLeases slot {} }, .ok)
  else (s, .ok)

/-- Move construction/assignment for a watch lease. -/
def moveWatchState (src dst : Slot) (s : State) : State × Reply :=
  if src = dst then (s, .ok)
  else
    let (s1, _) := watchUnbindState dst s
    let moved := s.watchLeases src
    let s2 :=
      { s1 with
          watchLeases :=
            Function.update (Function.update s1.watchLeases src {}) dst moved }
    (s2, .ok)

/-! ## Teardown / new owner generations -/

/-- Runtime teardown/`DisarmLeases`: clears the live anchor flag, current
install and all entries; leaves caller leases armed but stale. -/
def teardownRuntimeState (s : State) : State × Reply :=
  if s.rt.alive then
    ({ s with rt := { s.rt with alive := false, installed := none, entries := [] } }, .ok)
  else (s, .ok)

/-- Create a new runtime after teardown: increments the owner generation and
resets per-instance token/entry counters (matching the C++ per-instance
counters).  Old leases keep the old generation and can never match. -/
def newRuntimeState (s : State) : State × Reply :=
  if s.rt.alive then (s, .conflict)
  else
    ({ s with
        rt :=
          { alive := true
            gen := s.rt.gen + 1
            installed := none
            entries := []
            lastToken := 0
            lastEntry := 0 } },
      .ok)

/-- Binding teardown/`DisarmLeases`: clears the live anchor flag and current
watch; leaves caller leases armed but stale. -/
def teardownBindingState (s : State) : State × Reply :=
  if s.bd.alive then
    ({ s with bd := { s.bd with alive := false, current := none } }, .ok)
  else (s, .ok)

/-- Create a new binding after teardown: increments owner generation and resets
the per-instance watch counter. -/
def newBindingState (s : State) : State × Reply :=
  if s.bd.alive then (s, .conflict)
  else
    ({ s with
        bd :=
          { alive := true
            gen := s.bd.gen + 1
            current := none
            lastWatch := 0 } },
      .ok)

/-! ## Transition system -/

inductive Action where
  | install (slot : Slot) (caps : List Nat)
  | uninstall (token : Nat)
  | subscribe (slot : Slot) (token cap handler : Nat)
  | unsubscribeEntry (token entryId : Nat)
  | unsubscribeAgg (token handler : Nat)
  | subUnbind (slot : Slot)
  | subDestroy (slot : Slot)
  | subRelease (slot : Slot)
  | moveSub (src dst : Slot)
  | installUnbind (slot : Slot)
  | installDestroy (slot : Slot)
  | installRelease (slot : Slot)
  | moveInstall (src dst : Slot)
  | watch (slot : Slot) (callback : Nat)
  | unwatch
  | watchUnbind (slot : Slot)
  | watchDestroy (slot : Slot)
  | watchRelease (slot : Slot)
  | moveWatch (src dst : Slot)
  | teardownRuntime
  | newRuntime
  | teardownBinding
  | newBinding
  deriving DecidableEq, Repr

/-- One transition: returns the updated state and the observable reply. -/
def step (act : Action) (s : State) : State × Reply :=
  match act with
  | .install slot caps => installState slot caps s
  | .uninstall tok => rawUninstall tok s
  | .subscribe slot tok cap handler => subscribeState slot tok cap handler s
  | .unsubscribeEntry tok eid => rawUnsubscribeEntry tok eid s
  | .unsubscribeAgg tok handler => rawUnsubscribeAgg tok handler s
  | .subUnbind slot => subUnbindState slot s
  | .subDestroy slot => subDestroyState slot s
  | .subRelease slot => subReleaseState slot s
  | .moveSub src dst => moveSubState src dst s
  | .installUnbind slot => installUnbindState slot s
  | .installDestroy slot => installDestroyState slot s
  | .installRelease slot => installReleaseState slot s
  | .moveInstall src dst => moveInstallState src dst s
  | .watch slot callback => watchState slot callback s
  | .unwatch => rawUnwatch s
  | .watchUnbind slot => watchUnbindState slot s
  | .watchDestroy slot => watchDestroyState slot s
  | .watchRelease slot => watchReleaseState slot s
  | .moveWatch src dst => moveWatchState src dst s
  | .teardownRuntime => teardownRuntimeState s
  | .newRuntime => newRuntimeState s
  | .teardownBinding => teardownBindingState s
  | .newBinding => newBindingState s

/-- Execute a finite action list, keeping the final state. -/
def run : List Action → State → State
  | [], s => s
  | a :: rest, s => run rest (step a s).1

/-- Reachability from the initial model state. -/
def Reachable (s : State) : Prop :=
  ∃ acts : List Action, run acts init = s

/-- Reachability from an arbitrary state (used for concrete prefix witnesses). -/
def ReachableFrom (s t : State) : Prop :=
  ∃ acts : List Action, run acts s = t

theorem reachable_from_refl (s : State) : ReachableFrom s s :=
  ⟨[], rfl⟩

theorem run_append (as bs : List Action) (s : State) :
    run (as ++ bs) s = run bs (run as s) := by
  induction as generalizing s with
  | nil => rfl
  | cons a rest ih => simp [run, ih]

theorem reachable_from_trans {s t u : State}
    (hst : ReachableFrom s t) (htu : ReachableFrom t u) : ReachableFrom s u := by
  rcases hst with ⟨as, rfl⟩
  rcases htu with ⟨bs, hbs⟩
  exact ⟨as ++ bs, by rw [run_append, hbs]⟩

theorem reachable_iff_reachableFrom_init (s : State) :
    Reachable s ↔ ReachableFrom init s := Iff.rfl

end Leases
