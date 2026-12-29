import Leases.Safety

/-!
# Reachable positive witnesses

Every state below is produced by a concrete action list from `init`; the
reachability theorems use definitional evaluation (`rfl`), and the observable
facts are kernel-decided (`decide`, no compiler-trust axiom).
-/

namespace Leases

def entry1 : Entry := { entryId := 1, token := 1, cap := 1, handler := 7 }
def entry2 : Entry := { entryId := 2, token := 1, cap := 1, handler := 7 }
def entry1tok2 : Entry := { entryId := 1, token := 2, cap := 1, handler := 7 }
def watch1cb9 : Watch := { watchId := 1, callback := 9 }
def watch2cb22 : Watch := { watchId := 2, callback := 22 }
def watch1cb99 : Watch := { watchId := 1, callback := 99 }

/-! ## D1: exact single-entry removal leaves a same-handler sibling -/

def traceSiblings : List Action :=
  [ .install .a [1]
  , .subscribe .a 1 1 7
  , .subscribe .b 1 1 7
  , .unsubscribeEntry 1 1
  , .unsubscribeEntry 1 1 ]

def wSiblings : State := run traceSiblings init

theorem wSiblings_reachable : Reachable wSiblings := ⟨traceSiblings, rfl⟩

theorem wSiblings_entries_eq : wSiblings.rt.entries = [entry2] := by decide

theorem wSiblings_sibling_kept : entry2 ∈ wSiblings.rt.entries := by
  rw [wSiblings_entries_eq]
  decide

theorem wSiblings_first_removed : entry1 ∉ wSiblings.rt.entries := by
  rw [wSiblings_entries_eq]
  decide

theorem wSiblings_repeat_notFound :
    (step (.unsubscribeEntry 1 1) wSiblings).2 = .notFound := by decide

/-! ## D2: reinstall gets a new token; old lease cannot remove it -/

def traceReinstall : List Action :=
  [ .install .a [1]
  , .uninstall 1
  , .install .b [1]
  , .subscribe .c 2 1 7
  , .installDestroy .a ]

def wReinstall : State := run traceReinstall init

theorem wReinstall_reachable : Reachable wReinstall := ⟨traceReinstall, rfl⟩

theorem wReinstall_install :
    wReinstall.rt.installed = some { token := 2, caps := [1], active := true } := by
  decide

theorem wReinstall_new_entry : wReinstall.rt.entries = [entry1tok2] := by decide

theorem wReinstall_token_order :
    (some { token := 2, caps := [1], active := true } : Option Install) =
      wReinstall.rt.installed := by
  decide

/-! ## D3: rewatch gets a new watch id; old lease keeps the new watch -/

def traceRewatch : List Action :=
  [ .watch .a 11
  , .unwatch
  , .watch .b 22
  , .watchDestroy .a ]

def wRewatch : State := run traceRewatch init

theorem wRewatch_reachable : Reachable wRewatch := ⟨traceRewatch, rfl⟩

theorem wRewatch_current : wRewatch.bd.current = some watch2cb22 := by decide

theorem wRewatch_last : wRewatch.bd.lastWatch = 2 := by decide

/-! ## D4: Release keeps registrations; later destroy is a no-op -/

def traceReleaseDestroy : List Action :=
  [ .install .a [1]
  , .subscribe .b 1 1 7
  , .watch .c 9
  , .installRelease .a
  , .subRelease .b
  , .watchRelease .c
  , .installDestroy .a
  , .subDestroy .b
  , .watchDestroy .c ]

def wRelease : State := run traceReleaseDestroy init

theorem wRelease_reachable : Reachable wRelease := ⟨traceReleaseDestroy, rfl⟩

theorem wRelease_install_stays :
    wRelease.rt.installed = some { token := 1, caps := [1], active := true } := by
  decide

theorem wRelease_entry_stays : wRelease.rt.entries = [entry1] := by decide

theorem wRelease_watch_stays : wRelease.bd.current = some watch1cb9 := by decide

theorem wRelease_install_lease_disarmed :
    (wRelease.installLeases .a).armed = false := by decide

theorem wRelease_sub_lease_disarmed :
    (wRelease.subLeases .b).armed = false := by decide

theorem wRelease_watch_lease_disarmed :
    (wRelease.watchLeases .c).armed = false := by decide

/-! ## D5: late old-generation leases after teardown/restart and id collision -/

def traceLate : List Action :=
  [ .install .a [1]
  , .subscribe .b 1 1 7
  , .watch .c 9
  , .teardownRuntime
  , .newRuntime
  , .install .b [1]
  , .subscribe .c 1 1 7
  , .teardownBinding
  , .newBinding
  , .watch .a 99
  , .installDestroy .a
  , .subDestroy .b
  , .watchDestroy .c ]

def wLate : State := run traceLate init

theorem wLate_reachable : Reachable wLate := ⟨traceLate, rfl⟩

theorem wLate_runtime_gen : wLate.rt.gen = 2 := by decide

theorem wLate_install_stays :
    wLate.rt.installed = some { token := 1, caps := [1], active := true } := by
  decide

theorem wLate_entry_stays : wLate.rt.entries = [entry1] := by decide

theorem wLate_binding_gen : wLate.bd.gen = 2 := by decide

theorem wLate_watch_stays : wLate.bd.current = some watch1cb99 := by decide

/-! ## D6: move transfers ownership to the destination; source slots are empty -/

def traceMove : List Action :=
  [ .install .a [1]
  , .subscribe .b 1 1 7
  , .watch .c 9
  , .moveInstall .a .b
  , .moveSub .b .c
  , .moveWatch .c .a
  , .installDestroy .a
  , .subDestroy .b
  , .watchDestroy .c ]

def wMove : State := run traceMove init

theorem wMove_reachable : Reachable wMove := ⟨traceMove, rfl⟩

theorem wMove_install_stays :
    wMove.rt.installed = some { token := 1, caps := [1], active := true } := by
  decide

theorem wMove_entry_stays : wMove.rt.entries = [entry1] := by decide

theorem wMove_watch_stays : wMove.bd.current = some watch1cb9 := by decide

theorem wMove_install_dest_armed : (wMove.installLeases .b).armed = true := by decide

theorem wMove_sub_dest_armed : (wMove.subLeases .c).armed = true := by decide

theorem wMove_watch_dest_armed : (wMove.watchLeases .a).armed = true := by decide

theorem wMove_install_src_empty : wMove.installLeases .a = {} := by decide

theorem wMove_sub_src_empty : wMove.subLeases .b = {} := by decide

theorem wMove_watch_src_empty : wMove.watchLeases .c = {} := by decide

end Leases
