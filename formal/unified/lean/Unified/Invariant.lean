import Unified.Core

set_option linter.unusedSectionVars false

/-!
# Safety invariant of the unified model (SPEC section 4, U1–U6)

`Inv cfg s` bundles the single-state invariants.  Transition properties
(errors leave the state unchanged, bounds are fail-closed, only successful
`TryCommit`/`TryWrite` change memory, ghosts are updated only by the documented
commands) are proved in `Unified.Safety`; `Inv` is preserved by every command and
lifted to arbitrary finite executions via CSLib `TrInv`/`MTrInv`.
-/

namespace Unified

open Composition
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-- U1: session generations, resource ownership, draining/dead accounting,
ghost last writer. `accounted` is the per-generation phase partition used by the
HotReload projection; `lastWriter_current` is the HotReload ghost invariant. -/
structure SessionInv (cfg : Config) (s : State P R S J Op Sigma) : Prop where
  sessGen_le : ∀ p : P, s.sessGen p ≤ cfg.maxSessGen
  active_accounting : ∀ p : P, s.active p = 0 ∨ s.active p = s.sessGen p
  owner_active : ∀ (p : P) (r : R), s.owner p r ≠ 0 → s.active p = s.owner p r
  draining_bound : ∀ (p : P) (g : Nat), g ∈ s.draining p → 0 < g ∧ g ≤ s.sessGen p
  dead_bound : ∀ (p : P) (g : Nat), g ∈ s.dead p → 0 < g ∧ g ≤ s.sessGen p
  draining_dead_disjoint : ∀ (p : P) (g : Nat), g ∈ s.draining p → g ∉ s.dead p
  active_not_draining : ∀ p : P, s.active p ≠ 0 → s.active p ∉ s.draining p
  active_not_dead : ∀ p : P, s.active p ≠ 0 → s.active p ∉ s.dead p
  accounted : ∀ (p : P) (g : Nat), 0 < g → g ≤ s.sessGen p →
    g = s.active p ∨ g ∈ s.draining p ∨ g ∈ s.dead p
  lastWriter_current : ∀ p : P, s.lastWriter p ≠ 0 → s.lastWriter p = s.active p

/-- U2: handle generations, epochs, liveness and the handle ghost. -/
structure HandleInv (cfg : Config) (s : State P R S J Op Sigma) : Prop where
  gen_le : ∀ slot : S, s.gen slot ≤ cfg.maxSlotGen
  epoch_le : s.epoch ≤ cfg.maxEpoch
  live_pos : ∀ slot : S, s.live slot = true → 0 < s.gen slot
  handleLastWrite_valid : ∀ h : Handle S, s.handleLastWrite = some h → ValidHandle h s

/-- U3: ticket bounds, owner generation bookkeeping and payload shape. -/
structure JobInv (cfg : Config) (s : State P R S J Op Sigma) : Prop where
  ticket_le : ∀ j : J, s.jobTicket j ≤ cfg.maxTicket
  ticket_pos_of_ne_idle : ∀ j : J, s.jobState j ≠ idle → 0 < s.jobTicket j
  idle_iff_ownerGen_zero : ∀ j : J, s.jobState j = idle ↔ s.jobOwnerGen j = 0
  nonidle_owner_bound : ∀ j : J, s.jobState j ≠ idle →
    0 < s.jobOwnerGen j ∧ s.jobOwnerGen j ≤ s.sessGen (s.jobPlugin j)
  payload_none_of_not_done : ∀ j : J, s.jobState j ≠ done → s.jobPayload j = none
  done_payload_exists : ∀ j : J, s.jobState j = done → ∃ op : Op, s.jobPayload j = some op

/-- U4: completion ghost soundness. -/
structure GhostInv (s : State P R S J Op Sigma) : Prop where
  done_ghost : ∀ j : J, s.jobState j = done →
    s.confirmedTicket j = s.jobTicket j ∧ s.jobPayload j = s.sealedPayload j
  not_done_ghost : ∀ j : J, s.jobState j ≠ done →
    s.sealedPayload j = none ∧ s.confirmedTicket j = 0

/-- U5: the last committed tuple points at the current session and a valid handle. -/
structure CommitInv (s : State P R S J Op Sigma) : Prop where
  lastCommit_valid : ∀ (p : P) (g : Nat) (h : Handle S),
    s.lastCommit = some (p, g, h) → 0 < g ∧ s.active p = g ∧ ValidHandle h s

/-- Complete safety invariant (U1–U5 single-state parts; U6 is transition-level). -/
structure Inv (cfg : Config) (s : State P R S J Op Sigma) : Prop where
  session : SessionInv cfg s
  handle : HandleInv cfg s
  jobs : JobInv cfg s
  ghosts : GhostInv s
  commit : CommitInv s

/-- U4 diagnostic completion soundness (same shape as the Callbacks invariant). -/
def CompletionSound (s : State P R S J Op Sigma) : Prop :=
  (∀ j : J, s.jobState j = done →
    s.confirmedTicket j = s.jobTicket j ∧ s.jobPayload j = s.sealedPayload j) ∧
  (∀ j : J, s.jobState j ≠ done →
    s.sealedPayload j = none ∧ s.confirmedTicket j = 0)

theorem Inv.completionSound {cfg : Config} {s : State P R S J Op Sigma}
    (hi : Inv cfg s) : CompletionSound s :=
  ⟨hi.ghosts.done_ghost, hi.ghosts.not_done_ghost⟩

namespace Inv

variable {cfg : Config} {s : State P R S J Op Sigma}

theorem active_eq_sessGen_of_pos (hi : Inv cfg s) {p : P} (hp : 0 < s.active p) :
    s.active p = s.sessGen p := by
  rcases hi.session.active_accounting p with h | h
  · omega
  · exact h

theorem owner_eq_zero_of_active_zero (hi : Inv cfg s) {p : P} (ha : s.active p = 0)
    (r : R) : s.owner p r = 0 := by
  by_contra h
  have h' := hi.session.owner_active p r h
  omega

theorem idle_of_ownerGen_zero (hi : Inv cfg s) {j : J} (h0 : s.jobOwnerGen j = 0) :
    s.jobState j = idle := (hi.jobs.idle_iff_ownerGen_zero j).mpr h0

theorem ownerGen_eq_zero_of_idle (hi : Inv cfg s) {j : J} (hi' : s.jobState j = idle) :
    s.jobOwnerGen j = 0 := (hi.jobs.idle_iff_ownerGen_zero j).mp hi'

theorem ownerGen_ne_zero_of_ne_idle (hi : Inv cfg s) {j : J}
    (hj : s.jobState j ≠ idle) : s.jobOwnerGen j ≠ 0 := by
  intro h0
  exact hj (hi.idle_of_ownerGen_zero h0)

theorem lastWriter_eq_zero_or_active (hi : Inv cfg s) (p : P) :
    s.lastWriter p = 0 ∨ s.lastWriter p = s.active p := by
  by_cases h0 : s.lastWriter p = 0
  · exact Or.inl h0
  · exact Or.inr (hi.session.lastWriter_current p h0)

end Inv

/-- The initial state satisfies all invariant components. -/
theorem init_inv (cfg : Config) (mem : Sigma) (jobPlugin : J → P) (h₀ : Handle S) :
    Inv cfg (State.init (P := P) (R := R) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      mem jobPlugin h₀) := by
  refine ⟨?_, ?_, ?_, ?_, ?_⟩
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro p; simp [State.init]
    · intro p; simp [State.init]
    · intro p r h; simp [State.init] at h
    · intro p g h; simp [State.init] at h
    · intro p g h; simp [State.init] at h
    · intro p g h; simp [State.init] at h
    · intro p h; simp [State.init] at h
    · intro p h; simp [State.init] at h
    · intro p g hg hle; simp [State.init] at hle; omega
    · intro p h; simp [State.init] at h
  · refine ⟨?_, ?_, ?_, ?_⟩ <;> simp [State.init]
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩ <;> simp [State.init]
  · refine ⟨?_, ?_⟩ <;> simp [State.init]
  · refine ⟨?_⟩
    intro p g h hw; simp [State.init] at hw

end Unified
