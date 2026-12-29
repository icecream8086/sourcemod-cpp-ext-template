import Progress.StepLemmas

set_option linter.unusedSectionVars false

/-!
# Progress.Liveness: conditional liveness over the real Callbacks state machine

This module proves the four families of liveness results requested by
`formal/progress/SPEC.md` §1–§4:

* `workerCompletionLiveness`: `WorkerFair` + a pending job implies eventual `done`.
* `commitLiveness_continuousEnabled_vacuous`: the literal continuous-`Enabled` SPEC
  form; its hypotheses are jointly inconsistent for this self-disabling action, so it is
  **vacuous** and not a liveness guarantee.  The usable theorem is `commitLiveness_until_taken`
  (gate persists **until TryCommit is selected**); `commitLiveness_of_stableGate_vacuous`
  is the also-inconsistent stable-gate corollary; `worker_then_commit` combines worker+until-taken.
* `drainAttachLiveness`: `WeakFair (Attach p)` and `WeakFair (FinishDrain p g)` for the
  initially draining generations, from a state with `active p = 0` and
  `sessGen p < cfg.maxSessGen`, imply eventual `active p > 0` (new session attached),
  for either value of `cfg.allowOverlap`.
* `reclaimLiveness`: a done job with a matching positive owner generation and
  `WeakFair (ReclaimDone p g j)` eventually leaves `done`.

Everything is untimed and conditional on the explicit fairness hypotheses.  See
`README.md` / `RESULTS.md` for the exact reading of every premise and for the
vacuity/necessity discussion.
-/

namespace Progress

open Callbacks
open Composition.JobState

variable {P R S J Op Sigma : Type*}
  [DecidableEq P] [DecidableEq R] [DecidableEq S] [DecidableEq J]

/-! ## Worker completion liveness -/

/-- **Worker completion liveness.**  In any infinite real `Callbacks` execution that
satisfies worker completion fairness, a job that is `pending` at time `n` is `done` at
some time `m ≥ n`.  No session liveness, handle validity, epoch stability or bound
hypothesis is needed: an accepted `Complete` checks only `pending` and the ticket. -/
theorem workerCompletionLiveness (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma}
    (hexec : Executes cfg s0 cmd st) (hwf : WorkerFair cfg st cmd)
    {n : Nat} {j : J} (hp : (st n).jobState j = pending) :
    ∃ m : Nat, n ≤ m ∧ (st m).jobState j = done := by
  set t : Nat := (st n).jobTicket j with ht
  obtain ⟨m, hm, payload, hcmd⟩ := hwf n j t ⟨hp, ht.symm⟩
  -- Along `[n, m]`, either `done` was already reached, or the job is still pending
  -- with the same ticket `t`; its ticket never changes while pending.
  have hP : ∀ k : Nat, n ≤ k → k ≤ m →
      (∃ r : Nat, n ≤ r ∧ r ≤ k ∧ (st r).jobState j = done) ∨
        ((st k).jobState j = pending ∧ (st k).jobTicket j = t) := by
    intro k hnk
    induction k, hnk using Nat.le_induction with
    | base =>
        intro _
        exact Or.inr ⟨hp, ht.symm⟩
    | succ k hk ih =>
        intro hkm
        rcases ih (by omega) with ⟨r, hnr, hrk, hrdone⟩ | ⟨hpk, htk⟩
        · exact Or.inl ⟨r, hnr, by omega, hrdone⟩
        · rcases jobState_step_of_pending (cfg := cfg) (s := st k) (c := cmd k) hpk with
            hnext | hnext
          · have htk' : (st (k + 1)).jobTicket j = t := by
              rw [executes_step hexec k]
              rw [jobTicket_step_of_pending (cfg := cfg) (s := st k) (c := cmd k) hpk, htk]
            exact Or.inr ⟨by rw [executes_step hexec k]; exact hnext, htk'⟩
          · exact Or.inl ⟨k + 1, by omega, by omega, by
              rw [executes_step hexec k]; exact hnext⟩
  rcases hP m hm le_rfl with ⟨r, hnr, hrm, hrdone⟩ | ⟨hpm, htm⟩
  · exact ⟨r, hnr, hrdone⟩
  · -- At `m` the job is still pending with its ticket `t`; the fairness witness
    -- `cmd m = complete j t payload` therefore satisfies the real `CompleteGuard`.
    have hdone_next : (st (m + 1)).jobState j = done := by
      rw [executes_step hexec m, hcmd, ← htm]
      exact complete_step_jobState_done (cfg := cfg) (s := st m) (j := j) (payload := payload) hpm
    exact ⟨m + 1, Nat.le_trans hm (Nat.le_succ m), hdone_next⟩

/-- Same statement with the `EventuallyFrom` modality. -/
theorem workerCompletionLiveness_eventually (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma}
    (hexec : Executes cfg s0 cmd st) (hwf : WorkerFair cfg st cmd)
    {n : Nat} {j : J} (hp : (st n).jobState j = pending) :
    EventuallyFrom st n (fun s => s.jobState j = done) :=
  workerCompletionLiveness cfg hexec hwf hp

/-! ## Fair selection from a gate that persists until taken -/

/-- If a command is enabled **as long as it has not yet been taken** from `N` on, and
`a` is weakly fair, then some `n ≥ N` selects `a` at a state where it is enabled; in
fact the first such selection is enabled.  This is the standard usable form of weak
fairness for one-shot commands: their gate cannot stay enabled after they are taken,
so the literal "enabled at all times from N" premise is incompatible with fairness
and success (see `not_stably_enabled_tryCommit_of_weakFair`). -/
theorem exists_selected_enabled_until {cfg : Config Op Sigma}
    {st : Nat → State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {a : Cmd P R S J Op} {N : Nat}
    (hwf : WeakFair cfg st cmd a)
    (hstab : ∀ n : Nat, N ≤ n →
      (∀ m : Nat, N ≤ m → m < n → cmd m ≠ a) → Enabled cfg (st n) a) :
    ∃ n : Nat, N ≤ n ∧ cmd n = a ∧ Enabled cfg (st n) a ∧
      (∀ m : Nat, N ≤ m → m < n → cmd m ≠ a) := by
  classical
  by_cases hex : ∃ n : Nat, N ≤ n ∧ cmd n = a
  · let n := Nat.find hex
    have hn : N ≤ n ∧ cmd n = a := Nat.find_spec hex
    have hmin : ∀ m : Nat, m < n → ¬ (N ≤ m ∧ cmd m = a) :=
      fun m hm => Nat.find_min hex hm
    have hbefore : ∀ m : Nat, N ≤ m → m < n → cmd m ≠ a := by
      intro m hNm hmn hcmd
      exact hmin m hmn ⟨hNm, hcmd⟩
    exact ⟨n, hn.1, hn.2, hstab n hn.1 hbefore, hbefore⟩
  · have hno : ∀ n : Nat, N ≤ n → cmd n ≠ a := by
      intro n hn hcmd
      exact hex ⟨n, hn, hcmd⟩
    have hen : ∀ n : Nat, N ≤ n → Enabled cfg (st n) a := by
      intro n hn
      exact hstab n hn (fun m hNm _ hcmd => hno m hNm hcmd)
    obtain ⟨n, hn, hcmd⟩ := hwf N hen
    exact absurd hcmd (hno n hn)

/-! ## Commit liveness -/

/-- What a successful `TryCommit p g j` does to the real state, exactly: it commits
`op` to `mem`, records `(p,g,h)` in `lastCommit`, resets the job to `idle` (owner none,
payload none, ticket preserved), leaves all sessions/resources/handles/epochs/other jobs
untouched, is disabled immediately afterwards and rejects its immediate repetition with
`Error jobNotDone`. -/
def CommitPost (cfg : Config Op Sigma) (s t : State P R S J Op Sigma)
    (p : P) (g : Nat) (j : J) (h : Handle S) (op : Op) : Prop :=
  t.mem = cfg.commit op s.mem ∧
    t.lastCommit = some (p, g, h) ∧
    t.jobState j = idle ∧
    t.jobOwner j = none ∧
    t.jobPayload j = none ∧
    t.jobTicket j = s.jobTicket j ∧
    t.active p = s.active p ∧
    t.epoch = s.epoch ∧
    t.sessGen = s.sessGen ∧
    t.draining = s.draining ∧
    t.live = s.live ∧
    t.gen = s.gen ∧
    t.owner = s.owner ∧
    (∀ x : J, x ≠ j → t.jobState x = s.jobState x ∧
      t.jobOwner x = s.jobOwner x ∧ t.jobPayload x = s.jobPayload x) ∧
    ¬ Enabled cfg t (.tryCommit p g j) ∧
    exec cfg (.tryCommit p g j) t = (t, .Error .jobNotDone)

/-- From the concrete gate data at a selected `TryCommit`, derive the whole
`CommitPost` for the following state. -/
theorem commitOutcome (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {n : Nat} {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op}
    (hcmd : cmd n = .tryCommit p g j)
    (hgate : TryCommitGate cfg (st n) p g j h op) :
    CommitPost cfg (st n) (st (n + 1)) p g j h op := by
  have heff := tryCommit_effect_of_gate cfg hexec hcmd hgate
  have haft := tryCommit_after_commit_error cfg hexec hcmd hgate
  obtain ⟨hmem, hlast, hjob, hown, hpay, htk, hact, hepoch, hsess, hdrain, hlive,
    hgen, howner, hframe⟩ := heff
  obtain ⟨hidle, hnotenabled, herr⟩ := haft
  exact ⟨hmem, hlast, hjob, hown, hpay, htk, hact, hepoch, hsess, hdrain, hlive,
    hgen, howner, hframe, hnotenabled, herr⟩

/-- A real guard at a state whose payload is `some op` yields the concrete gate
witness with that same `op` and the captured handle from the job's owner. -/
theorem tryCommitGate_at_of_guard_payload (cfg : Config Op Sigma)
    {s : State P R S J Op Sigma} {p : P} {g : Nat} {j : J} {op : Op}
    (hg : TryCommitGuard s p g j) (hpayload : s.jobPayload j = some op) :
    ∃ h : Handle S, TryCommitGate cfg s p g j h op := by
  rcases hg with ⟨hg0, hact, hdone, hrest⟩
  cases ho : s.jobOwner j with
  | none => simp [ho, hpayload] at hrest
  | some x =>
      rcases x with ⟨p', g', h⟩
      simp only [ho, hpayload] at hrest
      rcases hrest with ⟨hp', hg', hv⟩
      refine ⟨h, hg0, hact, hdone, ?_, hv, hpayload⟩
      rw [ho]
      simp [hp', hg']

/-- If `TryCommit p g j` is enabled at every state from `N` on, it is enabled at
state `N`; from the gate at `N` and the guard at a selected time `n ≥ N`, the gate
data persists to `n`: owner, payload and ticket cannot change while the job stays
`done`. -/
theorem commitLiveness_select (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op} {N : Nat}
    (hwf : WeakFair cfg st cmd (.tryCommit p g j))
    (hen : ∀ n : Nat, N ≤ n → Enabled cfg (st n) (.tryCommit p g j))
    (hN : TryCommitGate cfg (st N) p g j h op) :
    ∃ n : Nat, N ≤ n ∧ cmd n = .tryCommit p g j ∧
      TryCommitGate cfg (st n) p g j h op := by
  have hguard_all : ∀ k : Nat, N ≤ k → TryCommitGuard (st k) p g j :=
    fun k hk => (enabled_tryCommit_iff cfg (st k) p g j).mp (hen k hk)
  have hdone_all : ∀ k : Nat, N ≤ k → (st k).jobState j = done :=
    fun k hk => (hguard_all k hk).2.2.1
  have hfields := job_fields_eq_of_done_all (cfg := cfg) (st := st) (cmd := cmd)
    (n0 := N) (j := j) (fun k => executes_step hexec k) hdone_all
  obtain ⟨n, hnN, hcmdn⟩ := hwf N hen
  have hgn : TryCommitGuard (st n) p g j := hguard_all n hnN
  have hfn := hfields n hnN
  have howner : (st n).jobOwner j = some (p, g, h) := by
    rw [hfn.1]; exact hN.2.2.2.1
  have hpayload : (st n).jobPayload j = some op := by
    rw [hfn.2.1]; exact hN.2.2.2.2.2
  refine ⟨n, hnN, hcmdn, hgn.1, hgn.2.1, hgn.2.2.1, howner, ?_, hpayload⟩
  have hrest := hgn.2.2.2
  rw [howner, hpayload] at hrest
  exact hrest.2.2

/-- **VACUOUS literal continuous-`Enabled` commit liveness — not a guarantee.**
If `TryCommit p g j` is weakly fair and enabled at every state from `N` on, and
the payload at `N` is `some op`, then at some `n ≥ N` the run selects it and
commits `op` with all effects in `CommitPost`.

Note (documented in `RESULTS.md`): with the one-shot, self-disabling `TryCommit`,
"weakly fair" and "enabled at every state from `N`" are jointly inconsistent —
see `not_stably_enabled_tryCommit_of_weakFair` (it proves `False` from them).
The usable, satisfiable statement is `commitLiveness_until_taken`. -/
theorem commitLiveness_continuousEnabled_vacuous (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {j : J} {op : Op} {N : Nat}
    (hwf : WeakFair cfg st cmd (.tryCommit p g j))
    (hen : ∀ n : Nat, N ≤ n → Enabled cfg (st n) (.tryCommit p g j))
    (hpayload : (st N).jobPayload j = some op) :
    ∃ n : Nat, N ≤ n ∧ ∃ h : Handle S,
      cmd n = .tryCommit p g j ∧
        TryCommitGate cfg (st n) p g j h op ∧
        CommitPost cfg (st n) (st (n + 1)) p g j h op := by
  have hgN : TryCommitGuard (st N) p g j :=
    (enabled_tryCommit_iff cfg (st N) p g j).mp (hen N le_rfl)
  obtain ⟨h, hgateN⟩ := tryCommitGate_at_of_guard_payload (cfg := cfg) hgN hpayload
  obtain ⟨n, hnN, hcmdn, hgate⟩ := commitLiveness_select cfg hexec hwf hen hgateN
  exact ⟨n, hnN, h, hcmdn, hgate, commitOutcome cfg hexec hcmdn hgate⟩

/-- **Usable commit liveness (until taken).**  If the concrete `TryCommit` gate holds
at every state from `N` on **as long as `TryCommit` has not yet been selected in
`[N, n)`**, and `TryCommit` is weakly fair, then the first selection `n ≥ N` occurs at
an enabled state, commits `op`, and every component of `CommitPost` holds.  Unlike
the literal continuous-`Enabled` form, these hypotheses are satisfiable (see
`Progress.Examples`). -/
theorem commitLiveness_until_taken (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op} {N : Nat}
    (hwf : WeakFair cfg st cmd (.tryCommit p g j))
    (hstable : ∀ n : Nat, N ≤ n →
      (∀ m : Nat, N ≤ m → m < n → cmd m ≠ .tryCommit p g j) →
        TryCommitGate cfg (st n) p g j h op) :
    ∃ n : Nat, N ≤ n ∧ cmd n = .tryCommit p g j ∧
      TryCommitGate cfg (st n) p g j h op ∧
      CommitPost cfg (st n) (st (n + 1)) p g j h op := by
  have hstab : ∀ n : Nat, N ≤ n →
      (∀ m : Nat, N ≤ m → m < n → cmd m ≠ .tryCommit p g j) →
        Enabled cfg (st n) (.tryCommit p g j) :=
    fun n hn hbefore => enabled_tryCommit_of_gate (cfg := cfg) (hstable n hn hbefore)
  obtain ⟨n, hnN, hcmdn, _, hbefore⟩ :=
    exists_selected_enabled_until (cfg := cfg) hwf hstab
  have hgate := hstable n hnN hbefore
  exact ⟨n, hnN, hcmdn, hgate, commitOutcome cfg hexec hcmdn hgate⟩

/-- **VACUOUS** corollary: a gate that holds at **every** state from `N` on (fixed
`p,g,j,h,op`) makes `TryCommit` continuously enabled; weak fairness then selects it
and `CommitPost` holds.  As with `commitLiveness_continuousEnabled_vacuous`, the
stable-gate + fairness hypotheses cannot be jointly satisfied by a real execution:
a successful commit makes the gate false at the next state. -/
theorem commitLiveness_of_stableGate_vacuous (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op} {N : Nat}
    (hwf : WeakFair cfg st cmd (.tryCommit p g j))
    (hstable : StableTryCommitGate cfg st p g j h op N) :
    ∃ n : Nat, N ≤ n ∧ cmd n = .tryCommit p g j ∧
      TryCommitGate cfg (st n) p g j h op ∧
      CommitPost cfg (st n) (st (n + 1)) p g j h op := by
  have hen := enabled_tryCommit_of_stableGate (cfg := cfg) hstable
  obtain ⟨n, hnN, hcmdn, hgate⟩ :=
    commitLiveness_select cfg hexec hwf hen (hstable N le_rfl)
  exact ⟨n, hnN, hcmdn, hgate, commitOutcome cfg hexec hcmdn hgate⟩

/-- **Impossibility of a continuously enabled, weakly fair, self-disabling action.**
If `TryCommit p g j` is enabled at every state from `N` on and is weakly fair, then a
contradiction follows: fairness selects it at some `n ≥ N`; the real effect makes the
job `idle`, so the command is disabled at `n+1`, contradicting continuous enabling.
This records explicitly why the literal `commitLiveness_continuousEnabled_vacuous` hypotheses are inconsistent
(and therefore why `commitLiveness_until_taken` is the non-vacuous formulation). -/
theorem not_stably_enabled_tryCommit_of_weakFair (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {j : J} {N : Nat}
    (hwf : WeakFair cfg st cmd (.tryCommit p g j))
    (hen : ∀ n : Nat, N ≤ n → Enabled cfg (st n) (.tryCommit p g j)) : False := by
  obtain ⟨n, hnN, hcmdn⟩ := hwf N hen
  have hgn : TryCommitGuard (st n) p g j :=
    (enabled_tryCommit_iff cfg (st n) p g j).mp (hen n hnN)
  obtain ⟨h, op, ho, hp, heq⟩ := tryCommit_of_guard (cfg := cfg) hgn
  have hdone_next : (st (n + 1)).jobState j = done :=
    (enabled_tryCommit_iff cfg (st (n + 1)) p g j).mp (hen (n + 1) (Nat.le_succ_of_le hnN)) |>.2.2.1
  have hidle : (st (n + 1)).jobState j = idle := by
    rw [executes_step hexec n, hcmdn, step, heq]
    simp
  rw [hidle] at hdone_next
  cases hdone_next

/-- The same observation for `Attach p`: if `Attach p` is enabled at every state from
`N` on and weakly fair, then it is selected at some `n ≥ N`; the successful attach
makes `active p > 0`, hence `Attach p` is disabled at `n+1`, contradicting continuous
enabling.  Thus under `WeakFair (Attach p)` the weak-fairness antecedent can never be
true, for any `N`. -/
theorem not_stably_enabled_attach_of_weakFair (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {N : Nat} (hwf : WeakFair cfg st cmd (.attach p))
    (hen : ∀ n : Nat, N ≤ n → Enabled cfg (st n) (.attach p)) : False := by
  obtain ⟨n, hnN, hcmdn⟩ := hwf N hen
  have hg : AttachGuard cfg (st n) p := (enabled_attach_iff cfg (st n) p).mp (hen n hnN)
  have hpos : 0 < (st (n + 1)).active p := by
    rw [executes_step hexec n, hcmdn]
    exact active_attach_step_pos (cfg := cfg) hg
  have hgnext : AttachGuard cfg (st (n + 1)) p :=
    (enabled_attach_iff cfg (st (n + 1)) p).mp (hen (n + 1) (Nat.le_succ_of_le hnN))
  have hzero : (st (n + 1)).active p = 0 := hgnext.1
  omega

/-- The same observation for `FinishDrain p g`: if it is enabled at every state from
`N` on and weakly fair, it is selected at some `n ≥ N`; the successful drain removes
`g` from `draining p`, so `FinishDrain p g` is disabled at `n+1`, contradicting
continuous enabling.  Thus under `WeakFair (FinishDrain p g)` its weak-fairness
antecedent can never be true, for any `N`. -/
theorem not_stably_enabled_finishDrain_of_weakFair (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {N : Nat} (hwf : WeakFair cfg st cmd (.finishDrain p g))
    (hen : ∀ n : Nat, N ≤ n → Enabled cfg (st n) (.finishDrain p g)) : False := by
  obtain ⟨n, hnN, hcmdn⟩ := hwf N hen
  have hg : FinishDrainGuard (st n) p g :=
    (enabled_finishDrain_iff cfg (st n) p g).mp (hen n hnN)
  have hnot : g ∉ (st (n + 1)).draining p := by
    rw [executes_step hexec n, hcmdn]
    exact (K1_finishDrain_moves (cfg := cfg) (s := st n) (p := p) (g := g) hg).1
  have hgnext : FinishDrainGuard (st (n + 1)) p g :=
    (enabled_finishDrain_iff cfg (st (n + 1)) p g).mp (hen (n + 1) (Nat.le_succ_of_le hnN))
  exact hnot hgnext.2

/-- **Worker completion followed by a commit (combined usable form).**  If job `j` is
`pending` at `n0`, worker fairness gives some `m ≥ n0` with the job `done`; if from that
`done` state onwards the environment keeps the full concrete gate (fixed `p,g,h,op`)
true at every later state **until `TryCommit p g j` is selected**, and `TryCommit` is
weakly fair, then at some `n ≥ m` the run selects it and commits `op` with all
`CommitPost` effects.  Both fairness assumptions are used; the hypothesis on `hstable`
is exactly the stability promise that prevents `DetachSession`/`NewEpoch`/etc. from
breaking the gate before the commit is scheduled. -/
theorem worker_then_commit (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {j : J} {h : Handle S} {op : Op} {n0 : Nat}
    (hworker : WorkerFair cfg st cmd)
    (hwf : WeakFair cfg st cmd (.tryCommit p g j))
    (hpending : (st n0).jobState j = pending)
    (hstable : ∀ m : Nat, n0 ≤ m → (st m).jobState j = done →
      ∀ k : Nat, m ≤ k →
        (∀ r : Nat, m ≤ r → r < k → cmd r ≠ .tryCommit p g j) →
          TryCommitGate cfg (st k) p g j h op) :
    ∃ m : Nat, n0 ≤ m ∧ (st m).jobState j = done ∧
      ∃ n : Nat, m ≤ n ∧ cmd n = .tryCommit p g j ∧
        TryCommitGate cfg (st n) p g j h op ∧
        CommitPost cfg (st n) (st (n + 1)) p g j h op := by
  obtain ⟨m, hm0, hmdone⟩ := workerCompletionLiveness cfg hexec hworker hpending
  obtain ⟨n, hnm, hcmdn, hgate, hpost⟩ :=
    commitLiveness_until_taken cfg hexec (p := p) (g := g) (j := j) (h := h) (op := op)
      (N := m) hwf (hstable m hm0 hmdone)
  exact ⟨m, hm0, hmdone, n, hnm, hcmdn, hgate, hpost⟩

/-! ## Drain-then-attach liveness -/

/-- **Drain → re-attach liveness.**  In an infinite real execution, if at `n0` the
plugin `p` is inactive (`active p = 0`) and its session counter is not exhausted
(`sessGen p < cfg.maxSessGen`), and weak fairness holds for `Attach p` and for
`FinishDrain p g` for every generation `g` draining at `n0`, then eventually
`active p > 0`.

`cfg.allowOverlap` is arbitrary:

* `true`: `Attach p` is enabled at every state from `n0` (until it is taken); fairness
  selects it directly.
* `false`: `Attach p` is disabled while `draining p` is nonempty.  As long as no attach
  occurred, `active p` stays `0`; then `DetachSession p` is disabled, no command adds to
  `draining p`, and only `FinishDrain p g` removes `g`.  For each initial draining
  generation `g` (`0 < g`, assumed in `hpos`), if it were never removed then
  `FinishDrain p g` would stay enabled and weakness fairness would select it, removing
  `g`; so each is eventually removed.  Since `(st n0).draining p` is a finite `Finset`,
  taking the maximum of finitely many removal times gives `T ≥ n0` with
  `draining p = ∅` at `T`; `sessGen p` has not changed and remains `< maxSessGen`.
  Hence `Attach p` is enabled from `T` on, and fairness selects it, giving
  `active p > 0` at the next state.

`hpos` (`0 < g` for every initially draining `g`) is automatic for every reachable
state (`Inv.session.draining_bound`), see `drainAttachLiveness_of_inv`; it is required
for arbitrary non-`Inv` initial states because `FinishDrain p 0` is never enabled and
`0 ∈ draining p` would block `Attach p` forever under `allowOverlap = false`. -/
theorem drainAttachLiveness (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {n0 : Nat}
    (hfa : WeakFair cfg st cmd (.attach p))
    (hfd : ∀ g : Nat, g ∈ (st n0).draining p → WeakFair cfg st cmd (.finishDrain p g))
    (ha0 : (st n0).active p = 0)
    (hlt : (st n0).sessGen p < cfg.maxSessGen)
    (hpos : ∀ g : Nat, g ∈ (st n0).draining p → 0 < g) :
    ∃ m : Nat, n0 ≤ m ∧ 0 < (st m).active p := by
  by_contra hno
  have hact0 : ∀ m : Nat, n0 ≤ m → (st m).active p = 0 := by
    intro m hm
    rcases eq_or_lt_of_le hm with hEq | hlt
    · subst hEq
      exact ha0
    · have hnot : ¬ 0 < (st m).active p := fun h => hno ⟨m, hm, h⟩
      omega
  have hstep : ∀ n : Nat, st (n + 1) = step cfg (st n) (cmd n) := fun n => executes_step hexec n
  -- While `active p = 0` all along, `draining p` only shrinks and `sessGen p` is fixed.
  have hmono : ∀ a b : Nat, n0 ≤ a → a ≤ b →
      (st b).draining p ⊆ (st a).draining p := by
    intro a b hna hab
    induction b, hab using Nat.le_induction with
    | base => exact Finset.Subset.refl _
    | succ k hk ih =>
        have hk0 : n0 ≤ k := le_trans hna hk
        have hsub : (st (k + 1)).draining p ⊆ (st k).draining p := by
          rw [hstep k]
          exact draining_step_subset_of_active_zero (cfg := cfg) (s := st k) (p := p)
            (c := cmd k) (hact0 k hk0)
        exact Finset.Subset.trans hsub ih
  have hsess_step : ∀ k : Nat, n0 ≤ k →
      (st (k + 1)).sessGen p = (st k).sessGen p := by
    intro k hk
    rw [hstep k]
    exact sessGen_step_eq_of_active_zero_next_zero (cfg := cfg) (s := st k) (p := p)
      (c := cmd k) (hact0 k hk)
      (by rw [← hstep k]; exact hact0 (k + 1) (Nat.le_succ_of_le hk))
  have hsess_const : ∀ m : Nat, n0 ≤ m →
      (st m).sessGen p = (st n0).sessGen p := by
    intro m hm
    induction m, hm using Nat.le_induction with
    | base => rfl
    | succ k hk ih => rw [hsess_step k hk, ih]
  cases hov : cfg.allowOverlap
  · -- `allowOverlap = false`: first drain every initially draining generation.
    have hleaves : ∀ g : Nat, g ∈ (st n0).draining p →
        ∃ t : Nat, n0 ≤ t ∧ g ∉ (st t).draining p := by
      intro g hg
      by_contra hnever
      have hmem : ∀ t : Nat, n0 ≤ t → g ∈ (st t).draining p := by
        intro t ht
        by_contra h
        exact hnever ⟨t, ht, h⟩
      have heng : ∀ t : Nat, n0 ≤ t → Enabled cfg (st t) (.finishDrain p g) := by
        intro t ht
        rw [enabled_finishDrain_iff]
        exact ⟨hpos g hg, hmem t ht⟩
      obtain ⟨t, ht, hcmdt⟩ := hfd g hg n0 heng
      have hguard : FinishDrainGuard (st t) p g := ⟨hpos g hg, hmem t ht⟩
      have hnot : g ∉ (st (t + 1)).draining p := by
        rw [hstep t, hcmdt]
        exact (K1_finishDrain_moves (cfg := cfg) (s := st t) (p := p) (g := g) hguard).1
      exact hnever ⟨t + 1, le_trans ht (Nat.le_succ t), hnot⟩
    -- Finitely many initial draining generations: take the maximum of their removal
    -- times by `Finset` induction.
    have hfin : ∃ T : Nat, n0 ≤ T ∧
        ∀ g : Nat, g ∈ (st n0).draining p → g ∉ (st T).draining p := by
      let D0 := (st n0).draining p
      have aux : ∀ D : Finset Nat, D ⊆ D0 →
          ∃ T : Nat, n0 ≤ T ∧ ∀ g : Nat, g ∈ D → g ∉ (st T).draining p := by
        intro D
        induction D using Finset.induction_on with
        | empty =>
            intro _
            exact ⟨n0, le_rfl, by simp⟩
        | @insert g D hgD ih =>
            intro hD
            have hgD0 : g ∈ D0 := hD (Finset.mem_insert_self g D)
            have hD' : D ⊆ D0 := fun x hx => hD (Finset.mem_insert_of_mem hx)
            obtain ⟨TD, hTD0, hTD⟩ := ih hD'
            obtain ⟨Tg, hTg0, hTg⟩ := hleaves g hgD0
            refine ⟨max TD Tg, le_trans hTD0 (le_max_left _ _), ?_⟩
            intro x hx
            rcases Finset.mem_insert.mp hx with rfl | hxD
            · have hsub := hmono Tg (max TD Tg) hTg0 (le_max_right TD Tg)
              intro hmem_max
              exact hTg (hsub hmem_max)
            · have hsub := hmono TD (max TD Tg) hTD0 (le_max_left TD Tg)
              intro hmem_max
              exact hTD x hxD (hsub hmem_max)
      exact aux D0 (Finset.Subset.refl D0)
    obtain ⟨T, hT0, hTrm⟩ := hfin
    have hdrainT : (st T).draining p = ∅ := by
      rw [Finset.eq_empty_iff_forall_notMem]
      intro g hgT
      exact hTrm g (hmono n0 T le_rfl hT0 hgT) hgT
    have hen : ∀ m : Nat, T ≤ m → Enabled cfg (st m) (.attach p) := by
      intro m hm
      have hm0 : n0 ≤ m := le_trans hT0 hm
      have hdrainm : (st m).draining p = ∅ := by
        rw [Finset.eq_empty_iff_forall_notMem]
        intro g hgm
        have hgT : g ∈ (st T).draining p := hmono T m hT0 hm hgm
        rw [hdrainT] at hgT
        exact absurd hgT (by simp)
      rw [enabled_attach_iff]
      refine ⟨hact0 m hm0, ?_, Or.inr hdrainm⟩
      rw [hsess_const m hm0]
      exact hlt
    obtain ⟨m, hmT, hcmdm⟩ := hfa T hen
    have hg : AttachGuard cfg (st m) p := (enabled_attach_iff cfg (st m) p).mp (hen m hmT)
    have hposm : 0 < (st (m + 1)).active p := by
      rw [hstep m, hcmdm]
      exact active_attach_step_pos (cfg := cfg) hg
    exact hno ⟨m + 1, le_trans hT0 (le_trans hmT (Nat.le_succ m)), hposm⟩
  · -- `allowOverlap = true`: `Attach p` is enabled from `n0` on without draining.
    have hen : ∀ m : Nat, n0 ≤ m → Enabled cfg (st m) (.attach p) := by
      intro m hm
      rw [enabled_attach_iff]
      refine ⟨hact0 m hm, ?_, Or.inl hov⟩
      rw [hsess_const m hm]
      exact hlt
    obtain ⟨m, hm, hcmdm⟩ := hfa n0 hen
    have hg : AttachGuard cfg (st m) p := (enabled_attach_iff cfg (st m) p).mp (hen m hm)
    have hposm : 0 < (st (m + 1)).active p := by
      rw [hstep m, hcmdm]
      exact active_attach_step_pos (cfg := cfg) hg
    exact hno ⟨m + 1, le_trans hm (Nat.le_succ m), hposm⟩

/-- Corollary for a state satisfying the real `Callbacks.Inv`: every draining
generation is positive, so the `hpos` premise is discharged (`Inv.session.draining_bound`). -/
theorem drainAttachLiveness_of_inv (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {n0 : Nat} (hinv : Inv cfg (st n0))
    (hfa : WeakFair cfg st cmd (.attach p))
    (hfd : ∀ g : Nat, g ∈ (st n0).draining p → WeakFair cfg st cmd (.finishDrain p g))
    (ha0 : (st n0).active p = 0) (hlt : (st n0).sessGen p < cfg.maxSessGen) :
    ∃ m : Nat, n0 ≤ m ∧ 0 < (st m).active p :=
  drainAttachLiveness cfg hexec hfa hfd ha0 hlt
    (fun g hg => (hinv.session.draining_bound p g hg).1)

/-- Corollary: reachable state (from `State.init mem`) gives the positivity premise. -/
theorem drainAttachLiveness_of_reachable (cfg : Config Op Sigma) {mem : Sigma}
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {n0 : Nat} (hreach : Reachable cfg (State.init mem) (st n0))
    (hfa : WeakFair cfg st cmd (.attach p))
    (hfd : ∀ g : Nat, g ∈ (st n0).draining p → WeakFair cfg st cmd (.finishDrain p g))
    (ha0 : (st n0).active p = 0) (hlt : (st n0).sessGen p < cfg.maxSessGen) :
    ∃ m : Nat, n0 ≤ m ∧ 0 < (st m).active p :=
  drainAttachLiveness_of_inv cfg hexec (reachable_inv cfg hreach) hfa hfd ha0 hlt

/-- Convenience form: weak fairness of `FinishDrain p g` for **all** generations `g`
suffices (it implies the premise for the initially draining ones). -/
theorem drainAttachLiveness_of_all (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {n0 : Nat}
    (hfa : WeakFair cfg st cmd (.attach p))
    (hfd : ∀ g : Nat, WeakFair cfg st cmd (.finishDrain p g))
    (ha0 : (st n0).active p = 0) (hlt : (st n0).sessGen p < cfg.maxSessGen)
    (hpos : ∀ g : Nat, g ∈ (st n0).draining p → 0 < g) :
    ∃ m : Nat, n0 ≤ m ∧ 0 < (st m).active p :=
  drainAttachLiveness cfg hexec hfa (fun g _ => hfd g) ha0 hlt hpos

/-! ## Reclaim (done-job cleanup) liveness -/

/-- **Reclaim liveness.**  If job `j` is `done` at `n0`, its captured owner matches
`(p,g)` with `0 < g`, and `ReclaimDone p g j` is weakly fair, then the job eventually
leaves `done` (`∃ m ≥ n0, jobState j ≠ done`).  The leaving step may be either a
successful `ReclaimDone` or a successful `TryCommit` that consumes the done job; both
are `done → idle` transitions.  Reachability supplies `0 < g` via
`Inv.jobs.owner_bound`. -/
theorem reclaimLiveness (cfg : Config Op Sigma)
    {s0 : State P R S J Op Sigma} {cmd : Nat → Cmd P R S J Op}
    {st : Nat → State P R S J Op Sigma} (hexec : Executes cfg s0 cmd st)
    {p : P} {g : Nat} {j : J} {n0 : Nat}
    (hwf : WeakFair cfg st cmd (.reclaimDone p g j))
    (hg : 0 < g) (hdone0 : (st n0).jobState j = done)
    (howner : OwnerMatches (st n0) p g j) :
    ∃ m : Nat, n0 ≤ m ∧ (st m).jobState j ≠ done := by
  by_contra hno
  have hdone_all : ∀ m : Nat, n0 ≤ m → (st m).jobState j = done := by
    intro m hm
    rcases eq_or_lt_of_le hm with hEq | hlt
    · subst hEq
      exact hdone0
    · by_contra hne
      exact hno ⟨m, hm, hne⟩
  have hstep : ∀ n : Nat, st (n + 1) = step cfg (st n) (cmd n) := fun n => executes_step hexec n
  -- If the job stayed done forever, its owner would stay the matching one forever.
  have hfields := job_fields_eq_of_done_all (cfg := cfg) (st := st) (cmd := cmd)
    (n0 := n0) (j := j) hstep hdone_all
  have hgate_all : ∀ n : Nat, n0 ≤ n → ReclaimGuard (st n) p g j := by
    intro n hn
    refine ⟨hg, hdone_all n hn, ?_⟩
    have hown := (hfields n hn).1
    unfold OwnerMatches
    rw [hown]
    exact howner
  have hen : ∀ n : Nat, n0 ≤ n → Enabled cfg (st n) (.reclaimDone p g j) :=
    fun n hn => (enabled_reclaimDone_iff cfg (st n) p g j).mpr (hgate_all n hn)
  obtain ⟨m, hm, hcmdm⟩ := hwf n0 hen
  have hgm : ReclaimGuard (st m) p g j := hgate_all m hm
  have hidle : (st (m + 1)).jobState j = idle := by
    rw [hstep m, hcmdm]
    exact (K3_reclaimDone_clears_job (cfg := cfg) (s := st m) (p := p) (g := g) (j := j) hgm).1
  have hdone_next : (st (m + 1)).jobState j = done := hdone_all (m + 1) (Nat.le_succ_of_le hm)
  rw [hidle] at hdone_next
  cases hdone_next

end Progress
