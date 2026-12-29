import Callbacks.ActionLemmas

set_option linter.unusedSectionVars false

/-!
# K1--K6 reachable-state invariant and arbitrary finite executions

`Inv cfg s` bundles the accounting invariants of SPEC section 4:

* `SessionInv`: session generation bound and accounting, resource ownership only for
  the active generation, draining/dead bounds, disjointness and exclusion of the
  active generation;
* `HandleInv`: generation/epoch bounds and live => positive generation;
* `JobInv`: ticket bound, idle iff no owner, payload only on done, done has a
  payload, and captured owner generation bounds;
* `GhostInv`: on done, `confirmedTicket = jobTicket` and
  `jobPayload = sealedPayload`; outside done both diagnostic ghosts are cleared;
* `CommitInv`: `lastCommit = some (p,g,h)` implies a positive current session and
  a currently valid captured handle.

Every command (including every rejected/stuttering call) preserves `Inv`, and the
CSLib `TrInv` / `MTrInv` / `mtrInv_of_trInv` lifting gives the invariant for every
finite execution from `State.init`.
-/

namespace Callbacks

open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

structure SessionInv (cfg : Config Op Sigma) (s : State P R S J Op Sigma) : Prop where
  sessGen_le : ∀ p : P, s.sessGen p ≤ cfg.maxSessGen
  active_accounting : ∀ p : P, s.active p = 0 ∨ s.active p = s.sessGen p
  owner_active : ∀ (p : P) (r : R), s.owner p r ≠ 0 → s.active p = s.owner p r
  draining_bound : ∀ (p : P) (g : Nat), g ∈ s.draining p → 0 < g ∧ g ≤ s.sessGen p
  dead_bound : ∀ (p : P) (g : Nat), g ∈ s.dead p → 0 < g ∧ g ≤ s.sessGen p
  draining_dead_disjoint : ∀ (p : P) (g : Nat), g ∈ s.draining p → g ∉ s.dead p
  active_not_draining : ∀ p : P, s.active p ≠ 0 → s.active p ∉ s.draining p
  active_not_dead : ∀ p : P, s.active p ≠ 0 → s.active p ∉ s.dead p

structure HandleInv (cfg : Config Op Sigma) (s : State P R S J Op Sigma) : Prop where
  gen_le : ∀ slot : S, s.gen slot ≤ cfg.maxSlotGen
  epoch_le : s.epoch ≤ cfg.maxEpoch
  live_pos : ∀ slot : S, s.live slot = true → 0 < s.gen slot

structure JobInv (cfg : Config Op Sigma) (s : State P R S J Op Sigma) : Prop where
  ticket_le : ∀ j : J, s.jobTicket j ≤ cfg.maxTicket
  ticket_pos_of_ne_idle : ∀ j : J, s.jobState j ≠ idle → 0 < s.jobTicket j
  idle_iff_owner_none : ∀ j : J, s.jobState j = idle ↔ s.jobOwner j = none
  payload_none_of_not_done : ∀ j : J, s.jobState j ≠ done → s.jobPayload j = none
  done_payload_exists : ∀ j : J, s.jobState j = done → ∃ op : Op, s.jobPayload j = some op
  owner_bound : ∀ (j : J) (p : P) (g : Nat) (h : Handle S),
    s.jobOwner j = some (p, g, h) → 0 < g ∧ g ≤ s.sessGen p

structure GhostInv (s : State P R S J Op Sigma) : Prop where
  done_ghost : ∀ j : J, s.jobState j = done →
    s.confirmedTicket j = s.jobTicket j ∧ s.jobPayload j = s.sealedPayload j
  not_done_ghost : ∀ j : J, s.jobState j ≠ done →
    s.sealedPayload j = none ∧ s.confirmedTicket j = 0

structure CommitInv (s : State P R S J Op Sigma) : Prop where
  lastCommit_valid : ∀ (p : P) (g : Nat) (h : Handle S),
    s.lastCommit = some (p, g, h) → 0 < g ∧ s.active p = g ∧ ValidHandle h s

structure Inv (cfg : Config Op Sigma) (s : State P R S J Op Sigma) : Prop where
  session : SessionInv cfg s
  handle : HandleInv cfg s
  jobs : JobInv cfg s
  ghosts : GhostInv s
  commit : CommitInv s

/-- K4 diagnostic completion soundness: a done job has its confirmed ticket equal
to its current ticket and its payload equal to the payload sealed on the accepted
pending-to-done transition; outside done both diagnostic ghosts are cleared. -/
def CompletionSound (s : State P R S J Op Sigma) : Prop :=
  (∀ j : J, s.jobState j = done →
    s.confirmedTicket j = s.jobTicket j ∧ s.jobPayload j = s.sealedPayload j) ∧
  (∀ j : J, s.jobState j ≠ done →
    s.sealedPayload j = none ∧ s.confirmedTicket j = 0)

theorem Inv.completionSound {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) : CompletionSound s :=
  ⟨hi.ghosts.done_ghost, hi.ghosts.not_done_ghost⟩

namespace Inv

variable {cfg : Config Op Sigma} {s : State P R S J Op Sigma}

theorem active_le_sessGen (hi : Inv cfg s) (p : P) : s.active p ≤ s.sessGen p := by
  rcases hi.session.active_accounting p with h | h <;> omega

theorem active_eq_sessGen_of_pos (hi : Inv cfg s) {p : P} (hp : 0 < s.active p) :
    s.active p = s.sessGen p := by
  rcases hi.session.active_accounting p with h | h
  · omega
  · exact h

theorem owner_eq_zero_of_active_zero (hi : Inv cfg s) {p : P} (ha : s.active p = 0)
    (r : R) : s.owner p r = 0 := by
  by_contra h
  have := hi.session.owner_active p r h
  omega

theorem owner_ne_zero_of_active (hi : Inv cfg s) {p : P} {r : R} {g : Nat}
    (hact : s.active p = g) (ho : s.owner p r ≠ 0) : s.owner p r = g := by
  have := hi.session.owner_active p r ho
  omega

theorem idle_of_owner_none (hi : Inv cfg s) {j : J} (ho : s.jobOwner j = none) :
    s.jobState j = idle := (hi.jobs.idle_iff_owner_none j).2 ho

theorem owner_ne_none_of_ne_idle (hi : Inv cfg s) {j : J} (hj : s.jobState j ≠ idle) :
    s.jobOwner j ≠ none := by
  intro ho
  exact hj ((hi.jobs.idle_iff_owner_none j).2 ho)

theorem owner_some_of_done (hi : Inv cfg s) {j : J} (hd : s.jobState j = done) :
    ∃ p g h, s.jobOwner j = some (p, g, h) := by
  have hne : s.jobOwner j ≠ none := hi.owner_ne_none_of_ne_idle (by simp [hd])
  cases ho : s.jobOwner j with
  | none => exact absurd ho hne
  | some x =>
      rcases x with ⟨p, g, h⟩
      exact ⟨p, g, h, rfl⟩

theorem done_payload_exists (hi : Inv cfg s) {j : J} (hd : s.jobState j = done) :
    ∃ op : Op, s.jobPayload j = some op := hi.jobs.done_payload_exists j hd

theorem pending_owner_ne_none (hi : Inv cfg s) {j : J} (hd : s.jobState j = pending) :
    s.jobOwner j ≠ none := hi.owner_ne_none_of_ne_idle (by simp [hd])

theorem lastCommit_guard (hi : Inv cfg s) {p : P} {g : Nat} {h : Handle S}
    (hw : s.lastCommit = some (p, g, h)) :
    0 < g ∧ s.active p = g ∧ ValidHandle h s := hi.commit.lastCommit_valid p g h hw

end Inv

/-! ## Congruence lemmas for unchanged state components -/

namespace SessionInv

theorem congr {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    (h : SessionInv cfg s)
    (hactive : t.active = s.active) (hsess : t.sessGen = s.sessGen)
    (hdrain : t.draining = s.draining) (hdead : t.dead = s.dead)
    (howner : t.owner = s.owner) : SessionInv cfg t := by
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro p; rw [hsess]; exact h.sessGen_le p
  · intro p; rw [hactive, hsess]; exact h.active_accounting p
  · intro p r hne
    rw [howner] at hne
    rw [hactive, howner]
    exact h.owner_active p r hne
  · intro p g hmem
    rw [hdrain] at hmem
    rw [hsess]
    exact h.draining_bound p g hmem
  · intro p g hmem
    rw [hdead] at hmem
    rw [hsess]
    exact h.dead_bound p g hmem
  · intro p g hmem
    rw [hdrain] at hmem
    rw [hdead]
    exact h.draining_dead_disjoint p g hmem
  · intro p hne hmem
    rw [hactive] at hne
    rw [hdrain] at hmem
    rw [hactive] at hmem
    exact h.active_not_draining p hne hmem
  · intro p hne hmem
    rw [hactive] at hne
    rw [hdead] at hmem
    rw [hactive] at hmem
    exact h.active_not_dead p hne hmem

end SessionInv

namespace HandleInv

theorem congr {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    (h : HandleInv cfg s)
    (hgen : t.gen = s.gen) (hepoch : t.epoch = s.epoch) (hlive : t.live = s.live) :
    HandleInv cfg t := by
  refine ⟨?_, ?_, ?_⟩
  · intro slot; rw [hgen]; exact h.gen_le slot
  · rw [hepoch]; exact h.epoch_le
  · intro slot hl; rw [hlive] at hl; rw [hgen]; exact h.live_pos slot hl

end HandleInv

namespace JobInv

theorem congr {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    (h : JobInv cfg s)
    (hTicket : t.jobTicket = s.jobTicket) (hState : t.jobState = s.jobState)
    (hOwner : t.jobOwner = s.jobOwner) (hPayload : t.jobPayload = s.jobPayload)
    (hSess : t.sessGen = s.sessGen) : JobInv cfg t := by
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro j; rw [hTicket]; exact h.ticket_le j
  · intro j hj
    rw [hState] at hj
    rw [hTicket]
    exact h.ticket_pos_of_ne_idle j hj
  · intro j; rw [hState, hOwner]; exact h.idle_iff_owner_none j
  · intro j hj
    rw [hState] at hj
    rw [hPayload]
    exact h.payload_none_of_not_done j hj
  · intro j hj
    rw [hState] at hj
    obtain ⟨op, hop⟩ := h.done_payload_exists j hj
    exact ⟨op, by rw [hPayload]; exact hop⟩
  · intro j p g hd ho
    rw [hOwner] at ho
    have hb := h.owner_bound j p g hd ho
    rw [hSess]
    exact hb

end JobInv

namespace GhostInv

theorem congr {s t : State P R S J Op Sigma} (h : GhostInv s)
    (hState : t.jobState = s.jobState) (hTicket : t.jobTicket = s.jobTicket)
    (hPayload : t.jobPayload = s.jobPayload) (hSealed : t.sealedPayload = s.sealedPayload)
    (hConfirmed : t.confirmedTicket = s.confirmedTicket) : GhostInv t := by
  refine ⟨?_, ?_⟩
  · intro j hj
    rw [hState] at hj
    have hg := h.done_ghost j hj
    rw [hConfirmed, hTicket, hPayload, hSealed]
    exact hg
  · intro j hj
    rw [hState] at hj
    have hg := h.not_done_ghost j hj
    constructor
    · rw [hSealed]; exact hg.1
    · rw [hConfirmed]; exact hg.2

end GhostInv

namespace CommitInv

theorem congr {s t : State P R S J Op Sigma} (h : CommitInv s)
    (hLast : t.lastCommit = s.lastCommit) (hActive : t.active = s.active)
    (hLive : t.live = s.live) (hGen : t.gen = s.gen) (hEpoch : t.epoch = s.epoch) :
    CommitInv t := by
  refine ⟨?_⟩
  intro p g hd hw
  rw [hLast] at hw
  have hc := h.lastCommit_valid p g hd hw
  refine ⟨hc.1, ?_, ?_⟩
  · rw [hActive]; exact hc.2.1
  · rw [ValidHandle] at hc ⊢
    rw [hLive, hGen, hEpoch]
    exact hc.2.2

end CommitInv

/-! ## Initial state -/

theorem init_inv (cfg : Config Op Sigma) (mem : Sigma) :
    Inv cfg (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) mem) := by
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro p; simp [State.init]
    · intro p; exact Or.inl (by simp [State.init])
    · intro p r h; simp [State.init] at h
    · intro p g h; simp [State.init] at h
    · intro p g h; simp [State.init] at h
    · intro p g h; simp [State.init] at h
    · intro p h; simp [State.init] at h
    · intro p h; simp [State.init] at h
  · refine ⟨?_, ?_, ?_⟩
    · intro slot; simp [State.init]
    · simp [State.init]
    · intro slot h; simp [State.init] at h
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro j; simp [State.init]
    · intro j h; simp [State.init] at h
    · intro j; simp [State.init]
    · intro j h; simp [State.init]
    · intro j h; simp [State.init] at h
    · intro j p g h ho; simp [State.init] at ho
  · refine ⟨?_, ?_⟩
    · intro j h; simp [State.init] at h
    · intro j h; simp [State.init]
  · refine ⟨?_⟩
    intro p g h hw; simp [State.init] at hw

/-! ## Attach -/

theorem inv_attach {cfg : Config Op Sigma} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    (p : P) : Inv cfg (step cfg s (.attach p)) := by
  by_cases hg : AttachGuard cfg s p
  · have hstep : step cfg s (.attach p) =
        { s with
            active := Function.update s.active p (s.sessGen p + 1)
            sessGen := Function.update s.sessGen p (s.sessGen p + 1)
            lastCommit := none } := by
      simp only [step, exec_attach_of_guard hg]
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x
        by_cases hx : x = p
        · subst x
          simp only [Function.update_self]
          omega
        · simpa [Function.update, hx] using hi.session.sessGen_le x
      · intro x
        by_cases hx : x = p
        · subst x
          right
          simp only [Function.update_self]
        · simpa [Function.update, hx] using hi.session.active_accounting x
      · intro x r hne
        by_cases hx : x = p
        · subst x
          have hzero : s.owner p r = 0 := hi.owner_eq_zero_of_active_zero hg.1 r
          exact absurd hzero hne
        · have hne' : s.owner x r ≠ 0 := by simpa [Function.update, hx] using hne
          simpa [Function.update, hx] using hi.session.owner_active x r hne'
      · intro x g hmem
        by_cases hx : x = p
        · subst x
          have hb := hi.session.draining_bound p g hmem
          refine ⟨hb.1, ?_⟩
          simp only [Function.update_self]
          omega
        · simpa [Function.update, hx] using hi.session.draining_bound x g hmem
      · intro x g hmem
        by_cases hx : x = p
        · subst x
          have hb := hi.session.dead_bound p g hmem
          refine ⟨hb.1, ?_⟩
          simp only [Function.update_self]
          omega
        · simpa [Function.update, hx] using hi.session.dead_bound x g hmem
      · intro x g hmem
        simpa using hi.session.draining_dead_disjoint x g hmem
      · intro x hxne hmem
        by_cases hx : x = p
        · subst x
          simp only [Function.update_self] at hxne hmem
          have hb := hi.session.draining_bound p _ hmem
          omega
        · simp [Function.update, hx] at hxne hmem ⊢
          exact hi.session.active_not_draining x hxne hmem
      · intro x hxne hmem
        by_cases hx : x = p
        · subst x
          simp only [Function.update_self] at hxne hmem
          have hb := hi.session.dead_bound p _ hmem
          omega
        · simp [Function.update, hx] at hxne hmem ⊢
          exact hi.session.active_not_dead x hxne hmem
    · exact hi.handle.congr rfl rfl rfl
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro j; simpa using hi.jobs.ticket_le j
      · intro j hj
        have hj' : s.jobState j ≠ idle := by simpa using hj
        simpa using hi.jobs.ticket_pos_of_ne_idle j hj'
      · intro j; simpa using hi.jobs.idle_iff_owner_none j
      · intro j h; simpa using hi.jobs.payload_none_of_not_done j h
      · intro j h; simpa using hi.jobs.done_payload_exists j h
      · intro j x g h ho
        have hb := hi.jobs.owner_bound j x g h ho
        by_cases hx : x = p
        · subst x
          refine ⟨hb.1, ?_⟩
          simp only [Function.update_self]
          omega
        · simpa [Function.update, hx] using hb
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · refine ⟨?_⟩
      intro x g h hw
      simp at hw
  · rw [step, exec_attach_error hg]
    simpa using hi

/-! ## DetachSession -/

theorem inv_detachSession {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) (g : Nat) : Inv cfg (step cfg s (.detachSession p g)) := by
  by_cases hg : DetachSessionGuard s p g
  · have hstep : step cfg s (.detachSession p g) =
        { s with
            active := Function.update s.active p 0
            owner := Function.update s.owner p
              (fun r => if s.owner p r = g then 0 else s.owner p r)
            draining := Function.update s.draining p (insert g (s.draining p))
            lastCommit := none } := by
      simp only [step, exec_detachSession_of_guard hg]
    have hgpos : 0 < g := hg.1
    have hact : s.active p = g := hg.2
    have hle : g ≤ s.sessGen p := by
      have := hi.active_le_sessGen p
      omega
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x; simpa using hi.session.sessGen_le x
      · intro x
        by_cases hx : x = p
        · subst x
          left; simp [Function.update]
        · simpa [Function.update, hx] using hi.session.active_accounting x
      · intro x r hne
        by_cases hx : x = p
        · subst x
          by_cases hxg : s.owner p r = g
          · simp [hxg]
          · have hne' : s.owner p r ≠ 0 := by simpa [hxg] using hne
            have hcontra := hi.session.owner_active p r hne'
            exact absurd (by omega : s.owner p r = g) hxg
        · simp [Function.update, hx] at hne ⊢
          exact hi.session.owner_active x r hne
      · intro x g0 hmem
        by_cases hx : x = p
        · subst x
          simp only [Function.update_self, Finset.mem_insert] at hmem
          rcases hmem with rfl | hmem
          · exact ⟨hgpos, hle⟩
          · exact hi.session.draining_bound p g0 hmem
        · simp [Function.update, hx] at hmem ⊢
          exact hi.session.draining_bound x g0 hmem
      · intro x g0 hmem
        simpa using hi.session.dead_bound x g0 hmem
      · intro x g0 hmem
        by_cases hx : x = p
        · subst x
          have hmem' : g0 ∈ insert g (s.draining p) := by simpa using hmem
          have hmem'' : g0 = g ∨ g0 ∈ s.draining p := by
            simpa only [Finset.mem_insert] using hmem'
          intro hdead
          have hdead' : g0 ∈ s.dead p := by simpa using hdead
          rcases hmem'' with rfl | hmem'
          · rw [← hact] at hdead'
            exact hi.session.active_not_dead p (by omega) hdead'
          · exact hi.session.draining_dead_disjoint p g0 hmem' hdead'
        · simp [Function.update, hx] at hmem ⊢
          exact hi.session.draining_dead_disjoint x g0 hmem
      · intro x hxne hmem
        by_cases hx : x = p
        · subst x
          exact hxne (by simp [Function.update])
        · simp [Function.update, hx] at hxne hmem ⊢
          exact hi.session.active_not_draining x hxne hmem
      · intro x hxne hmem
        by_cases hx : x = p
        · subst x
          exact hxne (by simp [Function.update])
        · simp [Function.update, hx] at hxne hmem ⊢
          exact hi.session.active_not_dead x hxne hmem
    · exact hi.handle.congr rfl rfl rfl
    · exact hi.jobs.congr rfl rfl rfl rfl rfl
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · refine ⟨?_⟩
      intro x g0 h0 hw
      simp at hw
  · rw [step, exec_detachSession_error hg]
    simpa using hi

/-! ## FinishDrain -/

theorem inv_finishDrain {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) (g : Nat) : Inv cfg (step cfg s (.finishDrain p g)) := by
  by_cases hg : FinishDrainGuard s p g
  · have hstep : step cfg s (.finishDrain p g) =
        { s with
            draining := Function.update s.draining p ((s.draining p).erase g)
            dead := Function.update s.dead p (insert g (s.dead p)) } := by
      simp only [step, exec_finishDrain_of_guard hg]
    have hgpos : 0 < g := hg.1
    have hmem : g ∈ s.draining p := hg.2
    have hgd : 0 < g ∧ g ≤ s.sessGen p := hi.session.draining_bound p g hmem
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x; simpa using hi.session.sessGen_le x
      · intro x; simpa using hi.session.active_accounting x
      · intro x r hne; simpa using hi.session.owner_active x r hne
      · intro x g0 hmem0
        by_cases hx : x = p
        · subst x
          have hmem0' : g0 ∈ (s.draining p).erase g := by simpa using hmem0
          exact hi.session.draining_bound p g0 (Finset.mem_erase.mp hmem0').2
        · simp [Function.update, hx] at hmem0 ⊢
          exact hi.session.draining_bound x g0 hmem0
      · intro x g0 hmem0
        by_cases hx : x = p
        · subst x
          simp only [Function.update_self, Finset.mem_insert] at hmem0
          rcases hmem0 with rfl | hmem0
          · exact hgd
          · exact hi.session.dead_bound p g0 hmem0
        · simp [Function.update, hx] at hmem0 ⊢
          exact hi.session.dead_bound x g0 hmem0
      · intro x g0 hmem0 hdead
        by_cases hx : x = p
        · subst x
          have hmem0' : g0 ∈ (s.draining p).erase g := by simpa using hmem0
          have hmemOld : g0 ∈ s.draining p := (Finset.mem_erase.mp hmem0').2
          have hne : g0 ≠ g := (Finset.mem_erase.mp hmem0').1
          have hdead' : g0 = g ∨ g0 ∈ s.dead p := by
            simpa only [Function.update_self, Finset.mem_insert] using hdead
          rcases hdead' with h' | h'
          · exact hne h'
          · exact hi.session.draining_dead_disjoint p g0 hmemOld h'
        · simp [Function.update, hx] at hmem0 hdead
          exact hi.session.draining_dead_disjoint x g0 hmem0 hdead
      · intro x hxne hmem0
        by_cases hx : x = p
        · subst x
          have hmem0' : s.active p ∈ (s.draining p).erase g := by simpa using hmem0
          exact hi.session.active_not_draining p hxne
            (Finset.mem_erase.mp hmem0').2
        · simp [Function.update, hx] at hxne hmem0 ⊢
          exact hi.session.active_not_draining x hxne hmem0
      · intro x hxne hmem0
        by_cases hx : x = p
        · subst x
          have hmem' : s.active p = g ∨ s.active p ∈ s.dead p := by
            simpa only [Function.update_self, Finset.mem_insert] using hmem0
          rcases hmem' with h' | h'
          · have hmemD : s.active p ∈ s.draining p := by
              rw [h']; exact hg.2
            exact hi.session.active_not_draining p (by omega) hmemD
          · exact hi.session.active_not_dead p hxne h'
        · simp [Function.update, hx] at hxne hmem0 ⊢
          exact hi.session.active_not_dead x hxne hmem0
    · exact hi.handle.congr rfl rfl rfl
    · exact hi.jobs.congr rfl rfl rfl rfl rfl
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · exact hi.commit.congr rfl rfl rfl rfl rfl
  · rw [step, exec_finishDrain_error hg]
    simpa using hi

/-! ## Register -/

theorem inv_register {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) (g : Nat) (r : R) :
    Inv cfg (step cfg s (.register p g r)) := by
  by_cases hg : RegisterGuard s p g r
  · have hstep : step cfg s (.register p g r) =
        { s with owner := updateOwner s.owner p r g } := by
      simp only [step, exec_register_of_guard hg]
    have hact : s.active p = g := hg.2.1
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x; simpa using hi.session.sessGen_le x
      · intro x; simpa using hi.session.active_accounting x
      · intro x r' hne
        by_cases hx : x = p
        · subst x
          by_cases hr : r' = r
          · subst r'
            simp only [updateOwner_apply_self] at hne ⊢
            exact hact
          · simp only [updateOwner_apply_of_ne_r s.owner p hr g] at hne ⊢
            exact hi.session.owner_active p r' hne
        · simp only [updateOwner_apply_of_ne_p' s.owner hx] at hne ⊢
          exact hi.session.owner_active x r' hne
      · intro x g0 hmem; simpa using hi.session.draining_bound x g0 hmem
      · intro x g0 hmem; simpa using hi.session.dead_bound x g0 hmem
      · intro x g0 hmem; simpa using hi.session.draining_dead_disjoint x g0 hmem
      · intro x hxne hmem; simpa using hi.session.active_not_draining x hxne hmem
      · intro x hxne hmem; simpa using hi.session.active_not_dead x hxne hmem
    · exact hi.handle.congr rfl rfl rfl
    · exact hi.jobs.congr rfl rfl rfl rfl rfl
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · exact hi.commit.congr rfl rfl rfl rfl rfl
  · rw [step, exec_register_error hg]
    simpa using hi

/-! ## Unregister -/

theorem inv_unregister {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) (g : Nat) (r : R) :
    Inv cfg (step cfg s (.unregister p g r)) := by
  by_cases hg : UnregisterGuard s p g r
  · have hstep : step cfg s (.unregister p g r) =
        { s with owner := updateOwner s.owner p r 0 } := by
      simp only [step, exec_unregister_of_guard hg]
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x; simpa using hi.session.sessGen_le x
      · intro x; simpa using hi.session.active_accounting x
      · intro x r' hne
        by_cases hx : x = p
        · subst x
          by_cases hr : r' = r
          · subst r'
            simp only [updateOwner_apply_self] at hne ⊢
            exact absurd rfl hne
          · simp only [updateOwner_apply_of_ne_r s.owner p hr 0] at hne ⊢
            exact hi.session.owner_active p r' hne
        · simp only [updateOwner_apply_of_ne_p' s.owner hx] at hne ⊢
          exact hi.session.owner_active x r' hne
      · intro x g0 hmem; simpa using hi.session.draining_bound x g0 hmem
      · intro x g0 hmem; simpa using hi.session.dead_bound x g0 hmem
      · intro x g0 hmem; simpa using hi.session.draining_dead_disjoint x g0 hmem
      · intro x hxne hmem; simpa using hi.session.active_not_draining x hxne hmem
      · intro x hxne hmem; simpa using hi.session.active_not_dead x hxne hmem
    · exact hi.handle.congr rfl rfl rfl
    · exact hi.jobs.congr rfl rfl rfl rfl rfl
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · exact hi.commit.congr rfl rfl rfl rfl rfl
  · rw [step, exec_unregister_error hg]
    simpa using hi

/-! ## Bind, DetachHandle and NewEpoch -/

theorem inv_bind {cfg : Config Op Sigma} {s : State P R S J Op Sigma} (hi : Inv cfg s)
    (slot : S) : Inv cfg (step cfg s (.bind slot)) := by
  by_cases hg : BindGuard cfg s slot
  · have hstep : step cfg s (.bind slot) =
        { s with
            live := Function.update s.live slot true
            gen := Function.update s.gen slot (s.gen slot + 1)
            lastCommit := none } := by
      simp only [step, exec_bind_of_guard hg]
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.congr rfl rfl rfl rfl rfl
    · refine ⟨?_, ?_, ?_⟩
      · intro x
        by_cases hx : x = slot
        · subst x
          simp only [Function.update_self]
          omega
        · simp [Function.update, hx]
          exact hi.handle.gen_le x
      · simpa using hi.handle.epoch_le
      · intro x hx
        by_cases hx' : x = slot
        · subst x
          simp only [Function.update_self]
          omega
        · have hxold : s.live x = true := by simpa [Function.update, hx'] using hx
          have hpos := hi.handle.live_pos x hxold
          simpa [Function.update, hx'] using hpos
    · exact hi.jobs.congr rfl rfl rfl rfl rfl
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · refine ⟨?_⟩
      intro x g h hw
      simp at hw
  · rw [step, exec_bind_error hg]
    simpa using hi

theorem inv_detachHandle {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (slot : S) (g : Nat) :
    Inv cfg (step cfg s (.detachHandle slot g)) := by
  by_cases hg : DetachHandleGuard s slot g
  · have hstep : step cfg s (.detachHandle slot g) =
        { s with
            live := Function.update s.live slot false
            lastCommit := none } := by
      simp only [step, exec_detachHandle_of_guard hg]
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.congr rfl rfl rfl rfl rfl
    · refine ⟨?_, ?_, ?_⟩
      · intro x; simpa using hi.handle.gen_le x
      · simpa using hi.handle.epoch_le
      · intro x hx
        by_cases hx' : x = slot
        · subst x
          simp [Function.update] at hx
        · have hxold : s.live x = true := by simpa [Function.update, hx'] using hx
          have hpos := hi.handle.live_pos x hxold
          simpa [Function.update, hx'] using hpos
    · exact hi.jobs.congr rfl rfl rfl rfl rfl
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · refine ⟨?_⟩
      intro x g0 h0 hw
      simp at hw
  · rw [step, exec_detachHandle_error hg]
    simpa using hi

theorem inv_newEpoch {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) : Inv cfg (step cfg s .newEpoch) := by
  by_cases hg : NewEpochGuard cfg s
  · have hstep : step cfg s .newEpoch =
        { s with epoch := s.epoch + 1, lastCommit := none } := by
      simp only [step, exec_newEpoch_of_guard hg]
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.congr rfl rfl rfl rfl rfl
    · refine ⟨?_, ?_, ?_⟩
      · intro x; simpa using hi.handle.gen_le x
      · show s.epoch + 1 ≤ cfg.maxEpoch
        omega
      · intro x hx
        simpa using hi.handle.live_pos x hx
    · exact hi.jobs.congr rfl rfl rfl rfl rfl
    · exact hi.ghosts.congr rfl rfl rfl rfl rfl
    · refine ⟨?_⟩
      intro x g h hw
      simp at hw
  · rw [step, exec_newEpoch_error hg]
    simpa using hi

/-! ## Submit -/

theorem inv_submit {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) (g : Nat) (h : Handle S) (j : J) :
    Inv cfg (step cfg s (.submit p g h j)) := by
  by_cases hg : SubmitGuard cfg s p g h j
  · have hstep : step cfg s (.submit p g h j) =
        { s with
            jobTicket := Function.update s.jobTicket j (s.jobTicket j + 1)
            jobState := Function.update s.jobState j pending
            jobOwner := Function.update s.jobOwner j (some (p, g, h))
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, exec_submit_of_guard hg]
    have hg0 : 0 < g := hg.1
    have hact : s.active p = g := hg.2.1
    have hidle : s.jobState j = idle := hg.2.2.1
    have ht : s.jobTicket j < cfg.maxTicket := hg.2.2.2.2
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.congr rfl rfl rfl rfl rfl
    · exact hi.handle.congr rfl rfl rfl
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x
        by_cases hx : x = j
        · subst x
          simp only [Function.update_self]
          omega
        · simp [Function.update, hx]
          exact hi.jobs.ticket_le x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          simp only [Function.update_self]
          omega
        · have hxold : s.jobState x ≠ idle := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.ticket_pos_of_ne_idle x hxold
      · intro x
        by_cases hx : x = j
        · subst x
          simp [Function.update]
        · simpa [Function.update, hx] using hi.jobs.idle_iff_owner_none x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          simp [Function.update]
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.payload_none_of_not_done x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd hx (by simp [Function.update])
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          obtain ⟨op, hop⟩ := hi.jobs.done_payload_exists x hxold
          exact ⟨op, by simpa [Function.update, hx'] using hop⟩
      · intro x p' g' h' ho
        by_cases hx : x = j
        · subst x
          simp only [Function.update_self] at ho
          cases ho
          refine ⟨hg0, ?_⟩
          have hle := hi.active_le_sessGen p
          show g ≤ s.sessGen p
          omega
        · have ho' : s.jobOwner x = some (p', g', h') := by
            simpa [Function.update, hx] using ho
          simpa using hi.jobs.owner_bound x p' g' h' ho'
    · refine ⟨?_, ?_⟩
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd hx (by simp [Function.update])
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.done_ghost x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          simp [Function.update]
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.not_done_ghost x hxold
    · exact hi.commit.congr rfl rfl rfl rfl rfl
  · rw [step, exec_submit_error hg]
    simpa using hi

/-! ## Complete -/

theorem inv_complete {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (j : J) (ticket : Nat) (payload : Op) :
    Inv cfg (step cfg s (.complete j ticket payload)) := by
  by_cases hg : CompleteGuard s j ticket
  · have hstep : step cfg s (.complete j ticket payload) =
        { s with
            jobState := Function.update s.jobState j done
            jobPayload := Function.update s.jobPayload j (some payload)
            confirmedTicket := Function.update s.confirmedTicket j ticket
            sealedPayload := Function.update s.sealedPayload j (some payload) } := by
      simp only [step, exec_complete_of_guard hg]
    have hpend : s.jobState j = pending := hg.1
    have hteq : s.jobTicket j = ticket := hg.2
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.congr rfl rfl rfl rfl rfl
    · exact hi.handle.congr rfl rfl rfl
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x; simpa using hi.jobs.ticket_le x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          have hpos := hi.jobs.ticket_pos_of_ne_idle j (by rw [hpend]; decide)
          simpa using hpos
        · have hxold : s.jobState x ≠ idle := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.ticket_pos_of_ne_idle x hxold
      · intro x
        by_cases hx : x = j
        · subst x
          have hown : s.jobOwner j ≠ none := by
            apply hi.owner_ne_none_of_ne_idle
            rw [hpend]
            decide
          simp [Function.update, hown]
        · simpa [Function.update, hx] using hi.jobs.idle_iff_owner_none x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd (by simp [Function.update]) hx
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.payload_none_of_not_done x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact ⟨payload, by simp [Function.update]⟩
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          obtain ⟨op, hop⟩ := hi.jobs.done_payload_exists x hxold
          exact ⟨op, by simpa [Function.update, hx'] using hop⟩
      · intro x p g' h' ho
        simpa using hi.jobs.owner_bound x p g' h' ho
    · refine ⟨?_, ?_⟩
      · intro x hx
        by_cases hx' : x = j
        · subst x
          constructor
          · simp only [Function.update_self]
            exact hteq.symm
          · simp only [Function.update_self]
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.done_ghost x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd (by simp [Function.update]) hx
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.not_done_ghost x hxold
    · exact hi.commit.congr rfl rfl rfl rfl rfl
  · rw [step, exec_complete_error hg]
    simpa using hi

/-! ## ReclaimDone -/

theorem inv_reclaimDone {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) (g : Nat) (j : J) :
    Inv cfg (step cfg s (.reclaimDone p g j)) := by
  by_cases hg : ReclaimGuard s p g j
  · have hstep : step cfg s (.reclaimDone p g j) =
        { s with
            jobState := Function.update s.jobState j idle
            jobOwner := Function.update s.jobOwner j none
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, exec_reclaimDone_of_guard hg]
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.congr rfl rfl rfl rfl rfl
    · exact hi.handle.congr rfl rfl rfl
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x; simpa using hi.jobs.ticket_le x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd (by simp [Function.update]) hx
        · have hxold : s.jobState x ≠ idle := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.ticket_pos_of_ne_idle x hxold
      · intro x
        by_cases hx : x = j
        · subst x
          simp [Function.update]
        · simpa [Function.update, hx] using hi.jobs.idle_iff_owner_none x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          simp [Function.update]
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.payload_none_of_not_done x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd hx (by simp [Function.update])
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          obtain ⟨op, hop⟩ := hi.jobs.done_payload_exists x hxold
          exact ⟨op, by simpa [Function.update, hx'] using hop⟩
      · intro x p' g' h' ho
        by_cases hx : x = j
        · subst x
          simp [Function.update] at ho
        · have ho' : s.jobOwner x = some (p', g', h') := by
            simpa [Function.update, hx] using ho
          simpa using hi.jobs.owner_bound x p' g' h' ho'
    · refine ⟨?_, ?_⟩
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd hx (by simp [Function.update])
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.done_ghost x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          simp [Function.update]
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.not_done_ghost x hxold
    · exact hi.commit.congr rfl rfl rfl rfl rfl
  · rw [step, exec_reclaimDone_error hg]
    simpa using hi

/-! ## TryCommit -/

theorem inv_tryCommit {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (p : P) (g : Nat) (j : J) :
    Inv cfg (step cfg s (.tryCommit p g j)) := by
  by_cases hg : TryCommitGuard s p g j
  · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
    have hstep : step cfg s (.tryCommit p g j) =
        { s with
            mem := cfg.commit op s.mem
            lastCommit := some (p, g, hh)
            jobState := Function.update s.jobState j idle
            jobOwner := Function.update s.jobOwner j none
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, heq]
    have hg0 : 0 < g := hg.1
    have hact : s.active p = g := hg.2.1
    have hv : ValidHandle hh s := by
      have hrest := hg.2.2.2
      simpa [ho, hp] using hrest
    rw [hstep]
    refine ⟨?_, ?_, ?_, ?_, ?_⟩
    · exact hi.session.congr rfl rfl rfl rfl rfl
    · exact hi.handle.congr rfl rfl rfl
    · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
      · intro x; simpa using hi.jobs.ticket_le x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd (by simp [Function.update]) hx
        · have hxold : s.jobState x ≠ idle := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.ticket_pos_of_ne_idle x hxold
      · intro x
        by_cases hx : x = j
        · subst x
          simp [Function.update]
        · simpa [Function.update, hx] using hi.jobs.idle_iff_owner_none x
      · intro x hx
        by_cases hx' : x = j
        · subst x
          simp [Function.update]
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.jobs.payload_none_of_not_done x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd hx (by simp [Function.update])
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          obtain ⟨op', hop'⟩ := hi.jobs.done_payload_exists x hxold
          exact ⟨op', by simpa [Function.update, hx'] using hop'⟩
      · intro x p' g' h' ho'
        by_cases hx : x = j
        · subst x
          simp only [Function.update_self] at ho'
          cases ho'
        · have ho'' : s.jobOwner x = some (p', g', h') := by
            simpa [Function.update, hx] using ho'
          simpa using hi.jobs.owner_bound x p' g' h' ho''
    · refine ⟨?_, ?_⟩
      · intro x hx
        by_cases hx' : x = j
        · subst x
          exact absurd hx (by simp [Function.update])
        · have hxold : s.jobState x = done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.done_ghost x hxold
      · intro x hx
        by_cases hx' : x = j
        · subst x
          simp [Function.update]
        · have hxold : s.jobState x ≠ done := by simpa [Function.update, hx'] using hx
          simpa [Function.update, hx'] using hi.ghosts.not_done_ghost x hxold
    · refine ⟨?_⟩
      intro p0 g0 h0 hw
      simp only [Option.some.injEq, Prod.mk.injEq] at hw
      rcases hw with ⟨hp0, hg0eq, hh0⟩
      subst hp0
      subst hg0eq
      subst hh0
      refine ⟨hg0, ?_, ?_⟩
      · simpa using hact
      · simpa using hv
  · rw [step, exec_tryCommit_error hg]
    simpa using hi
/-! ## CSLib `TrInv`, `MTrInv` and arbitrary finite executions -/

theorem inv_step {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) (c : Cmd P R S J Op) : Inv cfg (step cfg s c) := by
  cases c with
  | attach p => exact inv_attach hi p
  | detachSession p g => exact inv_detachSession hi p g
  | finishDrain p g => exact inv_finishDrain hi p g
  | register p g r => exact inv_register hi p g r
  | unregister p g r => exact inv_unregister hi p g r
  | bind slot => exact inv_bind hi slot
  | detachHandle slot g => exact inv_detachHandle hi slot g
  | newEpoch => exact inv_newEpoch hi
  | submit p g h j => exact inv_submit hi p g h j
  | complete j ticket payload => exact inv_complete hi j ticket payload
  | reclaimDone p g j => exact inv_reclaimDone hi p g j
  | tryCommit p g j => exact inv_tryCommit hi p g j

/-- One transition preserves `Inv` (CSLib `LTS.TrInv`). -/
theorem trInv (cfg : Config Op Sigma) :
    (lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg).TrInv
      (Inv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg) := by
  intro s c t htr hs
  have ht : t = step cfg s c := htr
  rw [ht]
  exact inv_step hs c

/-- Arbitrary finite executions preserve `Inv` (CSLib `LTS.MTrInv`). -/
theorem mtrInv (cfg : Config Op Sigma) :
    (lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg).MTrInv
      (Inv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg) :=
  Cslib.LTS.mtrInv_of_trInv (trInv (P := P) (R := R) (S := S) (J := J)
    (Op := Op) (Sigma := Sigma) cfg)

/-- From any invariant state, every finite `MTr` endpoint satisfies `Inv`. -/
theorem execution_inv (cfg : Config Op Sigma) {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)}
    (h : (lts (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg).MTr
      s cmds t) (hs : Inv cfg s) : Inv cfg t :=
  mtrInv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg s cmds t h hs

/-- Every finite command list from `State.init` ends in an invariant state. -/
theorem run_inv (cfg : Config Op Sigma) (mem : Sigma) (cmds : List (Cmd P R S J Op)) :
    Inv cfg (run (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg
      (State.init mem) cmds) :=
  execution_inv (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg
    (mtr_run (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg
      (State.init mem) cmds) (init_inv cfg mem)

/-- Every state reachable from `State.init` satisfies `Inv`. -/
theorem reachable_inv (cfg : Config Op Sigma) {mem : Sigma}
    {t : State P R S J Op Sigma}
    (h : Reachable (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma) cfg
      (State.init mem) t) : Inv cfg t := by
  obtain ⟨cmds, hmtr⟩ := h
  exact execution_inv cfg hmtr (init_inv cfg mem)

/-- K4 ghost soundness for every state reachable from `State.init`. -/
theorem reachable_completionSound (cfg : Config Op Sigma) {mem : Sigma}
    {t : State P R S J Op Sigma} (h : Reachable cfg (State.init mem) t) :
    CompletionSound t :=
  (reachable_inv cfg h).completionSound

end Callbacks
