import ApplyBridge.Invariant

/-!
# Bridge obligations: rejection zero-change, success equivalence and mapping

Theorems in this file close obligations 1–4 and 7 of the design section 4.6
under `DomainSpec`.  `stepNew` uses `validate`'s proof-carrying `Accepted` token,
so `applyMem` cannot run before both the shared protocol gate and domain
`validate` have passed.
-/

namespace ApplyBridge

variable {P S J Op Mem : Type*} [DecidableEq P] [DecidableEq J]

/-! ## Validation reductions -/

theorem validate_of_gate_reject {D : Domain Op Mem}
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} {e : LegacyError}
    (hg : gate s cmd = .reject e) :
    validate D s cmd =
      .rejected { status := gateStatus e, domain := 0 } := by
  unfold validate
  split
  · rename_i e' h'
    rw [hg] at h'
    injection h' with heq
    subst heq
    rfl
  · rename_i op' h'
    rw [hg] at h'
    cases h'

theorem validate_of_gate_pass_zero {D : Domain Op Mem}
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} {op : Op}
    (hg : gate s cmd = .pass op) (hv : D.validate op s.mem = 0) :
    validate D s cmd = .accepted ⟨op, hg, hv⟩ := by
  unfold validate
  split
  · rename_i e' h'
    rw [hg] at h'
    cases h'
  · rename_i op' h'
    have hop : op' = op := by
      rw [hg] at h'
      injection h' with hEq
      exact hEq.symm
    subst op'
    simp [hv]

theorem validate_of_gate_pass_nonzero {D : Domain Op Mem}
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} {op : Op}
    (hg : gate s cmd = .pass op) (hv : D.validate op s.mem ≠ 0) :
    validate D s cmd =
      .rejected { status := .DomainRejected, domain := D.validate op s.mem } := by
  unfold validate
  split
  · rename_i e' h'
    rw [hg] at h'
    cases h'
  · rename_i op' h'
    have hop : op' = op := by
      rw [hg] at h'
      injection h' with hEq
      exact hEq.symm
    subst op'
    simp [hv]

/-! ## Transition reductions -/

theorem stepNew_rejected {D : Domain Op Mem} {s : State P S J Op Mem}
    {cmd : HotCmd P S J Op} {out : ProtocolOutcome}
    (h : validate D s cmd = .rejected out) :
    stepNew D s cmd = (s, .error out) := by
  unfold stepNew
  rw [h]

theorem stepNew_accepted {D : Domain Op Mem} {s : State P S J Op Mem}
    {cmd : HotCmd P S J Op} {a : Accepted D s cmd}
    (h : validate D s cmd = .accepted a) :
    stepNew D s cmd =
      (recordSideEffects { s with mem := D.apply a.op s.mem } cmd a.op, .ok) := by
  unfold stepNew
  rw [h]
  rfl

theorem stepOld_gate_reject {commit : Op → Mem → Option Mem}
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} {e : LegacyError}
    (hg : gate s cmd = .reject e) :
    stepOld commit s cmd = (s, .error e) := by
  unfold stepOld
  rw [hg]

theorem stepOld_gate_pass_some {commit : Op → Mem → Option Mem}
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} {op : Op} {m : Mem}
    (hg : gate s cmd = .pass op) (hm : commit op s.mem = some m) :
    stepOld commit s cmd =
      (recordSideEffects { s with mem := m } cmd op, .ok) := by
  unfold stepOld
  rw [hg]
  simp [hm]

theorem stepOld_gate_pass_none {commit : Op → Mem → Option Mem}
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} {op : Op}
    (hg : gate s cmd = .pass op) (hm : commit op s.mem = none) :
    stepOld commit s cmd = (s, .error .domainRejected) := by
  unfold stepOld
  rw [hg]
  simp [hm]

theorem stepNew_gate_reject_identity (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op) {e : LegacyError}
    (hg : gate s cmd = .reject e) :
    stepNew D s cmd =
      (s, .error { status := gateStatus e, domain := 0 }) := by
  rw [stepNew_rejected (D := D) (validate_of_gate_reject (D := D) hg)]

theorem stepNew_gate_pass_zero (D : Domain Op Mem)
    {s : State P S J Op Mem} {cmd : HotCmd P S J Op} {op : Op}
    (hg : gate s cmd = .pass op) (hv : D.validate op s.mem = 0) :
    stepNew D s cmd =
      (recordSideEffects { s with mem := D.apply op s.mem } cmd op, .ok) := by
  rw [stepNew_accepted (D := D) (validate_of_gate_pass_zero (D := D) hg hv)]

theorem stepNew_domain_reject_identity (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op) {op : Op}
    (hg : gate s cmd = .pass op) (hv : D.validate op s.mem ≠ 0) :
    stepNew D s cmd =
      (s, .error { status := .DomainRejected, domain := D.validate op s.mem }) := by
  rw [stepNew_rejected (D := D)
    (validate_of_gate_pass_nonzero (D := D) hg hv)]

/-! ## Apply only after validation; rejection is exactly zero-change -/

/-- A rejected new transition returns the original state and an error reply. -/
theorem stepNew_not_validatePass (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (h : ¬ ValidatePass D s cmd) :
    (stepNew D s cmd).1 = s ∧ ∃ out, (stepNew D s cmd).2 = .error out := by
  unfold stepNew
  cases validate D s cmd with
  | rejected out => exact ⟨rfl, out, rfl⟩
  | accepted a =>
      exact absurd ⟨a.op, a.gate_pass, a.validate_zero⟩ h

/-- New success is equivalent to passing both protocol gate and domain
validation. -/
theorem stepNew_ok_iff_validatePass (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op) :
    (stepNew D s cmd).2 = .ok ↔ ValidatePass D s cmd := by
  constructor
  · intro h
    unfold stepNew at h
    cases hv : validate D s cmd with
    | rejected out =>
        rw [hv] at h
        simp at h
    | accepted a =>
        exact ⟨a.op, a.gate_pass, a.validate_zero⟩
  · rintro ⟨op, hg, hv⟩
    rw [stepNew_gate_pass_zero (D := D) hg hv]

theorem stepNew_ok_implies_validatePass (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (h : (stepNew D s cmd).2 = .ok) : ValidatePass D s cmd :=
  (stepNew_ok_iff_validatePass D s cmd).1 h

/-- Any state change of the new transition implies validation passed. -/
theorem stepNew_changes_implies_validatePass (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (h : (stepNew D s cmd).1 ≠ s) : ValidatePass D s cmd := by
  by_contra hnp
  have hs := (stepNew_not_validatePass D s cmd hnp).1
  exact h (by rw [hs])

/-- Structural Apply-last/no-write-before-validate theorem: if the new
transition succeeds or changes the state at all, validation (protocol gate and
domain validate) passed. -/
theorem stepNew_apply_only_after_validate (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (h : (stepNew D s cmd).1 ≠ s ∨ (stepNew D s cmd).2 = .ok) :
    ValidatePass D s cmd := by
  rcases h with hchg | hok
  · exact stepNew_changes_implies_validatePass D s cmd hchg
  · exact stepNew_ok_implies_validatePass D s cmd hok

/-- Conversely, any rejected new transition is exactly the original state with
an error and never reaches `applyMem`. -/
theorem stepNew_reject_zero_change (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (hout : ∃ out, (stepNew D s cmd).2 = .error out) :
    (stepNew D s cmd).1 = s := by
  rcases hout with ⟨out, hout⟩
  unfold stepNew at hout ⊢
  cases hv : validate D s cmd with
  | rejected out' => rfl
  | accepted a =>
      rw [hv] at hout
      simp at hout

/-- No validation means no state change in the new transition. -/
theorem stepNew_no_change_of_not_validatePass (D : Domain Op Mem)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (h : ¬ ValidatePass D s cmd) : (stepNew D s cmd).1 = s :=
  (stepNew_not_validatePass D s cmd h).1

/-! ## Core equivalence (`DomainSpec`) -/

/-- Helper: on a passed gate with `D.validate = 0`, both transitions take the
exact same side-effect path and state. -/
theorem bridge_gate_pass_success (D : Domain Op Mem)
    (commit : Op → Mem → Option Mem) (hspec : DomainSpec D commit)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op) {op : Op}
    (hg : gate s cmd = .pass op) (hv : D.validate op s.mem = 0) :
    stepNew D s cmd =
        (recordSideEffects { s with mem := D.apply op s.mem } cmd op, .ok) ∧
      stepOld commit s cmd =
        (recordSideEffects { s with mem := D.apply op s.mem } cmd op, .ok) := by
  have hsome : ∃ m', commit op s.mem = some m' :=
    (hspec.validate_zero_iff op s.mem).1 hv
  rcases hsome with ⟨m', hm'⟩
  have happly : D.apply op s.mem = m' :=
    hspec.apply_eq_of_commit op s.mem m' hm'
  constructor
  · rw [stepNew_gate_pass_zero (D := D) hg hv, happly]
  · rw [stepOld_gate_pass_some (commit := commit) hg hm', happly]

/-- Success sets of old copy-commit and new Validate→Apply coincide for every
state/command under the domain obligation. -/
theorem bridge_success_iff (D : Domain Op Mem)
    (commit : Op → Mem → Option Mem) (hspec : DomainSpec D commit)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op) :
    (stepNew D s cmd).2 = .ok ↔ (stepOld commit s cmd).2 = .ok := by
  cases hg : gate s cmd with
  | reject e =>
      rw [stepNew_gate_reject_identity (D := D) s cmd hg,
        stepOld_gate_reject (commit := commit) hg]
      simp
  | pass op =>
      by_cases hv : D.validate op s.mem = 0
      · rcases bridge_gate_pass_success D commit hspec s cmd hg hv with ⟨hn, ho⟩
        rw [hn, ho]
        simp
      · have hv' : D.validate op s.mem ≠ 0 := hv
        have hnone : commit op s.mem = none := by
          cases hc : commit op s.mem with
          | none => rfl
          | some m' =>
              have hz : D.validate op s.mem = 0 :=
                (hspec.validate_zero_iff op s.mem).2 ⟨m', hc⟩
              exact absurd hz hv
        rw [stepNew_domain_reject_identity (D := D) s cmd hg hv',
          stepOld_gate_pass_none (commit := commit) hg hnone]
        simp

/-- On success, new and old produce the *same* complete state: domain `mem`,
session/handle/job tables, ghosts, job reset and retained ticket. -/
theorem bridge_success_states_eq (D : Domain Op Mem)
    (commit : Op → Mem → Option Mem) (hspec : DomainSpec D commit)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (hnew : (stepNew D s cmd).2 = .ok) :
    (stepNew D s cmd).1 = (stepOld commit s cmd).1 := by
  cases hg : gate s cmd with
  | reject e =>
      rw [stepNew_gate_reject_identity (D := D) s cmd hg] at hnew
      simp at hnew
  | pass op =>
      by_cases hv : D.validate op s.mem = 0
      · rcases bridge_gate_pass_success D commit hspec s cmd hg hv with ⟨hn, ho⟩
        rw [hn, ho]
      · have hv' : D.validate op s.mem ≠ 0 := hv
        rw [stepNew_domain_reject_identity (D := D) s cmd hg hv'] at hnew
        simp at hnew

/-- On any rejected new transition, new and old are both exactly the input
state (so memory, all protocol fields, ghosts and jobs are identical), old also
fails, and the abstract error categories agree. -/
theorem bridge_failure_identity_and_category (D : Domain Op Mem)
    (commit : Op → Mem → Option Mem) (hspec : DomainSpec D commit)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op)
    (hfail : (stepNew D s cmd).2 ≠ .ok) :
    (stepNew D s cmd).1 = s ∧ (stepOld commit s cmd).1 = s ∧
      ∃ out oldErr,
        (stepNew D s cmd).2 = .error out ∧
        (stepOld commit s cmd).2 = .error oldErr ∧
        outcomeClass out = legacyErrorClass oldErr := by
  cases hg : gate s cmd with
  | reject e =>
      refine ⟨?_, ?_, ?_⟩
      · rw [stepNew_gate_reject_identity (D := D) s cmd hg]
      · rw [stepOld_gate_reject (commit := commit) hg]
      · refine ⟨{ status := gateStatus e, domain := 0 }, e, ?_, ?_, ?_⟩
        · rw [stepNew_gate_reject_identity (D := D) s cmd hg]
        · rw [stepOld_gate_reject (commit := commit) hg]
        · cases e <;> rfl
  | pass op =>
      by_cases hv : D.validate op s.mem = 0
      · have hne : (stepNew D s cmd).2 = .ok := by
          rw [stepNew_gate_pass_zero (D := D) hg hv]
        exact absurd hne hfail
      · have hv' : D.validate op s.mem ≠ 0 := hv
        have hnone : commit op s.mem = none := by
          cases hc : commit op s.mem with
          | none => rfl
          | some m' =>
              have hz : D.validate op s.mem = 0 :=
                (hspec.validate_zero_iff op s.mem).2 ⟨m', hc⟩
              exact absurd hz hv
        refine ⟨?_, ?_, ?_⟩
        · rw [stepNew_domain_reject_identity (D := D) s cmd hg hv']
        · rw [stepOld_gate_pass_none (commit := commit) hg hnone]
        · refine ⟨{ status := .DomainRejected, domain := D.validate op s.mem },
            .domainRejected, ?_, ?_, ?_⟩
          · rw [stepNew_domain_reject_identity (D := D) s cmd hg hv']
          · rw [stepOld_gate_pass_none (commit := commit) hg hnone]
          · rfl

/-- Combined old/new agreement: success is simultaneous; on success complete
states coincide; on failure both keep the input state and old/new categories
coincide. -/
theorem bridge_old_new_agree (D : Domain Op Mem)
    (commit : Op → Mem → Option Mem) (hspec : DomainSpec D commit)
    (s : State P S J Op Mem) (cmd : HotCmd P S J Op) :
    ((stepNew D s cmd).2 = .ok ↔ (stepOld commit s cmd).2 = .ok) ∧
      ((stepNew D s cmd).2 = .ok →
        (stepNew D s cmd).1 = (stepOld commit s cmd).1) ∧
      ((stepNew D s cmd).2 ≠ .ok →
        (stepNew D s cmd).1 = s ∧ (stepOld commit s cmd).1 = s ∧
          ∃ out oldErr,
            (stepNew D s cmd).2 = .error out ∧
            (stepOld commit s cmd).2 = .error oldErr ∧
            outcomeClass out = legacyErrorClass oldErr) := by
  refine ⟨bridge_success_iff D commit hspec s cmd,
    fun h => bridge_success_states_eq D commit hspec s cmd h,
    fun h => bridge_failure_identity_and_category D commit hspec s cmd h⟩

/-! ## Status/error mapping -/

/-- Explicit old-hot-gate error kind table from `protocol.h`. -/
theorem old_gate_error_kind_table :
    oldGateErrorKind .UnknownPlugin = some .invalidArgument ∧
    oldGateErrorKind .UnknownJob = some .invalidArgument ∧
    oldGateErrorKind .DirectWriteDisabled = some .permission ∧
    oldGateErrorKind .SessionInactive = some .conflict ∧
    oldGateErrorKind .InvalidHandle = some .conflict ∧
    oldGateErrorKind .JobNotDone = some .conflict ∧
    oldGateErrorKind .JobOwnerMismatch = some .permission ∧
    oldGateErrorKind .MissingPayload = some .notFound := by
  decide

/-- New hot-gate status → ErrorKind mapping agrees with the old gate table on
every status the modelled gates can produce. -/
theorem gate_error_mapping_matches_old (st : ProtocolStatus)
    (h : isHotGateStatus st = true) :
    protocolStatusErrorKind st = oldGateErrorKind st := by
  cases st <;>
    simp [isHotGateStatus, protocolStatusErrorKind, oldGateErrorKind] at h ⊢

/-- Cold mapping agreement for a gate rejection (independent of the domain
formatter, since `DomainRejected` is not a gate status). -/
theorem gate_reject_cold_mapping_agrees (D : Domain Op Mem)
    (st : ProtocolStatus) (h : isHotGateStatus st = true) :
    coldErrorKind D { status := st, domain := 0 } =
      LegacyError.toErrorKind (.gate st) := by
  cases st <;>
    simp [isHotGateStatus, coldErrorKind, protocolStatusErrorKind,
      LegacyError.toErrorKind, oldGateErrorKind] at h ⊢

/-- Old/new abstract category agreement for a domain rejection.  The new cold
kind comes from `Domain.format`, while old `commit = none` maps to `Internal`;
this theorem does not falsely identify those two cold formatters. -/
theorem domain_failure_category_agrees (code : Nat) :
    outcomeClass { status := .DomainRejected, domain := code } =
      legacyErrorClass .domainRejected := rfl

/-- New domain rejection uses the domain formatter at the cold boundary. -/
theorem domain_rejected_cold_formatter (D : Domain Op Mem) (code : Nat) :
    coldErrorKind D { status := .DomainRejected, domain := code } =
      some (D.format code) := rfl

/-- Old captured domain failure maps to `Internal`. -/
theorem old_domain_failure_kind :
    LegacyError.toErrorKind .domainRejected = some .internal := rfl

/-! ## Success effects (ghosts and job reset) -/

/-- Commit success resets the target job's owner/handle/payload/confirmed,
sets it idle, and retains its ticket. -/
theorem commit_success_job_fields (s : State P S J Op Mem)
    (p : P) (g : Nat) (j : J) (op : Op) (m : Mem) :
    let t := recordSideEffects { s with mem := m } (.commit p g j) op
    t.jobState j = .idle ∧ t.jobOwnerGen j = 0 ∧ t.jobHandle j = none ∧
      t.jobPayload j = none ∧ t.confirmed j = 0 ∧ t.jobTicket j = s.jobTicket j := by
  simp [recordSideEffects, Function.update]

/-- Commit success leaves every *other* job row (including its ticket)
unchanged. -/
theorem commit_success_other_jobs (s : State P S J Op Mem)
    (p : P) (g : Nat) (j : J) (op : Op) (m : Mem) {k : J} (hkj : k ≠ j) :
    let t := recordSideEffects { s with mem := m } (.commit p g j) op
    t.jobState k = s.jobState k ∧ t.jobOwnerGen k = s.jobOwnerGen k ∧
      t.jobHandle k = s.jobHandle k ∧ t.jobPayload k = s.jobPayload k ∧
      t.confirmed k = s.confirmed k ∧ t.jobTicket k = s.jobTicket k := by
  simp [recordSideEffects, Function.update, hkj]

/-- Commit success updates `lastCommit`, `lastWriter`, `handleLastWrite` from
the captured job handle and writes exactly `m` into `mem`. -/
theorem commit_success_ghosts (s : State P S J Op Mem)
    (p : P) (g : Nat) (j : J) (op : Op) (m : Mem) {h : Handle S}
    (hh : s.jobHandle j = some h) :
    let t := recordSideEffects { s with mem := m } (.commit p g j) op
    t.mem = m ∧ t.lastCommit = some ⟨p, g, h⟩ ∧
      t.lastWriter p = g ∧ t.handleLastWrite = some h := by
  simp [recordSideEffects, Function.update, hh]

/-- Commit success leaves sessions, resources/layout flags, handles, epoch and
all job-ticket counters untouched. -/
theorem commit_success_frame (s : State P S J Op Mem)
    (p : P) (g : Nat) (j : J) (op : Op) (m : Mem) :
    let t := recordSideEffects { s with mem := m } (.commit p g j) op
    t.enableDirectWrite = s.enableDirectWrite ∧ t.knownP = s.knownP ∧
      t.knownS = s.knownS ∧ t.knownJ = s.knownJ ∧
      t.active = s.active ∧ t.sessGen = s.sessGen ∧ t.live = s.live ∧
      t.gen = s.gen ∧ t.epoch = s.epoch ∧ t.jobPlugin = s.jobPlugin ∧
      t.jobTicket = s.jobTicket := by
  simp [recordSideEffects]

/-- Direct-write success updates ghosts and memory, and leaves every job row
(including state, owner/handle/payload/confirmed/ticket) untouched. -/
theorem write_success_ghosts_and_jobs (s : State P S J Op Mem)
    (p : P) (g : Nat) (h : Handle S) (op : Op) (m : Mem) (j : J) :
    let t := recordSideEffects { s with mem := m } (.write p g h op) op
    t.mem = m ∧ t.lastCommit = some ⟨p, g, h⟩ ∧
      t.lastWriter p = g ∧ t.handleLastWrite = some h ∧
      t.jobState j = s.jobState j ∧ t.jobOwnerGen j = s.jobOwnerGen j ∧
      t.jobHandle j = s.jobHandle j ∧ t.jobPayload j = s.jobPayload j ∧
      t.confirmed j = s.confirmed j ∧ t.jobTicket j = s.jobTicket j := by
  simp [recordSideEffects, Function.update]

/-- Direct-write success also leaves session/handle tables, epoch and layout
unchanged. -/
theorem write_success_frame (s : State P S J Op Mem)
    (p : P) (g : Nat) (h : Handle S) (op : Op) (m : Mem) :
    let t := recordSideEffects { s with mem := m } (.write p g h op) op
    t.active = s.active ∧ t.sessGen = s.sessGen ∧ t.live = s.live ∧
      t.gen = s.gen ∧ t.epoch = s.epoch ∧ t.jobPlugin = s.jobPlugin ∧
      t.jobTicket = s.jobTicket := by
  simp [recordSideEffects]

end ApplyBridge
