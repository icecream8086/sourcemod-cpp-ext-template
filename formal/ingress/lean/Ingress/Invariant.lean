import Ingress.ActionLemmas

/-!
# 状态不变量（`Inv`）

`Inv s` 是运行期状态的安全不变量，供 `Preservation.lean` 对全部动作做归纳，并经 CSLib
`TrInv` / `MTrInv` 提升到任意有限执行。它覆盖：

* 代次上界与“活跃/隔离记录的 token 均不大于当前代次”（保证新安装拿到的代次严格更新）；
* 每条 hook 记录（无论 Installed 还是 Quarantined）的 `RecInv`：token 与 hook point 绑定且
  合法、capability 良构/去重/按 `(kind, mode)` 唯一、非空、分组非空/严格按 provider 下标
  递增且与唯一解析结果完全一致、活跃记录的分组覆盖全部 capability、隔离记录无订阅、
  订阅只引用已安装的 capability；
* 队列长度不超过容量，且队列元素都是良构的 Observe 事件。

失败/过期/隔离路径的无效果、隔离语义、旧 token 不拆新装等定理不在此结构里，而在
`Safety.lean` / `Preservation.lean` 中以迁移级等式或不变式保持的形式给出。
-/

namespace Ingress

/-- 单条 hook 记录在静态 provider 表 `env` 下的合法性（与全局代次无关的部分）。 -/
structure RecInv (env : List Provider) (p : Nat) (r : Record) : Prop where
  token_point : r.token.point = p
  token_valid : r.token.valid = true
  caps_wf : ∀ c ∈ r.caps, c.wf = true
  caps_nodup : r.caps.Nodup
  caps_key_unique : KeyUnique r.caps
  caps_nonempty : r.caps ≠ []
  groups_nonempty : r.groups ≠ []
  groups_sorted : (r.groups.map Group.pid).Nodup ∧
    r.groups.Pairwise (fun a b => a.pid < b.pid)
  groups_ok : ∀ g ∈ r.groups, g.caps ≠ [] ∧ ∀ c ∈ g.caps, c ∈ r.caps ∧
    ∃ offer, resolve env c.kind c.mode = .unique g.pid offer ∧ offer = c
  groups_cover_active : r.active = true → ∀ c ∈ r.caps, ∃ g ∈ r.groups, c ∈ g.caps
  inactive_subs : r.active = false → r.subs = []
  subs_cap_mem : ∀ sub ∈ r.subs, sub.1 ∈ r.caps

/-- 运行期状态安全不变量。 -/
structure Inv (s : State) : Prop where
  gen_le_max : s.gen ≤ s.maxGen
  records : ∀ p r, s.hooks p = some r → RecInv s.env p r
  token_install_le_gen : ∀ p r, s.hooks p = some r → r.token.install ≤ s.gen
  queue_bound : s.queue.length ≤ s.capacity
  queue_wf : ∀ e ∈ s.queue, e.wf = true ∧ e.mode = .observe

/-! ## `RecInv` 的常用推论 -/

theorem RecInv.group_cap_support {env : List Provider} {p : Nat} {r : Record}
    (hr : RecInv env p r) {g : Group} (hg : g ∈ r.groups) {c : Cap} (hc : c ∈ g.caps) :
    ∃ offer, resolve env c.kind c.mode = .unique g.pid offer ∧ offer = c :=
  ((hr.groups_ok g hg).2 c hc).2

theorem RecInv.group_cap_mem {env : List Provider} {p : Nat} {r : Record}
    (hr : RecInv env p r) {g : Group} (hg : g ∈ r.groups) {c : Cap} (hc : c ∈ g.caps) :
    c ∈ r.caps :=
  ((hr.groups_ok g hg).2 c hc).1

theorem RecInv.group_cap_supports {env : List Provider} {p : Nat} {r : Record}
    (hr : RecInv env p r) {g : Group} (hg : g ∈ r.groups) {c : Cap} (hc : c ∈ g.caps) :
    supports env c = true := by
  obtain ⟨offer, hres, hoff⟩ := hr.group_cap_support hg hc
  exact supports_of_unique hres hoff

theorem RecInv.sub_cap_mem {env : List Provider} {p : Nat} {r : Record}
    (hr : RecInv env p r) {sub : Cap × Nat} (hsub : sub ∈ r.subs) : sub.1 ∈ r.caps :=
  hr.subs_cap_mem sub hsub

theorem RecInv.findCap_eq_of_mem {env : List Provider} {p : Nat} {r : Record}
    (hr : RecInv env p r) {c : Cap} (hc : c ∈ r.caps) :
    findCap r c.kind c.mode = some c :=
  Ingress.findCap_some_of_mem hr.caps_key_unique hc rfl rfl

/-- 把记录置为非活跃并清空订阅：保持 `RecInv`。 -/
theorem RecInv.deactivate {env : List Provider} {p : Nat} {r : Record}
    (hr : RecInv env p r) :
    RecInv env p { r with active := false, subs := [] } where
  token_point := hr.token_point
  token_valid := hr.token_valid
  caps_wf := hr.caps_wf
  caps_nodup := hr.caps_nodup
  caps_key_unique := hr.caps_key_unique
  caps_nonempty := hr.caps_nonempty
  groups_nonempty := hr.groups_nonempty
  groups_sorted := hr.groups_sorted
  groups_ok := hr.groups_ok
  groups_cover_active := fun hact => by simp at hact
  inactive_subs := fun _ => rfl
  subs_cap_mem := fun sub hsub => by simp at hsub

/-- 在活跃记录末尾追加一条订阅（capability 已在记录中）：保持 `RecInv`。 -/
theorem RecInv.addSub {env : List Provider} {p : Nat} {r : Record} {cap : Cap} {h : Nat}
    (hr : RecInv env p r) (hcap : cap ∈ r.caps) (hact : r.active = true) :
    RecInv env p { r with subs := r.subs ++ [(cap, h)] } where
  token_point := hr.token_point
  token_valid := hr.token_valid
  caps_wf := hr.caps_wf
  caps_nodup := hr.caps_nodup
  caps_key_unique := hr.caps_key_unique
  caps_nonempty := hr.caps_nonempty
  groups_nonempty := hr.groups_nonempty
  groups_sorted := hr.groups_sorted
  groups_ok := hr.groups_ok
  groups_cover_active := hr.groups_cover_active
  inactive_subs := fun hfalse => by simp [hact] at hfalse
  subs_cap_mem := by
    intro sub hsub
    rw [List.mem_append] at hsub
    rcases hsub with hsub | hsub
    · exact hr.subs_cap_mem sub hsub
    · rw [List.mem_singleton] at hsub
      subst hsub
      exact hcap

/-- 删除某 handler 的全部订阅：保持 `RecInv`。 -/
theorem RecInv.filterSubs {env : List Provider} {p : Nat} {r : Record} {h : Nat}
    (hr : RecInv env p r) :
    RecInv env p { r with subs := r.subs.filter (fun sub => !(decide (sub.2 = h))) } where
  token_point := hr.token_point
  token_valid := hr.token_valid
  caps_wf := hr.caps_wf
  caps_nodup := hr.caps_nodup
  caps_key_unique := hr.caps_key_unique
  caps_nonempty := hr.caps_nonempty
  groups_nonempty := hr.groups_nonempty
  groups_sorted := hr.groups_sorted
  groups_ok := hr.groups_ok
  groups_cover_active := hr.groups_cover_active
  inactive_subs := by
    intro hfalse
    rw [hr.inactive_subs hfalse]
    simp
  subs_cap_mem := by
    intro sub hsub
    rw [List.mem_filter] at hsub
    exact hr.subs_cap_mem sub hsub.1

/-- 初始状态满足 `Inv`。 -/
theorem init_inv (env : List Provider) (capacity maxGen : Nat) :
    Inv (State.init env capacity maxGen) := by
  refine ⟨by simp [State.init], ?_, ?_, by simp [State.init], ?_⟩
  · intro p r hh
    simp [State.init] at hh
  · intro p r hh
    simp [State.init] at hh
  · intro e he
    simp [State.init] at he

/-! ## hook 表更新的通用保持引理 -/

theorem hooks_update_some_cases {s : State} {p q : Nat} {r0 r : Record}
    (h : (Function.update s.hooks p (some r0)) q = some r) :
    (q = p ∧ r = r0) ∨ (q ≠ p ∧ s.hooks q = some r) := by
  by_cases hq : q = p
  · subst hq
    left
    refine ⟨rfl, ?_⟩
    have h' : r0 = r := by simpa [hooks_update_same] using h
    exact h'.symm
  · right
    refine ⟨hq, ?_⟩
    simpa [hooks_update_ne s p q (some r0) hq] using h

theorem hooks_update_none_cases {s : State} {p q : Nat} {r : Record}
    (h : (Function.update s.hooks p none) q = some r) :
    q ≠ p ∧ s.hooks q = some r := by
  by_cases hq : q = p
  · subst hq
    simp [hooks_update_same] at h
  · refine ⟨hq, ?_⟩
    simpa [hooks_update_ne s p q none hq] using h

/-- 在某个 hook point 写入一条满足 `RecInv` 且代次不超过当前 `gen` 的记录：保持 `Inv`。 -/
theorem inv_setHook_some {s : State} (h : Inv s) {p : Nat} {r0 : Record}
    (hrec : RecInv s.env p r0) (hinst : r0.token.install ≤ s.gen) :
    Inv { s with hooks := Function.update s.hooks p (some r0) } := by
  refine ⟨h.gen_le_max, ?_, ?_, h.queue_bound, h.queue_wf⟩
  · intro q r hq
    rcases hooks_update_some_cases hq with ⟨rfl, rfl⟩ | ⟨_, hqold⟩
    · exact hrec
    · exact h.records q r hqold
  · intro q r hq
    rcases hooks_update_some_cases hq with ⟨rfl, rfl⟩ | ⟨_, hqold⟩
    · exact hinst
    · exact h.token_install_le_gen q r hqold

/-- 删除某个 hook point 的记录：保持 `Inv`。 -/
theorem inv_clearHook {s : State} (h : Inv s) (p : Nat) :
    Inv { s with hooks := Function.update s.hooks p none } := by
  refine ⟨h.gen_le_max, ?_, ?_, h.queue_bound, h.queue_wf⟩
  · intro q r hq
    obtain ⟨_, hqold⟩ := hooks_update_none_cases hq
    exact h.records q r hqold
  · intro q r hq
    obtain ⟨_, hqold⟩ := hooks_update_none_cases hq
    exact h.token_install_le_gen q r hqold

end Ingress
