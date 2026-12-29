import Unified.Invariant
import Unified.ActionLemmas

set_option linter.unusedSectionVars false

/-!
# Single-step preservation of the unified invariant

Every command (including failed, rejected, stale and bound-exhausted calls)
preserves `Inv`.  The final section lifts this to CSLib `TrInv`/`MTrInv` and
arbitrary finite executions.
-/

namespace Unified

open Composition
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Update helpers -/

theorem update_apply_self {α β : Type*} [DecidableEq α] (f : α → β) (a : α) (b : β) :
    Function.update f a b a = b := by simp

theorem update_apply_ne {α β : Type*} [DecidableEq α] (f : α → β) {a a' : α} (b : β)
    (h : a' ≠ a) : Function.update f a b a' = f a' := by
  simp [Function.update, h]

theorem updateOwner_apply_same {P R : Type*} [DecidableEq P] [DecidableEq R]
    (o : P → R → Nat) (p : P) (r : R) (v : Nat) :
    updateOwner o p r v p r = v := by
  simp [updateOwner]

theorem updateOwner_apply_ne_p {P R : Type*} [DecidableEq P] [DecidableEq R]
    (o : P → R → Nat) {p p' : P} (r : R) (v : Nat) (h : p' ≠ p) :
    updateOwner o p r v p' r = o p' r := by
  simp [updateOwner, h]

theorem updateOwner_apply_ne_r {P R : Type*} [DecidableEq P] [DecidableEq R]
    (o : P → R → Nat) (p : P) {r r' : R} (v : Nat) (h : r' ≠ r) :
    updateOwner o p r v p r' = o p r' := by
  simp [updateOwner, Function.update, h]

/-! ## Frame lemmas for unchanged invariant components -/

theorem SessionInv.frame {cfg : Config} {s t : State P R S J Op Sigma}
    (h : SessionInv cfg s)
    (hsess : t.sessGen = s.sessGen) (hact : t.active = s.active)
    (hown : t.owner = s.owner) (hdrain : t.draining = s.draining)
    (hdead : t.dead = s.dead) (hlw : t.lastWriter = s.lastWriter) :
    SessionInv cfg t := by
  rcases h with ⟨h1, h2, h3, h4, h5, h6, h7, h8, h9, h10⟩
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro p; simpa [hsess] using h1 p
  · intro p; simpa [hsess, hact] using h2 p
  · intro p r hown'; simpa [hact, hown] using h3 p r (by simpa [hown] using hown')
  · intro p g hmem; simpa [hsess, hdrain] using h4 p g (by simpa [hdrain] using hmem)
  · intro p g hmem; simpa [hsess, hdead] using h5 p g (by simpa [hdead] using hmem)
  · intro p g hmem hmem'
    exact h6 p g (by simpa [hdrain] using hmem) (by simpa [hdead] using hmem')
  · intro p hact' hmem
    have hact'' : s.active p ≠ 0 := by simpa [hact] using hact'
    have hmem' : s.active p ∈ s.draining p := by simpa [hact, hdrain] using hmem
    exact h7 p hact'' hmem'
  · intro p hact' hmem
    have hact'' : s.active p ≠ 0 := by simpa [hact] using hact'
    have hmem' : s.active p ∈ s.dead p := by simpa [hact, hdead] using hmem
    exact h8 p hact'' hmem'
  · intro p g hg hle
    have hle' : g ≤ s.sessGen p := by simpa [hsess] using hle
    rcases h9 p g hg hle' with hA | hD | hDd
    · exact Or.inl (by simpa [hact] using hA)
    · exact Or.inr (Or.inl (by simpa [hdrain] using hD))
    · exact Or.inr (Or.inr (by simpa [hdead] using hDd))
  · intro p hne
    have hne' : s.lastWriter p ≠ 0 := by simpa [hlw] using hne
    exact by simpa [hlw, hact] using h10 p hne'

theorem HandleInv.frame {cfg : Config} {s t : State P R S J Op Sigma}
    (h : HandleInv cfg s)
    (hlive : t.live = s.live) (hgen : t.gen = s.gen) (hepoch : t.epoch = s.epoch)
    (hlw : t.handleLastWrite = s.handleLastWrite) : HandleInv cfg t := by
  rcases h with ⟨h1, h2, h3, h4⟩
  refine ⟨?_, ?_, ?_, ?_⟩
  · intro slot; simpa [hgen] using h1 slot
  · simpa [hepoch] using h2
  · intro slot hl; simpa [hlive, hgen] using h3 slot (by simpa [hlive] using hl)
  · intro hd hw
    have hw' : s.handleLastWrite = some hd := by simpa [hlw] using hw
    have hv := h4 hd hw'
    simpa [ValidHandle, hlive, hgen, hepoch] using hv

theorem JobInv.frame {cfg : Config} {s t : State P R S J Op Sigma}
    (h : JobInv cfg s)
    (ht : t.jobTicket = s.jobTicket) (hst : t.jobState = s.jobState)
    (hog : t.jobOwnerGen = s.jobOwnerGen) (hpl : t.jobPlugin = s.jobPlugin)
    (hpay : t.jobPayload = s.jobPayload) (hsess : ∀ p, s.sessGen p ≤ t.sessGen p) :
    JobInv cfg t := by
  rcases h with ⟨h1, h2, h3, h4, h5, h6⟩
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro j; simpa [ht] using h1 j
  · intro j hne
    have hne' : s.jobState j ≠ idle := by simpa [hst] using hne
    simpa [ht] using h2 j hne'
  · intro j; simpa [hst, hog] using h3 j
  · intro j hne
    have hne' : s.jobState j ≠ idle := by simpa [hst] using hne
    rcases h4 j hne' with ⟨hpos, hbound⟩
    have hle : s.sessGen (s.jobPlugin j) ≤ t.sessGen (t.jobPlugin j) := by
      simpa [hpl] using hsess (s.jobPlugin j)
    exact ⟨by simpa [hog] using hpos, by simpa [hog] using le_trans hbound hle⟩
  · intro j hne
    have hne' : s.jobState j ≠ done := by simpa [hst] using hne
    simpa [hpay] using h5 j hne'
  · intro j hd
    have hd' : s.jobState j = done := by simpa [hst] using hd
    obtain ⟨op, hop⟩ := h6 j hd'
    exact ⟨op, by simpa [hpay] using hop⟩

theorem GhostInv.frame {s t : State P R S J Op Sigma}
    (h : GhostInv s)
    (htk : t.jobTicket = s.jobTicket) (hst : t.jobState = s.jobState)
    (hct : t.confirmedTicket = s.confirmedTicket) (hsp : t.sealedPayload = s.sealedPayload)
    (hpay : t.jobPayload = s.jobPayload) : GhostInv t := by
  rcases h with ⟨h1, h2⟩
  refine ⟨?_, ?_⟩
  · intro j hd
    have hd' : s.jobState j = done := by simpa [hst] using hd
    rcases h1 j hd' with ⟨hc, hp⟩
    exact ⟨by simpa [hct, htk] using hc, by simpa [hpay, hsp] using hp⟩
  · intro j hne
    have hne' : s.jobState j ≠ done := by simpa [hst] using hne
    rcases h2 j hne' with ⟨hs, hc⟩
    exact ⟨by simpa [hsp] using hs, by simpa [hct] using hc⟩

theorem CommitInv.frame {s t : State P R S J Op Sigma}
    (h : CommitInv s)
    (hlc : t.lastCommit = s.lastCommit) (hact : t.active = s.active)
    (hlive : t.live = s.live) (hgen : t.gen = s.gen) (hepoch : t.epoch = s.epoch) :
    CommitInv t := by
  rcases h with ⟨h1⟩
  refine ⟨?_⟩
  intro p g hd hw
  have hw' : s.lastCommit = some (p, g, hd) := by simpa [hlc] using hw
  rcases h1 p g hd hw' with ⟨hp, ha, hv⟩
  refine ⟨hp, ?_, ?_⟩
  · simpa [hact] using ha
  · simpa [ValidHandle, hlive, hgen, hepoch] using hv

theorem SessionInv.lastWriter_frame {cfg : Config} {s t : State P R S J Op Sigma}
    (h : SessionInv cfg s) {p : P} {g : Nat}
    (hsess : t.sessGen = s.sessGen) (hact : t.active = s.active)
    (hown : t.owner = s.owner) (hdrain : t.draining = s.draining)
    (hdead : t.dead = s.dead)
    (hlw : t.lastWriter = Function.update s.lastWriter p g)
    (_hgpos : 0 < g) (hga : g = s.active p) : SessionInv cfg t := by
  rcases h with ⟨h1, h2, h3, h4, h5, h6, h7, h8, h9, h10⟩
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro q; simpa [hsess] using h1 q
  · intro q; simpa [hsess, hact] using h2 q
  · intro q r hown'; simpa [hact, hown] using h3 q r (by simpa [hown] using hown')
  · intro q g' hmem; simpa [hsess, hdrain] using h4 q g' (by simpa [hdrain] using hmem)
  · intro q g' hmem; simpa [hsess, hdead] using h5 q g' (by simpa [hdead] using hmem)
  · intro q g' hmem hmem'
    exact h6 q g' (by simpa [hdrain] using hmem) (by simpa [hdead] using hmem')
  · intro q hact' hmem
    have hact'' : s.active q ≠ 0 := by simpa [hact] using hact'
    have hmem' : s.active q ∈ s.draining q := by simpa [hact, hdrain] using hmem
    exact h7 q hact'' hmem'
  · intro q hact' hmem
    have hact'' : s.active q ≠ 0 := by simpa [hact] using hact'
    have hmem' : s.active q ∈ s.dead q := by simpa [hact, hdead] using hmem
    exact h8 q hact'' hmem'
  · intro q g' hg0 hle
    have hle' : g' ≤ s.sessGen q := by simpa [hsess] using hle
    rcases h9 q g' hg0 hle' with hA | hD | hDd
    · exact Or.inl (by simpa [hact] using hA)
    · exact Or.inr (Or.inl (by simpa [hdrain] using hD))
    · exact Or.inr (Or.inr (by simpa [hdead] using hDd))
  · intro q hne
    by_cases hq : q = p
    · subst hq
      have hv : t.lastWriter q = g := by simp [hlw]
      rw [hv]
      simpa [hact] using hga
    · have htq : t.lastWriter q = s.lastWriter q := by
        simp [hlw, Function.update, hq]
      have hne' : s.lastWriter q ≠ 0 := by simpa [htq] using hne
      have hcur := h10 q hne'
      simpa [htq, hact] using hcur

theorem HandleInv.setLastWrite {cfg : Config} {s t : State P R S J Op Sigma}
    (h : HandleInv cfg s) (hd : Handle S)
    (hlive : t.live = s.live) (hgen : t.gen = s.gen) (hepoch : t.epoch = s.epoch)
    (hlw : t.handleLastWrite = some hd) (hv : ValidHandle hd s) : HandleInv cfg t := by
  rcases h with ⟨h1, h2, h3, h4⟩
  refine ⟨?_, ?_, ?_, ?_⟩
  · intro slot; simpa [hgen] using h1 slot
  · simpa [hepoch] using h2
  · intro slot hl; simpa [hlive, hgen] using h3 slot (by simpa [hlive] using hl)
  · intro h' hw
    rw [hlw] at hw
    cases hw
    simpa [ValidHandle, hlive, hgen, hepoch] using hv

theorem CommitInv.setLastCommit {s t : State P R S J Op Sigma}
    {p : P} {g : Nat} {hd : Handle S}
    (hlc : t.lastCommit = some (p, g, hd))
    (hact : t.active = s.active) (hlive : t.live = s.live)
    (hgen : t.gen = s.gen) (hepoch : t.epoch = s.epoch)
    (hpos : 0 < g) (ha : s.active p = g) (hv : ValidHandle hd s) : CommitInv t := by
  refine ⟨?_⟩
  intro p' g' h' hw
  rw [hlc] at hw
  simp only [Option.some.injEq, Prod.mk.injEq] at hw
  rcases hw with ⟨rfl, rfl, rfl⟩
  refine ⟨hpos, ?_, ?_⟩
  · simpa [hact] using ha
  · simpa [ValidHandle, hlive, hgen, hepoch] using hv

/-! ## Individual commands -/

theorem inv_attach (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (h : Inv cfg s) (p : P) (hg : AttachGuard cfg s p) :
    Inv cfg (step cfg commit s (.attach p)) := by
  rw [step, exec_attach_of_guard cfg commit s p hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self]
        have := hg.2.1
        omega
      · simp only [Function.update_of_ne hq]
        exact h.session.sessGen_le q
    · intro q
      by_cases hq : q = p
      · subst hq
        right
        simp
      · simp only [Function.update_of_ne hq]
        exact h.session.active_accounting q
    · intro q r hown
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hown ⊢
        have hcur := h.session.owner_active q r (by simpa using hown)
        omega
      · simp only [Function.update_of_ne hq] at hown ⊢
        exact h.session.owner_active q r hown
    · intro q g hmem
      by_cases hq : q = p
      · subst hq
        have hb := h.session.draining_bound q g hmem
        have := hg.2.1
        simp only [Function.update_self]
        omega
      · simp only [Function.update_of_ne hq]
        exact h.session.draining_bound q g hmem
    · intro q g hmem
      by_cases hq : q = p
      · subst hq
        have hb := h.session.dead_bound q g hmem
        have := hg.2.1
        simp only [Function.update_self]
        omega
      · simp only [Function.update_of_ne hq]
        exact h.session.dead_bound q g hmem
    · intro q g hmem
      by_cases hq : q = p
      · subst hq
        have hb := h.session.draining_bound q g hmem
        exact h.session.draining_dead_disjoint q g hmem
      · exact h.session.draining_dead_disjoint q g hmem
    · intro q hact hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hact hmem
        have hb := h.session.draining_bound q (s.sessGen q + 1) hmem
        omega
      · simp only [Function.update_of_ne hq] at hact hmem
        exact h.session.active_not_draining q hact hmem
    · intro q hact hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hact hmem
        have hb := h.session.dead_bound q (s.sessGen q + 1) hmem
        omega
      · simp only [Function.update_of_ne hq] at hact hmem
        exact h.session.active_not_dead q hact hmem
    · intro q g hg0 hle
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hle
        by_cases hge : g = s.sessGen q + 1
        · left
          simp [hge]
        · have hle' : g ≤ s.sessGen q := by omega
          rcases h.session.accounted q g hg0 hle' with ha | hd | hdd
          · exfalso
            have h0 := hg.1
            omega
          · right; left
            simpa using hd
          · right; right
            simpa using hdd
      · simp only [Function.update_of_ne hq] at hle ⊢
        rcases h.session.accounted q g hg0 hle with ha | hd | hdd
        · exact Or.inl ha
        · exact Or.inr (Or.inl hd)
        · exact Or.inr (Or.inr hdd)
    · intro q hne
      by_cases hq : q = p
      · subst hq
        simp at hne
      · simp only [Function.update_of_ne hq] at hne ⊢
        exact h.session.lastWriter_current q hne
  · exact h.handle.frame rfl rfl rfl rfl
  · exact h.jobs.frame rfl rfl rfl rfl rfl (fun q => by
      by_cases hq : q = p
      · subst hq; simp [Function.update]
      · simp [Function.update, hq])
  · exact h.ghosts.frame rfl rfl rfl rfl rfl
  · refine ⟨?_⟩
    intro p g hh hw
    simp at hw

theorem inv_detachSession (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat)
    (hg : DetachSessionGuard s p g) :
    Inv cfg (step cfg commit s (.detachSession p g)) := by
  rw [step, exec_detachSession_of_guard commit s p g hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.session.sessGen_le
    · intro q
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self]
        left; trivial
      · simp only [Function.update_of_ne hq]
        exact hi.session.active_accounting q
    · intro q r hown
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hown ⊢
        have hown' : s.owner q r ≠ 0 := by
          intro h0
          apply hown
          simp [h0]
        have hcur := hi.session.owner_active q r hown'
        have he : s.owner q r = g := by omega
        simp [he]
      · simp only [Function.update_of_ne hq] at hown ⊢
        exact hi.session.owner_active q r hown
    · intro q g' hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hmem
        rcases Finset.mem_insert.mp hmem with hEq | hOld
        · have hgEq : g = s.sessGen q := by
            rcases hi.session.active_accounting q with h0 | h1
            · omega
            · omega
          exact ⟨by omega, by rw [hEq, hgEq]⟩
        · exact hi.session.draining_bound q g' hOld
      · simp only [Function.update_of_ne hq] at hmem
        exact hi.session.draining_bound q g' hmem
    · intro q g' hmem
      simpa using hi.session.dead_bound q g' hmem
    · intro q g' hmem hmemD
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hmem hmemD
        rcases Finset.mem_insert.mp hmem with hEq | hOld
        · have hm : s.active q ∈ s.dead q := by
            simpa [hg.2, hEq] using hmemD
          exact hi.session.active_not_dead q (by omega) hm
        · exact hi.session.draining_dead_disjoint q g' hOld hmemD
      · simp only [Function.update_of_ne hq] at hmem
        exact hi.session.draining_dead_disjoint q g' hmem hmemD
    · intro q hact hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hact
        exact absurd rfl hact
      · simp only [Function.update_of_ne hq] at hact hmem
        exact hi.session.active_not_draining q hact hmem
    · intro q hact hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hact
        exact absurd rfl hact
      · simp only [Function.update_of_ne hq] at hact
        simp only [Function.update_of_ne hq] at hmem
        exact hi.session.active_not_dead q hact hmem
    · intro q g' hg0 hle
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hle ⊢
        rcases hi.session.accounted q g' hg0 hle with ha | hd | hdd
        · right; left
          rw [ha, hg.2]
          exact Finset.mem_insert_self g _
        · right; left
          exact Finset.mem_insert_of_mem hd
        · right; right
          exact hdd
      · simp only [Function.update_of_ne hq] at hle ⊢
        rcases hi.session.accounted q g' hg0 hle with ha | hd | hdd
        · exact Or.inl ha
        · exact Or.inr (Or.inl hd)
        · exact Or.inr (Or.inr hdd)
    · intro q hne
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hne
        exact absurd rfl hne
      · simp only [Function.update_of_ne hq] at hne ⊢
        exact hi.session.lastWriter_current q hne
  · exact hi.handle.frame rfl rfl rfl rfl
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · refine ⟨?_⟩
    intro p' g' h' hw
    simp at hw

theorem inv_finishDrain (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat)
    (hg : FinishDrainGuard s p g) :
    Inv cfg (step cfg commit s (.finishDrain p g)) := by
  rw [step, exec_finishDrain_of_guard cfg commit s p g hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.session.sessGen_le
    · simpa using hi.session.active_accounting
    · simpa using hi.session.owner_active
    · intro q g' hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hmem
        exact hi.session.draining_bound q g' (Finset.mem_of_mem_erase hmem)
      · simp only [Function.update_of_ne hq] at hmem
        exact hi.session.draining_bound q g' hmem
    · intro q g' hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hmem
        rcases Finset.mem_insert.mp hmem with hEq | hOld
        · subst hEq
          exact hi.session.draining_bound q g' hg.2
        · exact hi.session.dead_bound q g' hOld
      · simp only [Function.update_of_ne hq] at hmem
        exact hi.session.dead_bound q g' hmem
    · intro q g' hmem hmemD
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hmem hmemD
        rcases Finset.mem_insert.mp hmemD with hEq | hOld
        · exact (Finset.mem_erase.mp hmem).1 hEq
        · exact hi.session.draining_dead_disjoint q g'
            (Finset.mem_of_mem_erase hmem) hOld
      · simp only [Function.update_of_ne hq] at hmem hmemD
        exact hi.session.draining_dead_disjoint q g' hmem hmemD
    · intro q hact hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hmem
        exact hi.session.active_not_draining q hact (Finset.mem_of_mem_erase hmem)
      · simp only [Function.update_of_ne hq] at hmem
        exact hi.session.active_not_draining q hact hmem
    · intro q hact hmem
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hmem
        rcases Finset.mem_insert.mp hmem with hEq | hOld
        · have hmem' : s.active q ∈ s.draining q := by
            rw [hEq]; exact hg.2
          exact hi.session.active_not_draining q hact hmem'
        · exact hi.session.active_not_dead q hact hOld
      · simp only [Function.update_of_ne hq] at hmem
        exact hi.session.active_not_dead q hact hmem
    · intro q g' hg0 hle
      by_cases hq : q = p
      · subst hq
        simp only [Function.update_self] at hle ⊢
        rcases hi.session.accounted q g' hg0 hle with ha | hd | hdd
        · exact Or.inl ha
        · by_cases hEq : g' = g
          · right; right; exact Finset.mem_insert.mpr (Or.inl hEq)
          · right; left; exact Finset.mem_erase.mpr ⟨hEq, hd⟩
        · right; right; exact Finset.mem_insert.mpr (Or.inr hdd)
      · simp only [Function.update_of_ne hq] at hle ⊢
        rcases hi.session.accounted q g' hg0 hle with ha | hd | hdd
        · exact Or.inl ha
        · exact Or.inr (Or.inl hd)
        · exact Or.inr (Or.inr hdd)
    · intro q hne
      simpa using hi.session.lastWriter_current q hne
  · exact hi.handle.frame rfl rfl rfl rfl
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · exact hi.commit.frame rfl rfl rfl rfl rfl

theorem inv_register (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat) (r : R)
    (hg : RegisterGuard s p g r) :
    Inv cfg (step cfg commit s (.register p g r)) := by
  rw [step, exec_register_of_guard cfg commit s p g r hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.session.sessGen_le
    · simpa using hi.session.active_accounting
    · intro q r' hown
      by_cases hq : q = p
      · subst hq
        by_cases hr : r' = r
        · subst hr
          simpa [updateOwner] using hg.2.1
        · have hown' : s.owner q r' ≠ 0 := by
            simpa [updateOwner, Function.update, hr] using hown
          have hcur := hi.session.owner_active q r' hown'
          simpa [updateOwner, Function.update, hr] using hcur
      · have hown' : s.owner q r' ≠ 0 := by
          simpa [updateOwner, Function.update, hq] using hown
        have hcur := hi.session.owner_active q r' hown'
        simpa [updateOwner, Function.update, hq] using hcur
    · simpa using hi.session.draining_bound
    · simpa using hi.session.dead_bound
    · simpa using hi.session.draining_dead_disjoint
    · simpa using hi.session.active_not_draining
    · simpa using hi.session.active_not_dead
    · simpa using hi.session.accounted
    · simpa using hi.session.lastWriter_current
  · exact hi.handle.frame rfl rfl rfl rfl
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · exact hi.commit.frame rfl rfl rfl rfl rfl

theorem inv_unregister (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat) (r : R)
    (hg : UnregisterGuard s p g r) :
    Inv cfg (step cfg commit s (.unregister p g r)) := by
  rw [step, exec_unregister_of_guard cfg commit s p g r hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.session.sessGen_le
    · simpa using hi.session.active_accounting
    · intro q r' hown
      by_cases hq : q = p
      · subst hq
        by_cases hr : r' = r
        · subst hr
          simp [updateOwner, Function.update] at hown
        · have hown' : s.owner q r' ≠ 0 := by
            simpa [updateOwner, Function.update, hr] using hown
          have hcur := hi.session.owner_active q r' hown'
          simpa [updateOwner, Function.update, hr] using hcur
      · have hown' : s.owner q r' ≠ 0 := by
          simpa [updateOwner, Function.update, hq] using hown
        have hcur := hi.session.owner_active q r' hown'
        simpa [updateOwner, Function.update, hq] using hcur
    · simpa using hi.session.draining_bound
    · simpa using hi.session.dead_bound
    · simpa using hi.session.draining_dead_disjoint
    · simpa using hi.session.active_not_draining
    · simpa using hi.session.active_not_dead
    · simpa using hi.session.accounted
    · simpa using hi.session.lastWriter_current
  · exact hi.handle.frame rfl rfl rfl rfl
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · exact hi.commit.frame rfl rfl rfl rfl rfl

theorem inv_bind (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (slot : S)
    (hg : BindGuard cfg s slot) :
    Inv cfg (step cfg commit s (.bind slot)) := by
  rw [step, exec_bind_of_guard cfg commit s slot hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.frame rfl rfl rfl rfl rfl rfl
  · refine ⟨?_, ?_, ?_, ?_⟩
    · intro q
      by_cases hq : q = slot
      · subst hq
        simp only [Function.update_self]
        have := hg.2
        omega
      · simp only [Function.update_of_ne hq]
        exact hi.handle.gen_le q
    · simpa using hi.handle.epoch_le
    · intro q hl
      by_cases hq : q = slot
      · subst hq
        simp only [Function.update_self] at hl ⊢
        omega
      · simp only [Function.update_of_ne hq] at hl ⊢
        exact hi.handle.live_pos q hl
    · intro hd hw
      simp at hw
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · refine ⟨?_⟩
    intro p' g' h' hw
    simp at hw

theorem inv_detachHandle (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (slot : S) (g : Nat)
    (hg : DetachHandleGuard s slot g) :
    Inv cfg (step cfg commit s (.detachHandle slot g)) := by
  rw [step, exec_detachHandle_of_guard cfg commit s slot g hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.frame rfl rfl rfl rfl rfl rfl
  · refine ⟨?_, ?_, ?_, ?_⟩
    · simpa using hi.handle.gen_le
    · simpa using hi.handle.epoch_le
    · intro q hl
      by_cases hq : q = slot
      · subst hq
        simp only [Function.update_self] at hl
        simp at hl
      · simp only [Function.update_of_ne hq] at hl
        exact hi.handle.live_pos q hl
    · intro hd hw
      simp at hw
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · refine ⟨?_⟩
    intro p' g' h' hw
    simp at hw

theorem inv_newEpoch (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (hg : NewEpochGuard cfg s) :
    Inv cfg (step cfg commit s .newEpoch) := by
  rw [step, exec_newEpoch_of_guard cfg commit s hg]
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.frame rfl rfl rfl rfl rfl rfl
  · refine ⟨?_, ?_, ?_, ?_⟩
    · simpa using hi.handle.gen_le
    · have hlt : s.epoch < cfg.maxEpoch := hg
      exact Nat.succ_le_of_lt hlt
    · simpa using hi.handle.live_pos
    · intro hd hw
      simp at hw
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · refine ⟨?_⟩
    intro p' g' h' hw
    simp at hw

theorem inv_submit (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat) (h : Handle S)
    (j : J) (hg : SubmitGuard cfg s p g h j) :
    Inv cfg (step cfg commit s (.submit p g h j)) := by
  rw [step, exec_submit_of_guard cfg commit s p g h j hg]
  rcases hg with ⟨hgpos, hgact, hgplug, hgidle, hgvalid, hgticket⟩
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.frame rfl rfl rfl rfl rfl rfl
  · exact hi.handle.frame rfl rfl rfl rfl
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self]
        omega
      · simp only [Function.update_of_ne hq]
        exact hi.jobs.ticket_le q
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self]
        omega
      · simp only [Function.update_of_ne hq] at hne ⊢
        exact hi.jobs.ticket_pos_of_ne_idle q hne
    · intro q
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self]
        have hg0 : g ≠ 0 := by omega
        simp [hg0]
      · simp only [Function.update_of_ne hq]
        exact hi.jobs.idle_iff_ownerGen_zero q
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hne ⊢
        refine ⟨by omega, ?_⟩
        rw [hgplug]
        rcases hi.session.active_accounting p with h0 | h1
        · omega
        · omega
      · simp only [Function.update_of_ne hq] at hne ⊢
        exact hi.jobs.nonidle_owner_bound q hne
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp
      · simp only [Function.update_of_ne hq] at hne ⊢
        exact hi.jobs.payload_none_of_not_done q hne
    · intro q hd
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hd
        simp at hd
      · simp only [Function.update_of_ne hq] at hd ⊢
        exact hi.jobs.done_payload_exists q hd
  · refine ⟨?_, ?_⟩
    · intro q hd
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hd
        simp at hd
      · simp only [Function.update_of_ne hq] at hd ⊢
        exact hi.ghosts.done_ghost q hd
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp
      · simp only [Function.update_of_ne hq] at hne ⊢
        exact hi.ghosts.not_done_ghost q hne
  · exact hi.commit.frame rfl rfl rfl rfl rfl

theorem inv_complete (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (j : J) (ticket : Nat) (payload : Op)
    (hg : CompleteGuard s j ticket) :
    Inv cfg (step cfg commit s (.complete j ticket payload)) := by
  rw [step, exec_complete_of_guard cfg commit s j ticket payload hg]
  rcases hg with ⟨hgpending, hgticket⟩
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.frame rfl rfl rfl rfl rfl rfl
  · exact hi.handle.frame rfl rfl rfl rfl
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.jobs.ticket_le
    · intro q hne
      by_cases hq : q = j
      · subst hq
        have hne' : s.jobState q ≠ idle := by simp [hgpending]
        have hpos := hi.jobs.ticket_pos_of_ne_idle q hne'
        simpa using hpos
      · have hne' : s.jobState q ≠ idle := by simpa [Function.update, hq] using hne
        have hpos := hi.jobs.ticket_pos_of_ne_idle q hne'
        simpa [Function.update, hq] using hpos
    · intro q
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self]
        have hne' : s.jobState q ≠ idle := by simp [hgpending]
        have hne0 := hi.ownerGen_ne_zero_of_ne_idle hne'
        simp [hne0]
      · simp only [Function.update_of_ne hq]
        exact hi.jobs.idle_iff_ownerGen_zero q
    · intro q hne
      by_cases hq : q = j
      · subst hq
        have hne' : s.jobState q ≠ idle := by simp [hgpending]
        have hb := hi.jobs.nonidle_owner_bound q hne'
        simpa using hb
      · have hne' : s.jobState q ≠ idle := by simpa [Function.update, hq] using hne
        have hb := hi.jobs.nonidle_owner_bound q hne'
        simpa [Function.update, hq] using hb
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hne
        exact absurd rfl hne
      · have hne' : s.jobState q ≠ done := by simpa [Function.update, hq] using hne
        have hpay := hi.jobs.payload_none_of_not_done q hne'
        simpa [Function.update, hq] using hpay
    · intro q hd
      by_cases hq : q = j
      · subst hq
        exact ⟨payload, by simp⟩
      · have hd' : s.jobState q = done := by simpa [Function.update, hq] using hd
        obtain ⟨op, hop⟩ := hi.jobs.done_payload_exists q hd'
        exact ⟨op, by simpa [Function.update, hq] using hop⟩
  · refine ⟨?_, ?_⟩
    · intro q hd
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self]
        exact ⟨hgticket.symm, trivial⟩
      · have hd' : s.jobState q = done := by simpa [Function.update, hq] using hd
        have hg' := hi.ghosts.done_ghost q hd'
        simpa [Function.update, hq] using hg'
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hne
        exact absurd rfl hne
      · have hne' : s.jobState q ≠ done := by simpa [Function.update, hq] using hne
        have hg' := hi.ghosts.not_done_ghost q hne'
        simpa [Function.update, hq] using hg'
  · exact hi.commit.frame rfl rfl rfl rfl rfl

theorem inv_reclaimDone (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat) (j : J)
    (hg : ReclaimGuard s p g j) :
    Inv cfg (step cfg commit s (.reclaimDone p g j)) := by
  rw [step, exec_reclaimDone_of_guard cfg commit s p g j hg]
  rcases hg with ⟨hgpos, hgdone, hgplug, hgown⟩
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.frame rfl rfl rfl rfl rfl rfl
  · exact hi.handle.frame rfl rfl rfl rfl
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.jobs.ticket_le
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hne
        exact absurd rfl hne
      · have hne' : s.jobState q ≠ idle := by simpa [Function.update, hq] using hne
        have hpos := hi.jobs.ticket_pos_of_ne_idle q hne'
        simpa [Function.update, hq] using hpos
    · intro q
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self]
      · simp only [Function.update_of_ne hq]
        exact hi.jobs.idle_iff_ownerGen_zero q
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hne
        exact absurd rfl hne
      · have hne' : s.jobState q ≠ idle := by simpa [Function.update, hq] using hne
        have hb := hi.jobs.nonidle_owner_bound q hne'
        simpa [Function.update, hq] using hb
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp
      · have hne' : s.jobState q ≠ done := by simpa [Function.update, hq] using hne
        have hpay := hi.jobs.payload_none_of_not_done q hne'
        simpa [Function.update, hq] using hpay
    · intro q hd
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hd
        exact absurd hd (by decide)
      · have hd' : s.jobState q = done := by simpa [Function.update, hq] using hd
        obtain ⟨op, hop⟩ := hi.jobs.done_payload_exists q hd'
        exact ⟨op, by simpa [Function.update, hq] using hop⟩
  · refine ⟨?_, ?_⟩
    · intro q hd
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hd
        exact absurd hd (by decide)
      · have hd' : s.jobState q = done := by simpa [Function.update, hq] using hd
        have hg' := hi.ghosts.done_ghost q hd'
        simpa [Function.update, hq] using hg'
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp
      · have hne' : s.jobState q ≠ done := by simpa [Function.update, hq] using hne
        have hg' := hi.ghosts.not_done_ghost q hne'
        simpa [Function.update, hq] using hg'
  · exact hi.commit.frame rfl rfl rfl rfl rfl

theorem inv_tryCommit (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat) (j : J)
    (hg : TryCommitGuard s p g j) {op : Op} (hp : s.jobPayload j = some op) :
    Inv cfg (step cfg commit s (.tryCommit p g j)) := by
  rw [step, exec_tryCommit_of_guard cfg commit s p g j hg hp]
  rcases hg with ⟨hgpos, hgact, hgdone, hgplug, hgown, hgvalid, hghas⟩
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.lastWriter_frame rfl rfl rfl rfl rfl rfl hgpos hgact.symm
  · exact hi.handle.setLastWrite (s.jobHandle j) rfl rfl rfl rfl hgvalid
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
    · simpa using hi.jobs.ticket_le
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hne
        exact absurd rfl hne
      · have hne' : s.jobState q ≠ idle := by simpa [Function.update, hq] using hne
        have hpos := hi.jobs.ticket_pos_of_ne_idle q hne'
        simpa [Function.update, hq] using hpos
    · intro q
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self]
      · simp only [Function.update_of_ne hq]
        exact hi.jobs.idle_iff_ownerGen_zero q
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hne
        exact absurd rfl hne
      · have hne' : s.jobState q ≠ idle := by simpa [Function.update, hq] using hne
        have hb := hi.jobs.nonidle_owner_bound q hne'
        simpa [Function.update, hq] using hb
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp
      · have hne' : s.jobState q ≠ done := by simpa [Function.update, hq] using hne
        have hpay := hi.jobs.payload_none_of_not_done q hne'
        simpa [Function.update, hq] using hpay
    · intro q hd
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hd
        exact absurd hd (by decide)
      · have hd' : s.jobState q = done := by simpa [Function.update, hq] using hd
        obtain ⟨op', hop⟩ := hi.jobs.done_payload_exists q hd'
        exact ⟨op', by simpa [Function.update, hq] using hop⟩
  · refine ⟨?_, ?_⟩
    · intro q hd
      by_cases hq : q = j
      · subst hq
        simp only [Function.update_self] at hd
        exact absurd hd (by decide)
      · have hd' : s.jobState q = done := by simpa [Function.update, hq] using hd
        have hg' := hi.ghosts.done_ghost q hd'
        simpa [Function.update, hq] using hg'
    · intro q hne
      by_cases hq : q = j
      · subst hq
        simp
      · have hne' : s.jobState q ≠ done := by simpa [Function.update, hq] using hne
        have hg' := hi.ghosts.not_done_ghost q hne'
        simpa [Function.update, hq] using hg'
  · exact CommitInv.setLastCommit (p := p) (g := g) (hd := s.jobHandle j)
      rfl rfl rfl rfl rfl hgpos hgact hgvalid

theorem inv_tryWrite (cfg : Config) (commit : Op → Sigma → Sigma)
    {s : State P R S J Op Sigma} (hi : Inv cfg s) (p : P) (g : Nat) (h : Handle S)
    (op : Op) (hg : TryWriteGuard cfg s p g h) :
    Inv cfg (step cfg commit s (.tryWrite p g h op)) := by
  rw [step, exec_tryWrite_of_guard cfg commit s p g h op hg]
  rcases hg with ⟨hgen, hgpos, hgact, hgvalid⟩
  dsimp only
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · exact hi.session.lastWriter_frame rfl rfl rfl rfl rfl rfl hgpos hgact.symm
  · exact hi.handle.setLastWrite h rfl rfl rfl rfl hgvalid
  · exact hi.jobs.frame rfl rfl rfl rfl rfl (fun _ => le_rfl)
  · exact hi.ghosts.frame rfl rfl rfl rfl rfl
  · exact CommitInv.setLastCommit (p := p) (g := g) (hd := h)
      rfl rfl rfl rfl rfl hgpos hgact hgvalid

end Unified
