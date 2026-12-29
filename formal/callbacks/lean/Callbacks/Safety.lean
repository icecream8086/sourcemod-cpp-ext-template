import Callbacks.Lifecycle
import Callbacks.Refinement

set_option linter.unusedSectionVars false

/-!
# K1--K6 acceptance-facing safety theorems

These are named aliases and action-level corollaries of `Invariant`, `ActionLemmas`,
`Lifecycle` and `Refinement`.  Reachable-state versions take a CSLib `MTr` from
`State.init`; action versions are unconditional on reachable states.  The projection
refinement to the real imported `Composition` is in `Callbacks.Refinement`.
-/

namespace Callbacks

open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## K1: session/resource accounting -/

theorem K1_sessGen_le {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) (p : P) :
    t.sessGen p ≤ cfg.maxSessGen :=
  (reachable_inv cfg hr).session.sessGen_le p

theorem K1_active_accounting {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) (p : P) :
    t.active p = 0 ∨ t.active p = t.sessGen p :=
  (reachable_inv cfg hr).session.active_accounting p

theorem K1_owner_active {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    (p : P) (r : R) (h : t.owner p r ≠ 0) : t.active p = t.owner p r :=
  (reachable_inv cfg hr).session.owner_active p r h

theorem K1_draining_bound {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    (p : P) {g : Nat} (h : g ∈ t.draining p) : 0 < g ∧ g ≤ t.sessGen p :=
  (reachable_inv cfg hr).session.draining_bound p g h

theorem K1_dead_bound {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    (p : P) {g : Nat} (h : g ∈ t.dead p) : 0 < g ∧ g ≤ t.sessGen p :=
  (reachable_inv cfg hr).session.dead_bound p g h

theorem K1_draining_dead_disjoint {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    (p : P) {g : Nat} (h : g ∈ t.draining p) : g ∉ t.dead p :=
  (reachable_inv cfg hr).session.draining_dead_disjoint p g h

theorem K1_active_not_draining {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    (p : P) (h : t.active p ≠ 0) : t.active p ∉ t.draining p :=
  (reachable_inv cfg hr).session.active_not_draining p h

theorem K1_active_not_dead {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    (p : P) (h : t.active p ≠ 0) : t.active p ∉ t.dead p :=
  (reachable_inv cfg hr).session.active_not_dead p h

/-- Overlap policy: a successful `Attach` either has overlap enabled or no generation
is draining. -/
theorem K1_attach_overlap_policy {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} (hg : AttachGuard cfg s p) :
    cfg.allowOverlap = true ∨ s.draining p = ∅ := hg.2.2

/-- With overlap disabled, a successful `Attach` requires an empty draining set. -/
theorem K1_attach_nonoverlap_draining_empty {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} (hg : AttachGuard cfg s p)
    (hno : cfg.allowOverlap = false) : s.draining p = ∅ := by
  rcases hg.2.2 with h | h
  · rw [hno] at h; cases h
  · exact h

theorem K1_attach_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {p : P}
    (hg : AttachGuard cfg s p) :
    (step cfg s (.attach p)).sessGen p = s.sessGen p + 1 :=
  attach_sessGen_strict hg

theorem K1_attach_active {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {p : P}
    (hg : AttachGuard cfg s p) :
    (step cfg s (.attach p)).active p = (step cfg s (.attach p)).sessGen p := by
  have hs : step cfg s (.attach p) =
      { s with
          active := Function.update s.active p (s.sessGen p + 1)
          sessGen := Function.update s.sessGen p (s.sessGen p + 1)
          lastCommit := none } := by
    simp only [step, exec_attach_of_guard hg]
  rw [hs]
  simp

theorem K1_detachSession_draining_mem {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} (hg : DetachSessionGuard s p g) :
    g ∈ (step cfg s (.detachSession p g)).draining p := by
  have hs : step cfg s (.detachSession p g) =
      { s with
          active := Function.update s.active p 0
          owner := Function.update s.owner p
            (fun r => if s.owner p r = g then 0 else s.owner p r)
          draining := Function.update s.draining p (insert g (s.draining p))
          lastCommit := none } := by
    simp only [step, exec_detachSession_of_guard hg]
  rw [hs]
  simp [Function.update]

/-- Detaching the active session clears every resource owned by that generation. -/
theorem K1_detachSession_clears_resources {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} (hi : Inv cfg s) {p : P} {g : Nat}
    (hg : DetachSessionGuard s p g) (r : R) :
    (step cfg s (.detachSession p g)).owner p r = 0 := by
  have hs : step cfg s (.detachSession p g) =
      { s with
          active := Function.update s.active p 0
          owner := Function.update s.owner p
            (fun r => if s.owner p r = g then 0 else s.owner p r)
          draining := Function.update s.draining p (insert g (s.draining p))
          lastCommit := none } := by
    simp only [step, exec_detachSession_of_guard hg]
  rw [hs]
  by_cases h0 : s.owner p r = 0
  · simp [Function.update, h0]
  · have hg_eq : s.owner p r = g := by
      have hown := hi.session.owner_active p r h0
      omega
    simp [Function.update, hg_eq]

/-- `FinishDrain` only moves the generation from draining to dead. -/
theorem K1_finishDrain_moves {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} (hg : FinishDrainGuard s p g) :
    g ∉ (step cfg s (.finishDrain p g)).draining p ∧
      g ∈ (step cfg s (.finishDrain p g)).dead p := by
  have hs : step cfg s (.finishDrain p g) =
      { s with
          draining := Function.update s.draining p ((s.draining p).erase g)
          dead := Function.update s.dead p (insert g (s.dead p)) } := by
    simp only [step, exec_finishDrain_of_guard hg]
  rw [hs]
  constructor <;> simp [Function.update]

theorem K1_detachSession_stale_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} (hne : s.active p ≠ g) :
    exec cfg (.detachSession p g) s = (s, .Error .sessionInactive) := by
  apply exec_detachSession_error
  intro hg
  exact hne hg.2

theorem K1_finishDrain_not_draining_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} (h : g ∉ s.draining p) :
    exec cfg (.finishDrain p g) s = (s, .Error .notDraining) := by
  apply exec_finishDrain_error
  intro hg
  exact h hg.2

/-! ## K2: handle counters and permanent invalidation -/

theorem K2_gen_le {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) (slot : S) :
    t.gen slot ≤ cfg.maxSlotGen :=
  (reachable_inv cfg hr).handle.gen_le slot

theorem K2_epoch_le {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) :
    t.epoch ≤ cfg.maxEpoch :=
  (reachable_inv cfg hr).handle.epoch_le

theorem K2_live_pos {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    {slot : S} (h : t.live slot = true) : 0 < t.gen slot :=
  (reachable_inv cfg hr).handle.live_pos slot h

theorem K2_bind_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma} {slot : S}
    (hg : BindGuard cfg s slot) :
    (step cfg s (.bind slot)).gen slot = s.gen slot + 1 :=
  bind_gen_strict hg

theorem K2_newEpoch_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hg : NewEpochGuard cfg s) : (step cfg s .newEpoch).epoch = s.epoch + 1 :=
  newEpoch_epoch_strict hg

theorem K2_bind_counterExhausted {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {slot : S} (hl : s.live slot = false) (hat : s.gen slot = cfg.maxSlotGen) :
    exec cfg (.bind slot) s = (s, .Error .counterExhausted) :=
  bind_error_counterExhausted hl (by omega)

theorem K2_newEpoch_counterExhausted {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    (hat : s.epoch = cfg.maxEpoch) :
    exec cfg .newEpoch s = (s, .Error .counterExhausted) :=
  exec_newEpoch_error (by omega)

theorem K2_gen_mono {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) (slot : S) :
    s.gen slot ≤ t.gen slot :=
  gen_mtr_mono cfg h slot

theorem K2_epoch_mono {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) :
    s.epoch ≤ t.epoch :=
  epoch_mtr_mono cfg h

theorem K2_classical_validHandle_iff {s : State P R S J Op Sigma} {h : Handle S} :
    ValidHandle h s ↔
      s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen ∧ s.epoch = h.epoch :=
  Iff.rfl

theorem K2_old_epoch_invalid {s : State P R S J Op Sigma} {h : Handle S}
    (hne : s.epoch ≠ h.epoch) : ¬ ValidHandle h s := by
  intro hv
  exact hne hv.2.2.2

/-- A handle detached at its current valid generation is invalid forever after. -/
theorem K2_after_detachHandle_never_valid {cfg : Config Op Sigma}
    {s t : State P R S J Op Sigma} {hd : Handle S} (hv : ValidHandle hd s)
    {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg).MTr (step cfg s (.detachHandle hd.slot hd.gen)) cmds t) :
    ¬ ValidHandle hd t :=
  after_detachHandle_never_valid hv h

/-- After a successful `NewEpoch`, an old valid handle is invalid forever after. -/
theorem K2_after_newEpoch_never_valid {cfg : Config Op Sigma}
    {s t : State P R S J Op Sigma} {hd : Handle S} (hg : NewEpochGuard cfg s)
    (hv : ValidHandle hd s) {cmds : List (Cmd P R S J Op)}
    (h : (lts cfg).MTr (step cfg s .newEpoch) cmds t) :
    ¬ ValidHandle hd t :=
  after_newEpoch_never_valid hg hv h

/-! ## K3: job tickets, payloads and frames -/

theorem K3_ticket_le {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) (j : J) :
    t.jobTicket j ≤ cfg.maxTicket :=
  (reachable_inv cfg hr).jobs.ticket_le j

theorem K3_idle_iff_owner_none {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) (j : J) :
    t.jobState j = idle ↔ t.jobOwner j = none :=
  (reachable_inv cfg hr).jobs.idle_iff_owner_none j

theorem K3_payload_none_of_not_done {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) {j : J}
    (h : t.jobState j ≠ done) : t.jobPayload j = none :=
  (reachable_inv cfg hr).jobs.payload_none_of_not_done j h

theorem K3_done_payload_exists {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) {j : J}
    (h : t.jobState j = done) : ∃ op : Op, t.jobPayload j = some op :=
  (reachable_inv cfg hr).jobs.done_payload_exists j h

theorem K3_done_owner_exists {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) {j : J}
    (h : t.jobState j = done) : ∃ p g hd, t.jobOwner j = some (p, g, hd) :=
  (reachable_inv cfg hr).owner_some_of_done h

theorem K3_pending_owner_exists {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) {j : J}
    (h : t.jobState j = pending) : ∃ p g hd, t.jobOwner j = some (p, g, hd) := by
  have hne : t.jobOwner j ≠ none :=
    (reachable_inv cfg hr).owner_ne_none_of_ne_idle (by simp [h])
  cases ho : t.jobOwner j with
  | none => exact absurd ho hne
  | some x =>
      rcases x with ⟨p, g, hd⟩
      exact ⟨p, g, hd, rfl⟩

theorem K3_owner_bound {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    {j : J} {p : P} {g : Nat} {h : Handle S} (ho : t.jobOwner j = some (p, g, h)) :
    0 < g ∧ g ≤ t.sessGen p :=
  (reachable_inv cfg hr).jobs.owner_bound j p g h ho

theorem K3_submit_strict {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J} (hg : SubmitGuard cfg s p g h j) :
    (step cfg s (.submit p g h j)).jobTicket j = s.jobTicket j + 1 :=
  submit_ticket_strict hg

theorem K3_submit_reply_ticket {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {h : Handle S} {j : J} (hg : SubmitGuard cfg s p g h j) :
    reply cfg s (.submit p g h j) = .Ok (some (s.jobTicket j + 1)) :=
  submit_reply_ticket hg

theorem K3_ticket_monotone {cfg : Config Op Sigma} {s t : State P R S J Op Sigma}
    {cmds : List (Cmd P R S J Op)} (h : (lts cfg).MTr s cmds t) (j : J) :
    s.jobTicket j ≤ t.jobTicket j :=
  ticket_mtr_mono cfg h j

/-- Once a `Submit` succeeds returning `t = old + 1`, every later reachable high-water
mark is at least `t`: the issued ticket is never reused. -/
theorem K3_submitted_ticket_never_reused {cfg : Config Op Sigma}
    {s t : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j : J}
    {cmds : List (Cmd P R S J Op)} (hg : SubmitGuard cfg s p g h j)
    (hrun : (lts cfg).MTr (step cfg s (.submit p g h j)) cmds t) :
    s.jobTicket j + 1 ≤ t.jobTicket j := by
  have hmono := ticket_mtr_mono cfg hrun j
  rwa [submit_ticket_strict hg] at hmono

theorem K3_other_actions_keep_ticket {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {c : Cmd P R S J Op}
    (hc : ∀ (p : P) (g : Nat) (h : Handle S) (j : J), c ≠ .submit p g h j) (j : J) :
    (step cfg s c).jobTicket j = s.jobTicket j :=
  ticket_step_of_not_submit cfg s c hc j

theorem K3_reclaim_pending_error {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J} (hg : 0 < g) (hjob : s.jobState j = pending) :
    exec cfg (.reclaimDone p g j) s = (s, .Error .jobNotDone) :=
  reclaim_error_jobNotDone hg (by simp [hjob])

/-- `ReclaimDone` only changes the target job; other jobs are framed. -/
theorem K3_reclaimDone_frame_other {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J} (x : J) (hx : x ≠ j) :
    (step cfg s (.reclaimDone p g j)).jobState x = s.jobState x ∧
      (step cfg s (.reclaimDone p g j)).jobOwner x = s.jobOwner x ∧
      (step cfg s (.reclaimDone p g j)).jobPayload x = s.jobPayload x ∧
      (step cfg s (.reclaimDone p g j)).jobTicket x = s.jobTicket x := by
  by_cases hg : ReclaimGuard s p g j
  · have hs : step cfg s (.reclaimDone p g j) =
        { s with
            jobState := Function.update s.jobState j idle
            jobOwner := Function.update s.jobOwner j none
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, exec_reclaimDone_of_guard hg]
    rw [hs]
    simp [Function.update, hx]
  · rw [step, exec_reclaimDone_error hg]
    simp

/-- `TryCommit` only changes the target job; other jobs are framed. -/
theorem K3_tryCommit_frame_other {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J} (x : J) (hx : x ≠ j) :
    (step cfg s (.tryCommit p g j)).jobState x = s.jobState x ∧
      (step cfg s (.tryCommit p g j)).jobOwner x = s.jobOwner x ∧
      (step cfg s (.tryCommit p g j)).jobPayload x = s.jobPayload x ∧
      (step cfg s (.tryCommit p g j)).jobTicket x = s.jobTicket x := by
  by_cases hg : TryCommitGuard s p g j
  · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
    have hs : step cfg s (.tryCommit p g j) =
        { s with
            mem := cfg.commit op s.mem
            lastCommit := some (p, g, hh)
            jobState := Function.update s.jobState j idle
            jobOwner := Function.update s.jobOwner j none
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, heq]
    rw [hs]
    simp [Function.update, hx]
  · rw [step, exec_tryCommit_error hg]
    simp

theorem K3_reclaimDone_preserves_ticket {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} :
    (step cfg s (.reclaimDone p g j)).jobTicket j = s.jobTicket j := by
  by_cases hg : ReclaimGuard s p g j
  · have hs : step cfg s (.reclaimDone p g j) =
        { s with
            jobState := Function.update s.jobState j idle
            jobOwner := Function.update s.jobOwner j none
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, exec_reclaimDone_of_guard hg]
    rw [hs]
  · rw [step, exec_reclaimDone_error hg]

theorem K3_reclaimDone_clears_job {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : ReclaimGuard s p g j) :
    (step cfg s (.reclaimDone p g j)).jobState j = idle ∧
      (step cfg s (.reclaimDone p g j)).jobOwner j = none ∧
      (step cfg s (.reclaimDone p g j)).jobPayload j = none := by
  have hs : step cfg s (.reclaimDone p g j) =
      { s with
          jobState := Function.update s.jobState j idle
          jobOwner := Function.update s.jobOwner j none
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none } := by
    simp only [step, exec_reclaimDone_of_guard hg]
  rw [hs]
  simp

theorem K3_tryCommit_clears_job {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : TryCommitGuard s p g j) :
    (step cfg s (.tryCommit p g j)).jobState j = idle ∧
      (step cfg s (.tryCommit p g j)).jobOwner j = none ∧
      (step cfg s (.tryCommit p g j)).jobPayload j = none := by
  obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
  have hs : step cfg s (.tryCommit p g j) =
      { s with
          mem := cfg.commit op s.mem
          lastCommit := some (p, g, hh)
          jobState := Function.update s.jobState j idle
          jobOwner := Function.update s.jobOwner j none
          jobPayload := Function.update s.jobPayload j none
          confirmedTicket := Function.update s.confirmedTicket j 0
          sealedPayload := Function.update s.sealedPayload j none } := by
    simp only [step, heq]
  rw [hs]
  simp

theorem K3_tryCommit_preserves_ticket {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} :
    (step cfg s (.tryCommit p g j)).jobTicket j = s.jobTicket j := by
  by_cases hg : TryCommitGuard s p g j
  · obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
    have hs : step cfg s (.tryCommit p g j) =
        { s with
            mem := cfg.commit op s.mem
            lastCommit := some (p, g, hh)
            jobState := Function.update s.jobState j idle
            jobOwner := Function.update s.jobOwner j none
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, heq]
    rw [hs]
  · rw [step, exec_tryCommit_error hg]

/-! ## K4: completion uniqueness and ghost invariant -/

theorem K4_completionSound {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t) :
    CompletionSound t :=
  reachable_completionSound cfg hr

theorem K4_done_confirmed {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    {j : J} (hd : t.jobState j = done) : t.confirmedTicket j = t.jobTicket j :=
  ((reachable_inv cfg hr).ghosts.done_ghost j hd).1

theorem K4_done_payload_sealed {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    {j : J} (hd : t.jobState j = done) : t.jobPayload j = t.sealedPayload j :=
  ((reachable_inv cfg hr).ghosts.done_ghost j hd).2

/-- `Complete` changes the state exactly when the job is pending and the ticket
matches; every other call (idle, done, wrong ticket, zero, out-of-range) stutters. -/
theorem K4_complete_changes_iff_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op} :
    step cfg s (.complete j ticket payload) ≠ s ↔ CompleteGuard s j ticket := by
  constructor
  · intro hne
    by_contra hg
    rw [step, exec_complete_error hg] at hne
    exact hne rfl
  · intro hg heq
    have hs : step cfg s (.complete j ticket payload) =
        { s with
            jobState := Function.update s.jobState j done
            jobPayload := Function.update s.jobPayload j (some payload)
            confirmedTicket := Function.update s.confirmedTicket j ticket
            sealedPayload := Function.update s.sealedPayload j (some payload) } := by
      simp only [step, exec_complete_of_guard hg]
    rw [hs] at heq
    have hj := congrArg (fun st : State P R S J Op Sigma => st.jobState j) heq
    simp only [Function.update_self] at hj
    rw [hg.1] at hj
    cases hj

theorem K4_done_complete_no_overwrite {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hd : s.jobState j = done) :
    exec cfg (.complete j ticket payload) s = (s, .Error .jobNotPending) :=
  complete_done_error hd

theorem K4_stale_ticket_no_effect {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hjob : s.jobState j = pending) (hne : s.jobTicket j ≠ ticket) :
    exec cfg (.complete j ticket payload) s = (s, .Error .staleTicket) :=
  complete_error_staleTicket hjob hne

/-- Under `Inv` no non-idle job has ticket zero, so `Complete` with ticket 0 can
never satisfy the completion guard. -/
theorem K4_zero_ticket_not_guard {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} (hi : Inv cfg s) :
    ¬ CompleteGuard s j 0 := by
  intro hg
  have hpos : 0 < s.jobTicket j :=
    hi.jobs.ticket_pos_of_ne_idle j (by rw [hg.1]; decide)
  omega

/-- For any state satisfying `Inv`, a zero-ticket `Complete` is rejected and the whole
state is unchanged. -/
theorem K4_zero_ticket_complete_stutters {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {payload : Op} (hi : Inv cfg s) :
    step cfg s (.complete j 0 payload) = s := by
  rw [step, exec_complete_error (K4_zero_ticket_not_guard hi)]

theorem K4_zero_ticket_complete_rejected {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {payload : Op} (hi : Inv cfg s) :
    exec cfg (.complete j 0 payload) s = (s, .Error (completeError s j 0)) :=
  exec_complete_error (K4_zero_ticket_not_guard hi)

/-- Reachable-state corollary: zero-ticket `Complete` always stutters. -/
theorem K4_reachable_zero_ticket_complete_stutters {cfg : Config Op Sigma}
    {mem : Sigma} {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    {j : J} {payload : Op} :
    step cfg t (.complete j 0 payload) = t :=
  K4_zero_ticket_complete_stutters (reachable_inv cfg hr)

theorem K4_complete_accepted_seals {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hg : CompleteGuard s j ticket) :
    (step cfg s (.complete j ticket payload)).confirmedTicket j = ticket ∧
      (step cfg s (.complete j ticket payload)).sealedPayload j = some payload ∧
      (step cfg s (.complete j ticket payload)).jobPayload j = some payload := by
  have hs : step cfg s (.complete j ticket payload) =
      { s with
          jobState := Function.update s.jobState j done
          jobPayload := Function.update s.jobPayload j (some payload)
          confirmedTicket := Function.update s.confirmedTicket j ticket
          sealedPayload := Function.update s.sealedPayload j (some payload) } := by
    simp only [step, exec_complete_of_guard hg]
  rw [hs]
  simp

/-! ## K5: commit gate and payload provenance -/

theorem K5_lastCommit_guard {cfg : Config Op Sigma} {mem : Sigma}
    {t : State P R S J Op Sigma} (hr : Reachable cfg (State.init mem) t)
    {p : P} {g : Nat} {h : Handle S} (hw : t.lastCommit = some (p, g, h)) :
    0 < g ∧ t.active p = g ∧ ValidHandle h t :=
  (reachable_inv cfg hr).lastCommit_guard hw

/-- Only a successful `TryCommit` can change `mem`; it commits the payload extracted
from the target job, using the captured handle stored in its owner. -/
theorem K5_only_tryCommit_changes_mem (cfg : Config Op Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op) :
    (step cfg s c).mem = s.mem ∨
      ∃ (p : P) (g : Nat) (j : J) (op : Op),
        c = .tryCommit p g j ∧ TryCommitGuard s p g j ∧
          (step cfg s c).mem = cfg.commit op s.mem := by
  cases c with
  | attach p =>
      left
      simp only [step, exec, execAttach]
      split_ifs <;> simp_all
  | detachSession p g =>
      left
      simp only [step, exec, execDetachSession]
      split_ifs <;> simp_all
  | finishDrain p g =>
      left
      simp only [step, exec, execFinishDrain]
      split_ifs <;> simp_all
  | register p g r =>
      left
      simp only [step, exec, execRegister]
      split_ifs <;> simp_all
  | unregister p g r =>
      left
      simp only [step, exec, execUnregister]
      split_ifs <;> simp_all
  | bind slot =>
      left
      simp only [step, exec, execBind]
      split_ifs <;> simp_all
  | detachHandle slot g =>
      left
      simp only [step, exec, execDetachHandle]
      split_ifs <;> simp_all
  | newEpoch =>
      left
      simp only [step, exec, execNewEpoch]
      split_ifs <;> simp_all
  | submit p g h j =>
      left
      simp only [step, exec, execSubmit]
      split_ifs <;> simp_all
  | complete j ticket payload =>
      left
      simp only [step, exec, execComplete]
      split_ifs <;> simp_all
  | reclaimDone p g j =>
      left
      simp only [step, exec, execReclaimDone]
      split_ifs <;> simp_all
  | tryCommit p g j =>
      by_cases hg : TryCommitGuard s p g j
      · right
        obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
        exact ⟨p, g, j, op, rfl, hg, by simp [step, heq]⟩
      · left
        simp [step, exec_tryCommit_error hg]

/-- Every command except `TryCommit` leaves `mem` unchanged. -/
theorem K5_step_mem_of_not_tryCommit (cfg : Config Op Sigma)
    (s : State P R S J Op Sigma) (c : Cmd P R S J Op)
    (hc : ∀ (p : P) (g : Nat) (j : J), c ≠ .tryCommit p g j) :
    (step cfg s c).mem = s.mem := by
  rcases K5_only_tryCommit_changes_mem cfg s c with h | ⟨p, g, j, op, hc', _, _⟩
  · exact h
  · exact absurd hc' (hc p g j)

theorem K5_tryCommit_commits_payload {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : TryCommitGuard s p g j) :
    ∃ (h : Handle S) (op : Op),
      s.jobOwner j = some (p, g, h) ∧ s.jobPayload j = some op ∧
        (step cfg s (.tryCommit p g j)).mem = cfg.commit op s.mem ∧
        (step cfg s (.tryCommit p g j)).lastCommit = some (p, g, h) := by
  obtain ⟨hh, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hg
  refine ⟨hh, op, ho, hp, ?_, ?_⟩ <;> simp [step, heq]

theorem K5_tryCommit_error_mem {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} {g : Nat} {j : J} (hg : ¬ TryCommitGuard s p g j) :
    (step cfg s (.tryCommit p g j)).mem = s.mem := by
  rw [step, exec_tryCommit_error hg]

theorem K5_attach_clears_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} (hg : AttachGuard cfg s p) :
    (step cfg s (.attach p)).lastCommit = none := by
  have hs : step cfg s (.attach p) =
      { s with
          active := Function.update s.active p (s.sessGen p + 1)
          sessGen := Function.update s.sessGen p (s.sessGen p + 1)
          lastCommit := none } := by
    simp only [step, exec_attach_of_guard hg]
  rw [hs]

theorem K5_detachSession_clears_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} (hg : DetachSessionGuard s p g) :
    (step cfg s (.detachSession p g)).lastCommit = none := by
  have hs : step cfg s (.detachSession p g) =
      { s with
          active := Function.update s.active p 0
          owner := Function.update s.owner p
            (fun r => if s.owner p r = g then 0 else s.owner p r)
          draining := Function.update s.draining p (insert g (s.draining p))
          lastCommit := none } := by
    simp only [step, exec_detachSession_of_guard hg]
  rw [hs]

theorem K5_bind_clears_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {slot : S} (hg : BindGuard cfg s slot) :
    (step cfg s (.bind slot)).lastCommit = none := by
  have hs : step cfg s (.bind slot) =
      { s with
          live := Function.update s.live slot true
          gen := Function.update s.gen slot (s.gen slot + 1)
          lastCommit := none } := by
    simp only [step, exec_bind_of_guard hg]
  rw [hs]

theorem K5_detachHandle_clears_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {slot : S} {g : Nat}
    (hg : DetachHandleGuard s slot g) :
    (step cfg s (.detachHandle slot g)).lastCommit = none := by
  have hs : step cfg s (.detachHandle slot g) =
      { s with
          live := Function.update s.live slot false
          lastCommit := none } := by
    simp only [step, exec_detachHandle_of_guard hg]
  rw [hs]

theorem K5_newEpoch_clears_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} (hg : NewEpochGuard cfg s) :
    (step cfg s .newEpoch).lastCommit = none := by
  have hs : step cfg s .newEpoch =
      { s with epoch := s.epoch + 1, lastCommit := none } := by
    simp only [step, exec_newEpoch_of_guard hg]
  rw [hs]

theorem K5_finishDrain_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} :
    (step cfg s (.finishDrain p g)).lastCommit = s.lastCommit := by
  by_cases hg : FinishDrainGuard s p g
  · have hs : step cfg s (.finishDrain p g) =
        { s with
            draining := Function.update s.draining p ((s.draining p).erase g)
            dead := Function.update s.dead p (insert g (s.dead p)) } := by
      simp only [step, exec_finishDrain_of_guard hg]
    rw [hs]
  · rw [step, exec_finishDrain_error hg]

theorem K5_register_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R} :
    (step cfg s (.register p g r)).lastCommit = s.lastCommit := by
  by_cases hg : RegisterGuard s p g r
  · have hs : step cfg s (.register p g r) =
        { s with owner := updateOwner s.owner p r g } := by
      simp only [step, exec_register_of_guard hg]
    rw [hs]
  · rw [step, exec_register_error hg]

theorem K5_unregister_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R} :
    (step cfg s (.unregister p g r)).lastCommit = s.lastCommit := by
  by_cases hg : UnregisterGuard s p g r
  · have hs : step cfg s (.unregister p g r) =
        { s with owner := updateOwner s.owner p r 0 } := by
      simp only [step, exec_unregister_of_guard hg]
    rw [hs]
  · rw [step, exec_unregister_error hg]

theorem K5_submit_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j : J} :
    (step cfg s (.submit p g h j)).lastCommit = s.lastCommit := by
  by_cases hg : SubmitGuard cfg s p g h j
  · have hs : step cfg s (.submit p g h j) =
        { s with
            jobTicket := Function.update s.jobTicket j (s.jobTicket j + 1)
            jobState := Function.update s.jobState j pending
            jobOwner := Function.update s.jobOwner j (some (p, g, h))
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, exec_submit_of_guard hg]
    rw [hs]
  · rw [step, exec_submit_error hg]

theorem K5_complete_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op} :
    (step cfg s (.complete j ticket payload)).lastCommit = s.lastCommit := by
  by_cases hg : CompleteGuard s j ticket
  · have hs : step cfg s (.complete j ticket payload) =
        { s with
            jobState := Function.update s.jobState j done
            jobPayload := Function.update s.jobPayload j (some payload)
            confirmedTicket := Function.update s.confirmedTicket j ticket
            sealedPayload := Function.update s.sealedPayload j (some payload) } := by
      simp only [step, exec_complete_of_guard hg]
    rw [hs]
  · rw [step, exec_complete_error hg]

theorem K5_reclaimDone_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} :
    (step cfg s (.reclaimDone p g j)).lastCommit = s.lastCommit := by
  by_cases hg : ReclaimGuard s p g j
  · have hs : step cfg s (.reclaimDone p g j) =
        { s with
            jobState := Function.update s.jobState j idle
            jobOwner := Function.update s.jobOwner j none
            jobPayload := Function.update s.jobPayload j none
            confirmedTicket := Function.update s.confirmedTicket j 0
            sealedPayload := Function.update s.sealedPayload j none } := by
      simp only [step, exec_reclaimDone_of_guard hg]
    rw [hs]
  · rw [step, exec_reclaimDone_error hg]

theorem K5_tryCommit_error_lastCommit {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : ¬ TryCommitGuard s p g j) :
    (step cfg s (.tryCommit p g j)).lastCommit = s.lastCommit := by
  rw [step, exec_tryCommit_error hg]

/-! ## K6: result hygiene, boundary rejection and idempotence -/

/-- **K6 core**: any `Error` reply returns the entire input state unchanged. -/
theorem K6_error_identity {cfg : Config Op Sigma} {s s' : State P R S J Op Sigma}
    {c : Cmd P R S J Op} {e : Error}
    (h : exec cfg c s = (s', .Error e)) : s' = s :=
  exec_fst_eq_self_of_error h

theorem K6_reply_error_identity {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {c : Cmd P R S J Op} {e : Error} (h : reply cfg s c = .Error e) :
    step cfg s c = s :=
  step_eq_self_of_reply_error h

theorem K6_repeat_complete_done {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {j : J} {ticket : Nat} {payload : Op}
    (hd : s.jobState j = done) :
    exec cfg (.complete j ticket payload) s = (s, .Error .jobNotPending) :=
  complete_done_error hd

theorem K6_idle_reclaim_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (hg : 0 < g) (hjob : s.jobState j = idle) :
    exec cfg (.reclaimDone p g j) s = (s, .Error .jobNotDone) :=
  reclaim_error_jobNotDone hg (by simp [hjob])

theorem K6_reclaim_old_owner_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    {p' : P} {g' : Nat} {h : Handle S}
    (hg : 0 < g) (hjob : s.jobState j = done)
    (ho : s.jobOwner j = some (p', g', h)) (hne : ¬ (p' = p ∧ g' = g)) :
    exec cfg (.reclaimDone p g j) s = (s, .Error .ownerMismatch) := by
  apply reclaim_error_ownerMismatch hg hjob
  intro hom
  simp only [OwnerMatches, ho] at hom
  exact hne hom

theorem K6_register_conflict_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {r : R}
    (hs : 0 < g ∧ s.active p = g) (ho : s.owner p r ≠ 0) :
    exec cfg (.register p g r) s = (s, .Error .resourceBusy) :=
  register_error_resourceBusy hs ho

theorem K6_tryCommit_stale_session_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J}
    (h : ¬ (0 < g ∧ s.active p = g)) :
    exec cfg (.tryCommit p g j) s = (s, .Error .sessionInactive) :=
  tryCommit_error_sessionInactive h

theorem K6_detachHandle_zero_gen_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {slot : S} :
    exec cfg (.detachHandle slot 0) s = (s, .Error .staleHandle) := by
  apply exec_detachHandle_error
  simp

theorem K6_tryCommit_old_epoch_error {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} {h : Handle S}
    (hs : 0 < g ∧ s.active p = g) (hd : s.jobState j = done)
    (ho : s.jobOwner j = some (p, g, h)) (hne : s.epoch ≠ h.epoch) :
    exec cfg (.tryCommit p g j) s = (s, .Error .invalidHandle) :=
  tryCommit_error_invalidHandle hs hd ho (fun hv => hne hv.2.2.2)

theorem K6_attach_counterExhausted {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P}
    (ha : s.active p = 0) (hat : s.sessGen p = cfg.maxSessGen) :
    exec cfg (.attach p) s = (s, .Error .counterExhausted) :=
  attach_error_counterExhausted ha (by omega)

theorem K6_bind_counterExhausted {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {slot : S}
    (hl : s.live slot = false) (hat : s.gen slot = cfg.maxSlotGen) :
    exec cfg (.bind slot) s = (s, .Error .counterExhausted) :=
  bind_error_counterExhausted hl (by omega)

theorem K6_newEpoch_counterExhausted {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} (hat : s.epoch = cfg.maxEpoch) :
    exec cfg .newEpoch s = (s, .Error .counterExhausted) :=
  exec_newEpoch_error (by omega)

theorem K6_submit_counterExhausted {cfg : Config Op Sigma}
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {h : Handle S} {j : J}
    (hs : 0 < g ∧ s.active p = g) (hidle : s.jobState j = idle)
    (hv : ValidHandle h s) (hat : s.jobTicket j = cfg.maxTicket) :
    exec cfg (.submit p g h j) s = (s, .Error .counterExhausted) :=
  submit_error_counterExhausted hs hidle hv (by omega)

/-- Repeating a successful `Attach` has no effect (it is rejected as active). -/
theorem K6_attach_idempotent {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {p : P} (hg : AttachGuard cfg s p) :
    exec cfg (.attach p) (step cfg s (.attach p)) =
      (step cfg s (.attach p), .Error .sessionActive) := by
  have hs : step cfg s (.attach p) =
      { s with
          active := Function.update s.active p (s.sessGen p + 1)
          sessGen := Function.update s.sessGen p (s.sessGen p + 1)
          lastCommit := none } := by
    simp only [step, exec_attach_of_guard hg]
  apply attach_error_sessionActive
  rw [hs]
  simp [Function.update]

/-- Repeating `Bind` on a live slot is rejected and leaves the state unchanged. -/
theorem K6_bind_idempotent {cfg : Config Op Sigma} {s : State P R S J Op Sigma}
    {slot : S} (hg : BindGuard cfg s slot) :
    exec cfg (.bind slot) (step cfg s (.bind slot)) =
      (step cfg s (.bind slot), .Error .slotLive) := by
  have hs : step cfg s (.bind slot) =
      { s with
          live := Function.update s.live slot true
          gen := Function.update s.gen slot (s.gen slot + 1)
          lastCommit := none } := by
    simp only [step, exec_bind_of_guard hg]
  apply bind_error_slotLive
  rw [hs]
  simp [Function.update]

end Callbacks
