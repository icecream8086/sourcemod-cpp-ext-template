import Ingress.PlanLemmas

/-!
# 不变量归纳：初始状态、单步保持与任意有限执行

每个动作一个 `inv_*` 引理（失败/过期/重入分支复用 `ActionLemmas` 的等式：状态恒等，
或仅代次消耗 / 隔离记录），再用 CSLib：

* `LTS.TrInv` 表达“单步保持 `Inv`”；
* `Cslib.LTS.mtrInv_of_trInv` 提升为任意有限执行的 `MTrInv`；
* `execution_inv` / `run_inv` / `reachable_inv` 是从初始状态可达状态满足 `Inv` 的形式。
-/

namespace Ingress

theorem mem_of_mem_drop {α : Type*} {l : List α} : ∀ {k : Nat} {x : α},
    x ∈ l.drop k → x ∈ l
  | 0, x, hx => by simpa using hx
  | k + 1, x, hx => by
      cases l with
      | nil => simp at hx
      | cons a t =>
          rw [List.drop_succ_cons] at hx
          exact List.mem_cons.mpr (Or.inr (mem_of_mem_drop hx))

/-! ## 安装结果状态的保持 -/

theorem inv_genState {s : State} (h : Inv s) (hlt : s.gen < s.maxGen) :
    Inv (genState s) := by
  refine ⟨?_, ?_, ?_, h.queue_bound, h.queue_wf⟩
  · simp [genState]; omega
  · intro p r hh
    exact h.records p r (by simpa [genState] using hh)
  · intro p r hh
    have hle := h.token_install_le_gen p r (by simpa [genState] using hh)
    simp [genState]
    omega

theorem inv_installSuccessState {s : State} (h : Inv s) {req : InstallReq}
    {plan : List Group} {tok : Token}
    (hpt : req.point ≠ 0) (hses : req.session ≠ 0) (hcap : req.caps ≠ [])
    (hhook : s.hooks req.point = none)
    (hpcheck : planCheck s.env req.caps.dedup plan = true)
    (hgen : ¬ s.gen ≥ s.maxGen)
    (htok : tok = ⟨req.point, req.session, s.gen + 1⟩) :
    Inv (installSuccessState s req plan tok) := by
  subst htok
  have hpOK : PlanOK s.env req.caps.dedup plan :=
    planCheck_true_imp_PlanOK _ _ _ hpcheck
  have hreqN : req.caps.dedup ≠ [] := dedup_ne_nil_of_ne_nil hcap
  have hvalid : (Token.mk req.point req.session (s.gen + 1)).valid = true := by
    simp [Token.valid, hpt, hses]
  have hsubs : ∀ sub ∈ (match req.handler with
      | none => []
      | some h => req.caps.dedup.map (fun c => (c, h))),
      sub.1 ∈ req.caps.dedup := by
    cases req.handler with
    | none =>
        intro sub hs
        simp at hs
    | some hd =>
        intro sub hs
        rw [List.mem_map] at hs
        obtain ⟨c, hc, rfl⟩ := hs
        exact hc
  have hrec : RecInv s.env req.point
      (installedRecord req plan ⟨req.point, req.session, s.gen + 1⟩) := by
    unfold installedRecord
    exact recInv_active_of_plan hpOK hreqN rfl hvalid hsubs
  refine ⟨?_, ?_, ?_, h.queue_bound, h.queue_wf⟩
  · simp [installSuccessState]
    omega
  · intro q r hq
    have hq' : Function.update s.hooks req.point
        (some (installedRecord req plan ⟨req.point, req.session, s.gen + 1⟩)) q = some r := by
      simpa [installSuccessState] using hq
    rcases hooks_update_some_cases hq' with ⟨rfl, rfl⟩ | ⟨_, hqold⟩
    · exact hrec
    · exact h.records q r hqold
  · intro q r hq
    have hq' : Function.update s.hooks req.point
        (some (installedRecord req plan ⟨req.point, req.session, s.gen + 1⟩)) q = some r := by
      simpa [installSuccessState] using hq
    rcases hooks_update_some_cases hq' with ⟨rfl, rfl⟩ | ⟨_, hqold⟩
    · have hunfold : (installedRecord req plan
          ⟨req.point, req.session, s.gen + 1⟩).token.install = s.gen + 1 := rfl
      rw [hunfold]
      simp [installSuccessState]
    · have hle := h.token_install_le_gen q r hqold
      simp [installSuccessState]
      omega

theorem inv_installQuarantineState {s : State} (h : Inv s) {req : InstallReq}
    {plan : List Group} {iok : Nat → Bool} {tok : Token}
    (hpt : req.point ≠ 0) (hses : req.session ≠ 0) (hcap : req.caps ≠ [])
    (hhook : s.hooks req.point = none)
    (hpcheck : planCheck s.env req.caps.dedup plan = true)
    (hgen : ¬ s.gen ≥ s.maxGen)
    (htok : tok = ⟨req.point, req.session, s.gen + 1⟩) :
    Inv (installQuarantineState s req plan iok tok) := by
  subst htok
  have hpOK : PlanOK s.env req.caps.dedup plan :=
    planCheck_true_imp_PlanOK _ _ _ hpcheck
  have hreqN : req.caps.dedup ≠ [] := dedup_ne_nil_of_ne_nil hcap
  have hvalid : (Token.mk req.point req.session (s.gen + 1)).valid = true := by
    simp [Token.valid, hpt, hses]
  have hatt : ∃ rest, plan = (runInstalls iok plan).1 ++ rest := runInstalls_prefix iok plan
  have hattne : (runInstalls iok plan).1 ≠ [] :=
    runInstalls_attempted_nonempty (hpOK.plan_nonempty hreqN)
  have hrec : RecInv s.env req.point
      (quarantinedRecord req plan iok ⟨req.point, req.session, s.gen + 1⟩) := by
    unfold quarantinedRecord
    exact recInv_quarantine_of_plan hpOK hreqN hatt hattne rfl hvalid
  refine ⟨?_, ?_, ?_, h.queue_bound, h.queue_wf⟩
  · simp [installQuarantineState]
    omega
  · intro q r hq
    have hq' : Function.update s.hooks req.point
        (some (quarantinedRecord req plan iok ⟨req.point, req.session, s.gen + 1⟩)) q =
          some r := by
      simpa [installQuarantineState] using hq
    rcases hooks_update_some_cases hq' with ⟨rfl, rfl⟩ | ⟨_, hqold⟩
    · exact hrec
    · exact h.records q r hqold
  · intro q r hq
    have hq' : Function.update s.hooks req.point
        (some (quarantinedRecord req plan iok ⟨req.point, req.session, s.gen + 1⟩)) q =
          some r := by
      simpa [installQuarantineState] using hq
    rcases hooks_update_some_cases hq' with ⟨rfl, rfl⟩ | ⟨_, hqold⟩
    · have hunfold : (quarantinedRecord req plan iok
          ⟨req.point, req.session, s.gen + 1⟩).token.install = s.gen + 1 := rfl
      rw [hunfold]
      simp [installQuarantineState]
    · have hle := h.token_install_le_gen q r hqold
      simp [installQuarantineState]
      omega

/-! ## 各动作保持 `Inv` -/

theorem inv_install {s : State} (h : Inv s) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) : Inv (step s (.install req plan iok uok)) := by
  by_cases hpt : req.point = 0
  · have hs : step s (.install req plan iok uok) = s := by
      simp [step, installExec_invalid_point s req plan iok uok hpt]
    rw [hs]; exact h
  by_cases hses : req.session = 0
  · have hs : step s (.install req plan iok uok) = s := by
      simp [step, installExec_invalid_session s req plan iok uok hpt hses]
    rw [hs]; exact h
  by_cases hcap : req.caps = []
  · have hs : step s (.install req plan iok uok) = s := by
      simp [step, installExec_invalid_caps_empty s req plan iok uok hpt hses hcap]
    rw [hs]; exact h
  by_cases hbad : req.caps.any (fun c => !c.wf) = true
  · have hs : step s (.install req plan iok uok) = s := by
      simp [step, installExec_invalid_caps_wf s req plan iok uok hpt hses hcap hbad]
    rw [hs]; exact h
  have hbadf : req.caps.any (fun c => !c.wf) = false := by
    cases h' : req.caps.any (fun c => !c.wf) <;> simp_all
  have hwf : req.caps.all Cap.wf = true := wf_of_any_false hbadf
  cases hhook : s.hooks req.point with
  | some r0 =>
      have hs : step s (.install req plan iok uok) = s := by
        simp [step, installExec_conflict_existing s req plan iok uok hpt hses hcap hbadf hhook]
      rw [hs]; exact h
  | none =>
      cases hreq : reqError s.env req.caps.dedup with
      | some e =>
          have hs : step s (.install req plan iok uok) = s := by
            simp [step, installExec_cap_error s req plan iok uok hpt hses hcap
              hbadf hhook hreq]
          rw [hs]; exact h
      | none =>
          by_cases hpcheck : planCheck s.env req.caps.dedup plan = true
          · by_cases hgen : s.gen ≥ s.maxGen
            · have hs : step s (.install req plan iok uok) = s := by
                simp [step, installExec_gen_exhausted s req plan iok uok hpt hses hcap hbadf
                  hhook hpcheck hreq hgen]
              rw [hs]; exact h
            have hlt : s.gen < s.maxGen := by omega
            by_cases hrun : (runInstalls iok plan).2 = true
            · have hs : step s (.install req plan iok uok) =
                  installSuccessState s req plan ⟨req.point, req.session, s.gen + 1⟩ := by
                simp [step, installExec_ok s req plan iok uok hpt hses hcap hwf hhook
                  hpcheck hreq hgen hrun]
              rw [hs]
              exact inv_installSuccessState h hpt hses hcap hhook hpcheck hgen rfl
            · have hrf : (runInstalls iok plan).2 = false := by
                cases h' : (runInstalls iok plan).2 <;> simp_all
              by_cases hroll : (runInstalls iok plan).1.all (fun g => uok g.pid) = true
              · have hs : step s (.install req plan iok uok) = genState s := by
                  simp [step, installExec_provider_error s req plan iok uok hpt hses hcap
                    hbadf hhook hpcheck hreq hgen hrf hroll, genState]
                rw [hs]
                exact inv_genState h hlt
              · have hrollf : (runInstalls iok plan).1.all (fun g => uok g.pid) = false := by
                  cases h' : (runInstalls iok plan).1.all (fun g => uok g.pid) <;> simp_all
                have hs : step s (.install req plan iok uok) =
                    installQuarantineState s req plan iok
                      ⟨req.point, req.session, s.gen + 1⟩ := by
                  simp [step, installExec_quarantine s req plan iok uok hpt hses hcap
                    hbadf hhook hpcheck hreq hgen hrf hrollf]
                rw [hs]
                exact inv_installQuarantineState h hpt hses hcap hhook hpcheck hgen rfl
          · have hpcf : planCheck s.env req.caps.dedup plan = false := by
              cases h' : planCheck s.env req.caps.dedup plan <;> simp_all
            have hs : step s (.install req plan iok uok) = s := by
              simp [step, installExec_invalid_plan s req plan iok uok hpt hses hcap
                hbadf hhook hreq hpcf]
            rw [hs]; exact h

theorem inv_uninstall {s : State} (h : Inv s) (tok : Token) (uok : Nat → Bool) :
    Inv (step s (.uninstall tok uok)) := by
  by_cases hv : tok.valid = true
  · cases hhook : s.hooks tok.point with
    | none =>
        have hs : step s (.uninstall tok uok) = s := by
          simp [step, uninstallExec_none s tok uok hv hhook]
        rw [hs]; exact h
    | some r =>
        by_cases heq : r.token = tok
        · by_cases hu : r.groups.all (fun g => uok g.pid) = true
          · have hs : step s (.uninstall tok uok) = uninstallRemovedState s tok := by
              simp [step, uninstallExec_ok s tok uok hv hhook heq hu]
            rw [hs]
            exact inv_clearHook h tok.point
          · have huf : r.groups.all (fun g => uok g.pid) = false := by
              cases h' : r.groups.all (fun g => uok g.pid) <;> simp_all
            have hs : step s (.uninstall tok uok) = uninstallQuarantineState s tok r := by
              simp [step, uninstallExec_quarantine s tok uok hv hhook heq huf]
            rw [hs]
            unfold uninstallQuarantineState
            have hrec : RecInv s.env tok.point r := h.records tok.point r hhook
            have hrec' : RecInv s.env tok.point { r with active := false, subs := [] } :=
              hrec.deactivate
            have hinst : ({ r with active := false, subs := [] } : Record).token.install ≤ s.gen := by
              simpa using h.token_install_le_gen tok.point r hhook
            exact inv_setHook_some h hrec' hinst
        · have hs : step s (.uninstall tok uok) = s := by
            simp [step, uninstallExec_mismatch s tok uok hv hhook heq]
          rw [hs]; exact h
  · have hvf : tok.valid = false := by cases h' : tok.valid <;> simp_all
    have hs : step s (.uninstall tok uok) = s := by
      simp [step, uninstallExec_invalid s tok uok hvf]
    rw [hs]; exact h

theorem inv_subscribe {s : State} (h : Inv s) (tok : Token) (cap : Cap)
    (handler : Option Nat) : Inv (step s (.subscribe tok cap handler)) := by
  cases handler with
  | none =>
      have hs : step s (.subscribe tok cap none) = s := by
        simp [step, subscribeExec_none_handler s tok cap]
      rw [hs]; exact h
  | some hd =>
      by_cases hshape : cap.shapeWF = true
      · cases hfa : findActive s tok with
        | none =>
            have hs : step s (.subscribe tok cap (some hd)) = s := by
              simp [step, subscribeExec_stale s tok cap hshape hfa]
            rw [hs]; exact h
        | some r =>
            cases hfc : findCap r cap.kind cap.mode with
            | none =>
                have hs : step s (.subscribe tok cap (some hd)) = s := by
                  simp [step, subscribeExec_no_cap s tok cap hshape hfa hfc]
                rw [hs]; exact h
            | some ic =>
                by_cases heq : ic = cap
                · have hs : step s (.subscribe tok cap (some hd)) =
                      subscribeState s tok cap hd r := by
                    simp [step, subscribeExec_ok s tok cap hshape hfa hfc heq]
                  rw [hs]
                  unfold subscribeState
                  have hfa' := (findActive_some_iff s tok r).mp hfa
                  obtain ⟨hh, hract, _⟩ := hfa'
                  have hrec : RecInv s.env tok.point r := h.records tok.point r hh
                  have hcap : cap ∈ r.caps := by
                    have hfc' : findCap r cap.kind cap.mode = some cap := by
                      rw [heq] at hfc
                      exact hfc
                    exact (findCap_some_imp hfc').1
                  have hrec' : RecInv s.env tok.point { r with subs := r.subs ++ [(cap, hd)] } :=
                    hrec.addSub hcap hract
                  have hinst : ({ r with subs := r.subs ++ [(cap, hd)] } : Record).token.install ≤
                      s.gen := h.token_install_le_gen tok.point r hh
                  exact inv_setHook_some h hrec' hinst
                · have hs : step s (.subscribe tok cap (some hd)) = s := by
                    simp [step, subscribeExec_mismatch s tok cap hshape hfa hfc heq]
                  rw [hs]; exact h
      · have hshapef : cap.shapeWF = false := by cases h' : cap.shapeWF <;> simp_all
        have hs : step s (.subscribe tok cap (some hd)) = s := by
          simp [step, subscribeExec_invalid_cap s tok cap hshapef]
        rw [hs]; exact h

theorem inv_unsubscribe {s : State} (h : Inv s) (tok : Token) (handler : Option Nat) :
    Inv (step s (.unsubscribe tok handler)) := by
  cases handler with
  | none =>
      have hs : step s (.unsubscribe tok none) = s := by
        simp [step, unsubscribeExec_none_handler s tok]
      rw [hs]; exact h
  | some hd =>
      cases hfa : findActive s tok with
      | none =>
          have hs : step s (.unsubscribe tok (some hd)) = s := by
            simp [step, unsubscribeExec_stale s tok hfa]
          rw [hs]; exact h
      | some r =>
          by_cases hany : r.subs.any (fun sub => decide (sub.2 = hd)) = true
          · have hs : step s (.unsubscribe tok (some hd)) = unsubscribeState s tok hd r := by
              simp [step, unsubscribeExec_ok s tok hfa hany]
            rw [hs]
            unfold unsubscribeState
            have hfa' := (findActive_some_iff s tok r).mp hfa
            obtain ⟨hh, _, _⟩ := hfa'
            have hrec : RecInv s.env tok.point r := h.records tok.point r hh
            let rec'' : Record :=
              { r with subs := r.subs.filter (fun sub => !(decide (sub.2 = hd))) }
            have hrec' : RecInv s.env tok.point rec'' := hrec.filterSubs
            have hinst : rec''.token.install ≤ s.gen := h.token_install_le_gen tok.point r hh
            exact inv_setHook_some h hrec' hinst
          · have hanyf : r.subs.any (fun sub => decide (sub.2 = hd)) = false := by
              cases h' : r.subs.any (fun sub => decide (sub.2 = hd)) <;> simp_all
            have hs : step s (.unsubscribe tok (some hd)) = s := by
              simp [step, unsubscribeExec_not_subscribed s tok hfa hanyf]
            rw [hs]; exact h

theorem inv_emit {s : State} (h : Inv s) (ev : Event) (reply : Nat → Reply) :
    Inv (step s (.emit ev reply)) := by
  have hs : step s (.emit ev reply) = s := by
    simp [step, emitExec_state]
  rw [hs]; exact h

theorem inv_post {s : State} (h : Inv s) (ev : Event) : Inv (step s (.post ev)) := by
  by_cases hwf : ev.wf = true
  · cases hfa : findActive s ev.token with
    | none =>
        have hs : step s (.post ev) = s := by
          simp [step, postExec_stale s ev hwf hfa]
        rw [hs]; exact h
    | some r =>
        cases hfc : findCap r ev.kind ev.mode with
        | none =>
            have hs : step s (.post ev) = s := by
              simp [step, postExec_no_cap s ev hwf hfa hfc]
            rw [hs]; exact h
        | some c =>
            by_cases hm : ev.mode = .intercept
            · have hs : step s (.post ev) = s := by
                simp [step, postExec_intercept s ev hwf hfa hfc hm]
              rw [hs]; exact h
            · have hmo : ev.mode = .observe := by cases h' : ev.mode <;> simp_all
              by_cases hfull : s.queue.length ≥ s.capacity
              · have hs : step s (.post ev) = s := by
                  simp [step, postExec_full s ev hwf hfa hfc hmo hfull]
                rw [hs]; exact h
              · have hs : step s (.post ev) = postState s ev := by
                  simp [step, postExec_ok s ev hwf hfa hfc hmo hfull, postState]
                rw [hs]
                unfold postState
                refine ⟨h.gen_le_max, ?_, ?_, ?_, ?_⟩
                · intro p r0 hh
                  exact h.records p r0 (by simpa using hh)
                · intro p r0 hh
                  exact h.token_install_le_gen p r0 (by simpa using hh)
                · simp only [List.length_append, List.length_singleton]
                  omega
                · intro e he
                  simp only [List.mem_append, List.mem_singleton] at he
                  rcases he with he | rfl
                  · exact h.queue_wf e he
                  · exact ⟨hwf, hmo⟩
  · have hwff : ev.wf = false := by cases h' : ev.wf <;> simp_all
    have hs : step s (.post ev) = s := by
      simp [step, postExec_not_wf s ev hwff]
    rw [hs]; exact h

theorem inv_drain {s : State} (h : Inv s) (maxEvents : Nat) (reply : Nat → Reply) :
    Inv (step s (.drain maxEvents reply)) := by
  obtain ⟨k, hk⟩ := drainStep_suffix s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩
  have hs : step s (.drain maxEvents reply) = { s with queue := s.queue.drop k } := by
    simp only [step, drainExec]
    rw [hk]
  rw [hs]
  refine ⟨h.gen_le_max, ?_, ?_, ?_, ?_⟩
  · intro p r hh
    exact h.records p r (by simpa using hh)
  · intro p r hh
    exact h.token_install_le_gen p r (by simpa using hh)
  · rw [List.length_drop]
    exact Nat.le_trans (Nat.sub_le _ _) h.queue_bound
  · intro e he
    exact h.queue_wf e (mem_of_mem_drop (by simpa using he))

theorem inv_reentrant {s : State} (h : Inv s) (cmd : ReentrantCmd) :
    Inv (step s (.reentrant cmd)) := by
  have hs : step s (.reentrant cmd) = s := by
    simp [step, reentrantExec]
  rw [hs]; exact h

/-- 每个动作（含无效调用导致的 stutter）都保持 `Inv`。 -/
theorem inv_step {s : State} (h : Inv s) (a : Act) : Inv (step s a) := by
  cases a with
  | install req plan iok uok => exact inv_install h req plan iok uok
  | uninstall tok uok => exact inv_uninstall h tok uok
  | subscribe tok cap handler => exact inv_subscribe h tok cap handler
  | unsubscribe tok handler => exact inv_unsubscribe h tok handler
  | emit ev reply => exact inv_emit h ev reply
  | post ev => exact inv_post h ev
  | drain maxEvents reply => exact inv_drain h maxEvents reply
  | reentrant cmd => exact inv_reentrant h cmd

/-! ## CSLib `TrInv` / `MTrInv` 与任意有限执行 -/

theorem trInv : lts.TrInv Inv := by
  intro s1 a s2 htr hs
  have hs2 : s2 = step s1 a := htr
  rw [hs2]
  exact inv_step hs a

theorem mtrInv : lts.MTrInv Inv :=
  Cslib.LTS.mtrInv_of_trInv trInv

theorem execution_inv {s t : State} {acts : List Act} (h : lts.MTr s acts t) (hs : Inv s) :
    Inv t :=
  mtrInv s acts t h hs

theorem run_inv (env : List Provider) (capacity maxGen : Nat) (acts : List Act) :
    Inv (run (State.init env capacity maxGen) acts) :=
  execution_inv (mtr_run (State.init env capacity maxGen) acts)
    (init_inv env capacity maxGen)

theorem reachable_inv {env : List Provider} {capacity maxGen : Nat} {t : State}
    (h : Reachable (State.init env capacity maxGen) t) : Inv t := by
  obtain ⟨acts, hmtr⟩ := h
  exact execution_inv hmtr (init_inv env capacity maxGen)

end Ingress
