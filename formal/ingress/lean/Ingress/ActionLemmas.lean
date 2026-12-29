import Ingress.FoldLemmas

/-!
# 命令级动作引理：精确的返回/状态刻画

本文件把 `Step.lean` 中每条命令的每条分支抽取为可重用的引理：成功时的精确效果、
各类失败时的错误码与状态恒等（或仅代次消耗/隔离）、以及队列/幽灵计数的性质。
这些引理是 `Safety.lean` 与 `Preservation.lean` 的基础。
-/

namespace Ingress

/-! ## 通用工具 -/

theorem any_not_eq_false_iff_all {α : Type*} (p : α → Bool) (l : List α) :
    l.any (fun x => !p x) = false ↔ l.all p = true := by
  rw [List.any_eq_false, List.all_eq_true]
  constructor
  · intro h x hx
    have := h x hx
    cases hpx : p x <;> simp_all
  · intro h x hx
    simp [h x hx]

theorem hooks_update_same (s : State) (p : Nat) (r : Option Record) :
    (Function.update s.hooks p r) p = r := by
  simp [Function.update_apply]

theorem hooks_update_ne (s : State) (p q : Nat) (r : Option Record) (h : q ≠ p) :
    (Function.update s.hooks p r) q = s.hooks q := by
  simp [Function.update_apply, h]

theorem dedup_ne_nil_of_ne_nil {l : List Cap} (h : l ≠ []) : l.dedup ≠ [] := by
  intro hd
  obtain ⟨c, hc⟩ := List.exists_mem_of_ne_nil l h
  have hmem : c ∈ l.dedup := List.mem_dedup.mpr hc
  rw [hd] at hmem
  cases hmem

theorem exists_mem_of_ne_nil {α : Type*} {l : List α} (h : l ≠ []) : ∃ x, x ∈ l :=
  List.exists_mem_of_ne_nil l h

theorem wf_of_any_false {caps : List Cap} (h : caps.any (fun c => !c.wf) = false) :
    caps.all Cap.wf = true :=
  (any_not_eq_false_iff_all Cap.wf caps).mp h

theorem any_false_of_all_wf {caps : List Cap} (h : caps.all Cap.wf = true) :
    caps.any (fun c => !c.wf) = false :=
  (any_not_eq_false_iff_all Cap.wf caps).mpr h

theorem mem_of_dedup {l : List Cap} {c : Cap} (h : c ∈ l.dedup) : c ∈ l :=
  List.mem_dedup.mp h

theorem mem_dedup_of_mem {l : List Cap} {c : Cap} (h : c ∈ l) : c ∈ l.dedup :=
  List.mem_dedup.mpr h

/-! ## `reqError` 的精确含义 -/

theorem reqError_none_iff (env : List Provider) (caps : List Cap) :
    reqError env caps = none ↔ ∀ c ∈ caps, supports env c = true := by
  induction caps with
  | nil => simp [reqError]
  | cons c cs ih =>
      simp only [reqError, List.mem_cons, forall_eq_or_imp]
      cases hr : resolve env c.kind c.mode with
      | unsupported =>
          have hs : supports env c = false := by simp [supports, hr]
          simp [hs, hr]
      | conflict =>
          have hs : supports env c = false := by simp [supports, hr]
          simp [hs, hr]
      | unique p offer =>
          by_cases ho : offer = c
          · have hs : supports env c = true := by simp [supports, hr, ho]
            simp [hs, ho, ih]
          · have hs : supports env c = false := by simp [supports, hr, ho]
            simp [hs, ho, hr]

theorem reqError_eq_none_of_supports {env : List Provider} {caps : List Cap}
    (h : ∀ c ∈ caps, supports env c = true) : reqError env caps = none :=
  (reqError_none_iff env caps).mpr h

theorem reqError_some_spec {env : List Provider} {caps : List Cap} {e : Err}
    (h : reqError env caps = some e) :
    (e = .permission ∨ e = .conflict) ∧ ∃ c ∈ caps, supports env c = false := by
  induction caps with
  | nil => simp [reqError] at h
  | cons c cs ih =>
      simp only [reqError] at h
      cases hr : resolve env c.kind c.mode with
      | unsupported =>
          simp only [hr] at h
          injection h with he
          refine ⟨Or.inl he.symm, c, by simp, ?_⟩
          simp [supports, hr]
      | conflict =>
          simp only [hr] at h
          injection h with he
          refine ⟨Or.inr he.symm, c, by simp, ?_⟩
          simp [supports, hr]
      | unique p offer =>
          rw [hr] at h
          dsimp only at h
          by_cases ho : offer = c
          · rw [if_pos ho] at h
            obtain ⟨he, x, hx, hfalse⟩ := ih h
            exact ⟨he, x, by simp [hx], hfalse⟩
          · rw [if_neg ho] at h
            injection h with he
            refine ⟨Or.inl he.symm, c, by simp, ?_⟩
            simp [supports, hr, ho]

theorem reqError_eq_some_of_not_supports {env : List Provider} {caps : List Cap}
    (h : ∃ c ∈ caps, supports env c = false) : ∃ e, reqError env caps = some e := by
  cases hr : reqError env caps with
  | none => exact absurd ((reqError_none_iff env caps).mp hr) (by
      obtain ⟨c, hc, hfalse⟩ := h
      exact fun hall => by have := hall c hc; simp [hfalse] at this)
  | some e => exact ⟨e, rfl⟩

theorem reqError_conflict_imp {env : List Provider} {caps : List Cap}
    (h : reqError env caps = some .conflict) :
    ∃ c ∈ caps, resolve env c.kind c.mode = .conflict := by
  induction caps with
  | nil => simp [reqError] at h
  | cons c cs ih =>
      simp only [reqError] at h
      cases hr : resolve env c.kind c.mode with
      | unsupported => simp [hr] at h
      | conflict =>
          simp only [hr] at h
          exact ⟨c, by simp, hr⟩
      | unique p offer =>
          rw [hr] at h
          dsimp only at h
          by_cases ho : offer = c
          · rw [if_pos ho] at h
            obtain ⟨x, hx, hcx⟩ := ih h
            exact ⟨x, by simp [hx], hcx⟩
          · rw [if_neg ho] at h
            simp at h

/-! ## `runInstalls` 的性质 -/

theorem runInstalls_prefix (iok : Nat → Bool) (plan : List Group) :
    ∃ rest, plan = (runInstalls iok plan).1 ++ rest := by
  induction plan with
  | nil => exact ⟨[], rfl⟩
  | cons g gs ih =>
      simp only [runInstalls]
      by_cases hg : iok g.pid = true
      · simp only [hg, ite_true]
        obtain ⟨rest, hrest⟩ := ih
        refine ⟨rest, ?_⟩
        have hh := congrArg (List.cons g) hrest
        rw [← List.cons_append] at hh
        exact hh
      · simp only [hg]
        exact ⟨gs, by simp⟩

theorem runInstalls_ok_iff (iok : Nat → Bool) (plan : List Group) :
    (runInstalls iok plan).2 = true ↔ ∀ g ∈ plan, iok g.pid = true := by
  induction plan with
  | nil => simp [runInstalls]
  | cons g gs ih =>
      simp only [runInstalls]
      by_cases hg : iok g.pid = true
      · simp only [hg, ite_true, List.mem_cons, forall_eq_or_imp, true_and]
        exact ih
      · simp [hg]

theorem runInstalls_attempted_of_ok {iok : Nat → Bool} {plan : List Group}
    (h : (runInstalls iok plan).2 = true) : (runInstalls iok plan).1 = plan := by
  induction plan with
  | nil => rfl
  | cons g gs ih =>
      have hall := (runInstalls_ok_iff iok (g :: gs)).mp h
      have hg : iok g.pid = true := hall g (by simp)
      have hrest : (runInstalls iok gs).2 = true :=
        (runInstalls_ok_iff iok gs).mpr (fun x hx => hall x (by simp [hx]))
      simp only [runInstalls, hg, ite_true]
      rw [ih hrest]

theorem runInstalls_failed_witness {iok : Nat → Bool} {plan : List Group}
    (h : (runInstalls iok plan).2 = false) : ∃ g ∈ plan, iok g.pid = false := by
  induction plan with
  | nil => simp [runInstalls] at h
  | cons g gs ih =>
      simp only [runInstalls] at h
      by_cases hg : iok g.pid = true
      · simp only [hg, ite_true] at h
        obtain ⟨x, hx, hxf⟩ := ih h
        exact ⟨x, by simp [hx], hxf⟩
      · have hgf : iok g.pid = false := by cases h' : iok g.pid <;> simp_all
        exact ⟨g, by simp, hgf⟩

/-- `runInstalls` 的已尝试列表对任何非空计划都非空（与成败无关）。 -/
theorem runInstalls_attempted_nonempty {iok : Nat → Bool} {plan : List Group}
    (h : plan ≠ []) : (runInstalls iok plan).1 ≠ [] := by
  cases plan with
  | nil => exact absurd rfl h
  | cons g gs =>
      by_cases hg : iok g.pid = true
      · simp only [runInstalls, hg, ite_true]
        simp
      · simp only [runInstalls, hg]
        simp

theorem runInstalls_attempted_subset {iok : Nat → Bool} {plan : List Group}
    {g : Group} (h : g ∈ (runInstalls iok plan).1) : g ∈ plan := by
  obtain ⟨rest, hplan⟩ := runInstalls_prefix iok plan
  have h' : g ∈ (runInstalls iok plan).1 ++ rest := List.mem_append_left rest h
  exact hplan.symm ▸ h'

/-! ## 状态构造辅助（供定理陈述使用，避免定理陈述里的嵌套 record 字面量） -/

/-- `gen` 加一、其余字段不变的 state（安装事务已消耗代次时的状态）。 -/
def genState (s : State) : State := { s with gen := s.gen + 1 }

/-- 安装成功时发布的活跃记录。 -/
def installedRecord (req : InstallReq) (plan : List Group) (tok : Token) : Record :=
  { token := tok, caps := req.caps.dedup, groups := plan,
    subs := match req.handler with
      | none => []
      | some h => req.caps.dedup.map (fun c => (c, h)),
    active := true }

/-- 安装成功后的 state：`gen+1`，在请求点发布活跃记录。 -/
def installSuccessState (s : State) (req : InstallReq) (plan : List Group) (tok : Token) :
    State :=
  let rec' := installedRecord req plan tok
  { s with gen := s.gen + 1, hooks := Function.update s.hooks req.point (some rec') }

/-- 安装回滚失败时写入的 Quarantined 记录（groups 为已尝试前缀）。 -/
def quarantinedRecord (req : InstallReq) (plan : List Group) (iok : Nat → Bool) (tok : Token) :
    Record :=
  { token := tok, caps := req.caps.dedup, groups := (runInstalls iok plan).1,
    subs := [], active := false }

/-- 安装回滚失败后的 state：`gen+1`，请求点写入 Quarantined 记录。 -/
def installQuarantineState (s : State) (req : InstallReq) (plan : List Group)
    (iok : Nat → Bool) (tok : Token) : State :=
  let rec' := quarantinedRecord req plan iok tok
  { s with gen := s.gen + 1, hooks := Function.update s.hooks req.point (some rec') }

/-- Uninstall 全部 teardown 成功后：删除记录。 -/
def uninstallRemovedState (s : State) (tok : Token) : State :=
  { s with hooks := Function.update s.hooks tok.point none }

/-- Uninstall teardown 失败后：记录保留但 `active=false, subs=[]`。 -/
def uninstallQuarantineState (s : State) (tok : Token) (r : Record) : State :=
  let rec' : Record := { r with active := false, subs := [] }
  { s with hooks := Function.update s.hooks tok.point (some rec') }

/-- Subscribe 成功后追加一条订阅。 -/
def subscribeState (s : State) (tok : Token) (cap : Cap) (h : Nat) (r : Record) : State :=
  let rec' : Record := { r with subs := r.subs ++ [(cap, h)] }
  { s with hooks := Function.update s.hooks tok.point (some rec') }

/-- Unsubscribe 成功后移除该 handler 的全部订阅。 -/
def unsubscribeState (s : State) (tok : Token) (h : Nat) (r : Record) : State :=
  let rec' : Record :=
    { r with subs := r.subs.filter (fun sub => !(decide (sub.2 = h))) }
  { s with hooks := Function.update s.hooks tok.point (some rec') }

/-- Post 成功后把事件追加到队尾。 -/
def postState (s : State) (ev : Event) : State := { s with queue := s.queue ++ [ev] }

/-! ## `installExec` -/

theorem installExec_ok_spec (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) {tok : Token} {res : State}
    (h : installExec s req plan iok uok = (.ok tok, res)) :
    req.point ≠ 0 ∧ req.session ≠ 0 ∧ req.caps ≠ [] ∧ req.caps.all Cap.wf = true ∧
    s.hooks req.point = none ∧ planCheck s.env req.caps.dedup plan = true ∧
    reqError s.env req.caps.dedup = none ∧ s.gen < s.maxGen ∧
    (runInstalls iok plan).2 = true ∧
    tok = ⟨req.point, req.session, s.gen + 1⟩ ∧
    res = installSuccessState s req plan tok := by
  unfold installExec at h
  by_cases hpt : req.point = 0
  · simp [hpt] at h
  by_cases hses : req.session = 0
  · simp [hpt, hses] at h
  by_cases hcap : req.caps = []
  · simp [hpt, hses, hcap] at h
  by_cases hbad : req.caps.any (fun c => !c.wf) = true
  · simp [hpt, hses, hcap, hbad] at h
  have hbadf : req.caps.any (fun c => !c.wf) = false := by
    cases h' : req.caps.any (fun c => !c.wf) <;> simp_all
  have hwf : req.caps.all Cap.wf = true := wf_of_any_false hbadf
  cases hhook : s.hooks req.point with
  | some r0 => simp [hpt, hses, hcap, hbad, hhook] at h
  | none =>
      cases hreq : reqError s.env req.caps.dedup with
      | some e => simp [hpt, hses, hcap, hbad, hhook, hreq] at h
      | none =>
          by_cases hpcheck : planCheck s.env req.caps.dedup plan = true
          · by_cases hgen : s.gen ≥ s.maxGen
            · simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen] at h
            have hlt : s.gen < s.maxGen := by omega
            have hrun : (runInstalls iok plan).2 = true := by
              by_contra hcon
              have hrf : (runInstalls iok plan).2 = false := by
                cases h' : (runInstalls iok plan).2 <;> simp_all
              simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrf] at h
              split at h <;> simp at h
            simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrun,
              installSuccessState, installedRecord] at h
            obtain ⟨htok, hres⟩ := h
            refine ⟨hpt, hses, hcap, hwf, ?_, hpcheck, ?_, hlt, hrun, htok.symm, ?_⟩
            · simp [hhook]
            · simp [hreq]
            · rw [← hres, ← htok]
              rfl
          · have hpcf : planCheck s.env req.caps.dedup plan = false := by
              cases h' : planCheck s.env req.caps.dedup plan <;> simp_all
            simp [hpt, hses, hcap, hbad, hhook, hreq, hpcf] at h

theorem installExec_ok (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool)
    (hpt : req.point ≠ 0) (hses : req.session ≠ 0) (hcap : req.caps ≠ [])
    (hwf : req.caps.all Cap.wf = true) (hhook : s.hooks req.point = none)
    (hpcheck : planCheck s.env req.caps.dedup plan = true)
    (hre : reqError s.env req.caps.dedup = none)
    (hgen : ¬ s.gen ≥ s.maxGen) (hrun : (runInstalls iok plan).2 = true) :
    installExec s req plan iok uok =
      (.ok ⟨req.point, req.session, s.gen + 1⟩,
        installSuccessState s req plan ⟨req.point, req.session, s.gen + 1⟩) := by
  have hbadf : req.caps.any (fun c => !c.wf) = false := any_false_of_all_wf hwf
  simp [installExec, hpt, hses, hcap, hbadf, hhook, hpcheck, hre, hgen, hrun,
    installSuccessState, installedRecord]
  rfl

theorem installExec_invalid_point (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (h : req.point = 0) :
    installExec s req plan iok uok = (.err .invalidArgument, s) := by
  simp [installExec, h]

theorem installExec_invalid_session (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (h : req.session = 0) :
    installExec s req plan iok uok = (.err .invalidArgument, s) := by
  simp [installExec, hp, h]

theorem installExec_invalid_caps_empty (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (h : req.caps = []) :
    installExec s req plan iok uok = (.err .invalidArgument, s) := by
  simp [installExec, hp, hs, h]

theorem installExec_invalid_caps_wf (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (hc : req.caps ≠ []) (h : req.caps.any (fun c => !c.wf) = true) :
    installExec s req plan iok uok = (.err .invalidArgument, s) := by
  simp [installExec, hp, hs, hc, h]

theorem installExec_conflict_existing (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (hc : req.caps ≠ []) (hbad : req.caps.any (fun c => !c.wf) = false)
    {r0 : Record} (hhook : s.hooks req.point = some r0) :
    installExec s req plan iok uok = (.err .conflict, s) := by
  simp [installExec, hp, hs, hc, hbad, hhook]

theorem installExec_invalid_plan (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (hc : req.caps ≠ []) (hbad : req.caps.any (fun c => !c.wf) = false)
    (hhook : s.hooks req.point = none)
    (hre : reqError s.env req.caps.dedup = none)
    (hpcf : planCheck s.env req.caps.dedup plan = false) :
    installExec s req plan iok uok = (.err .invalidArgument, s) := by
  simp [installExec, hp, hs, hc, hbad, hhook, hre, hpcf]

theorem installExec_cap_error (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (hc : req.caps ≠ []) (hbad : req.caps.any (fun c => !c.wf) = false)
    (hhook : s.hooks req.point = none)
    {e : Err} (hreq : reqError s.env req.caps.dedup = some e) :
    installExec s req plan iok uok = (.err e, s) := by
  simp [installExec, hp, hs, hc, hbad, hhook, hreq]

theorem installExec_gen_exhausted (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (hc : req.caps ≠ []) (hbad : req.caps.any (fun c => !c.wf) = false)
    (hhook : s.hooks req.point = none)
    (hpcheck : planCheck s.env req.caps.dedup plan = true)
    (hre : reqError s.env req.caps.dedup = none) (hgen : s.gen ≥ s.maxGen) :
    installExec s req plan iok uok = (.err .conflict, s) := by
  simp [installExec, hp, hs, hc, hbad, hhook, hpcheck, hre, hgen]

theorem installExec_provider_error (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (hc : req.caps ≠ []) (hbad : req.caps.any (fun c => !c.wf) = false)
    (hhook : s.hooks req.point = none)
    (hpcheck : planCheck s.env req.caps.dedup plan = true)
    (hre : reqError s.env req.caps.dedup = none) (hgen : ¬ s.gen ≥ s.maxGen)
    (hrun : (runInstalls iok plan).2 = false)
    (hroll : (runInstalls iok plan).1.all (fun g => uok g.pid) = true) :
    installExec s req plan iok uok = (.err .providerError, genState s) := by
  simp [installExec, hp, hs, hc, hbad, hhook, hpcheck, hre, hgen, hrun, hroll, genState]

theorem installExec_quarantine (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (hp : req.point ≠ 0) (hs : req.session ≠ 0)
    (hc : req.caps ≠ []) (hbad : req.caps.any (fun c => !c.wf) = false)
    (hhook : s.hooks req.point = none)
    (hpcheck : planCheck s.env req.caps.dedup plan = true)
    (hre : reqError s.env req.caps.dedup = none) (hgen : ¬ s.gen ≥ s.maxGen)
    (hrun : (runInstalls iok plan).2 = false)
    (hroll : (runInstalls iok plan).1.all (fun g => uok g.pid) = false) :
    installExec s req plan iok uok =
      (.err .internal,
        installQuarantineState s req plan iok ⟨req.point, req.session, s.gen + 1⟩) := by
  simp [installExec, hp, hs, hc, hbad, hhook, hpcheck, hre, hgen, hrun, hroll,
    installQuarantineState, quarantinedRecord]

/-! ## `uninstallExec` -/

theorem uninstallExec_invalid (s : State) (tok : Token) (uok : Nat → Bool)
    (h : tok.valid = false) :
    uninstallExec s tok uok = (.err .invalidArgument, s) := by
  simp [uninstallExec, h]

theorem uninstallExec_none (s : State) (tok : Token) (uok : Nat → Bool)
    (hv : tok.valid = true) (hh : s.hooks tok.point = none) :
    uninstallExec s tok uok = (.err .notFound, s) := by
  simp [uninstallExec, hv, hh]

theorem uninstallExec_mismatch (s : State) (tok : Token) (uok : Nat → Bool)
    (hv : tok.valid = true) {r : Record} (hh : s.hooks tok.point = some r)
    (hne : r.token ≠ tok) :
    uninstallExec s tok uok = (.err .notFound, s) := by
  simp [uninstallExec, hv, hh, hne]

theorem uninstallExec_ok (s : State) (tok : Token) (uok : Nat → Bool)
    (hv : tok.valid = true) {r : Record} (hh : s.hooks tok.point = some r)
    (heq : r.token = tok) (hu : r.groups.all (fun g => uok g.pid) = true) :
    uninstallExec s tok uok = (.ok (), uninstallRemovedState s tok) := by
  simp [uninstallExec, hv, hh, heq, hu, uninstallRemovedState]

theorem uninstallExec_quarantine (s : State) (tok : Token) (uok : Nat → Bool)
    (hv : tok.valid = true) {r : Record} (hh : s.hooks tok.point = some r)
    (heq : r.token = tok) (hu : r.groups.all (fun g => uok g.pid) = false) :
    uninstallExec s tok uok =
      (.err .providerError, uninstallQuarantineState s tok r) := by
  simp [uninstallExec, hv, hh, heq, hu, uninstallQuarantineState]

/-! ## `subscribeExec` / `unsubscribeExec` -/

theorem subscribeExec_none_handler (s : State) (tok : Token) (cap : Cap) :
    subscribeExec s tok cap none = (.err .invalidArgument, s) := by
  simp [subscribeExec]

theorem subscribeExec_invalid_cap (s : State) (tok : Token) (cap : Cap) {h : Nat}
    (hshape : cap.shapeWF = false) :
    subscribeExec s tok cap (some h) = (.err .invalidArgument, s) := by
  simp [subscribeExec, hshape]

theorem subscribeExec_stale (s : State) (tok : Token) (cap : Cap) {h : Nat}
    (hshape : cap.shapeWF = true) (hfa : findActive s tok = none) :
    subscribeExec s tok cap (some h) = (.err .notFound, s) := by
  simp [subscribeExec, hshape, hfa]

theorem subscribeExec_no_cap (s : State) (tok : Token) (cap : Cap) {h : Nat} {r : Record}
    (hshape : cap.shapeWF = true) (hfa : findActive s tok = some r)
    (hfc : findCap r cap.kind cap.mode = none) :
    subscribeExec s tok cap (some h) = (.err .notFound, s) := by
  simp [subscribeExec, hshape, hfa, hfc]

theorem subscribeExec_mismatch (s : State) (tok : Token) (cap : Cap) {h : Nat}
    {r : Record} {ic : Cap}
    (hshape : cap.shapeWF = true) (hfa : findActive s tok = some r)
    (hfc : findCap r cap.kind cap.mode = some ic) (hne : ic ≠ cap) :
    subscribeExec s tok cap (some h) = (.err .notFound, s) := by
  simp [subscribeExec, hshape, hfa, hfc, hne]

theorem subscribeExec_ok (s : State) (tok : Token) (cap : Cap) {h : Nat} {r : Record}
    {ic : Cap} (hshape : cap.shapeWF = true) (hfa : findActive s tok = some r)
    (hfc : findCap r cap.kind cap.mode = some ic) (heq : ic = cap) :
    subscribeExec s tok cap (some h) = (.ok (), subscribeState s tok cap h r) := by
  simp [subscribeExec, hshape, hfa, hfc, heq, subscribeState]

theorem unsubscribeExec_none_handler (s : State) (tok : Token) :
    unsubscribeExec s tok none = (.err .invalidArgument, s) := by
  simp [unsubscribeExec]

theorem unsubscribeExec_stale (s : State) (tok : Token) {h : Nat}
    (hfa : findActive s tok = none) :
    unsubscribeExec s tok (some h) = (.err .notFound, s) := by
  simp [unsubscribeExec, hfa]

theorem unsubscribeExec_not_subscribed (s : State) (tok : Token) {h : Nat} {r : Record}
    (hfa : findActive s tok = some r)
    (hany : r.subs.any (fun sub => decide (sub.2 = h)) = false) :
    unsubscribeExec s tok (some h) = (.err .notFound, s) := by
  simp [unsubscribeExec, hfa, hany]

theorem unsubscribeExec_ok (s : State) (tok : Token) {h : Nat} {r : Record}
    (hfa : findActive s tok = some r)
    (hany : r.subs.any (fun sub => decide (sub.2 = h)) = true) :
    unsubscribeExec s tok (some h) = (.ok (), unsubscribeState s tok h r) := by
  simp [unsubscribeExec, hfa, hany, unsubscribeState]

/-! ## `emitExec` 与幽灵调用计数 -/

theorem emitExec_not_wf (s : State) (ev : Event) (reply : Nat → Reply) (h : ev.wf = false) :
    emitExec s ev reply = (.err .invalidArgument, s) := by
  simp [emitExec, h]

theorem emitExec_stale (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) (hfa : findActive s ev.token = none) :
    emitExec s ev reply = (.err .notFound, s) := by
  simp [emitExec, hwf, hfa]

theorem emitExec_no_cap (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) {r : Record} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = none) :
    emitExec s ev reply = (.err .permission, s) := by
  simp [emitExec, hwf, hfa, hfc]

theorem emitExec_async (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = false) :
    emitExec s ev reply = (.err .permission, s) := by
  simp [emitExec, hwf, hfa, hfc, hsync]

theorem emitExec_ok_intercept (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .intercept) :
    emitExec s ev reply = (foldIntercept (matched r ev reply), s) := by
  rw [hm] at hfc
  simp [emitExec, hwf, hfa, hfc, hsync, hm]

theorem emitExec_ok_observe (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .observe) :
    emitExec s ev reply = (foldObserve (matched r ev reply), s) := by
  rw [hm] at hfc
  simp [emitExec, hwf, hfa, hfc, hsync, hm]

theorem emitExec_state (s : State) (ev : Event) (reply : Nat → Reply) :
    (emitExec s ev reply).2 = s := by
  unfold emitExec
  cases hwf : ev.wf with
  | false => simp [hwf]
  | true =>
      simp only [hwf, ite_true]
      cases hfa : findActive s ev.token with
      | none => rfl
      | some r =>
          simp only [hfa]
          cases hfc : findCap r ev.kind ev.mode with
          | none => rfl
          | some c =>
              simp only [hfc]
              cases hsync : c.sync with
              | false => simp [hsync]
              | true =>
                  simp only [hsync, ite_true]
                  cases hm : ev.mode <;> simp

theorem emitCalls_not_wf (s : State) (ev : Event) (reply : Nat → Reply)
    (h : ev.wf = false) : emitCalls s ev reply = 0 := by
  simp [emitCalls, h]

theorem emitCalls_stale (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) (hfa : findActive s ev.token = none) :
    emitCalls s ev reply = 0 := by
  simp [emitCalls, hwf, hfa]

theorem emitCalls_no_cap (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) {r : Record} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = none) :
    emitCalls s ev reply = 0 := by
  simp [emitCalls, hwf, hfa, hfc]

theorem emitCalls_async (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = false) :
    emitCalls s ev reply = 0 := by
  simp [emitCalls, hwf, hfa, hfc, hsync]

theorem emitCalls_sync (s : State) (ev : Event) (reply : Nat → Reply)
    (hwf : ev.wf = true) {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true) :
    emitCalls s ev reply = (matched r ev reply).length := by
  simp [emitCalls, hwf, hfa, hfc, hsync]

/-! ## `postExec` -/

theorem postExec_not_wf (s : State) (ev : Event) (h : ev.wf = false) :
    postExec s ev = (.err .invalidArgument, s) := by
  simp [postExec, h]

theorem postExec_stale (s : State) (ev : Event) (hwf : ev.wf = true)
    (hfa : findActive s ev.token = none) :
    postExec s ev = (.err .notFound, s) := by
  simp [postExec, hwf, hfa]

theorem postExec_no_cap (s : State) (ev : Event) (hwf : ev.wf = true)
    {r : Record} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = none) :
    postExec s ev = (.err .permission, s) := by
  simp [postExec, hwf, hfa, hfc]

theorem postExec_intercept (s : State) (ev : Event) (hwf : ev.wf = true)
    {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hm : ev.mode = .intercept) :
    postExec s ev = (.err .permission, s) := by
  rw [hm] at hfc
  simp [postExec, hwf, hfa, hfc, hm]

theorem postExec_full (s : State) (ev : Event) (hwf : ev.wf = true)
    {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hm : ev.mode = .observe)
    (hfull : s.queue.length ≥ s.capacity) :
    postExec s ev = (.err .conflict, s) := by
  rw [hm] at hfc
  simp [postExec, hwf, hfa, hfc, hm, hfull]

theorem postExec_ok (s : State) (ev : Event) (hwf : ev.wf = true)
    {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hm : ev.mode = .observe)
    (hfull : ¬ s.queue.length ≥ s.capacity) :
    postExec s ev = (.ok (), postState s ev) := by
  rw [hm] at hfc
  simp [postExec, hwf, hfa, hfc, hm, hfull, postState]

/-! ## `drainStep` / `drainExec` -/

theorem drainStep_suffix (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    ∀ (q : List Event) (rep : Report),
      ∃ k, (drainStep s maxEvents reply q rep).2 = q.drop k := by
  intro q
  induction q with
  | nil =>
      intro rep
      exact ⟨0, by simp [drainStep]⟩
  | cons ev rest ih =>
      intro rep
      simp only [drainStep]
      by_cases hp : rep.processed < maxEvents
      · simp only [hp, ite_true]
        cases hwf : ev.wf with
        | false =>
            simp only [hwf, Bool.false_eq_true, ite_false]
            obtain ⟨k, hk⟩ := ih _
            refine ⟨k + 1, ?_⟩
            rw [hk, List.drop_succ_cons]
        | true =>
            simp only [hwf, ite_true]
            cases hfa : findActive s ev.token with
            | none =>
                simp only [hfa]
                obtain ⟨k, hk⟩ := ih _
                refine ⟨k + 1, ?_⟩
                rw [hk, List.drop_succ_cons]
            | some r =>
                simp only [hfa]
                cases hfc : findCap r ev.kind ev.mode with
                | none =>
                    simp only [hfc]
                    obtain ⟨k, hk⟩ := ih _
                    refine ⟨k + 1, ?_⟩
                    rw [hk, List.drop_succ_cons]
                | some c =>
                    simp only [hfc]
                    by_cases hm : ev.mode = .intercept
                    · simp only [hm, ite_true]
                      obtain ⟨k, hk⟩ := ih _
                      refine ⟨k + 1, ?_⟩
                      rw [hk, List.drop_succ_cons]
                    · simp only [hm, ite_false]
                      obtain ⟨k, hk⟩ := ih _
                      refine ⟨k + 1, ?_⟩
                      rw [hk, List.drop_succ_cons]
      · simp only [hp, ite_false]
        exact ⟨0, rfl⟩

theorem drainExec_queue_suffix (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    ∃ k, (drainExec s maxEvents reply).2.queue = s.queue.drop k := by
  obtain ⟨k, hk⟩ := drainStep_suffix s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩
  exact ⟨k, by simpa [drainExec] using hk⟩

theorem drainExec_ok (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    (drainExec s maxEvents reply).1 =
      .ok (drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩).1 := rfl

theorem drainExec_hooks (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    (drainExec s maxEvents reply).2.hooks = s.hooks := rfl

theorem drainExec_gen (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    (drainExec s maxEvents reply).2.gen = s.gen := rfl

theorem drainExec_env (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    (drainExec s maxEvents reply).2.env = s.env := rfl

end Ingress
