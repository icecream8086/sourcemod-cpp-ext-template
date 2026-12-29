import Ingress.Invariant

/-!
# 合法安装计划（`PlanOK`）的推论与新记录构造

把 `planCheck` 的守卫结果提升为 `PlanOK`，并证明：

* 合法计划的 capability 列表按 `(kind, mode)` 唯一（`KeyUnique`）；这是记录中
  `caps_key_unique` 的来源，也是 `findCap` 唯一性的基础；
* 请求 capability 非空 ⇒ 计划非空 ⇒ 已尝试 provider 列表非空；
* provider 下标严格递增/不重复；已尝试列表是计划的“前缀”时仍保持有序/不重复，
  且每个已尝试分组仍与唯一解析结果完全一致（隔离记录的 `groups_ok`）。
-/

namespace Ingress

theorem PlanOK.pids_nodup {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) : (plan.map Group.pid).Nodup := hp.2.2.2.2.1

theorem PlanOK.pids_sorted {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) : plan.Pairwise (fun a b => a.pid < b.pid) :=
  hp.2.2.2.2.2

theorem PlanOK.cover {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) : ∀ c ∈ req, ∃ g ∈ plan, c ∈ g.caps :=
  hp.2.2.2.1

theorem PlanOK.groups_ok {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) :
    ∀ g ∈ plan, g.caps ≠ [] ∧ ∀ c ∈ g.caps, c ∈ req ∧
      ∃ offer, resolve env c.kind c.mode = .unique g.pid offer ∧ offer = c :=
  hp.2.2.1

theorem PlanOK.caps_wf {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) : ∀ c ∈ req, c.wf = true := hp.1

theorem PlanOK.caps_nodup {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) : req.Nodup := hp.2.1

theorem PlanOK.keyUnique {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) : KeyUnique req := by
  intro c1 h1 c2 h2 hk hm
  obtain ⟨g1, hg1, hc1⟩ := hp.cover c1 h1
  obtain ⟨g2, hg2, hc2⟩ := hp.cover c2 h2
  obtain ⟨_, o1, ho1, heq1⟩ := (hp.groups_ok g1 hg1).2 c1 hc1
  obtain ⟨_, o2, ho2, heq2⟩ := (hp.groups_ok g2 hg2).2 c2 hc2
  rw [hk, hm] at ho1
  rw [ho1] at ho2
  have hoff : o1 = o2 := by
    have h2 := ho2
    simp only [Resolution.unique.injEq] at h2
    exact h2.2
  exact heq1.symm.trans (hoff.trans heq2)

theorem PlanOK.plan_nonempty {env : List Provider} {req : List Cap} {plan : List Group}
    (hp : PlanOK env req plan) (hreq : req ≠ []) : plan ≠ [] := by
  intro hpl
  obtain ⟨c, hc⟩ := List.exists_mem_of_ne_nil req hreq
  obtain ⟨g, hg, _⟩ := hp.cover c hc
  rw [hpl] at hg
  cases hg

theorem prefix_sorted_nodup {plan att rest : List Group} (h : plan = att ++ rest)
    (hnd : (plan.map Group.pid).Nodup)
    (hpw : plan.Pairwise (fun a b => a.pid < b.pid)) :
    (att.map Group.pid).Nodup ∧ att.Pairwise (fun a b => a.pid < b.pid) := by
  subst h
  rw [List.map_append, List.nodup_append] at hnd
  rw [List.pairwise_append] at hpw
  exact ⟨hnd.1, hpw.1⟩

/-- 活跃记录（由合法计划构造）：满足 `RecInv`。 -/
theorem recInv_active_of_plan {env : List Provider} {req : List Cap} {plan : List Group}
    {p : Nat} {tok : Token} {subs : List (Cap × Nat)}
    (hplan : PlanOK env req plan) (hreq : req ≠ [])
    (hh : tok.point = p) (hv : tok.valid = true)
    (hsubs : ∀ sub ∈ subs, sub.1 ∈ req) :
    RecInv env p { token := tok, caps := req, groups := plan, subs := subs, active := true } where
  token_point := hh
  token_valid := hv
  caps_wf := hplan.caps_wf
  caps_nodup := hplan.caps_nodup
  caps_key_unique := hplan.keyUnique
  caps_nonempty := hreq
  groups_nonempty := hplan.plan_nonempty hreq
  groups_sorted := ⟨hplan.pids_nodup, hplan.pids_sorted⟩
  groups_ok := hplan.groups_ok
  groups_cover_active := fun _ => hplan.cover
  inactive_subs := fun hact => by simp at hact
  subs_cap_mem := hsubs

/-- 隔离记录（由合法计划的已尝试前缀构造）：满足 `RecInv`。 -/
theorem recInv_quarantine_of_plan {env : List Provider} {req : List Cap} {plan att : List Group}
    {p : Nat} {tok : Token}
    (hplan : PlanOK env req plan) (hreq : req ≠ [])
    (hatt : ∃ rest, plan = att ++ rest) (hattne : att ≠ [])
    (hh : tok.point = p) (hv : tok.valid = true) :
    RecInv env p { token := tok, caps := req, groups := att, subs := [], active := false } where
  token_point := hh
  token_valid := hv
  caps_wf := hplan.caps_wf
  caps_nodup := hplan.caps_nodup
  caps_key_unique := hplan.keyUnique
  caps_nonempty := hreq
  groups_nonempty := hattne
  groups_sorted := by
    obtain ⟨rest, hrest⟩ := hatt
    exact prefix_sorted_nodup hrest hplan.pids_nodup hplan.pids_sorted
  groups_ok := by
    intro g hg
    change g ∈ att at hg
    obtain ⟨rest, hrest⟩ := hatt
    have hg' : g ∈ att ++ rest := List.mem_append_left rest hg
    have hgplan : g ∈ plan := hrest.symm ▸ hg'
    simpa using hplan.groups_ok g hgplan
  groups_cover_active := fun hact => by simp at hact
  inactive_subs := fun _ => rfl
  subs_cap_mem := fun sub hsub => by simp at hsub

end Ingress
