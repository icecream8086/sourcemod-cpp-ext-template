import Leases.Core

/-!
# Invariants and induction over arbitrary finite executions

The invariant is intentionally observable-state only: per-generation id
freshness and uniqueness, current install/entry/watch consistency, local lease
armed shape, and owner-generation bounds for armed leases.  It contains no
memory/lifetime claim.
-/

namespace Leases

/-! ## List membership facts -/

theorem mem_removeEntry {l : List Entry} {tok eid : Nat} {e : Entry} :
    e ∈ removeEntry l tok eid ↔
      e ∈ l ∧ (e.entryId ≠ eid ∨ e.token ≠ tok) := by
  simp [removeEntry, List.mem_filter, Bool.and_eq_true, Bool.not_eq_true,
    Bool.or_eq_true, beq_iff_eq]

theorem removeEntry_subset {l : List Entry} {tok eid : Nat} {e : Entry}
    (h : e ∈ removeEntry l tok eid) : e ∈ l :=
  (mem_removeEntry.mp h).1

theorem mem_removeEntry_of_ne {l : List Entry} {tok eid : Nat} {e : Entry}
    (hm : e ∈ l) (hid : e.entryId ≠ eid) : e ∈ removeEntry l tok eid :=
  mem_removeEntry.mpr ⟨hm, Or.inl hid⟩

theorem not_mem_removeEntry_target {l : List Entry} {tok eid : Nat}
    {e : Entry} (hid : e.entryId = eid) (htok : e.token = tok) :
    e ∉ removeEntry l tok eid := by
  intro h
  rcases (mem_removeEntry.mp h).2 with hne | hne
  · exact hne hid
  · exact hne htok

theorem nodup_removeEntry {l : List Entry} {tok eid : Nat}
    (h : (l.map Entry.entryId).Nodup) :
    ((removeEntry l tok eid).map Entry.entryId).Nodup := by
  have hsub : List.Sublist ((removeEntry l tok eid).map Entry.entryId)
      (l.map Entry.entryId) := by
    apply List.Sublist.map
    exact List.filter_sublist
  exact h.sublist hsub

theorem mem_removeHandler {l : List Entry} {tok handler : Nat} {e : Entry} :
    e ∈ removeHandler l tok handler ↔
      e ∈ l ∧ (e.handler ≠ handler ∨ e.token ≠ tok) := by
  simp [removeHandler, List.mem_filter, Bool.and_eq_true, Bool.not_eq_true,
    Bool.or_eq_true, beq_iff_eq]

theorem nodup_removeHandler {l : List Entry} {tok handler : Nat}
    (h : (l.map Entry.entryId).Nodup) :
    ((removeHandler l tok handler).map Entry.entryId).Nodup := by
  have hsub : List.Sublist ((removeHandler l tok handler).map Entry.entryId)
      (l.map Entry.entryId) := by
    apply List.Sublist.map
    exact List.filter_sublist
  exact h.sublist hsub

/-! ## Invariant components -/

def InstallLeaseWF (l : InstallLease) : Prop :=
  (l.armed = true → l.token > 0 ∧ l.ownerGen > 0) ∧
  (l.armed = false → l.token = 0 ∧ l.ownerGen = 0)

def SubscriptionLeaseWF (l : SubscriptionLease) : Prop :=
  (l.armed = true → l.token > 0 ∧ l.entryId > 0 ∧ l.ownerGen > 0) ∧
  (l.armed = false → l.token = 0 ∧ l.entryId = 0 ∧ l.ownerGen = 0)

def WatchLeaseWF (l : WatchLease) : Prop :=
  (l.armed = true → l.watchId > 0 ∧ l.ownerGen > 0) ∧
  (l.armed = false → l.watchId = 0 ∧ l.ownerGen = 0)

/-- Observable runtime well-formedness.  Counters are per generation and reset
on `newRuntime`; entry ids/tokens are unique and monotone within a generation. -/
def RuntimeInv (rt : RuntimeState) : Prop :=
  rt.gen > 0 ∧
  (∀ inst, rt.installed = some inst →
      inst.active = true ∧ inst.token > 0 ∧ inst.token ≤ rt.lastToken ∧ inst.caps ≠ []) ∧
  (rt.installed = none → rt.entries = []) ∧
  (∀ e ∈ rt.entries, ∃ inst, rt.installed = some inst ∧ inst.active = true ∧
      e.token = inst.token) ∧
  (rt.entries.map Entry.entryId).Nodup ∧
  (∀ e ∈ rt.entries, e.entryId > 0 ∧ e.entryId ≤ rt.lastEntry) ∧
  (rt.alive = false → rt.installed = none ∧ rt.entries = [])

def BindingInv (bd : BindingState) : Prop :=
  bd.gen > 0 ∧
  (∀ w, bd.current = some w → w.watchId > 0 ∧ w.watchId ≤ bd.lastWatch) ∧
  (bd.alive = false → bd.current = none)

/-- Every lease slot has the local armed/fields shape.  Owner-generation
isolation is checked by the transition functions themselves; per-generation
counter freshness is captured by `RuntimeInv`/`BindingInv`. -/
def LeaseInv (s : State) : Prop :=
  (∀ sl, InstallLeaseWF (s.installLeases sl)) ∧
  (∀ sl, SubscriptionLeaseWF (s.subLeases sl)) ∧
  (∀ sl, WatchLeaseWF (s.watchLeases sl))

def Inv (s : State) : Prop :=
  RuntimeInv s.rt ∧ BindingInv s.bd ∧ LeaseInv s

theorem init_inv : Inv init := by
  simp [Inv, RuntimeInv, BindingInv, LeaseInv, InstallLeaseWF,
    SubscriptionLeaseWF, WatchLeaseWF, init]

/-! ## Lease-shape preservation under table updates -/

theorem installLeaseWF_empty : InstallLeaseWF ({} : InstallLease) := by
  simp [InstallLeaseWF]

theorem subscriptionLeaseWF_empty :
    SubscriptionLeaseWF ({} : SubscriptionLease) := by
  simp [SubscriptionLeaseWF]

theorem watchLeaseWF_empty : WatchLeaseWF ({} : WatchLease) := by
  simp [WatchLeaseWF]

theorem installLeaseWF_update {f : Slot → InstallLease} {slot : Slot}
    {val : InstallLease} (hf : ∀ sl, InstallLeaseWF (f sl))
    (hv : InstallLeaseWF val) :
    ∀ sl, InstallLeaseWF (Function.update f slot val sl) := by
  intro sl
  by_cases h : sl = slot
  · subst h
    simpa [Function.update] using hv
  · simpa [Function.update, h] using hf sl

theorem subscriptionLeaseWF_update {f : Slot → SubscriptionLease}
    {slot : Slot} {val : SubscriptionLease}
    (hf : ∀ sl, SubscriptionLeaseWF (f sl)) (hv : SubscriptionLeaseWF val) :
    ∀ sl, SubscriptionLeaseWF (Function.update f slot val sl) := by
  intro sl
  by_cases h : sl = slot
  · subst h
    simpa [Function.update] using hv
  · simpa [Function.update, h] using hf sl

theorem watchLeaseWF_update {f : Slot → WatchLease} {slot : Slot}
    {val : WatchLease} (hf : ∀ sl, WatchLeaseWF (f sl))
    (hv : WatchLeaseWF val) :
    ∀ sl, WatchLeaseWF (Function.update f slot val sl) := by
  intro sl
  by_cases h : sl = slot
  · subst h
    simpa [Function.update] using hv
  · simpa [Function.update, h] using hf sl

/-! ## Teardown/re-creation and raw actions preserve `Inv` -/

theorem rawUnwatch_preserves {s : State} (h : Inv s) :
    Inv (rawUnwatch s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hbd with ⟨hgen, hcur, hdead⟩
  unfold Inv
  by_cases halive : s.bd.alive = true
  · cases hc : s.bd.current with
    | none =>
        simp only [rawUnwatch, halive, if_true, hc]
        exact ⟨hrt, ⟨hgen, hcur, hdead⟩, hlea⟩
    | some old =>
        simp only [rawUnwatch, halive, if_true, hc]
        refine ⟨hrt, ?_, hlea⟩
        refine ⟨hgen, ?_, ?_⟩
        · intro w hw
          simp at hw
        · intro hd
          simp at hd
  · have hfalse : s.bd.alive = false := by simpa using halive
    simp only [rawUnwatch, halive, if_false]
    exact ⟨hrt, ⟨hgen, hcur, hdead⟩, hlea⟩

theorem teardownRuntime_preserves {s : State} (h : Inv s) :
    Inv (teardownRuntimeState s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hrt with ⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩
  unfold Inv RuntimeInv LeaseInv
  simp only [teardownRuntimeState]
  split_ifs with halive
  · refine ⟨?_, hbd, hlea⟩
    refine ⟨hgen, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro inst hi
      simp at hi
    · intro hi
      rfl
    · intro e he
      simp at he
    · simp
    · intro e he
      simp at he
    · intro hd
      exact ⟨rfl, rfl⟩
  · exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩, hbd, hlea⟩

theorem newRuntime_preserves {s : State} (h : Inv s) :
    Inv (newRuntimeState s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hrt with ⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩
  rcases hbd with ⟨hbgen, hbcur, hbdead⟩
  unfold Inv RuntimeInv BindingInv LeaseInv
  simp only [newRuntimeState]
  split_ifs with halive
  · exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
      ⟨hbgen, hbcur, hbdead⟩, hlea⟩
  · refine ⟨?_, ⟨hbgen, hbcur, hbdead⟩, hlea⟩
    refine ⟨Nat.succ_pos _, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro inst hi
      simp at hi
    · intro hi
      rfl
    · intro e he
      simp at he
    · simp
    · intro e he
      simp at he
    · intro hd
      simp at hd

theorem teardownBinding_preserves {s : State} (h : Inv s) :
    Inv (teardownBindingState s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hbd with ⟨hgen, hcur, hdead⟩
  unfold Inv BindingInv LeaseInv
  simp only [teardownBindingState]
  split_ifs with halive
  · refine ⟨hrt, ?_, hlea⟩
    refine ⟨hgen, ?_, ?_⟩
    · intro w hw
      simp at hw
    · intro hd
      simp
  · exact ⟨hrt, ⟨hgen, hcur, hdead⟩, hlea⟩

theorem newBinding_preserves {s : State} (h : Inv s) :
    Inv (newBindingState s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hbd with ⟨hgen, hcur, hdead⟩
  unfold Inv BindingInv LeaseInv
  simp only [newBindingState]
  split_ifs with halive
  · exact ⟨hrt, ⟨hgen, hcur, hdead⟩, hlea⟩
  · refine ⟨hrt, ?_, hlea⟩
    refine ⟨Nat.succ_pos _, ?_, ?_⟩
    · intro w hw
      simp at hw
    · intro hd
      simp at hd

theorem runtimeInv_clear {rt : RuntimeState} (h : RuntimeInv rt) :
    RuntimeInv { rt with installed := none, entries := [] } := by
  rcases h with ⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩
  refine ⟨hgen, ?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro inst hi
    simp at hi
  · intro _
    rfl
  · intro e he
    simp at he
  · simp
  · intro e he
    simp at he
  · intro _
    exact ⟨rfl, rfl⟩

theorem runtimeInv_filterEntries {rt : RuntimeState} (h : RuntimeInv rt)
    (p : Entry → Bool) :
    RuntimeInv { rt with entries := rt.entries.filter p } := by
  rcases h with ⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩
  refine ⟨hgen, hinst, ?_, ?_, ?_, ?_, ?_⟩
  · intro hi
    simp [hnone hi]
  · intro e he
    exact htok e (List.mem_filter.mp he).1
  · have hs : List.Sublist ((rt.entries.filter p).map Entry.entryId)
        (rt.entries.map Entry.entryId) := by
      apply List.Sublist.map
      exact List.filter_sublist
    exact hnodup.sublist hs
  · intro e he
    exact hbound e (List.mem_filter.mp he).1
  · intro hd
    have hd' := hdead hd
    exact ⟨hd'.1, by simp [hd'.2]⟩

theorem rawUninstall_preserves {s : State} (h : Inv s) (tok : Nat) :
    Inv (rawUninstall tok s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  unfold Inv
  dsimp only [rawUninstall]
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none =>
        simp only [hi]
        exact ⟨hrt, hbd, hlea⟩
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true]
          exact ⟨by simpa [halive] using runtimeInv_clear hrt, hbd, hlea⟩
        · simp only [hc, if_false]
          exact ⟨hrt, hbd, hlea⟩
  · simp only [halive, if_false]
    exact ⟨hrt, hbd, hlea⟩

theorem rawUnsubscribeEntry_preserves {s : State} (h : Inv s) (tok eid : Nat) :
    Inv (rawUnsubscribeEntry tok eid s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  unfold Inv
  dsimp only [rawUnsubscribeEntry]
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none =>
        simp only [hi]
        exact ⟨hrt, hbd, hlea⟩
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true]
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp only [hany, if_true]
            have hfilt := runtimeInv_filterEntries hrt
              (fun e => !(e.entryId == eid && e.token == tok))
            exact ⟨by simpa [halive, hi, removeEntry] using hfilt, hbd, hlea⟩
          · simp only [hany, if_false]
            exact ⟨hrt, hbd, hlea⟩
        · simp only [hc, if_false]
          exact ⟨hrt, hbd, hlea⟩
  · simp only [halive, if_false]
    exact ⟨hrt, hbd, hlea⟩

theorem rawUnsubscribeAgg_preserves {s : State} (h : Inv s) (tok handler : Nat) :
    Inv (rawUnsubscribeAgg tok handler s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  unfold Inv
  dsimp only [rawUnsubscribeAgg]
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none =>
        simp only [hi]
        exact ⟨hrt, hbd, hlea⟩
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true]
          by_cases hany :
              (s.rt.entries.any (fun e => e.handler == handler && e.token == tok)) = true
          · simp only [hany, if_true]
            have hfilt := runtimeInv_filterEntries hrt
              (fun e => !(e.handler == handler && e.token == tok))
            exact ⟨by simpa [halive, hi, removeHandler] using hfilt, hbd, hlea⟩
          · simp only [hany, if_false]
            exact ⟨hrt, hbd, hlea⟩
        · simp only [hc, if_false]
          exact ⟨hrt, hbd, hlea⟩
  · simp only [halive, if_false]
    exact ⟨hrt, hbd, hlea⟩

theorem installState_preserves {s : State} (h : Inv s) (slot : Slot)
    (caps : List Nat) : Inv (installState slot caps s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hrt with ⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩
  rcases hbd with ⟨hbgen, hbcur, hbdead⟩
  rcases hlea with ⟨hilease, hsublease, hwatchlease⟩
  unfold Inv
  dsimp only [installState]
  by_cases halive : s.rt.alive = true
  · simp only [halive]
    by_cases hcaps : caps.isEmpty = true
    · simp only [hcaps]
      exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
        ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
    · simp only [hcaps]
      cases hi : s.rt.installed with
      | some inst =>
          simp only [hi]
          exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
            ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
      | none =>
          simp only [hi]
          by_cases hslot : (s.installLeases slot).armed = true
          · simp only [hslot]
            exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
              ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
          · simp only [hslot]
            refine ⟨?_, ⟨hbgen, hbcur, hbdead⟩, ?_⟩
            · refine ⟨hgen, ?_, ?_, ?_, ?_, ?_, ?_⟩
              · intro inst' hinst'
                rcases Option.some.inj hinst' with rfl
                refine ⟨rfl, Nat.succ_pos _, ?_, ?_⟩
                · rfl
                · intro hnil
                  exact hcaps (by simpa using hnil)
              · intro hnone'
                simp at hnone'
              · intro e he
                simp at he
              · simp
              · intro e he
                simp at he
              · intro hd
                simp at hd
            · have hnew : InstallLeaseWF
                  { armed := true, token := s.rt.lastToken + 1, ownerGen := s.rt.gen } := by
                unfold InstallLeaseWF
                constructor
                · intro _
                  exact ⟨Nat.succ_pos _, hgen⟩
                · intro h
                  simp at h
              exact ⟨installLeaseWF_update hilease hnew, hsublease, hwatchlease⟩
  · simp only [halive]
    exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
      ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩

theorem subscribeState_preserves {s : State} (h : Inv s) (slot : Slot)
    (tok cap handler : Nat) : Inv (subscribeState slot tok cap handler s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hrt with ⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩
  rcases hbd with ⟨hbgen, hbcur, hbdead⟩
  rcases hlea with ⟨hilease, hsublease, hwatchlease⟩
  unfold Inv
  dsimp only [subscribeState]
  by_cases halive : s.rt.alive = true
  · simp [halive]
    cases hi : s.rt.installed with
    | none =>
        simp [hi]
        exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
          ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
    | some inst =>
        simp [hi]
        by_cases hcond : (inst.active = true ∧ inst.token = tok) ∧ cap ∈ inst.caps
        · rw [if_pos hcond]
          by_cases hslot : (s.subLeases slot).armed = true
          · rw [if_pos hslot]
            exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
              ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
          · rw [if_neg hslot]
            dsimp only
            have htokenEq : inst.token = tok := hcond.1.2
            have htokpos : tok > 0 := by
              rw [← htokenEq]
              exact (hinst inst hi).2.1
            have hinstpos : inst.token > 0 := (hinst inst hi).2.1
            have hnewEntry : Entry :=
              { entryId := s.rt.lastEntry + 1, token := tok, cap := cap, handler := handler }
            refine ⟨?_, ⟨hbgen, hbcur, hbdead⟩, ?_⟩
            · refine ⟨hgen, ?_, ?_, ?_, ?_, ?_, ?_⟩
              · intro inst' hinst'
                have hinst'' : s.rt.installed = some inst' := by
                  simpa [hi] using hinst'
                exact hinst inst' hinst''
              · intro hn
                simp only [hi] at hn
                simp at hn
              · intro e he
                rcases List.mem_append.mp he with heold | henew
                · exact by simpa [hi] using htok e heold
                · simp only [List.mem_singleton] at henew
                  subst henew
                  exact ⟨inst, rfl, (hinst inst hi).1, htokenEq.symm⟩
              · rw [List.map_append]
                change (s.rt.entries.map Entry.entryId ++ [s.rt.lastEntry + 1]).Nodup
                have hnotmem : s.rt.lastEntry + 1 ∉ s.rt.entries.map Entry.entryId := by
                  intro hm
                  rcases List.mem_map.mp hm with ⟨e, he, hid⟩
                  have hle := (hbound e he).2
                  omega
                rw [List.nodup_append]
                refine ⟨hnodup, by simp, ?_⟩
                intro a ha b hb
                simp only [List.mem_map] at ha
                simp only [List.mem_singleton] at hb
                rcases ha with ⟨e, he, rfl⟩
                subst hb
                intro heq
                exact hnotmem (List.mem_map.mpr ⟨e, he, heq⟩)
              · intro e he
                rcases List.mem_append.mp he with heold | henew
                · exact ⟨(hbound e heold).1,
                    Nat.le_trans (hbound e heold).2 (Nat.le_succ _)⟩
                · simp only [List.mem_singleton] at henew
                  subst henew
                  exact ⟨Nat.succ_pos _, Nat.le_refl _⟩
              · intro hd
                simp at hd
            · have hnewWF : SubscriptionLeaseWF
                  { armed := true, token := tok, entryId := s.rt.lastEntry + 1,
                    ownerGen := s.rt.gen } := by
                unfold SubscriptionLeaseWF
                constructor
                · intro _
                  exact ⟨htokpos, Nat.succ_pos _, hgen⟩
                · intro h
                  simp at h
              exact ⟨hilease, subscriptionLeaseWF_update hsublease hnewWF, hwatchlease⟩
        · rw [if_neg hcond]
          dsimp only
          exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
            ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
  · simp [halive]
    exact ⟨⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩,
      ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩

theorem clearInstallSlot_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv { s with installLeases := Function.update s.installLeases slot {} } := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hlea with ⟨hil, hsl, hwl⟩
  exact ⟨hrt, hbd, installLeaseWF_update hil installLeaseWF_empty, hsl, hwl⟩

theorem clearSubSlot_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv { s with subLeases := Function.update s.subLeases slot {} } := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hlea with ⟨hil, hsl, hwl⟩
  exact ⟨hrt, hbd, hil, subscriptionLeaseWF_update hsl subscriptionLeaseWF_empty, hwl⟩

theorem clearWatchSlot_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv { s with watchLeases := Function.update s.watchLeases slot {} } := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hlea with ⟨hil, hsl, hwl⟩
  exact ⟨hrt, hbd, hil, hsl, watchLeaseWF_update hwl watchLeaseWF_empty⟩

theorem clearWatchCurrentAndSlot_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv { s with
      bd := { s.bd with current := none }
      watchLeases := Function.update s.watchLeases slot {} } := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hbd with ⟨hgen, hcur, hdead⟩
  rcases hlea with ⟨hil, hsl, hwl⟩
  unfold Inv
  refine ⟨hrt, ?_, ?_⟩
  · refine ⟨hgen, ?_, ?_⟩
    · intro w hw
      simp at hw
    · intro hd
      rfl
  · exact ⟨hil, hsl, watchLeaseWF_update hwl watchLeaseWF_empty⟩

theorem installUnbindState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (installUnbindState slot s).1 := by
  dsimp only [installUnbindState]
  by_cases harm : (s.installLeases slot).armed = true
  · simp [harm]
    by_cases hmatch :
        s.rt.alive = true ∧ (s.installLeases slot).ownerGen = s.rt.gen
    · rw [if_pos hmatch]
      dsimp only
      exact clearInstallSlot_preserves
        (rawUninstall_preserves h (s.installLeases slot).token) slot
    · rw [if_neg hmatch]
      dsimp only
      exact clearInstallSlot_preserves h slot
  · simp [harm]
    exact h

theorem installDestroyState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (installDestroyState slot s).1 := by
  simpa [installDestroyState] using installUnbindState_preserves h slot

theorem installReleaseState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (installReleaseState slot s).1 := by
  dsimp only [installReleaseState]
  by_cases harm : (s.installLeases slot).armed = true
  · rw [if_pos harm]
    dsimp only
    exact clearInstallSlot_preserves h slot
  · rw [if_neg harm]
    dsimp only
    exact h

theorem subUnbindState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (subUnbindState slot s).1 := by
  dsimp only [subUnbindState]
  by_cases harm : (s.subLeases slot).armed = true
  · simp [harm]
    by_cases hmatch :
        s.rt.alive = true ∧ (s.subLeases slot).ownerGen = s.rt.gen
    · rw [if_pos hmatch]
      dsimp only
      exact clearSubSlot_preserves
        (rawUnsubscribeEntry_preserves h (s.subLeases slot).token
          (s.subLeases slot).entryId) slot
    · rw [if_neg hmatch]
      dsimp only
      exact clearSubSlot_preserves h slot
  · simp [harm]
    exact h

theorem subDestroyState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (subDestroyState slot s).1 := by
  simpa [subDestroyState] using subUnbindState_preserves h slot

theorem subReleaseState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (subReleaseState slot s).1 := by
  dsimp only [subReleaseState]
  by_cases harm : (s.subLeases slot).armed = true
  · rw [if_pos harm]
    dsimp only
    exact clearSubSlot_preserves h slot
  · rw [if_neg harm]
    dsimp only
    exact h

theorem watchState_preserves {s : State} (h : Inv s) (slot : Slot)
    (callback : Nat) : Inv (watchState slot callback s).1 := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hbd with ⟨hbgen, hbcur, hbdead⟩
  rcases hlea with ⟨hilease, hsublease, hwatchlease⟩
  unfold Inv
  dsimp only [watchState]
  by_cases halive : s.bd.alive = true
  · simp [halive]
    cases hc : s.bd.current with
    | some old =>
        simp [hc]
        exact ⟨hrt, ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
    | none =>
        simp [hc]
        by_cases hslot : (s.watchLeases slot).armed = true
        · simp [hslot]
          exact ⟨hrt, ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩
        · simp [hslot]
          refine ⟨hrt, ?_, ?_⟩
          · refine ⟨hbgen, ?_, ?_⟩
            · intro w hw
              simp only [Option.some.injEq] at hw
              subst hw
              exact ⟨Nat.succ_pos _, Nat.le_refl _⟩
            · intro hd
              simp at hd
          · have hnewWF : WatchLeaseWF
                { armed := true, watchId := s.bd.lastWatch + 1,
                  ownerGen := s.bd.gen } := by
              unfold WatchLeaseWF
              constructor
              · intro _
                exact ⟨Nat.succ_pos _, hbgen⟩
              · intro h
                simp at h
            exact ⟨hilease, hsublease, watchLeaseWF_update hwatchlease hnewWF⟩
  · simp [halive]
    exact ⟨hrt, ⟨hbgen, hbcur, hbdead⟩, ⟨hilease, hsublease, hwatchlease⟩⟩

theorem watchUnbindState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (watchUnbindState slot s).1 := by
  dsimp only [watchUnbindState]
  by_cases harm : (s.watchLeases slot).armed = true
  · simp [harm]
    by_cases hmatch :
        s.bd.alive = true ∧ (s.watchLeases slot).ownerGen = s.bd.gen
    · rw [if_pos hmatch]
      dsimp only
      cases hc : s.bd.current with
      | none =>
          simpa using clearWatchSlot_preserves h slot
      | some w =>
          dsimp only
          by_cases hid : w.watchId = (s.watchLeases slot).watchId
          · rw [if_pos hid]
            simpa using clearWatchCurrentAndSlot_preserves h slot
          · rw [if_neg hid]
            simpa using clearWatchSlot_preserves h slot
    · rw [if_neg hmatch]
      dsimp only
      exact clearWatchSlot_preserves h slot
  · simp [harm]
    exact h

theorem watchDestroyState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (watchDestroyState slot s).1 := by
  simpa [watchDestroyState] using watchUnbindState_preserves h slot

theorem watchReleaseState_preserves {s : State} (h : Inv s) (slot : Slot) :
    Inv (watchReleaseState slot s).1 := by
  dsimp only [watchReleaseState]
  by_cases harm : (s.watchLeases slot).armed = true
  · rw [if_pos harm]
    dsimp only
    exact clearWatchSlot_preserves h slot
  · rw [if_neg harm]
    dsimp only
    exact h

/-! ## Move operations -/

theorem moveInstallTable_preserves {s : State} (h : Inv s) (src dst : Slot) :
    Inv { s with
      installLeases :=
        Function.update (Function.update s.installLeases src {}) dst
          (s.installLeases src) } := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hlea with ⟨hil, hsl, hwl⟩
  refine ⟨hrt, hbd, ?_, hsl, hwl⟩
  exact installLeaseWF_update
    (installLeaseWF_update hil installLeaseWF_empty) (hil src)

theorem moveSubTable_preserves {s : State} (h : Inv s) (src dst : Slot) :
    Inv { s with
      subLeases :=
        Function.update (Function.update s.subLeases src {}) dst
          (s.subLeases src) } := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hlea with ⟨hil, hsl, hwl⟩
  refine ⟨hrt, hbd, hil, ?_, hwl⟩
  exact subscriptionLeaseWF_update
    (subscriptionLeaseWF_update hsl subscriptionLeaseWF_empty) (hsl src)

theorem moveWatchTable_preserves {s : State} (h : Inv s) (src dst : Slot) :
    Inv { s with
      watchLeases :=
        Function.update (Function.update s.watchLeases src {}) dst
          (s.watchLeases src) } := by
  rcases h with ⟨hrt, hbd, hlea⟩
  rcases hlea with ⟨hil, hsl, hwl⟩
  refine ⟨hrt, hbd, hil, hsl, ?_⟩
  exact watchLeaseWF_update
    (watchLeaseWF_update hwl watchLeaseWF_empty) (hwl src)

theorem rawUninstall_installLeases (tok : Nat) (s : State) :
    (rawUninstall tok s).1.installLeases = s.installLeases := by
  unfold rawUninstall
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none => simp [hi]
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp [hc]
        · simp [hc]
  · simp only [halive, if_false]; rfl

theorem rawUninstall_subLeases (tok : Nat) (s : State) :
    (rawUninstall tok s).1.subLeases = s.subLeases := by
  unfold rawUninstall
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none => simp [hi]
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp [hc]
        · simp [hc]
  · simp only [halive, if_false]; rfl

theorem rawUninstall_watchLeases (tok : Nat) (s : State) :
    (rawUninstall tok s).1.watchLeases = s.watchLeases := by
  unfold rawUninstall
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none => simp [hi]
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp [hc]
        · simp [hc]
  · simp only [halive, if_false]; rfl

theorem rawUnsubscribeEntry_installLeases (tok eid : Nat) (s : State) :
    (rawUnsubscribeEntry tok eid s).1.installLeases = s.installLeases := by
  unfold rawUnsubscribeEntry
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none => simp [hi]
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true]
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp [hany]
          · simp [hany]
        · simp [hc]
  · simp only [halive, if_false]; rfl

theorem rawUnsubscribeEntry_subLeases (tok eid : Nat) (s : State) :
    (rawUnsubscribeEntry tok eid s).1.subLeases = s.subLeases := by
  unfold rawUnsubscribeEntry
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none => simp [hi]
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true]
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp [hany]
          · simp [hany]
        · simp [hc]
  · simp only [halive, if_false]; rfl

theorem rawUnsubscribeEntry_watchLeases (tok eid : Nat) (s : State) :
    (rawUnsubscribeEntry tok eid s).1.watchLeases = s.watchLeases := by
  unfold rawUnsubscribeEntry
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true]
    cases hi : s.rt.installed with
    | none => simp [hi]
    | some inst =>
        simp only [hi]
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true]
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp [hany]
          · simp [hany]
        · simp [hc]
  · simp only [halive, if_false]; rfl

theorem installUnbindState_installLeases_src {s : State} {src dst : Slot}
    (hne : src ≠ dst) :
    (installUnbindState dst s).1.installLeases src = s.installLeases src := by
  dsimp only [installUnbindState]
  by_cases harm : (s.installLeases dst).armed = true
  · simp [harm]
    by_cases hmatch :
        s.rt.alive = true ∧ (s.installLeases dst).ownerGen = s.rt.gen
    · rw [if_pos hmatch]
      dsimp only
      rw [rawUninstall_installLeases]
      simp [Function.update, hne]
    · rw [if_neg hmatch]
      dsimp only
      simp [Function.update, hne]
  · simp [harm]

theorem subUnbindState_subLeases_src {s : State} {src dst : Slot}
    (hne : src ≠ dst) :
    (subUnbindState dst s).1.subLeases src = s.subLeases src := by
  dsimp only [subUnbindState]
  by_cases harm : (s.subLeases dst).armed = true
  · simp [harm]
    by_cases hmatch :
        s.rt.alive = true ∧ (s.subLeases dst).ownerGen = s.rt.gen
    · rw [if_pos hmatch]
      dsimp only
      rw [rawUnsubscribeEntry_subLeases]
      simp [Function.update, hne]
    · rw [if_neg hmatch]
      dsimp only
      simp [Function.update, hne]
  · simp [harm]

theorem watchUnbindState_watchLeases_src {s : State} {src dst : Slot}
    (hne : src ≠ dst) :
    (watchUnbindState dst s).1.watchLeases src = s.watchLeases src := by
  dsimp only [watchUnbindState]
  by_cases harm : (s.watchLeases dst).armed = true
  · simp [harm]
    by_cases hmatch :
        s.bd.alive = true ∧ (s.watchLeases dst).ownerGen = s.bd.gen
    · rw [if_pos hmatch]
      dsimp only
      cases hc : s.bd.current with
      | none =>
          simp [Function.update, hne]
      | some w =>
          dsimp only
          split_ifs <;> simp [Function.update, hne]
    · rw [if_neg hmatch]
      dsimp only
      simp [Function.update, hne]
  · simp [harm]

theorem moveInstallState_preserves {s : State} (h : Inv s) (src dst : Slot) :
    Inv (moveInstallState src dst s).1 := by
  dsimp only [moveInstallState]
  by_cases heq : src = dst
  · rw [if_pos heq]
    exact h
  · rw [if_neg heq]
    dsimp only
    have h1 : Inv (installUnbindState dst s).1 :=
      installUnbindState_preserves h dst
    have hsrc := installUnbindState_installLeases_src (s := s) (src := src)
      (dst := dst) heq
    rw [← hsrc]
    exact moveInstallTable_preserves h1 src dst

theorem moveSubState_preserves {s : State} (h : Inv s) (src dst : Slot) :
    Inv (moveSubState src dst s).1 := by
  dsimp only [moveSubState]
  by_cases heq : src = dst
  · rw [if_pos heq]
    exact h
  · rw [if_neg heq]
    dsimp only
    have h1 : Inv (subUnbindState dst s).1 :=
      subUnbindState_preserves h dst
    have hsrc := subUnbindState_subLeases_src (s := s) (src := src)
      (dst := dst) heq
    rw [← hsrc]
    exact moveSubTable_preserves h1 src dst

theorem moveWatchState_preserves {s : State} (h : Inv s) (src dst : Slot) :
    Inv (moveWatchState src dst s).1 := by
  dsimp only [moveWatchState]
  by_cases heq : src = dst
  · rw [if_pos heq]
    exact h
  · rw [if_neg heq]
    dsimp only
    have h1 : Inv (watchUnbindState dst s).1 :=
      watchUnbindState_preserves h dst
    have hsrc := watchUnbindState_watchLeases_src (s := s) (src := src)
      (dst := dst) heq
    rw [← hsrc]
    exact moveWatchTable_preserves h1 src dst

/-! ## Whole transition system -/

theorem inv_step {s : State} (h : Inv s) (a : Action) : Inv (step a s).1 := by
  cases a with
  | install slot caps => exact installState_preserves h slot caps
  | uninstall tok => exact rawUninstall_preserves h tok
  | subscribe slot tok cap handler =>
      exact subscribeState_preserves h slot tok cap handler
  | unsubscribeEntry tok eid => exact rawUnsubscribeEntry_preserves h tok eid
  | unsubscribeAgg tok handler => exact rawUnsubscribeAgg_preserves h tok handler
  | subUnbind slot => exact subUnbindState_preserves h slot
  | subDestroy slot => exact subDestroyState_preserves h slot
  | subRelease slot => exact subReleaseState_preserves h slot
  | moveSub src dst => exact moveSubState_preserves h src dst
  | installUnbind slot => exact installUnbindState_preserves h slot
  | installDestroy slot => exact installDestroyState_preserves h slot
  | installRelease slot => exact installReleaseState_preserves h slot
  | moveInstall src dst => exact moveInstallState_preserves h src dst
  | watch slot callback => exact watchState_preserves h slot callback
  | unwatch => exact rawUnwatch_preserves h
  | watchUnbind slot => exact watchUnbindState_preserves h slot
  | watchDestroy slot => exact watchDestroyState_preserves h slot
  | watchRelease slot => exact watchReleaseState_preserves h slot
  | moveWatch src dst => exact moveWatchState_preserves h src dst
  | teardownRuntime => exact teardownRuntime_preserves h
  | newRuntime => exact newRuntime_preserves h
  | teardownBinding => exact teardownBinding_preserves h
  | newBinding => exact newBinding_preserves h

theorem run_inv {s : State} (h : Inv s) (acts : List Action) :
    Inv (run acts s) := by
  induction acts generalizing s with
  | nil => exact h
  | cons a rest ih =>
      simp only [run]
      exact ih (inv_step h a)

theorem reachable_inv {s : State} (h : Reachable s) : Inv s := by
  rcases h with ⟨acts, rfl⟩
  exact run_inv init_inv acts

end Leases
