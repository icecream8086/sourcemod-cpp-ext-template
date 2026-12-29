import Leases.Examples

/-!
# Reachable defect counterexamples

Each defective transition below is a separate function, not a change to the
main model.  Every pre-state is reachable from `init` by the displayed trace,
and the following theorems show the buggy transition differs from the main
model on that reachable state.
-/

namespace Leases

/-! ## Defect A: subscription unbind aggregates by handler and loses siblings -/

def traceTwoSubs : List Action :=
  [ .install .a [1]
  , .subscribe .a 1 1 7
  , .subscribe .b 1 1 7 ]

def wTwoSubs : State := run traceTwoSubs init

theorem wTwoSubs_reachable : Reachable wTwoSubs := ⟨traceTwoSubs, rfl⟩

theorem wTwoSubs_entries : wTwoSubs.rt.entries = [entry1, entry2] := by decide

/-- Buggy unbind: resolve the target entry, then call aggregate raw
`Unsubscribe(token, handler)`, deleting same-handler siblings. -/
def defectSubUnbindState (slot : Slot) (s : State) : State × Reply :=
  let l := s.subLeases slot
  if !l.armed then (s, .ok)
  else if s.rt.alive && l.ownerGen == s.rt.gen then
    match s.rt.entries.find? (fun e => e.entryId == l.entryId && e.token == l.token) with
    | some target =>
        let s1 :=
          { s with
              rt := { s.rt with entries := removeHandler s.rt.entries l.token target.handler } }
        ({ s1 with
            subLeases := Function.update s1.subLeases slot {} }, .ok)
    | none =>
        ({ s with subLeases := Function.update s.subLeases slot {} }, .ok)
  else
    ({ s with subLeases := Function.update s.subLeases slot {} }, .ok)

theorem defect_sub_aggregate_loses_sibling :
    (defectSubUnbindState .a wTwoSubs).1.rt.entries = [] := by decide

theorem main_sub_keeps_sibling :
    (subUnbindState .a wTwoSubs).1.rt.entries = [entry2] := by decide

theorem defect_sub_aggregate_differs_from_main :
    (defectSubUnbindState .a wTwoSubs).1.rt.entries ≠
      (subUnbindState .a wTwoSubs).1.rt.entries := by decide

/-! ## Defect B: install unbind ignores the owner generation -/

def traceGenCollision : List Action :=
  [ .install .a [1]
  , .teardownRuntime
  , .newRuntime
  , .install .b [1] ]

def wGenCollision : State := run traceGenCollision init

theorem wGenCollision_reachable : Reachable wGenCollision := ⟨traceGenCollision, rfl⟩

theorem wGenCollision_install :
    wGenCollision.rt.installed = some { token := 1, caps := [1], active := true } := by
  decide

theorem wGenCollision_old_lease_armed :
    (wGenCollision.installLeases .a).armed = true := by decide

theorem wGenCollision_old_lease_gen :
    (wGenCollision.installLeases .a).ownerGen = 1 := by decide

theorem wGenCollision_new_gen : wGenCollision.rt.gen = 2 := by decide

/-- Buggy unbind: checks only `alive`, omits `ownerGen == rt.gen`. -/
def defectInstallUnbindState (slot : Slot) (s : State) : State × Reply :=
  let l := s.installLeases slot
  if !l.armed then (s, .ok)
  else if s.rt.alive then
    let (s1, _) := rawUninstall l.token s
    ({ s1 with installLeases := Function.update s1.installLeases slot {} }, .ok)
  else
    ({ s with installLeases := Function.update s.installLeases slot {} }, .ok)

theorem defect_owner_ignored_removes_new_install :
    (defectInstallUnbindState .a wGenCollision).1.rt.installed = none := by decide

theorem main_owner_check_keeps_new_install :
    (installUnbindState .a wGenCollision).1.rt.installed =
      some { token := 1, caps := [1], active := true } := by decide

theorem defect_owner_ignored_differs_from_main :
    (defectInstallUnbindState .a wGenCollision).1.rt.installed ≠
      (installUnbindState .a wGenCollision).1.rt.installed := by decide

/-! ## Defect C: watch unbind ignores the watch id and tears down the new watch -/

def traceOldWatch : List Action :=
  [ .watch .a 11
  , .unwatch
  , .watch .b 22 ]

def wOldWatch : State := run traceOldWatch init

theorem wOldWatch_reachable : Reachable wOldWatch := ⟨traceOldWatch, rfl⟩

theorem wOldWatch_current : wOldWatch.bd.current = some watch2cb22 := by decide

/-- Buggy unbind: owner generation is checked, but `watchId == current` is not. -/
def defectWatchUnbindState (slot : Slot) (s : State) : State × Reply :=
  let l := s.watchLeases slot
  if !l.armed then (s, .ok)
  else if s.bd.alive && l.ownerGen == s.bd.gen then
    ({ s with
        bd := { s.bd with current := none }
        watchLeases := Function.update s.watchLeases slot {} }, .ok)
  else
    ({ s with watchLeases := Function.update s.watchLeases slot {} }, .ok)

theorem defect_watch_id_ignored_removes_new_watch :
    (defectWatchUnbindState .a wOldWatch).1.bd.current = none := by decide

theorem main_watch_id_check_keeps_new_watch :
    (watchUnbindState .a wOldWatch).1.bd.current = some watch2cb22 := by decide

theorem defect_watch_id_ignored_differs_from_main :
    (defectWatchUnbindState .a wOldWatch).1.bd.current ≠
      (watchUnbindState .a wOldWatch).1.bd.current := by decide

end Leases
