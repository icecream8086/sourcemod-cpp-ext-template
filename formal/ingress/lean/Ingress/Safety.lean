import Ingress.Generation

/-!
# 主安全定理（按 SPEC 的六组要求组织）

本文件把 `ActionLemmas` / `Invariant` / `Generation` / `FoldLemmas` 组合成面向
EngineIngress 契约的安全定理：

1. 能力解析与唯一 provider（成功安装的每个请求 capability 被唯一 provider 精确提供）；
2. 安装事务（成功发布、前置失败状态恒等、回滚成功只消耗代次、回滚失败隔离且阻止重装）；
3. `HookToken` 绑定（token 非法/不匹配 → `NotFound` 且恒等；卸载成功后同 token 幂等
   失效；旧 token 不能拆新装）；
4. 事件投递（仅当前 active token + 已安装 capability + synchronous 才 `Emit`；过期
   token 无效果且不调用 handler；`Post` 只入 Observe、队满 Conflict 不驱逐）；
5. verdict 折叠优先与 fail-closed（Supercede > Override > Ignore；异常/非法 decision →
   `Internal`；provider 对任何 `Error` 的抽象应用恒回退原行为）；
6. 任意有限执行的不变量（见 `Preservation.lean` / `Generation.lean`）及边界
   （无 provider、队列容量 0/已满、旧 session/旧 install 由 token 不匹配覆盖）。
-/

namespace Ingress

/-! ## 1. 能力解析与唯一 Provider -/

/-- 成功安装返回的 capability 良构且被唯一 provider 精确提供。 -/
theorem install_ok_resolve {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {tok : Token} {res : State}
    (h : installExec s req plan iok uok = (.ok tok, res)) {c : Cap} (hc : c ∈ req.caps) :
    ∃ p, resolve s.env c.kind c.mode = .unique p c := by
  obtain ⟨hpt, hses, hcap, hwf, hhook, hpcheck, hre, hlt, hrun, htok, hres⟩ :=
    installExec_ok_spec s req plan iok uok h
  have hpOK : PlanOK s.env req.caps.dedup plan :=
    planCheck_true_imp_PlanOK _ _ _ hpcheck
  have hcN : c ∈ req.caps.dedup := mem_dedup_of_mem hc
  obtain ⟨g, hg, hgc⟩ := hpOK.cover c hcN
  obtain ⟨offer, hresolv, hoffer⟩ := (hpOK.groups_ok g hg).2 c hgc |>.2
  refine ⟨g.pid, ?_⟩
  rw [hresolv, hoffer]

/-- 成功安装的 capability 恰被唯一可信 provider 声明；任何其它可信 provider 即使声明同键
也不可能是它的主 provider（两 provider 声明同键则冲突，安装不可成功）。 -/
theorem install_ok_provider_unique {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {tok : Token} {res : State}
    (h : installExec s req plan iok uok = (.ok tok, res)) {c : Cap} (hc : c ∈ req.caps) :
    ∃ p, resolve s.env c.kind c.mode = .unique p c ∧
      ∀ q pr, s.env[q]? = some pr → pr.ok = true →
        (∃ c' ∈ pr.caps, c'.kind = c.kind ∧ c'.mode = c.mode) → q = p := by
  obtain ⟨p, hp⟩ := install_ok_resolve h hc
  refine ⟨p, hp, ?_⟩
  intro q pr hq hok hc'
  obtain ⟨c', hc', hk, hm⟩ := hc'
  exact resolve_unique_provider_unique hp hq hok hc' hk hm

theorem install_ok_supports {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {tok : Token} {res : State}
    (h : installExec s req plan iok uok = (.ok tok, res)) {c : Cap} (hc : c ∈ req.caps) :
    supports s.env c = true := by
  obtain ⟨p, hp⟩ := install_ok_resolve h hc
  exact (supports_iff s.env c).mpr ⟨p, hp⟩

/-- 两个不同可信 provider 同时声明同一 `(kind, mode)` ⇒ 解析为冲突 ⇒ 安装必然失败。 -/
theorem install_not_ok_of_conflict {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {c : Cap} (hc : c ∈ req.caps)
    (hconf : resolve s.env c.kind c.mode = .conflict) :
    ∀ tok res, installExec s req plan iok uok ≠ (.ok tok, res) := by
  intro tok res h
  obtain ⟨p, hp⟩ := install_ok_resolve h hc
  rw [hconf] at hp
  cases hp

/-- 唯一 provider 的同步位与请求不一致 ⇒ 安装必然失败（Permission，不静默降级）。 -/
theorem install_not_ok_of_sync_mismatch {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {c : Cap} {p : Nat} {offer : Cap} (hc : c ∈ req.caps)
    (hresolv : resolve s.env c.kind c.mode = .unique p offer) (hne : offer ≠ c) :
    ∀ tok res, installExec s req plan iok uok ≠ (.ok tok, res) := by
  intro tok res h
  obtain ⟨q, hq⟩ := install_ok_resolve h hc
  rw [hresolv] at hq
  injection hq with _ hoffer
  exact hne hoffer

/-- 请求列表里出现不可用 capability ⇒ 安装必然失败。 -/
theorem install_not_ok_of_unsupported {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {c : Cap} (hc : c ∈ req.caps)
    (huns : resolve s.env c.kind c.mode = .unsupported) :
    ∀ tok res, installExec s req plan iok uok ≠ (.ok tok, res) := by
  intro tok res h
  have hsup := install_ok_supports h hc
  unfold supports at hsup
  rw [huns] at hsup
  cases hsup

/-- `Intercept` 且 `synchronous=false` 的 capability 永远不是良构请求项。 -/
theorem intercept_async_not_wf {c : Cap} (hm : c.mode = .intercept) (hs : c.sync = false) :
    c.wf = false := by
  simp [Cap.wf, hm, hs]

/-- 若某个请求 capability 是“异步 Intercept”，安装必以 `InvalidArgument` 拒绝且状态恒等。 -/
theorem install_invalid_intercept_async {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} (hpt : req.point ≠ 0) (hses : req.session ≠ 0)
    (hcap : req.caps ≠ []) {c : Cap} (hc : c ∈ req.caps) (hm : c.mode = .intercept)
    (hs : c.sync = false) :
    installExec s req plan iok uok = (.err .invalidArgument, s) := by
  have hbad : req.caps.any (fun c => !c.wf) = true := by
    rw [List.any_eq_true]
    exact ⟨c, hc, by simp [intercept_async_not_wf hm hs]⟩
  exact installExec_invalid_caps_wf s req plan iok uok hpt hses hcap hbad

/-- 空 provider 表：任何安装请求都失败且状态恒等（`Status().verified=false`、
`available=false`、无 capability 可支持）。 -/
theorem planCheck_nil_env_false {req : List Cap} {plan : List Group} (hreq : req ≠ []) :
    planCheck ([] : List Provider) req plan = false := by
  cases h : planCheck ([] : List Provider) req plan with
  | false => rfl
  | true =>
      have hpOK : PlanOK [] req plan := planCheck_true_imp_PlanOK _ _ _ h
      obtain ⟨c, hc⟩ := List.exists_mem_of_ne_nil req hreq
      obtain ⟨g, hg, hgc⟩ := hpOK.cover c hc
      obtain ⟨offer, hresolv, _⟩ := (hpOK.groups_ok g hg).2 c hgc |>.2
      rw [resolve_nil_env] at hresolv
      cases hresolv

theorem install_nil_env_err (s : State) (req : InstallReq) (plan : List Group)
    (iok uok : Nat → Bool) (henv : s.env = []) :
    ∃ e, installExec s req plan iok uok = (.err e, s) := by
  by_cases hpt : req.point = 0
  · exact ⟨.invalidArgument, installExec_invalid_point s req plan iok uok hpt⟩
  by_cases hses : req.session = 0
  · exact ⟨.invalidArgument, installExec_invalid_session s req plan iok uok hpt hses⟩
  by_cases hcap : req.caps = []
  · exact ⟨.invalidArgument, installExec_invalid_caps_empty s req plan iok uok hpt hses hcap⟩
  by_cases hbad : req.caps.any (fun c => !c.wf) = true
  · exact ⟨.invalidArgument, installExec_invalid_caps_wf s req plan iok uok hpt hses hcap hbad⟩
  have hbadf : req.caps.any (fun c => !c.wf) = false := by
    cases h' : req.caps.any (fun c => !c.wf) <;> simp_all
  have hreqN : req.caps.dedup ≠ [] := dedup_ne_nil_of_ne_nil hcap
  have hex : ∃ c ∈ req.caps.dedup, supports s.env c = false := by
    obtain ⟨c, hc⟩ := List.exists_mem_of_ne_nil req.caps.dedup hreqN
    refine ⟨c, hc, ?_⟩
    rw [henv]
    exact supports_nil_env c
  obtain ⟨e, hre⟩ := reqError_eq_some_of_not_supports hex
  cases hhook : s.hooks req.point with
  | some r0 =>
      exact ⟨.conflict, installExec_conflict_existing s req plan iok uok hpt hses hcap hbadf hhook⟩
  | none =>
      exact ⟨e, installExec_cap_error s req plan iok uok hpt hses hcap hbadf hhook hre⟩

/-! ## 2. 安装事务：失败无效果 / 回滚 / 隔离 / 重试 -/

/-- 安装开始调用 provider 之后若以 `ProviderError` 失败（回滚全部成功）：状态只有
`gen := s.gen + 1`，hooks/队列/订阅全部不变，没有发布任何 token。 -/
theorem install_rollback_ok_shape {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {res : State}
    (h : installExec s req plan iok uok = (.err .providerError, res)) :
    res.gen = s.gen + 1 ∧ res.hooks = s.hooks ∧ res.queue = s.queue ∧
    res.env = s.env ∧ res.capacity = s.capacity ∧ res.maxGen = s.maxGen := by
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
  cases hhook : s.hooks req.point with
  | some r0 => simp [hpt, hses, hcap, hbad, hhook] at h
  | none =>
      cases hreq : reqError s.env req.caps.dedup with
      | some e =>
          rcases (reqError_some_spec hreq).1 with he | he <;> subst he <;>
            simp [hpt, hses, hcap, hbad, hhook, hreq] at h
      | none =>
          by_cases hpcheck : planCheck s.env req.caps.dedup plan = true
          · by_cases hgen : s.gen ≥ s.maxGen
            · simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen] at h
            by_cases hrun : (runInstalls iok plan).2 = false
            · by_cases hroll : (runInstalls iok plan).1.all (fun g => uok g.pid) = true
              · simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrun, hroll,
                  genState] at h
                obtain rfl := h
                exact ⟨by simp [genState], by simp [genState], by simp [genState],
                  rfl, rfl, rfl⟩
              · have hrollf : (runInstalls iok plan).1.all (fun g => uok g.pid) = false := by
                  cases h' : (runInstalls iok plan).1.all (fun g => uok g.pid) <;> simp_all
                simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrun, hrollf] at h
            · have hrunt : (runInstalls iok plan).2 = true := by
                cases h' : (runInstalls iok plan).2 <;> simp_all
              simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrunt] at h
          · have hpcf : planCheck s.env req.caps.dedup plan = false := by
              cases h' : planCheck s.env req.caps.dedup plan <;> simp_all
            simp [hpt, hses, hcap, hbad, hhook, hreq, hpcf] at h

/-- 安装回滚失败（`Internal`）：`gen+1` 且请求点写入 `Quarantined` 记录
（`active=false, subs=[]`，`groups` 为已尝试 provider 前缀），返回 `Internal`。 -/
theorem install_quarantine_shape {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {res : State}
    (h : installExec s req plan iok uok = (.err .internal, res)) :
    ∃ (tok : Token) (hpt : req.point ≠ 0) (hses : req.session ≠ 0) (hcap : req.caps ≠ [])
      (_hhook : s.hooks req.point = none),
      tok = ⟨req.point, req.session, s.gen + 1⟩ ∧
      res = installQuarantineState s req plan iok tok ∧
      ∃ r, res.hooks req.point = some r ∧ r.active = false ∧ r.subs = [] ∧
        r.token = tok ∧ r.groups = (runInstalls iok plan).1 ∧
        r.caps = req.caps.dedup := by
  -- 直接对 `installExec` 分情况；只有“安装失败且回滚失败”分支返回 Internal。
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
  cases hhook : s.hooks req.point with
  | some r0 => simp [hpt, hses, hcap, hbad, hhook] at h
  | none =>
      cases hreq : reqError s.env req.caps.dedup with
      | some e =>
          rcases (reqError_some_spec hreq).1 with he | he <;> subst he <;>
            simp [hpt, hses, hcap, hbad, hhook, hreq] at h
      | none =>
          by_cases hpcheck : planCheck s.env req.caps.dedup plan = true
          · by_cases hgen : s.gen ≥ s.maxGen
            · simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen] at h
            by_cases hrun : (runInstalls iok plan).2 = false
            · by_cases hroll : (runInstalls iok plan).1.all (fun g => uok g.pid) = true
              · simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrun, hroll] at h
              · have hrollf : (runInstalls iok plan).1.all (fun g => uok g.pid) = false := by
                  cases h' : (runInstalls iok plan).1.all (fun g => uok g.pid) <;> simp_all
                simp only [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrun, hrollf,
                  Bool.false_eq_true, ite_false, ite_true] at h
                have hres : res = installQuarantineState s req plan iok
                    ⟨req.point, req.session, s.gen + 1⟩ :=
                  (congrArg Prod.snd h).symm
                refine ⟨⟨req.point, req.session, s.gen + 1⟩, hpt, hses, hcap, ?_, rfl, hres, ?_⟩
                · simp [hhook]
                · refine ⟨quarantinedRecord req plan iok ⟨req.point, req.session, s.gen + 1⟩,
                    ?_, rfl, rfl, rfl, rfl, rfl⟩
                  simp [hres, installQuarantineState, hooks_update_same, quarantinedRecord]
            · have hrunt : (runInstalls iok plan).2 = true := by
                cases h' : (runInstalls iok plan).2 <;> simp_all
              simp [hpt, hses, hcap, hbad, hhook, hreq, hpcheck, hgen, hrunt] at h
          · have hpcf : planCheck s.env req.caps.dedup plan = false := by
              cases h' : planCheck s.env req.caps.dedup plan <;> simp_all
            simp [hpt, hses, hcap, hbad, hhook, hreq, hpcf] at h

/-- 回滚失败隔离后的核心后果：请求点被占用（Quarantined）；对同一 hook point 的新安装
必然失败（且按照 `installExec_conflict_existing`，不修改状态、不消耗代次）。隔离只阻塞
该 hook point，其它 hook point 的安装不受影响。 -/
theorem quarantine_blocks_same_point {s : State} {req : InstallReq} {plan : List Group}
    {iok uok : Nat → Bool} {res : State}
    (h : installExec s req plan iok uok = (.err .internal, res)) :
    res.hooks req.point ≠ none ∧
      ∀ (req2 : InstallReq) (plan2 : List Group) (iok2 uok2 : Nat → Bool)
        (tok2 : Token) (res2 : State), req2.point = req.point →
        installExec res req2 plan2 iok2 uok2 ≠ (.ok tok2, res2) := by
  obtain ⟨tok, hpt, hses, hcap, hhook, _, hres, r, hrh, hact, hsubs, _, _, _⟩ :=
    install_quarantine_shape h
  rw [hres]
  constructor
  · simp [installQuarantineState, hooks_update_same, quarantinedRecord]
  · intro req2 plan2 iok2 uok2 tok2 res2 hsame hok
    obtain ⟨hpt2, hses2, hcap2, _, hhook2, _⟩ :=
      installExec_ok_spec (installQuarantineState s req plan iok tok) req2 plan2 iok2 uok2 hok
    rw [hsame] at hhook2
    simp [installQuarantineState, hooks_update_same, quarantinedRecord] at hhook2

/-! ## 3. `HookToken` 精确绑定与卸载 / 重装 -/

theorem uninstallExec_ok_spec {s : State} {tok : Token} {uok : Nat → Bool} {res : State}
    (h : uninstallExec s tok uok = (.ok (), res)) :
    tok.valid = true ∧ ∃ r, s.hooks tok.point = some r ∧ r.token = tok ∧
      r.groups.all (fun g => uok g.pid) = true ∧ res = uninstallRemovedState s tok := by
  by_cases hv : tok.valid = true
  · cases hhook : s.hooks tok.point with
    | none =>
        rw [uninstallExec_none s tok uok hv hhook] at h
        simp at h
    | some r =>
        by_cases heq : r.token = tok
        · by_cases hu : r.groups.all (fun g => uok g.pid) = true
          · rw [uninstallExec_ok s tok uok hv hhook heq hu] at h
            exact ⟨hv, r, by simp [hhook], heq, hu, (congrArg Prod.snd h).symm⟩
          · have huf : r.groups.all (fun g => uok g.pid) = false := by
              cases h' : r.groups.all (fun g => uok g.pid) <;> simp_all
            rw [uninstallExec_quarantine s tok uok hv hhook heq huf] at h
            simp at h
        · rw [uninstallExec_mismatch s tok uok hv hhook heq] at h
          simp at h
  · have hvf : tok.valid = false := by cases h' : tok.valid <;> simp_all
    rw [uninstallExec_invalid s tok uok hvf] at h
    simp at h

theorem uninstallExec_fail_spec {s : State} {tok : Token} {uok : Nat → Bool} {res : State}
    (h : uninstallExec s tok uok = (.err .providerError, res)) :
    tok.valid = true ∧ ∃ r, s.hooks tok.point = some r ∧ r.token = tok ∧
      r.groups.all (fun g => uok g.pid) = false ∧ res = uninstallQuarantineState s tok r := by
  by_cases hv : tok.valid = true
  · cases hhook : s.hooks tok.point with
    | none =>
        rw [uninstallExec_none s tok uok hv hhook] at h
        simp at h
    | some r =>
        by_cases heq : r.token = tok
        · by_cases hu : r.groups.all (fun g => uok g.pid) = true
          · rw [uninstallExec_ok s tok uok hv hhook heq hu] at h
            simp at h
          · have huf : r.groups.all (fun g => uok g.pid) = false := by
              cases h' : r.groups.all (fun g => uok g.pid) <;> simp_all
            rw [uninstallExec_quarantine s tok uok hv hhook heq huf] at h
            exact ⟨hv, r, by simp [hhook], heq, huf, (congrArg Prod.snd h).symm⟩
        · rw [uninstallExec_mismatch s tok uok hv hhook heq] at h
          simp at h
  · have hvf : tok.valid = false := by cases h' : tok.valid <;> simp_all
    rw [uninstallExec_invalid s tok uok hvf] at h
    simp at h

/-- 成功卸载后：该 point 无记录（`Idle`），`gen/queue/env` 不变，其它 hook point 原样。 -/
theorem uninstall_success_state {s : State} {tok : Token} {uok : Nat → Bool} {res : State}
    (h : uninstallExec s tok uok = (.ok (), res)) :
    res.hooks tok.point = none ∧ res.gen = s.gen ∧ res.queue = s.queue ∧
      res.env = s.env ∧ res.maxGen = s.maxGen ∧ res.capacity = s.capacity ∧
      ∀ q, q ≠ tok.point → res.hooks q = s.hooks q := by
  obtain ⟨hv, r, hh, heq, hu, rfl⟩ := uninstallExec_ok_spec h
  refine ⟨?_, rfl, rfl, rfl, rfl, rfl, ?_⟩
  · simp [uninstallRemovedState, hooks_update_same]
  · intro q hq
    simp only [uninstallRemovedState]
    rw [hooks_update_ne s tok.point q none hq]

/-- 重复卸载（已成功卸载过的 token）：第二次返回 `NotFound`，状态恒等。 -/
theorem uninstall_removed_hooks_none (s : State) (tok : Token) :
    (uninstallRemovedState s tok).hooks tok.point = none := by
  unfold uninstallRemovedState
  exact hooks_update_same s tok.point none

theorem uninstall_after_success_notFound {s : State} {tok : Token} {uok uok' : Nat → Bool}
    {res : State} (h : uninstallExec s tok uok = (.ok (), res)) :
    uninstallExec res tok uok' = (.err .notFound, res) := by
  obtain ⟨hv, r, hh, heq, hu, rfl⟩ := uninstallExec_ok_spec h
  exact uninstallExec_none (uninstallRemovedState s tok) tok uok' hv
    (uninstall_removed_hooks_none s tok)

/-- 卸载成功后，携带旧 token 的事件（格式正确）在 `Emit` 得到 `NotFound`，状态恒等、
不调用任何 handler。 -/
theorem uninstall_success_stale_emit {s : State} {tok : Token} {uok : Nat → Bool}
    {res : State} (h : uninstallExec s tok uok = (.ok (), res)) {ev : Event}
    {reply : Nat → Reply} (hwf : ev.wf = true) (htok : ev.token = tok) :
    emitExec res ev reply = (.err .notFound, res) ∧ emitCalls res ev reply = 0 := by
  obtain ⟨hv, r, hh, heq, hu, rfl⟩ := uninstallExec_ok_spec h
  have hfa : findActive (uninstallRemovedState s tok) ev.token = none := by
    rw [htok]
    unfold findActive
    rw [uninstall_removed_hooks_none s tok]
  exact ⟨emitExec_stale _ ev reply hwf hfa, emitCalls_stale _ ev reply hwf hfa⟩

/-- 卸载成功后，携带旧 token 的事件（格式正确）在 `Post` 得到 `NotFound`，状态恒等。 -/
theorem uninstall_success_stale_post {s : State} {tok : Token} {uok : Nat → Bool}
    {res : State} (h : uninstallExec s tok uok = (.ok (), res)) {ev : Event}
    (hwf : ev.wf = true) (htok : ev.token = tok) :
    postExec res ev = (.err .notFound, res) := by
  obtain ⟨hv, r, hh, heq, hu, rfl⟩ := uninstallExec_ok_spec h
  have hfa : findActive (uninstallRemovedState s tok) ev.token = none := by
    rw [htok]
    unfold findActive
    rw [uninstall_removed_hooks_none s tok]
  exact postExec_stale _ ev hwf hfa

/-- teardown 失败：记录被保留为 `Quarantined`（`active=false, subs=[]`），返回
`ProviderError`；`findActive` 对该 token 为 `none`（不活跃），但记录占用该 point。 -/
theorem uninstall_failure_quarantine_state {s : State} {tok : Token} {uok : Nat → Bool}
    {res : State} (h : uninstallExec s tok uok = (.err .providerError, res)) :
    ∃ r, s.hooks tok.point = some r ∧ r.token = tok ∧ res = uninstallQuarantineState s tok r ∧
      res.hooks tok.point = some { r with active := false, subs := [] } ∧
      findActive res tok = none ∧ res.gen = s.gen ∧ res.queue = s.queue := by
  obtain ⟨hv, r, hh, heq, huf, rfl⟩ := uninstallExec_fail_spec h
  refine ⟨r, hh, heq, rfl, ?_, ?_, rfl, rfl⟩
  · simp [uninstallQuarantineState, hooks_update_same]
  · unfold findActive
    simp [uninstallQuarantineState, hooks_update_same]

/-- teardown 失败后同 token 的 `Emit/Post` 均被 `NotFound` 拒绝且状态恒等、零 handler 调用。 -/
theorem uninstall_failure_stale_emit {s : State} {tok : Token} {uok : Nat → Bool}
    {res : State} (h : uninstallExec s tok uok = (.err .providerError, res)) {ev : Event}
    {reply : Nat → Reply} (hwf : ev.wf = true) (htok : ev.token = tok) :
    emitExec res ev reply = (.err .notFound, res) ∧ emitCalls res ev reply = 0 := by
  obtain ⟨r, hh, heq, rfl, hrh, hfa, hgen, hq⟩ := uninstall_failure_quarantine_state h
  have hfa' : findActive (uninstallQuarantineState s tok r) ev.token = none := by
    rw [htok]; exact hfa
  exact ⟨emitExec_stale _ ev reply hwf hfa', emitCalls_stale _ ev reply hwf hfa'⟩

theorem uninstall_failure_stale_post {s : State} {tok : Token} {uok : Nat → Bool}
    {res : State} (h : uninstallExec s tok uok = (.err .providerError, res)) {ev : Event}
    (hwf : ev.wf = true) (htok : ev.token = tok) :
    postExec res ev = (.err .notFound, res) := by
  obtain ⟨r, hh, heq, rfl, hrh, hfa, hgen, hq⟩ := uninstall_failure_quarantine_state h
  have hfa' : findActive (uninstallQuarantineState s tok r) ev.token = none := by
    rw [htok]; exact hfa
  exact postExec_stale _ ev hwf hfa'

/-- 对已经处于 Quarantined 状态的记录（`active=false, subs=[]`）再次调用 `Uninstall` 且
teardown 仍失败：仍然返回 `ProviderError`，状态**严格恒等**（不重复写入、不再清订阅、
不改变代次/队列）；失败可以无限重试而不产生状态增长（“有界失败”/幂等保持）。 -/
theorem uninstall_quarantine_retry_fail_identity {s : State} {tok : Token} {uok : Nat → Bool}
    (hv : tok.valid = true) {r : Record} (hh : s.hooks tok.point = some r)
    (heq : r.token = tok) (hact : r.active = false) (hsubs : r.subs = [])
    (huf : r.groups.all (fun g => uok g.pid) = false) :
    uninstallExec s tok uok = (.err .providerError, s) := by
  rw [uninstallExec_quarantine s tok uok hv hh heq huf]
  have hupd : Function.update s.hooks tok.point (some r) = s.hooks := by
    funext q
    by_cases hq : q = tok.point
    · subst hq
      rw [hooks_update_same, hh]
    · rw [hooks_update_ne s tok.point q (some r) hq]
  have hrec_eq : ({ r with active := false, subs := [] } : Record) = r := by
    cases r with
    | mk token caps groups subs active => simp_all
  unfold uninstallQuarantineState
  dsimp only
  rw [hrec_eq, hupd]

/-- 卸载的 teardown 失败后在原 token 上重试：全部成功则成功移除；再次卸载（已移除）为
`NotFound` 且恒等。 -/
theorem uninstall_quarantine_retry_then_idempotent {s : State} {tok : Token} {uok : Nat → Bool}
    {res : State} (h : uninstallExec s tok uok = (.err .providerError, res))
    (uok2 : Nat → Bool)
    (hretry : ∀ r, s.hooks tok.point = some r → r.token = tok →
      r.groups.all (fun g => uok2 g.pid) = true)
    {res2 : State} (h2 : uninstallExec res tok uok2 = (.ok (), res2)) :
    uninstallExec res2 tok uok = (.err .notFound, res2) := by
  exact uninstall_after_success_notFound h2

/-- 旧 token 不能拆掉之后重装的新装：同一 hook point 上先成功安装得到 `tok1`，成功卸载，
再次成功安装得到 `tok2`，则 `tok1 ≠ tok2`、`tok1.install < tok2.install`，且在新装状态
上 `Uninstall(tok1)` 返回 `NotFound` 并保持状态不变。 -/
theorem old_token_cannot_uninstall_reinstall {s0 s1 s2 s3 : State}
    {req1 : InstallReq} {plan1 : List Group} {iok1 uok1 : Nat → Bool} {tok1 : Token}
    {uokU : Nat → Bool} {req2 : InstallReq} {plan2 : List Group} {iok2 uok2 : Nat → Bool}
    {tok2 : Token}
    (h1 : installExec s0 req1 plan1 iok1 uok1 = (.ok tok1, s1))
    (hU : uninstallExec s1 tok1 uokU = (.ok (), s2))
    (h2 : installExec s2 req2 plan2 iok2 uok2 = (.ok tok2, s3)) :
    tok1 ≠ tok2 ∧ tok1.install < tok2.install ∧
      uninstallExec s3 tok1 uokU = (.err .notFound, s3) := by
  have hrun : run s1 [Act.uninstall tok1 uokU] = s2 := by
    simp [run, step, hU]
  have hstrict : tok1.install < tok2.install :=
    successive_install_gens_strict h1 hrun h2
  have hne : tok1 ≠ tok2 := by
    intro hEq
    rw [hEq] at hstrict
    exact Nat.lt_irrefl _ hstrict
  refine ⟨hne, hstrict, ?_⟩
  have hv1 : tok1.valid = true := by
    obtain ⟨hpt1, hses1, _, _, _, _, _, _, _, htok1, _⟩ :=
      installExec_ok_spec s0 req1 plan1 iok1 uok1 h1
    rw [htok1]
    simp [Token.valid, hpt1, hses1]
  obtain ⟨hpt2, hses2, hcap2, _, hhook2, _, _, _, _, htok2, hres2⟩ :=
    installExec_ok_spec s2 req2 plan2 iok2 uok2 h2
  have hs2none : s2.hooks tok1.point = none := (uninstall_success_state hU).1
  subst htok2
  subst hres2
  by_cases hpeq : req2.point = tok1.point
  · have hhook3 : (installSuccessState s2 req2 plan2
        ⟨req2.point, req2.session, s2.gen + 1⟩).hooks tok1.point =
        some (installedRecord req2 plan2 ⟨req2.point, req2.session, s2.gen + 1⟩) := by
      unfold installSuccessState
      rw [← hpeq]
      exact hooks_update_same s2 req2.point
        (some (installedRecord req2 plan2 ⟨req2.point, req2.session, s2.gen + 1⟩))
    have hne_token : (installedRecord req2 plan2
        ⟨req2.point, req2.session, s2.gen + 1⟩).token ≠ tok1 := by
      intro hEq
      exact hne hEq.symm
    exact uninstallExec_mismatch _ tok1 uokU hv1 hhook3 hne_token
  · have hne' : tok1.point ≠ req2.point := Ne.symm hpeq
    have hhook3 : (installSuccessState s2 req2 plan2
        ⟨req2.point, req2.session, s2.gen + 1⟩).hooks tok1.point = none := by
      simp [installSuccessState,
        hooks_update_ne s2 req2.point tok1.point _ hne', hs2none]
    exact uninstallExec_none _ tok1 uokU hv1 hhook3

/-! ## 4. 事件投递：token / capability / synchronous 门禁 -/

/-- 成功的 `EmitEvent` 必然携带良构事件、当前 active token、已安装 capability 且
`synchronous=true`；状态恒等。 -/
theorem emitExec_ok_implies {s : State} {ev : Event} {reply : Nat → Reply}
    {v : Verdict} {res : State} (h : emitExec s ev reply = (.ok v, res)) :
    ev.wf = true ∧ res = s ∧
      ∃ r c, findActive s ev.token = some r ∧ findCap r ev.kind ev.mode = some c ∧
        c.sync = true := by
  by_cases hwf : ev.wf = true
  · by_cases hfa : findActive s ev.token = none
    · have hh := emitExec_stale s ev reply hwf hfa
      rw [hh] at h
      simp at h
    · have hfa' : ∃ r, findActive s ev.token = some r := by
        cases h' : findActive s ev.token <;> simp_all
      obtain ⟨r, hfa⟩ := hfa'
      by_cases hfc : findCap r ev.kind ev.mode = none
      · have hh := emitExec_no_cap s ev reply hwf hfa hfc
        rw [hh] at h
        simp at h
      · have hfc' : ∃ c, findCap r ev.kind ev.mode = some c := by
          cases h' : findCap r ev.kind ev.mode <;> simp_all
        obtain ⟨c, hfc⟩ := hfc'
        by_cases hsync : c.sync = true
        · refine ⟨hwf, ?_, r, c, hfa, hfc, hsync⟩
          have h2 : (emitExec s ev reply).2 = res := congrArg Prod.snd h
          rw [emitExec_state] at h2
          exact h2.symm
        · have hsyncf : c.sync = false := by cases h' : c.sync <;> simp_all
          have hh := emitExec_async s ev reply hwf hfa hfc hsyncf
          rw [hh] at h
          simp at h
  · have hwff : ev.wf = false := by cases h' : ev.wf <;> simp_all
    have hh := emitExec_not_wf s ev reply hwff
    rw [hh] at h
    simp at h

/-- 成功 `EmitEvent` ⇒ token 是当前 active 安装（handler 不会被旧/伪造 token 调用）。 -/
theorem emitExec_ok_active {s : State} {ev : Event} {reply : Nat → Reply}
    {v : Verdict} {res : State} (h : emitExec s ev reply = (.ok v, res)) :
    IsActive s ev.token := by
  obtain ⟨_, _, r, _, hfa, _⟩ := emitExec_ok_implies h
  exact findActive_isActive.mp ⟨r, hfa⟩

theorem emit_intercept_fold {s : State} {ev : Event} {reply : Nat → Reply}
    {r : Record} {c : Cap} (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .intercept) :
    emitExec s ev reply = (foldIntercept (matched r ev reply), s) :=
  emitExec_ok_intercept s ev reply hwf hfa hfc hsync hm

/-- Intercept 优先定理：`Supercede` 短路胜出（无论其后 reply 是什么）。 -/
theorem emit_intercept_supercede_wins {s : State} {ev : Event} {reply : Nat → Reply}
    {r : Record} {c : Cap} (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .intercept) {vS : Verdict} {pre post : List (Nat × Reply)} {h0 : Nat}
    (hpre : ∀ x ∈ pre, ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede)
    (hvS : vS.decision = .supercede)
    (hmatch : matched r ev reply = pre ++ (h0, Reply.verdict vS) :: post) :
    emitExec s ev reply = (.ok ⟨.supercede, vS.result⟩, s) := by
  rw [emit_intercept_fold hwf hfa hfc hsync hm, hmatch, foldIntercept_supercede hpre hvS]

/-- Intercept 优先定理：不含 `Supercede` 且无错误时，最后一个 `Override` 胜出
（`Ignore` 不会覆盖已有 `Override`，后面的 `Override` 覆盖前面的）。 -/
theorem emit_intercept_override_only {s : State} {ev : Event} {reply : Nat → Reply}
    {r : Record} {c : Cap} (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .intercept)
    (hpre : ∀ x ∈ matched r ev reply, ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede) :
    emitExec s ev reply = (.ok (lastOverride ⟨.ignore, 0⟩ (matched r ev reply)), s) := by
  rw [emit_intercept_fold hwf hfa hfc hsync hm, foldIntercept_override_only hpre]

/-- 全为 `Ignore` 的 Intercept 链折叠为 `Ignore / 0`（回退原行为）。 -/
theorem emit_intercept_ignore_only {s : State} {ev : Event} {reply : Nat → Reply}
    {r : Record} {c : Cap} (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .intercept)
    (hpre : ∀ x ∈ matched r ev reply, ∃ w, x.2 = .verdict w ∧ w.decision = .ignore) :
    emitExec s ev reply = (.ok ⟨.ignore, 0⟩, s) := by
  rw [emit_intercept_fold hwf hfa hfc hsync hm, foldIntercept_ignore hpre]

/-- 首个 `Supercede` 之前的 handler 抛异常/非法 decision ⇒ `Internal`（已折叠的
`Override` 被丢弃，fail-closed）。 -/
theorem emit_intercept_error_before_supercede {s : State} {ev : Event} {reply : Nat → Reply}
    {r : Record} {c : Cap} (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .intercept) {pre post : List (Nat × Reply)} {h0 : Nat} {rp : Reply}
    (hpre : ∀ x ∈ pre, ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede)
    (hrp : rp = .threw ∨ rp = .invalid)
    (hmatch : matched r ev reply = pre ++ (h0, rp) :: post) :
    emitExec s ev reply = (.err .internal, s) := by
  rw [emit_intercept_fold hwf hfa hfc hsync hm, hmatch,
    foldIntercept_error_before_supercede hpre hrp]

/-- 具体反例型安全定理：handler 先返回 `Override 7`，随后另一 handler 抛异常 ⇒
`Emit` 返回 `Internal`（不能返回成功 verdict）。 -/
theorem emit_intercept_throw_after_override_internal {s : State} {ev : Event}
    {reply : Nat → Reply} {r : Record} {c : Cap}
    (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .intercept) {h1 h2 : Nat}
    (hmatch : matched r ev reply =
      [(h1, Reply.verdict ⟨.override, 7⟩), (h2, Reply.threw)]) :
    emitExec s ev reply = (.err .internal, s) := by
  have hpre : ∀ x ∈ [(h1, Reply.verdict ⟨.override, 7⟩)],
      ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede := by
    intro x hx
    simp only [List.mem_singleton] at hx
    subst hx
    exact ⟨⟨.override, 7⟩, rfl, by decide⟩
  have h := emit_intercept_error_before_supercede hwf hfa hfc hsync hm
    (pre := [(h1, Reply.verdict ⟨.override, 7⟩)]) (post := []) (h0 := h2)
    (rp := Reply.threw) hpre (Or.inl rfl) hmatch
  exact h

/-- Observe 成功结果恒为 `Ignore / 0`（无视 handler 返回的任何 verdict）。 -/
theorem emit_observe_ok_is_ignore {s : State} {ev : Event} {reply : Nat → Reply}
    {v : Verdict} {res : State} (hm : ev.mode = .observe)
    (h : emitExec s ev reply = (.ok v, res)) : v = ⟨.ignore, 0⟩ := by
  obtain ⟨hwf, hres, r, c, hfa, hfc, hsync⟩ := emitExec_ok_implies h
  have h1 : emitExec s ev reply = (foldObserve (matched r ev reply), s) :=
    emitExec_ok_observe s ev reply hwf hfa hfc hsync hm
  have hv : foldObserve (matched r ev reply) = .ok v := by
    rw [h1] at h
    exact congrArg Prod.fst h
  unfold foldObserve at hv
  by_cases hfault : observeFaulted (matched r ev reply) = true
  · simp [hfault] at hv
  · simp [hfault] at hv
    exact hv.symm

theorem emit_observe_ok_ignore {s : State} {ev : Event} {reply : Nat → Reply}
    {r : Record} {c : Cap} (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .observe) (hno : observeFaulted (matched r ev reply) = false) :
    emitExec s ev reply = (.ok ⟨.ignore, 0⟩, s) := by
  rw [emitExec_ok_observe s ev reply hwf hfa hfc hsync hm, foldObserve_ok _ hno]

theorem emit_observe_fault_internal {s : State} {ev : Event} {reply : Nat → Reply}
    {r : Record} {c : Cap} (hwf : ev.wf = true) (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hsync : c.sync = true)
    (hm : ev.mode = .observe) (hbad : observeFaulted (matched r ev reply) = true) :
    emitExec s ev reply = (.err .internal, s) := by
  rw [emitExec_ok_observe s ev reply hwf hfa hfc hsync hm]
  unfold foldObserve
  simp [hbad]

/-! ### Provider 侧 verdict 应用模型与 fail-closed -/

/-- Provider 把 runtime 的 `Emit` 结果应用到原调用上的抽象语义（例如 typed hook provider）：
`original` 调用原函数并返回原结果；`override r` 调用原函数但替换返回值；`supercede r`
跳过原函数直接返回 `r`。 -/
inductive Applied where
  | original
  | override (r : Nat)
  | supercede (r : Nat)
  deriving DecidableEq, Repr

/-- Provider 的 fail-closed 应用：任何 `Error`（以及 Observe/无 Override 的成功结果）都
回退 `original`；只有成功的 `Override`/`Supercede` verdict 改变调用语义。 -/
def applyVerdict : Res Verdict → Applied
  | .err _ => .original
  | .ok v =>
      match v.decision with
      | .ignore => .original
      | .override => .override v.result
      | .supercede => .supercede v.result

/-- 是否调用原函数：只有 `supercede` 跳过原函数。 -/
def Applied.callsOriginal : Applied → Bool
  | .supercede _ => false
  | _ => true

/-- 返回给调用方的标量：`original` 用原函数结果，`override`/`supercede` 用 verdict.result。 -/
def Applied.returnsOriginal (orig : Nat) : Applied → Nat
  | .original => orig
  | .override r => r
  | .supercede r => r

theorem applyVerdict_err (e : Err) : applyVerdict (.err e) = .original := rfl

theorem applyVerdict_err_fail_closed (e : Err) (orig : Nat) :
    (applyVerdict (.err e)).callsOriginal = true ∧
      (applyVerdict (.err e)).returnsOriginal orig = orig := ⟨rfl, rfl⟩

theorem applyVerdict_ignore (v : Verdict) (h : v.decision = .ignore) :
    applyVerdict (.ok v) = .original := by
  simp [applyVerdict, h]

theorem applyVerdict_override (v : Verdict) (h : v.decision = .override) :
    applyVerdict (.ok v) = .override v.result := by
  simp [applyVerdict, h]

theorem applyVerdict_supercede (v : Verdict) (h : v.decision = .supercede) :
    applyVerdict (.ok v) = .supercede v.result := by
  simp [applyVerdict, h]

/-- 只有成功的 `Supercede` 才跳过原函数；任何失败（Error）都不会吞掉原方法/提交。 -/
theorem applyVerdict_skips_original_iff (r : Res Verdict) :
    (applyVerdict r).callsOriginal = false ↔
      ∃ v, r = .ok v ∧ v.decision = .supercede := by
  cases r with
  | err e => simp [applyVerdict, Applied.callsOriginal]
  | ok v =>
      cases h : v.decision <;> simp [applyVerdict, Applied.callsOriginal, h]

/-- 任何 `Emit` 错误都由 provider fail-closed 成原行为（调用原函数并返回原结果），且
runtime 状态恒等。 -/
theorem emit_error_fail_closed {s : State} {ev : Event} {reply : Nat → Reply}
    {e : Err} {res : State} (h : emitExec s ev reply = (.err e, res)) (orig : Nat) :
    res = s ∧ applyVerdict (.err e) = .original ∧
      (applyVerdict (.err e)).callsOriginal = true ∧
      (applyVerdict (.err e)).returnsOriginal orig = orig := by
  have h2 : (emitExec s ev reply).2 = res := congrArg Prod.snd h
  rw [emitExec_state] at h2
  have hres : res = s := h2.symm
  exact ⟨hres, rfl, rfl, rfl⟩

/-- Observe 成功（即使 handler 返回 Override/Supercede）也不会改变原行为。 -/
theorem emit_observe_ok_fail_closed {s : State} {ev : Event} {reply : Nat → Reply}
    {v : Verdict} {res : State} (hm : ev.mode = .observe)
    (h : emitExec s ev reply = (.ok v, res)) :
    applyVerdict (.ok v) = .original := by
  have hv := emit_observe_ok_is_ignore hm h
  rw [hv]
  rfl

/-- 成功的 Intercept `Override` 仍调用原函数，只替换返回值。 -/
theorem applyVerdict_override_calls_original (v : Verdict) (h : v.decision = .override)
    (orig : Nat) :
    (applyVerdict (.ok v)).callsOriginal = true ∧
      (applyVerdict (.ok v)).returnsOriginal orig = v.result := by
  rw [applyVerdict_override v h]
  exact ⟨rfl, rfl⟩

/-- 成功的 Intercept `Supercede` 是唯一跳过原函数并返回 `result` 的路径。 -/
theorem applyVerdict_supercede_skips (v : Verdict) (h : v.decision = .supercede)
    (orig : Nat) :
    (applyVerdict (.ok v)).callsOriginal = false ∧
      (applyVerdict (.ok v)).returnsOriginal orig = v.result := by
  rw [applyVerdict_supercede v h]
  exact ⟨rfl, rfl⟩

/-! ## 5. `PostEvent` 有界 FIFO 与安全点丢弃 -/

theorem postExec_ok_spec {s : State} {ev : Event} {res : State}
    (h : postExec s ev = (.ok (), res)) :
    ev.wf = true ∧ res = postState s ev ∧ s.queue.length < s.capacity ∧
      ev.mode = .observe ∧ ∃ r c, findActive s ev.token = some r ∧
        findCap r ev.kind ev.mode = some c := by
  by_cases hwf : ev.wf = true
  · by_cases hfa : findActive s ev.token = none
    · have hh := postExec_stale s ev hwf hfa
      rw [hh] at h
      simp at h
    · have hfa' : ∃ r, findActive s ev.token = some r := by
        cases h' : findActive s ev.token <;> simp_all
      obtain ⟨r, hfa⟩ := hfa'
      by_cases hfc : findCap r ev.kind ev.mode = none
      · have hh := postExec_no_cap s ev hwf hfa hfc
        rw [hh] at h
        simp at h
      · have hfc' : ∃ c, findCap r ev.kind ev.mode = some c := by
          cases h' : findCap r ev.kind ev.mode <;> simp_all
        obtain ⟨c, hfc⟩ := hfc'
        by_cases hm : ev.mode = .intercept
        · have hh := postExec_intercept s ev hwf hfa hfc hm
          rw [hh] at h
          simp at h
        · have hmo : ev.mode = .observe := by cases h' : ev.mode <;> simp_all
          by_cases hfull : s.queue.length ≥ s.capacity
          · have hh := postExec_full s ev hwf hfa hfc hmo hfull
            rw [hh] at h
            simp at h
          · have hlt : s.queue.length < s.capacity := by omega
            have hh := postExec_ok s ev hwf hfa hfc hmo hfull
            rw [hh] at h
            have hres : res = postState s ev := (congrArg Prod.snd h).symm
            exact ⟨hwf, hres, hlt, hmo, r, c, hfa, hfc⟩
  · have hwff : ev.wf = false := by cases h' : ev.wf <;> simp_all
    have hh := postExec_not_wf s ev hwff
    rw [hh] at h
    simp at h

/-- 成功 `Post` 的事件必为 Observe、token 当前 active、capability 已安装，且入队前队列未满。 -/
theorem postExec_ok_active {s : State} {ev : Event} {res : State}
    (h : postExec s ev = (.ok (), res)) :
    IsActive s ev.token ∧ ev.mode = .observe := by
  obtain ⟨_, _, _, hmo, r, _, hfa, _⟩ := postExec_ok_spec h
  exact ⟨findActive_isActive.mp ⟨r, hfa⟩, hmo⟩

/-- 队列已满（含 capacity = 0）：`Post` 返回 `Conflict`，状态恒等，不驱逐任何已有事件。 -/
theorem post_full_conflict_no_evict {s : State} {ev : Event} (hwf : ev.wf = true)
    {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hm : ev.mode = .observe)
    (hfull : s.queue.length ≥ s.capacity) :
    postExec s ev = (.err .conflict, s) ∧ s.queue = s.queue :=
  ⟨postExec_full s ev hwf hfa hfc hm hfull, rfl⟩

theorem post_zero_capacity_conflict {s : State} {ev : Event} (hz : s.capacity = 0)
    (hwf : ev.wf = true) {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hm : ev.mode = .observe) :
    postExec s ev = (.err .conflict, s) := by
  apply postExec_full s ev hwf hfa hfc hm
  simp [hz]

/-- `Intercept` 事件不能进入延迟队列（`Permission`，状态恒等）。 -/
theorem post_intercept_rejected_state {s : State} {ev : Event} (hwf : ev.wf = true)
    {r : Record} {c : Cap} (hfa : findActive s ev.token = some r)
    (hfc : findCap r ev.kind ev.mode = some c) (hm : ev.mode = .intercept) :
    postExec s ev = (.err .permission, s) :=
  postExec_intercept s ev hwf hfa hfc hm

/-! ### `DrainSafePoint`：有界出队与过期事件零调用 -/

/-- 排空从不减少 `processed`。 -/
theorem drainStep_processed_ge (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    ∀ (q : List Event) (rep : Report),
      rep.processed ≤ (drainStep s maxEvents reply q rep).1.processed := by
  intro q
  induction q with
  | nil => intro rep; simp [drainStep]
  | cons ev rest ih =>
      intro rep
      simp only [drainStep]
      by_cases hp : rep.processed < maxEvents
      · simp only [hp, ite_true]
        cases hwf : ev.wf with
        | false =>
            simp only [hwf, Bool.false_eq_true, ite_false]
            exact Nat.le_trans (by simp) (ih _)
        | true =>
            simp only [hwf, ite_true]
            cases hfa : findActive s ev.token with
            | none =>
                simp only [hfa]
                exact Nat.le_trans (by simp) (ih _)
            | some r =>
                simp only [hfa]
                cases hfc : findCap r ev.kind ev.mode with
                | none =>
                    simp only [hfc]
                    exact Nat.le_trans (by simp) (ih _)
                | some c =>
                    simp only [hfc]
                    by_cases hm : ev.mode = .intercept
                    · simp only [hm, ite_true]
                      exact Nat.le_trans (by simp) (ih _)
                    · simp only [hm, ite_false]
                      exact Nat.le_trans (by simp) (ih _)
      · simp only [hp, ite_false]
        exact Nat.le_refl _

/-- 队首是“格式正确但 token 已失效”的事件：本步只增加 `processed/droppedStale` 并转去
处理剩余队列，不进入任何 dispatch 分支（因此不会调用 handler）。 -/
theorem drain_head_stale {s : State} {maxEvents : Nat} {reply : Nat → Reply}
    {ev : Event} {rest : List Event} {rep : Report}
    (hwf : ev.wf = true) (hfa : findActive s ev.token = none)
    (hp : rep.processed < maxEvents) :
    drainStep s maxEvents reply (ev :: rest) rep =
      drainStep s maxEvents reply rest
        { rep with processed := rep.processed + 1, droppedStale := rep.droppedStale + 1 } := by
  simp only [drainStep, hp, ite_true, hwf, hfa]

/-- 若队列中所有事件都已过期（格式正确、token 非当前 active），则整个安全点排空：
不 dispatch、不增加 `handlerCalls/handlerFailures`、不产生 `droppedInvalid`，且每条已处理
事件都恰好计入 `droppedStale`。 -/
theorem drainStep_all_stale (s : State) (maxEvents : Nat) (reply : Nat → Reply) :
    ∀ (q : List Event) (rep : Report),
      (∀ ev ∈ q, ev.wf = true ∧ findActive s ev.token = none) →
      (drainStep s maxEvents reply q rep).1.dispatched = rep.dispatched ∧
      (drainStep s maxEvents reply q rep).1.handlerCalls = rep.handlerCalls ∧
      (drainStep s maxEvents reply q rep).1.handlerFailures = rep.handlerFailures ∧
      (drainStep s maxEvents reply q rep).1.droppedInvalid = rep.droppedInvalid ∧
      (drainStep s maxEvents reply q rep).1.droppedStale =
        rep.droppedStale +
          ((drainStep s maxEvents reply q rep).1.processed - rep.processed) := by
  intro q
  induction q with
  | nil =>
      intro rep hq
      simp [drainStep]
  | cons ev rest ih =>
      intro rep hq
      have hhead := hq ev (by simp)
      have hrest : ∀ e ∈ rest, e.wf = true ∧ findActive s e.token = none :=
        fun e he => hq e (by simp [he])
      simp only [drainStep]
      by_cases hp : rep.processed < maxEvents
      · simp only [hp, ite_true, hhead.1, hhead.2]
        obtain ⟨h1, h2, h3, h4, h5⟩ := ih _ hrest
        have hge := drainStep_processed_ge s maxEvents reply rest
          { rep with processed := rep.processed + 1, droppedStale := rep.droppedStale + 1 }
        refine ⟨?_, ?_, ?_, ?_, ?_⟩
        · simpa using h1
        · simpa using h2
        · simpa using h3
        · simpa using h4
        · rw [h5]
          dsimp only at hge ⊢
          omega
      · simp only [hp, ite_false]
        simp

theorem drain_all_stale_report {s : State} {maxEvents : Nat} {reply : Nat → Reply}
    (hstale : ∀ e ∈ s.queue, e.wf = true ∧ findActive s e.token = none) :
    (drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩).1.dispatched = 0 ∧
    (drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩).1.handlerCalls = 0 ∧
    (drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩).1.handlerFailures = 0 ∧
    (drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩).1.droppedInvalid = 0 ∧
    (drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩).1.droppedStale =
      (drainStep s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩).1.processed := by
  have h := drainStep_all_stale s maxEvents reply s.queue ⟨0, 0, 0, 0, 0, 0⟩ hstale
  obtain ⟨h1, h2, h3, h4, h5⟩ := h
  refine ⟨by simpa using h1, by simpa using h2, by simpa using h3, by simpa using h4, ?_⟩
  rw [h5]
  simp

end Ingress
