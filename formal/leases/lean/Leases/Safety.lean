import Leases.Invariant

/-!
# Safety properties of the lease / entry-level refinement

All statements are observable-state properties.  `Conflict`/exception/
reentrancy branches are not modelled; the model's `Unbind` therefore coincides
with the successful/normalising destructor path of the C++ lease.
-/

namespace Leases

/-! ## Release, destroy and idempotence -/

theorem installReleaseState_armed_false (slot : Slot) (s : State) :
    ((installReleaseState slot s).1.installLeases slot).armed = false := by
  unfold installReleaseState
  by_cases h : (s.installLeases slot).armed = true
  · rw [if_pos h]
    dsimp only
    simp [Function.update]
  · rw [if_neg h]
    simpa using h

theorem installReleaseState_rt (slot : Slot) (s : State) :
    (installReleaseState slot s).1.rt = s.rt := by
  unfold installReleaseState
  by_cases h : (s.installLeases slot).armed = true <;> simp [h]

theorem installReleaseState_bd (slot : Slot) (s : State) :
    (installReleaseState slot s).1.bd = s.bd := by
  unfold installReleaseState
  by_cases h : (s.installLeases slot).armed = true <;> simp [h]

theorem installReleaseState_okToken (slot : Slot) (s : State)
    (h : (s.installLeases slot).armed = true) :
    installReleaseState slot s =
      ({ s with
        installLeases := Function.update s.installLeases slot {} },
        .okToken (s.installLeases slot).token) := by
  simp [installReleaseState, h]

theorem installDestroy_after_release (slot : Slot) (s : State) :
    installDestroyState slot (installReleaseState slot s).1 =
      ((installReleaseState slot s).1, .ok) := by
  have h := installReleaseState_armed_false slot s
  simp [installDestroyState, installUnbindState, h]

theorem subReleaseState_armed_false (slot : Slot) (s : State) :
    ((subReleaseState slot s).1.subLeases slot).armed = false := by
  unfold subReleaseState
  by_cases h : (s.subLeases slot).armed = true
  · rw [if_pos h]
    dsimp only
    simp [Function.update]
  · rw [if_neg h]
    simpa using h

theorem subReleaseState_rt (slot : Slot) (s : State) :
    (subReleaseState slot s).1.rt = s.rt := by
  unfold subReleaseState
  by_cases h : (s.subLeases slot).armed = true <;> simp [h]

theorem subReleaseState_entries (slot : Slot) (s : State) :
    (subReleaseState slot s).1.rt.entries = s.rt.entries := by
  rw [subReleaseState_rt]

theorem subDestroy_after_release (slot : Slot) (s : State) :
    subDestroyState slot (subReleaseState slot s).1 =
      ((subReleaseState slot s).1, .ok) := by
  have h := subReleaseState_armed_false slot s
  simp [subDestroyState, subUnbindState, h]

theorem watchReleaseState_armed_false (slot : Slot) (s : State) :
    ((watchReleaseState slot s).1.watchLeases slot).armed = false := by
  unfold watchReleaseState
  by_cases h : (s.watchLeases slot).armed = true
  · rw [if_pos h]
    dsimp only
    simp [Function.update]
  · rw [if_neg h]
    simpa using h

theorem watchReleaseState_bd (slot : Slot) (s : State) :
    (watchReleaseState slot s).1.bd = s.bd := by
  unfold watchReleaseState
  by_cases h : (s.watchLeases slot).armed = true <;> simp [h]

theorem watchDestroy_after_release (slot : Slot) (s : State) :
    watchDestroyState slot (watchReleaseState slot s).1 =
      ((watchReleaseState slot s).1, .ok) := by
  have h := watchReleaseState_armed_false slot s
  simp [watchDestroyState, watchUnbindState, h]

/-! ## Raw entry removal: exactness and idempotence -/

theorem rawUnsubscribeEntry_notFound_identity {s s' : State} {tok eid : Nat}
    (h : rawUnsubscribeEntry tok eid s = (s', .notFound)) : s' = s := by
  unfold rawUnsubscribeEntry at h
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true] at h
    cases hi : s.rt.installed with
    | none =>
        simp [hi] at h
        exact h.symm
    | some inst =>
        simp only [hi] at h
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true] at h
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp [hany] at h
          · simp [hany] at h
            exact h.symm
        · simp [hc] at h
          exact h.symm
  · simp [halive] at h
    exact h.symm

theorem rawUnsubscribeEntry_success_eq {s s' : State} {tok eid : Nat}
    (h : rawUnsubscribeEntry tok eid s = (s', .ok)) :
    ∃ inst, s.rt.alive = true ∧ s.rt.installed = some inst ∧
      inst.active = true ∧ inst.token = tok ∧
      s' = { s with rt := { s.rt with entries := removeEntry s.rt.entries tok eid } } := by
  unfold rawUnsubscribeEntry at h
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true] at h
    cases hi : s.rt.installed with
    | none =>
        simp [hi] at h
    | some inst =>
        simp only [hi] at h
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true] at h
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp [hany] at h
            refine ⟨inst, halive, rfl, ?_, ?_, ?_⟩
            · exact (by simpa [Bool.and_eq_true, beq_iff_eq] using hc : inst.active = true ∧ inst.token = tok).1
            · exact (by simpa [Bool.and_eq_true, beq_iff_eq] using hc : inst.active = true ∧ inst.token = tok).2
            · simpa [halive, hi] using h.symm
          · simp [hany] at h
        · simp [hc] at h
  · simp [halive] at h

theorem rawUnsubscribeEntry_success_entries {s s' : State} {tok eid : Nat}
    (h : rawUnsubscribeEntry tok eid s = (s', .ok)) :
    s'.rt.entries = removeEntry s.rt.entries tok eid ∧
    s'.rt.installed = s.rt.installed ∧
    s'.rt.alive = s.rt.alive ∧
    s'.rt.lastEntry = s.rt.lastEntry ∧
    s'.rt.lastToken = s.rt.lastToken ∧
    s'.bd = s.bd ∧
    s'.subLeases = s.subLeases ∧
    s'.watchLeases = s.watchLeases := by
  rcases rawUnsubscribeEntry_success_eq h with
    ⟨inst, halive, hinst, hactive, htoken, rfl⟩
  simp [halive, hinst]

theorem rawUnsubscribeEntry_success_only_target {s s' : State} {tok eid : Nat}
    {e : Entry} (h : rawUnsubscribeEntry tok eid s = (s', .ok)) :
    e ∈ s'.rt.entries ↔
      e ∈ s.rt.entries ∧ (e.entryId ≠ eid ∨ e.token ≠ tok) := by
  rw [(rawUnsubscribeEntry_success_entries h).1]
  exact mem_removeEntry

theorem rawUnsubscribeEntry_success_preserves_sibling {s s' : State}
    {tok eid : Nat} {e : Entry}
    (h : rawUnsubscribeEntry tok eid s = (s', .ok))
    (hmem : e ∈ s.rt.entries) (hne : e.entryId ≠ eid) :
    e ∈ s'.rt.entries :=
  (rawUnsubscribeEntry_success_only_target h).mpr ⟨hmem, Or.inl hne⟩

theorem rawUnsubscribeEntry_repeat_notFound {s s' : State} {tok eid : Nat}
    (h : rawUnsubscribeEntry tok eid s = (s', .ok)) :
    rawUnsubscribeEntry tok eid s' = (s', .notFound) := by
  rcases rawUnsubscribeEntry_success_eq h with
    ⟨inst, halive, hinst, hactive, htoken, rfl⟩
  have hnotmem : ∀ e ∈ removeEntry s.rt.entries tok eid,
      ¬ (e.entryId = eid ∧ e.token = tok) := by
    intro e he hc
    rcases (mem_removeEntry.mp he).2 with hne | hne
    · exact hne hc.1
    · exact hne hc.2
  have hany : ((removeEntry s.rt.entries tok eid).any
      (fun e => e.entryId == eid && e.token == tok)) = false := by
    apply List.any_eq_false.mpr
    intro e he
    have := hnotmem e he
    simp only [Bool.and_eq_true, beq_iff_eq]
    intro hc
    exact this hc
  simp [rawUnsubscribeEntry, halive, hinst, hactive, htoken, hany]

theorem rawUnsubscribeEntry_reply_cases {s s' : State} {tok eid : Nat} {r : Reply}
    (h : rawUnsubscribeEntry tok eid s = (s', r)) : r = .ok ∨ r = .notFound := by
  unfold rawUnsubscribeEntry at h
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true] at h
    cases hi : s.rt.installed with
    | none =>
        simp [hi] at h
        exact Or.inr h.2.symm
    | some inst =>
        simp only [hi] at h
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true] at h
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp [hany] at h
            exact Or.inl h.2.symm
          · simp [hany] at h
            exact Or.inr h.2.symm
        · simp [hc] at h
          exact Or.inr h.2.symm
  · simp [halive] at h
    exact Or.inr h.2.symm

theorem rawUnsubscribeEntry_notFound_removeEntry {s s' : State} {tok eid : Nat}
    (hinv : Inv s)
    (h : rawUnsubscribeEntry tok eid s = (s', .notFound)) :
    removeEntry s.rt.entries tok eid = s.rt.entries := by
  rcases hinv with ⟨hrt, hbd, hlea⟩
  rcases hrt with ⟨hgen, hinst, hnone, htok, hnodup, hbound, hdead⟩
  unfold rawUnsubscribeEntry at h
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true] at h
    cases hi : s.rt.installed with
    | none =>
        simp [removeEntry, hnone hi]
    | some inst =>
        simp only [hi] at h
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true] at h
          by_cases hany :
              (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = true
          · simp [hany] at h
          · simp [hany] at h
            have hanyFalse :
                (s.rt.entries.any (fun e => e.entryId == eid && e.token == tok)) = false := by
              simpa using hany
            apply List.filter_eq_self.mpr
            intro e he
            have hp := (List.any_eq_false.mp hanyFalse) e he
            by_cases hid : e.entryId = eid
            · have hne : e.token ≠ tok := by
                intro ht
                exact hp (by simp [hid, ht])
              simp [removeEntry, hid, hne]
            · simp [removeEntry, hid]
        · simp [hc] at h
          have hact : inst.active = true := (hinst inst hi).1
          have htokNe : inst.token ≠ tok := by
            intro heq
            apply hc
            simp [hact, heq]
          apply List.filter_eq_self.mpr
          intro e he
          rcases htok e he with ⟨inst', hi', hact', htok'⟩
          have hinstEq : inst' = inst := by
            have hs := hi'
            rw [hi] at hs
            injection hs with hEq
            exact hEq.symm
          subst hinstEq
          have heTok : e.token ≠ tok := by
            rw [htok']
            exact htokNe
          simp [removeEntry, heTok]
  · have hfalse : s.rt.alive = false := by simpa using halive
    have hent : s.rt.entries = [] := (hdead hfalse).2
    simp [removeEntry, hent]

theorem subUnbindState_armed_false (slot : Slot) (s : State) :
    ((subUnbindState slot s).1.subLeases slot).armed = false := by
  dsimp only [subUnbindState]
  by_cases h : (s.subLeases slot).armed = true
  · rw [if_neg (by simp [h])]
    by_cases hm :
        (s.rt.alive && (s.subLeases slot).ownerGen == s.rt.gen) = true
    · rw [if_pos hm]
      dsimp only
      simp [Function.update]
    · rw [if_neg hm]
      dsimp only
      simp [Function.update]
  · rw [if_pos (by simp [h])]
    simpa using h

theorem subUnbindState_entries_of_armed_valid {s : State} {slot : Slot}
    (hinv : Inv s)
    (harmed : (s.subLeases slot).armed = true)
    (hvalid : s.rt.alive = true ∧ (s.subLeases slot).ownerGen = s.rt.gen) :
    (subUnbindState slot s).1.rt.entries =
      removeEntry s.rt.entries (s.subLeases slot).token (s.subLeases slot).entryId := by
  dsimp only [subUnbindState]
  rw [if_neg (by simp [harmed])]
  have hcond :
      (s.rt.alive && (s.subLeases slot).ownerGen == s.rt.gen) = true := by
    simp [hvalid.1, hvalid.2]
  rw [if_pos hcond]
  dsimp only
  generalize hr : rawUnsubscribeEntry (s.subLeases slot).token
    (s.subLeases slot).entryId s = res
  rcases res with ⟨s1, r⟩
  rcases rawUnsubscribeEntry_reply_cases hr with hr' | hr'
  · rw [hr'] at hr
    have he := (rawUnsubscribeEntry_success_entries hr).1
    simpa [he]
  · rw [hr'] at hr
    have heq := rawUnsubscribeEntry_notFound_identity hr
    have hrem := rawUnsubscribeEntry_notFound_removeEntry hinv hr
    simpa [heq, hrem]

theorem subUnbind_sibling_preserved {s : State} {slot : Slot} {e : Entry}
    (hinv : Inv s)
    (harmed : (s.subLeases slot).armed = true)
    (halive : s.rt.alive = true)
    (hgen : (s.subLeases slot).ownerGen = s.rt.gen)
    (hmem : e ∈ s.rt.entries)
    (hid : e.entryId ≠ (s.subLeases slot).entryId) :
    e ∈ (subUnbindState slot s).1.rt.entries := by
  rw [subUnbindState_entries_of_armed_valid hinv harmed ⟨halive, hgen⟩]
  exact mem_removeEntry.mpr ⟨hmem, Or.inl hid⟩

theorem subUnbind_repeat (slot : Slot) (s : State) :
    subUnbindState slot (subUnbindState slot s).1 =
      ((subUnbindState slot s).1, .ok) := by
  let s1 := (subUnbindState slot s).1
  have h : (s1.subLeases slot).armed = false := subUnbindState_armed_false slot s
  change subUnbindState slot s1 = (s1, .ok)
  dsimp only [subUnbindState]
  rw [if_pos (by simp [h])]

theorem installUnbindState_armed_false (slot : Slot) (s : State) :
    ((installUnbindState slot s).1.installLeases slot).armed = false := by
  dsimp only [installUnbindState]
  by_cases h : (s.installLeases slot).armed = true
  · rw [if_neg (by simp [h])]
    by_cases hm :
        (s.rt.alive && (s.installLeases slot).ownerGen == s.rt.gen) = true
    · rw [if_pos hm]
      dsimp only
      simp [Function.update]
    · rw [if_neg hm]
      dsimp only
      simp [Function.update]
  · rw [if_pos (by simp [h])]
    simpa using h

theorem installUnbind_repeat (slot : Slot) (s : State) :
    installUnbindState slot (installUnbindState slot s).1 =
      ((installUnbindState slot s).1, .ok) := by
  let s1 := (installUnbindState slot s).1
  have h : (s1.installLeases slot).armed = false := installUnbindState_armed_false slot s
  change installUnbindState slot s1 = (s1, .ok)
  dsimp only [installUnbindState]
  rw [if_pos (by simp [h])]

theorem watchUnbindState_armed_false (slot : Slot) (s : State) :
    ((watchUnbindState slot s).1.watchLeases slot).armed = false := by
  dsimp only [watchUnbindState]
  by_cases h : (s.watchLeases slot).armed = true
  · rw [if_neg (by simp [h])]
    by_cases hm :
        (s.bd.alive && (s.watchLeases slot).ownerGen == s.bd.gen) = true
    · rw [if_pos hm]
      dsimp only
      cases hc : s.bd.current with
      | none => simp [Function.update]
      | some w =>
          dsimp only
          split_ifs <;> simp [Function.update]
    · rw [if_neg hm]
      dsimp only
      simp [Function.update]
  · rw [if_pos (by simp [h])]
    simpa using h

theorem watchUnbind_repeat (slot : Slot) (s : State) :
    watchUnbindState slot (watchUnbindState slot s).1 =
      ((watchUnbindState slot s).1, .ok) := by
  let s1 := (watchUnbindState slot s).1
  have h : (s1.watchLeases slot).armed = false := watchUnbindState_armed_false slot s
  change watchUnbindState slot s1 = (s1, .ok)
  dsimp only [watchUnbindState]
  rw [if_pos (by simp [h])]

/-! ## Raw aggregate unsubscribe -/

theorem rawUnsubscribeAgg_success_eq {s s' : State} {tok handler : Nat}
    (h : rawUnsubscribeAgg tok handler s = (s', .ok)) :
    ∃ inst, s.rt.alive = true ∧ s.rt.installed = some inst ∧
      inst.active = true ∧ inst.token = tok ∧
      s' = { s with rt := { s.rt with entries := removeHandler s.rt.entries tok handler } } := by
  unfold rawUnsubscribeAgg at h
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true] at h
    cases hi : s.rt.installed with
    | none => simp [hi] at h
    | some inst =>
        simp only [hi] at h
        by_cases hc : (inst.active && inst.token == tok) = true
        · simp only [hc, if_true] at h
          by_cases hany :
              (s.rt.entries.any (fun e => e.handler == handler && e.token == tok)) = true
          · simp [hany] at h
            refine ⟨inst, halive, rfl, ?_, ?_, ?_⟩
            · exact (by simpa [Bool.and_eq_true, beq_iff_eq] using hc : inst.active = true ∧ inst.token = tok).1
            · exact (by simpa [Bool.and_eq_true, beq_iff_eq] using hc : inst.active = true ∧ inst.token = tok).2
            · simpa [halive, hi] using h.symm
          · simp [hany] at h
        · simp [hc] at h
  · simp [halive] at h

theorem rawUnsubscribeAgg_success_entries {s s' : State} {tok handler : Nat}
    (h : rawUnsubscribeAgg tok handler s = (s', .ok)) :
    s'.rt.entries = removeHandler s.rt.entries tok handler ∧
    s'.rt.installed = s.rt.installed ∧ s'.bd = s.bd := by
  rcases rawUnsubscribeAgg_success_eq h with ⟨inst, halive, hinst, hactive, htoken, rfl⟩
  simp [halive, hinst]

theorem rawUnsubscribeAgg_success_preserves_other {s s' : State}
    {tok handler : Nat} {e : Entry}
    (h : rawUnsubscribeAgg tok handler s = (s', .ok))
    (hh : e.handler ≠ handler) :
    e ∈ s'.rt.entries ↔ e ∈ s.rt.entries := by
  rw [(rawUnsubscribeAgg_success_entries h).1]
  rw [mem_removeHandler]
  constructor
  · intro hc; exact hc.1
  · intro hc; exact ⟨hc, Or.inl hh⟩

/-! ## Install success, freshness and conflict -/

theorem installState_success_eq {s s' : State} {slot : Slot} {caps : List Nat}
    {tok : Nat} (h : installState slot caps s = (s', .okToken tok)) :
    s.rt.alive = true ∧ caps ≠ [] ∧ s.rt.installed = none ∧
    (s.installLeases slot).armed = false ∧
    tok = s.rt.lastToken + 1 ∧
    s' = { s with
      rt := { s.rt with
        installed := some { token := tok, caps := caps, active := true }
        entries := []
        lastToken := tok }
      installLeases := Function.update s.installLeases slot
        { armed := true, token := tok, ownerGen := s.rt.gen } } := by
  unfold installState at h
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true] at h
    by_cases hcaps : caps.isEmpty = true
    · simp [hcaps] at h
    · simp only [hcaps] at h
      cases hi : s.rt.installed with
      | some inst => simp [hi] at h
      | none =>
          simp only [hi] at h
          by_cases hslot : (s.installLeases slot).armed = true
          · simp [hslot] at h
          · simp only [hslot] at h
            injection h with hstate hreply
            have htok : tok = s.rt.lastToken + 1 := by
              injection hreply with h
              omega
            refine ⟨halive, ?_, rfl, by simpa using hslot, htok, ?_⟩
            · intro hnil
              exact hcaps (by simpa [hnil])
            · simpa [halive, htok] using hstate.symm
  · simp [halive] at h

theorem installState_success_fresh {s s' : State} {slot : Slot} {caps : List Nat}
    {tok : Nat} (hinv : Inv s)
    (h : installState slot caps s = (s', .okToken tok)) :
    tok = s.rt.lastToken + 1 ∧ s'.rt.lastToken = tok ∧
    ∀ old, s.rt.installed = some old → old.token < tok := by
  rcases installState_success_eq h with
    ⟨halive, hcaps, hnone, hslot, htok, rfl⟩
  rcases hinv with ⟨hrt, hbd, hlea⟩
  rcases hrt with ⟨hgen, hinst, hnoneI, htokI, hnodup, hbound, hdead⟩
  refine ⟨htok, by simp [htok], ?_⟩
  intro old hold
  have hle : old.token ≤ s.rt.lastToken := (hinst old hold).2.2.1
  omega

theorem watchState_conflict {s : State} (hinv : Inv s) (slot : Slot)
    (callback : Nat) {old : Watch} (hcur : s.bd.current = some old) :
    watchState slot callback s = (s, .conflict) := by
  rcases hinv with ⟨hrt, hbd, hlea⟩
  rcases hbd with ⟨hgen, hcurInv, hdead⟩
  have halive : s.bd.alive = true := by
    by_contra h
    have hfalse : s.bd.alive = false := by simpa using h
    have := hdead hfalse
    rw [hcur] at this
    simp at this
  unfold watchState
  simp [halive, hcur]

theorem watchState_success_eq {s s' : State} {slot : Slot} {callback wid : Nat}
    (h : watchState slot callback s = (s', .okWatch wid)) :
    s.bd.alive = true ∧ s.bd.current = none ∧
    (s.watchLeases slot).armed = false ∧
    wid = s.bd.lastWatch + 1 ∧
    s' = { s with
      bd := { s.bd with
        current := some { watchId := wid, callback := callback }
        lastWatch := wid }
      watchLeases := Function.update s.watchLeases slot
        { armed := true, watchId := wid, ownerGen := s.bd.gen } } := by
  unfold watchState at h
  by_cases halive : s.bd.alive = true
  · simp only [halive, if_true] at h
    cases hc : s.bd.current with
    | some old => simp [hc] at h
    | none =>
        simp only [hc] at h
        by_cases hslot : (s.watchLeases slot).armed = true
        · simp [hslot] at h
        · simp only [hslot] at h
          injection h with hstate hreply
          have hwid : wid = s.bd.lastWatch + 1 := by
            injection hreply with h
            omega
          refine ⟨halive, rfl, by simpa using hslot, hwid, ?_⟩
          simpa [halive, hwid] using hstate.symm
  · simp [halive] at h

theorem watchState_success_fresh {s s' : State} {slot : Slot} {callback wid : Nat}
    (_hinv : Inv s) (h : watchState slot callback s = (s', .okWatch wid)) :
    wid = s.bd.lastWatch + 1 ∧ s'.bd.lastWatch = wid ∧
    ∃ w, s'.bd.current = some w ∧ w.watchId = wid ∧ w.callback = callback := by
  rcases watchState_success_eq h with ⟨halive, hcur, hslot, hwid, rfl⟩
  refine ⟨hwid, by simp [hwid], ?_⟩
  exact ⟨{ watchId := wid, callback := callback }, rfl, rfl, rfl⟩

/-! ## Subscribe success and entry-id freshness -/

theorem subscribeState_success_eq {s s' : State} {slot : Slot}
    {tok cap handler eid : Nat}
    (h : subscribeState slot tok cap handler s = (s', .okEntry eid)) :
    s.rt.alive = true ∧
    ∃ inst, s.rt.installed = some inst ∧ inst.active = true ∧
      inst.token = tok ∧ cap ∈ inst.caps ∧
      (s.subLeases slot).armed = false ∧
      eid = s.rt.lastEntry + 1 ∧
      s' = { s with
        rt := { s.rt with
          entries := s.rt.entries ++
            [{ entryId := eid, token := tok, cap := cap, handler := handler }]
          lastEntry := eid }
        subLeases := Function.update s.subLeases slot
          { armed := true, token := tok, entryId := eid, ownerGen := s.rt.gen } } := by
  unfold subscribeState at h
  by_cases halive : s.rt.alive = true
  · simp only [halive, if_true] at h
    cases hi : s.rt.installed with
    | none => simp [hi] at h
    | some inst =>
        simp [hi] at h
        by_cases hcond : (inst.active = true ∧ inst.token = tok) ∧ cap ∈ inst.caps
        · rw [if_pos hcond] at h
          by_cases hslot : (s.subLeases slot).armed = true
          · simp [hslot] at h
          · rw [if_neg hslot] at h
            injection h with hstate hreply
            have heid : eid = s.rt.lastEntry + 1 := by
              injection hreply with h
              omega
            refine ⟨halive, inst, rfl, hcond.1.1, hcond.1.2, hcond.2,
              by simpa using hslot, heid, ?_⟩
            simpa [halive, hi, heid] using hstate.symm
        · rw [if_neg hcond] at h
          simp at h
  · simp [halive] at h

theorem subscribeState_success_fresh {s s' : State} {slot : Slot}
    {tok cap handler eid : Nat} (hinv : Inv s)
    (h : subscribeState slot tok cap handler s = (s', .okEntry eid)) :
    eid = s.rt.lastEntry + 1 ∧ s'.rt.lastEntry = eid ∧
    ∀ e ∈ s.rt.entries, e.entryId < eid := by
  rcases subscribeState_success_eq h with
    ⟨halive, inst, hinst, hactive, htoken, hcap, hslot, heid, rfl⟩
  rcases hinv with ⟨hrt, hbd, hlea⟩
  rcases hrt with ⟨hgen, hinstI, hnone, htok, hnodup, hbound, hdead⟩
  refine ⟨heid, by simp [heid], ?_⟩
  intro e he
  have hle := (hbound e he).2
  omega

/-! ## Owner-generation isolation, stale tokens and late leases -/

theorem installUnbindState_ownerGen_ne_no_effect {s : State} {slot : Slot}
    (hgen : (s.installLeases slot).ownerGen ≠ s.rt.gen) :
    (installUnbindState slot s).1.rt = s.rt := by
  dsimp only [installUnbindState]
  by_cases harm : (s.installLeases slot).armed = true
  · rw [if_neg (by simp [harm])]
    by_cases hm :
        (s.rt.alive && (s.installLeases slot).ownerGen == s.rt.gen) = true
    · exfalso
      have hprop : s.rt.alive = true ∧ (s.installLeases slot).ownerGen = s.rt.gen := by
        simpa [Bool.and_eq_true, beq_iff_eq] using hm
      exact hgen hprop.2
    · rw [if_neg hm]
  · rw [if_pos (by simp [harm])]

theorem subUnbindState_ownerGen_ne_no_effect {s : State} {slot : Slot}
    (hgen : (s.subLeases slot).ownerGen ≠ s.rt.gen) :
    (subUnbindState slot s).1.rt = s.rt := by
  dsimp only [subUnbindState]
  by_cases harm : (s.subLeases slot).armed = true
  · rw [if_neg (by simp [harm])]
    by_cases hm :
        (s.rt.alive && (s.subLeases slot).ownerGen == s.rt.gen) = true
    · exfalso
      have hprop : s.rt.alive = true ∧ (s.subLeases slot).ownerGen = s.rt.gen := by
        simpa [Bool.and_eq_true, beq_iff_eq] using hm
      exact hgen hprop.2
    · rw [if_neg hm]
  · rw [if_pos (by simp [harm])]

theorem watchUnbindState_ownerGen_ne_no_effect {s : State} {slot : Slot}
    (hgen : (s.watchLeases slot).ownerGen ≠ s.bd.gen) :
    (watchUnbindState slot s).1.bd = s.bd := by
  dsimp only [watchUnbindState]
  by_cases harm : (s.watchLeases slot).armed = true
  · rw [if_neg (by simp [harm])]
    by_cases hm :
        (s.bd.alive && (s.watchLeases slot).ownerGen == s.bd.gen) = true
    · exfalso
      have hprop : s.bd.alive = true ∧ (s.watchLeases slot).ownerGen = s.bd.gen := by
        simpa [Bool.and_eq_true, beq_iff_eq] using hm
      exact hgen hprop.2
    · rw [if_neg hm]
  · rw [if_pos (by simp [harm])]

theorem installUnbindState_stale_token_rt {s : State} {slot : Slot} {inst : Install}
    (halive : s.rt.alive = true)
    (harmed : (s.installLeases slot).armed = true)
    (hgen : (s.installLeases slot).ownerGen = s.rt.gen)
    (hcur : s.rt.installed = some inst)
    (hne : (s.installLeases slot).token ≠ inst.token) :
    (installUnbindState slot s).1.rt = s.rt := by
  dsimp only [installUnbindState]
  rw [if_neg (by simp [harmed])]
  have hcond :
      (s.rt.alive && (s.installLeases slot).ownerGen == s.rt.gen) = true := by
    simp [halive, hgen]
  rw [if_pos hcond]
  dsimp only
  have hraw : (rawUninstall (s.installLeases slot).token s).1.rt = s.rt := by
    unfold rawUninstall
    by_cases hali : s.rt.alive = true
    · simp only [hali, if_true]
      rw [hcur]
      dsimp only
      have hnotB :
          ¬ ((inst.active && inst.token == (s.installLeases slot).token) = true) := by
        intro hb
        have hp : inst.active = true ∧ inst.token = (s.installLeases slot).token := by
          simpa [Bool.and_eq_true, beq_iff_eq] using hb
        exact hne hp.2.symm
      rw [if_neg hnotB]
    · simp [hali]
  simp [hraw]

theorem watchUnbindState_stale_watch_bd {s : State} {slot : Slot} {w : Watch}
    (halive : s.bd.alive = true)
    (harmed : (s.watchLeases slot).armed = true)
    (hgen : (s.watchLeases slot).ownerGen = s.bd.gen)
    (hcur : s.bd.current = some w)
    (hne : w.watchId ≠ (s.watchLeases slot).watchId) :
    (watchUnbindState slot s).1.bd = s.bd := by
  dsimp only [watchUnbindState]
  rw [if_neg (by simp [harmed])]
  have hcond :
      (s.bd.alive && (s.watchLeases slot).ownerGen == s.bd.gen) = true := by
    simp [halive, hgen]
  rw [if_pos hcond]
  dsimp only
  simp [hcur, hne]

theorem teardownRuntime_clears {s : State} (halive : s.rt.alive = true) :
    (teardownRuntimeState s).1.rt.alive = false ∧
    (teardownRuntimeState s).1.rt.installed = none ∧
    (teardownRuntimeState s).1.rt.entries = [] := by
  simp [teardownRuntimeState, halive]

theorem newRuntime_generation_inc {s : State} (hdead : s.rt.alive = false) :
    (newRuntimeState s).1.rt.alive = true ∧
    (newRuntimeState s).1.rt.gen = s.rt.gen + 1 ∧
    (newRuntimeState s).1.rt.installed = none ∧
    (newRuntimeState s).1.rt.entries = [] := by
  simp [newRuntimeState, hdead]

theorem teardownBinding_clears {s : State} (halive : s.bd.alive = true) :
    (teardownBindingState s).1.bd.alive = false ∧
    (teardownBindingState s).1.bd.current = none := by
  simp [teardownBindingState, halive]

theorem newBinding_generation_inc {s : State} (hdead : s.bd.alive = false) :
    (newBindingState s).1.bd.alive = true ∧
    (newBindingState s).1.bd.gen = s.bd.gen + 1 ∧
    (newBindingState s).1.bd.current = none := by
  simp [newBindingState, hdead]

theorem rawUnwatch_idempotent (s : State) :
    rawUnwatch (rawUnwatch s).1 = ((rawUnwatch s).1, .ok) := by
  let s1 := (rawUnwatch s).1
  change rawUnwatch s1 = (s1, .ok)
  unfold rawUnwatch
  by_cases halive : s.bd.alive = true
  · cases hc : s.bd.current with
    | none =>
        simp [s1, rawUnwatch, halive, hc]
    | some w =>
        simp [s1, rawUnwatch, halive, hc]
  · simp [s1, rawUnwatch, halive]

/-! ## Move construction/assignment: source empties, destination owns -/

theorem moveInstallState_effect {s : State} {src dst : Slot} (hne : src ≠ dst)
    (hdst : (s.installLeases dst).armed = false) :
    (moveInstallState src dst s).1.rt = s.rt ∧
    (moveInstallState src dst s).1.bd = s.bd ∧
    (moveInstallState src dst s).1.installLeases dst = s.installLeases src ∧
    ((moveInstallState src dst s).1.installLeases src).armed = false := by
  dsimp only [moveInstallState, installUnbindState]
  rw [if_neg hne]
  simp [hdst, Function.update, hne]

theorem moveInstall_then_source_destroy {s : State} {src dst : Slot}
    (hne : src ≠ dst) (hdst : (s.installLeases dst).armed = false) :
    installDestroyState src (moveInstallState src dst s).1 =
      ((moveInstallState src dst s).1, .ok) := by
  let s1 := (moveInstallState src dst s).1
  have h : ((s1.installLeases src).armed = false) :=
    (moveInstallState_effect hne hdst).2.2.2
  change installDestroyState src s1 = (s1, .ok)
  simp [installDestroyState, installUnbindState, h]

theorem moveSubState_effect {s : State} {src dst : Slot} (hne : src ≠ dst)
    (hdst : (s.subLeases dst).armed = false) :
    (moveSubState src dst s).1.rt = s.rt ∧
    (moveSubState src dst s).1.bd = s.bd ∧
    (moveSubState src dst s).1.subLeases dst = s.subLeases src ∧
    ((moveSubState src dst s).1.subLeases src).armed = false := by
  dsimp only [moveSubState, subUnbindState]
  rw [if_neg hne]
  simp [hdst, Function.update, hne]

theorem moveSub_then_source_destroy {s : State} {src dst : Slot}
    (hne : src ≠ dst) (hdst : (s.subLeases dst).armed = false) :
    subDestroyState src (moveSubState src dst s).1 =
      ((moveSubState src dst s).1, .ok) := by
  let s1 := (moveSubState src dst s).1
  have h : ((s1.subLeases src).armed = false) :=
    (moveSubState_effect hne hdst).2.2.2
  change subDestroyState src s1 = (s1, .ok)
  simp [subDestroyState, subUnbindState, h]

theorem moveWatchState_effect {s : State} {src dst : Slot} (hne : src ≠ dst)
    (hdst : (s.watchLeases dst).armed = false) :
    (moveWatchState src dst s).1.rt = s.rt ∧
    (moveWatchState src dst s).1.bd = s.bd ∧
    (moveWatchState src dst s).1.watchLeases dst = s.watchLeases src ∧
    ((moveWatchState src dst s).1.watchLeases src).armed = false := by
  dsimp only [moveWatchState, watchUnbindState]
  rw [if_neg hne]
  simp [hdst, Function.update, hne]

theorem moveWatch_then_source_destroy {s : State} {src dst : Slot}
    (hne : src ≠ dst) (hdst : (s.watchLeases dst).armed = false) :
    watchDestroyState src (moveWatchState src dst s).1 =
      ((moveWatchState src dst s).1, .ok) := by
  let s1 := (moveWatchState src dst s).1
  have h : ((s1.watchLeases src).armed = false) :=
    (moveWatchState_effect hne hdst).2.2.2
  change watchDestroyState src s1 = (s1, .ok)
  simp [watchDestroyState, watchUnbindState, h]

/-! ## Direct late-lease corollaries after owner re-creation -/

theorem old_installLease_after_newRuntime_no_effect {s : State} {slot : Slot}
    (hdead : s.rt.alive = false)
    (howner : (s.installLeases slot).ownerGen = s.rt.gen) :
    (installUnbindState slot (newRuntimeState s).1).1.rt =
      (newRuntimeState s).1.rt := by
  apply installUnbindState_ownerGen_ne_no_effect
  simp [newRuntimeState, hdead, howner]

theorem old_subLease_after_newRuntime_no_effect {s : State} {slot : Slot}
    (hdead : s.rt.alive = false)
    (howner : (s.subLeases slot).ownerGen = s.rt.gen) :
    (subUnbindState slot (newRuntimeState s).1).1.rt =
      (newRuntimeState s).1.rt := by
  apply subUnbindState_ownerGen_ne_no_effect
  simp [newRuntimeState, hdead, howner]

theorem old_watchLease_after_newBinding_no_effect {s : State} {slot : Slot}
    (hdead : s.bd.alive = false)
    (howner : (s.watchLeases slot).ownerGen = s.bd.gen) :
    (watchUnbindState slot (newBindingState s).1).1.bd =
      (newBindingState s).1.bd := by
  apply watchUnbindState_ownerGen_ne_no_effect
  simp [newBindingState, hdead, howner]

end Leases
