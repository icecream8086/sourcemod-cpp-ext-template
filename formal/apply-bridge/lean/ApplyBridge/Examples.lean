import ApplyBridge.Safety

/-!
# Non-vacuous positive witnesses and concrete domain instance

Small finite instance: `P = Fin 2`, `S = Fin 2`, `J = Fin 2`, `Op = Nat`,
`Mem = Nat`, addition domain with a 100 budget.  `demoInit` is a post-cold-setup
hot state with an active session, a live handle and two accepted jobs.  All
concrete evaluations below use kernel `decide` only (no `native_decide`).
-/

namespace ApplyBridge

def demoDomain : Domain Nat Nat where
  validate := fun op m => if m + op ≤ 100 then 0 else 1
  apply := fun op m => m + op
  format := fun _ => .internal

def demoCommit (op m : Nat) : Option Nat :=
  if m + op ≤ 100 then some (m + op) else none

theorem demo_domainSpec : DomainSpec demoDomain demoCommit := by
  constructor
  · intro op m
    unfold demoDomain demoCommit
    by_cases h : m + op ≤ 100
    · simp [h]
    · simp [h]
  · intro op m m' hm
    unfold demoDomain demoCommit at hm
    by_cases h : m + op ≤ 100
    · simp [h] at hm
      exact hm
    · simp [h] at hm

def demoHandle : Handle (Fin 2) := ⟨0, 3, 2⟩

def demoInit : State (Fin 2) (Fin 2) (Fin 2) Nat Nat where
  enableDirectWrite := true
  knownP := fun p => p == 0
  knownS := fun s => s == 0
  knownJ := fun _ => true
  active := fun p => if p = 0 then 7 else 0
  sessGen := fun p => if p = 0 then 7 else 0
  live := fun s => s == 0
  gen := fun s => if s = 0 then 3 else 0
  epoch := 2
  jobPlugin := fun _ => 0
  jobState := fun _ => .done
  jobOwnerGen := fun _ => 7
  jobHandle := fun _ => some demoHandle
  jobTicket := fun j => if j = 0 then 5 else 9
  jobPayload := fun j => if j = 0 then some 5 else some 4
  confirmed := fun j => if j = 0 then 5 else 9
  mem := 10
  lastWriter := fun _ => 0
  handleLastWrite := none
  lastCommit := none

def cmdWrite2 : HotCmd (Fin 2) (Fin 2) (Fin 2) Nat :=
  .write 0 7 demoHandle 2

def cmdCommit0 : HotCmd (Fin 2) (Fin 2) (Fin 2) Nat :=
  .commit 0 7 0

def cmdStale : HotCmd (Fin 2) (Fin 2) (Fin 2) Nat :=
  .write 0 6 demoHandle 2

def cmdDomainFail : HotCmd (Fin 2) (Fin 2) (Fin 2) Nat :=
  .write 0 7 demoHandle 100

def wWrite : State (Fin 2) (Fin 2) (Fin 2) Nat Nat :=
  (stepNew demoDomain demoInit cmdWrite2).1

def wCommit : State (Fin 2) (Fin 2) (Fin 2) Nat Nat :=
  (stepNew demoDomain demoInit cmdCommit0).1

def wSeq : State (Fin 2) (Fin 2) (Fin 2) Nat Nat :=
  (stepNew demoDomain wWrite cmdCommit0).1

def demoInitInv : Inv demoInit := by
  intro j
  unfold IdleShape
  simp [demoInit]

/-! ## Gate/validation facts -/

theorem gate_init_write : gate demoInit cmdWrite2 = .pass 2 := by decide
theorem validate_init_write :
    demoDomain.validate 2 demoInit.mem = 0 := by decide
theorem gate_init_commit : gate demoInit cmdCommit0 = .pass 5 := by decide
theorem validate_init_commit :
    demoDomain.validate 5 demoInit.mem = 0 := by decide
theorem gate_stale_init : gate demoInit cmdStale = .reject (.gate .SessionInactive) := by
  decide

theorem wWrite_eq :
    wWrite = recordSideEffects
      { demoInit with mem := demoDomain.apply 2 demoInit.mem } cmdWrite2 2 := by
  unfold wWrite
  rw [stepNew_gate_pass_zero (D := demoDomain) gate_init_write validate_init_write]

theorem step_write_eq :
    stepNew demoDomain demoInit cmdWrite2 = (wWrite, .ok) := by
  rw [wWrite_eq]
  exact stepNew_gate_pass_zero (D := demoDomain) gate_init_write validate_init_write

theorem wWrite_mem : wWrite.mem = 12 := by
  rw [wWrite_eq]
  rfl

theorem gate_write_then_commit : gate wWrite cmdCommit0 = .pass 5 := by
  rw [wWrite_eq]
  decide

theorem validate_write_then_commit :
    demoDomain.validate 5 wWrite.mem = 0 := by
  rw [wWrite_mem]
  decide

theorem gate_stale_after_write :
    gate wWrite cmdStale = .reject (.gate .SessionInactive) := by
  rw [wWrite_eq]
  decide

theorem wCommit_eq :
    wCommit = recordSideEffects
      { demoInit with mem := demoDomain.apply 5 demoInit.mem } cmdCommit0 5 := by
  unfold wCommit
  rw [stepNew_gate_pass_zero (D := demoDomain) gate_init_commit validate_init_commit]

theorem step_commit_eq :
    stepNew demoDomain demoInit cmdCommit0 = (wCommit, .ok) := by
  rw [wCommit_eq]
  exact stepNew_gate_pass_zero (D := demoDomain) gate_init_commit validate_init_commit

theorem wCommit_mem : wCommit.mem = 15 := by
  rw [wCommit_eq]
  rfl

theorem wSeq_eq :
    wSeq = recordSideEffects
      { wWrite with mem := demoDomain.apply 5 wWrite.mem } cmdCommit0 5 := by
  unfold wSeq
  rw [stepNew_gate_pass_zero (D := demoDomain) gate_write_then_commit
    validate_write_then_commit]

theorem wSeq_mem : wSeq.mem = 17 := by
  rw [wSeq_eq, wWrite_mem]
  rfl

theorem wSeq_eq_run :
    runNew demoDomain demoInit [cmdWrite2, cmdCommit0] = wSeq := by
  simp [runNew, wSeq, wWrite]

/-! ## Positive witnesses: reachability and concrete effects -/

theorem wWrite_reachable : ReachableNew demoDomain demoInit wWrite :=
  ⟨[cmdWrite2], by simpa [runNew, wWrite] using
    (mtr_run_new demoDomain demoInit [cmdWrite2])⟩

theorem wCommit_reachable : ReachableNew demoDomain demoInit wCommit :=
  ⟨[cmdCommit0], by simpa [runNew, wCommit] using
    (mtr_run_new demoDomain demoInit [cmdCommit0])⟩

theorem wSeq_reachable : ReachableNew demoDomain demoInit wSeq := by
  refine ⟨[cmdWrite2, cmdCommit0], ?_⟩
  have h := mtr_run_new demoDomain demoInit [cmdWrite2, cmdCommit0]
  rw [wSeq_eq_run] at h
  exact h

theorem wWrite_inv : Inv wWrite := reachable_inv demoDomain wWrite_reachable demoInitInv
theorem wCommit_inv : Inv wCommit := reachable_inv demoDomain wCommit_reachable demoInitInv
theorem wSeq_inv : Inv wSeq := reachable_inv demoDomain wSeq_reachable demoInitInv

theorem wWrite_ghosts_jobs :
    wWrite.mem = 12 ∧
    wWrite.lastCommit = some ⟨(0 : Fin 2), 7, demoHandle⟩ ∧
    wWrite.lastWriter 0 = 7 ∧ wWrite.handleLastWrite = some demoHandle ∧
    wWrite.jobState 0 = .done ∧ wWrite.jobOwnerGen 0 = 7 ∧
    wWrite.jobHandle 0 = some demoHandle ∧ wWrite.jobPayload 0 = some 5 ∧
    wWrite.confirmed 0 = 5 ∧ wWrite.jobTicket 0 = 5 := by
  rw [wWrite_eq]
  simp [recordSideEffects, Function.update, demoInit, demoDomain, cmdWrite2]

theorem wCommit_job_reset :
    wCommit.mem = 15 ∧
    wCommit.jobState 0 = .idle ∧ wCommit.jobOwnerGen 0 = 0 ∧
    wCommit.jobHandle 0 = none ∧ wCommit.jobPayload 0 = none ∧
    wCommit.confirmed 0 = 0 ∧ wCommit.jobTicket 0 = 5 := by
  rw [wCommit_eq]
  simp [recordSideEffects, Function.update, demoInit, demoDomain, cmdCommit0]

theorem wCommit_other_job_preserved :
    wCommit.jobState 1 = .done ∧ wCommit.jobOwnerGen 1 = 7 ∧
    wCommit.jobHandle 1 = some demoHandle ∧ wCommit.jobPayload 1 = some 4 ∧
    wCommit.confirmed 1 = 9 ∧ wCommit.jobTicket 1 = 9 := by
  rw [wCommit_eq]
  simp [recordSideEffects, Function.update, demoInit, demoDomain, cmdCommit0]

theorem wCommit_ghosts :
    wCommit.lastCommit = some ⟨(0 : Fin 2), 7, demoHandle⟩ ∧
    wCommit.lastWriter 0 = 7 ∧ wCommit.handleLastWrite = some demoHandle := by
  rw [wCommit_eq]
  simp [recordSideEffects, Function.update, demoInit, demoDomain, cmdCommit0]

theorem wSeq_job_reset :
    wSeq.mem = 17 ∧
    wSeq.jobState 0 = .idle ∧ wSeq.jobOwnerGen 0 = 0 ∧
    wSeq.jobHandle 0 = none ∧ wSeq.jobPayload 0 = none ∧
    wSeq.confirmed 0 = 0 ∧ wSeq.jobTicket 0 = 5 ∧
    wSeq.jobTicket 1 = 9 ∧ wSeq.jobState 1 = .done := by
  rw [wSeq_eq]
  simp [recordSideEffects, Function.update, wWrite_eq, demoInit,
    demoDomain, cmdWrite2, cmdCommit0]

theorem wSeq_ghosts :
    wSeq.lastCommit = some ⟨(0 : Fin 2), 7, demoHandle⟩ ∧
    wSeq.lastWriter 0 = 7 ∧ wSeq.handleLastWrite = some demoHandle := by
  rw [wSeq_eq]
  simp [recordSideEffects, Function.update, wWrite_eq, demoInit,
    demoDomain, cmdWrite2, cmdCommit0]

theorem wReject_identity :
    (stepNew demoDomain wWrite cmdStale).1 = wWrite ∧
    (stepNew demoDomain wWrite cmdStale).2 =
      .error { status := .SessionInactive, domain := 0 } := by
  rw [stepNew_gate_reject_identity (D := demoDomain) wWrite cmdStale gate_stale_after_write]
  simp [gateStatus]

theorem gate_domainFail :
    gate demoInit cmdDomainFail = .pass 100 := by decide

theorem validate_domainFail :
    demoDomain.validate 100 demoInit.mem ≠ 0 := by decide

theorem wDomainReject_identity :
    (stepNew demoDomain demoInit cmdDomainFail).1 = demoInit ∧
    (stepNew demoDomain demoInit cmdDomainFail).2 =
      .error { status := .DomainRejected, domain := 1 } := by
  rw [stepNew_domain_reject_identity (D := demoDomain) demoInit cmdDomainFail
    gate_domainFail validate_domainFail]
  simp [demoInit, demoDomain]

/-- On the concrete internal-formatter domain, old and new domain-rejection
cold kinds agree (`Internal`).  The general model leaves this formatter choice
to the domain. -/
theorem demo_domain_cold_kind_matches_old (code : Nat) :
    coldErrorKind demoDomain { status := .DomainRejected, domain := code } =
      LegacyError.toErrorKind .domainRejected := by
  rfl

/-- The old transition agrees on this concrete domain as an instance of the
general bridge theorem. -/
theorem demo_old_new_agree_write :
    (stepNew demoDomain demoInit cmdWrite2).2 = .ok ∧
    (stepOld demoCommit demoInit cmdWrite2).2 = .ok ∧
    (stepNew demoDomain demoInit cmdWrite2).1 =
      (stepOld demoCommit demoInit cmdWrite2).1 := by
  have h := bridge_old_new_agree demoDomain demoCommit demo_domainSpec
    demoInit cmdWrite2
  refine ⟨?_, (h.1).mp ?_, ?_⟩
  · rw [stepNew_gate_pass_zero (D := demoDomain) gate_init_write validate_init_write]
  · rw [stepNew_gate_pass_zero (D := demoDomain) gate_init_write validate_init_write]
  · exact h.2.1 (by
      rw [stepNew_gate_pass_zero (D := demoDomain) gate_init_write validate_init_write])

/-- Positive and rejected paths are all reachable from the configured initial
hot state; the combined witness is non-vacuous. -/
theorem positive_and_reject_witness :
    ReachableNew demoDomain demoInit wWrite ∧
    ReachableNew demoDomain demoInit wCommit ∧
    ReachableNew demoDomain demoInit wSeq ∧
    Inv wWrite ∧ Inv wCommit ∧ Inv wSeq ∧
    wWrite.mem = 12 ∧ wCommit.mem = 15 ∧ wSeq.mem = 17 ∧
    (stepNew demoDomain wWrite cmdStale).1 = wWrite ∧
    (stepNew demoDomain wWrite cmdStale).2 =
      .error { status := .SessionInactive, domain := 0 } := by
  refine ⟨wWrite_reachable, wCommit_reachable, wSeq_reachable,
    wWrite_inv, wCommit_inv, wSeq_inv, wWrite_mem, wCommit_mem, wSeq_mem,
    wReject_identity.1, wReject_identity.2⟩

end ApplyBridge
