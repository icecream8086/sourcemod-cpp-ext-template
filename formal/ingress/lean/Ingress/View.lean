import Ingress.Core

/-!
# Provider capability 视图与唯一主 Provider 规则

把 C++ `IngressRuntime::Impl::ComputeCapabilityView` 与 `Install` 的能力解析抽象成
纯函数并证明其关键性质：

* `Provider.ok = true` 恰是 `verified && available`、能力列表良构、同一 `(kind, mode)`
  的 `synchronous` 位唯一；
* 一条 `(p, c) ∈ claims env k m` 表示可信 provider `p` 以 `c` 声明了 `(k, m)`；
* `resolve` 对每个 `(k, m)` 至多返回一个 `unique p c`；两个不同可信 provider 同时声明
  同一 `(k, m)` 时必为 `conflict`；
* `supports env c` 恰表示 `c` 被唯一 provider 以完全相同的 `(kind, mode, sync)` 提供；
* `Status().verified` / `available` 的 fail-closed 边界（空 provider 表、冲突、不可用）。
-/

namespace Ingress

/-! ## Provider 可信性展开 -/

theorem provider_ok_iff (pr : Provider) :
    pr.ok = true ↔ pr.verified = true ∧ pr.available = true ∧ pr.capsWF = true := by
  simp [Provider.ok, Provider.usable, Bool.and_eq_true, and_assoc]

theorem provider_ok_usable {pr : Provider} (h : pr.ok = true) :
    pr.verified = true ∧ pr.available = true := by
  have h1 := (provider_ok_iff pr).mp h
  exact ⟨h1.1, h1.2.1⟩

theorem provider_ok_caps_wf {pr : Provider} (h : pr.ok = true) :
    ∀ c ∈ pr.caps, c.wf = true := by
  have h1 := ((provider_ok_iff pr).mp h).2.2
  unfold Provider.capsWF at h1
  exact List.all_eq_true.mp (bool_and_mp h1).1

theorem provider_ok_sync_eq {pr : Provider} (h : pr.ok = true)
    {c c' : Cap} (hc : c ∈ pr.caps) (hc' : c' ∈ pr.caps)
    (hk : c.kind = c'.kind) (hm : c.mode = c'.mode) : c.sync = c'.sync := by
  have h1 := ((provider_ok_iff pr).mp h).2.2
  unfold Provider.capsWF at h1
  have hinner := List.all_eq_true.mp (bool_and_mp h1).2
  have h2 := (List.all_eq_true.mp (hinner c hc)) c' hc'
  have hpre : ((c.kind == c'.kind) && (c.mode == c'.mode)) = true := by simp [hk, hm]
  simp [hpre] at h2
  exact h2

/-! ## claims 的成员关系 -/

theorem mem_claimsFor_iff (pr : Provider) (p k : Nat) (m : Mode) (x : Nat × Cap) :
    x ∈ claimsFor pr p k m ↔
      x.1 = p ∧ pr.ok = true ∧
        pr.caps.find? (fun c => c.kind == k && c.mode == m) = some x.2 := by
  unfold claimsFor
  by_cases hok : pr.ok = true
  · rw [if_pos hok]
    cases hf : pr.caps.find? (fun c => c.kind == k && c.mode == m) with
    | none => simp [hf]
    | some c =>
        cases x with
        | mk a b =>
            simp only [List.mem_singleton, Prod.mk.injEq, Option.some.injEq, hok,
              true_and, and_true]
            constructor
            · rintro ⟨h1, h2⟩; exact ⟨h1, h2.symm⟩
            · rintro ⟨h1, h2⟩; exact ⟨h1, h2.symm⟩
  · rw [if_neg hok]
    simp [hok]

theorem mem_claims_iff (env : List Provider) (k : Nat) (m : Mode) (x : Nat × Cap) :
    x ∈ claims env k m ↔
      x.1 < env.length ∧ ∃ pr, env[x.1]? = some pr ∧ pr.ok = true ∧
        pr.caps.find? (fun c => c.kind == k && c.mode == m) = some x.2 := by
  unfold claims
  rw [List.mem_flatMap]
  constructor
  · rintro ⟨q, hq, hx⟩
    rw [List.mem_range] at hq
    cases hg : env[q]? with
    | none => simp [hg] at hx
    | some pr =>
        have hx' := (mem_claimsFor_iff pr q k m x).mp (by simpa [hg] using hx)
        obtain ⟨h1, h2, h3⟩ := hx'
        subst h1
        exact ⟨hq, pr, hg, h2, h3⟩
  · rintro ⟨hlt, pr, hg, hok, hf⟩
    refine ⟨x.1, List.mem_range.mpr hlt, ?_⟩
    rw [hg]
    exact (mem_claimsFor_iff pr x.1 k m x).mpr ⟨rfl, hok, hf⟩

theorem mem_of_getElem?_some {α : Type*} {l : List α} {i : Nat} {a : α}
    (h : l[i]? = some a) : a ∈ l := by
  obtain ⟨hi, hget⟩ := List.getElem?_eq_some_iff.mp h
  rw [← hget]
  exact List.getElem_mem hi

theorem claims_provider {env : List Provider} {k : Nat} {m : Mode} {x : Nat × Cap}
    (h : x ∈ claims env k m) :
    ∃ pr, env[x.1]? = some pr ∧ pr.ok = true ∧
      pr.caps.find? (fun c => c.kind == k && c.mode == m) = some x.2 :=
  ((mem_claims_iff env k m x).mp h).2

theorem claims_cap_mem {env : List Provider} {k : Nat} {m : Mode} {x : Nat × Cap}
    (h : x ∈ claims env k m) :
    ∃ pr, env[x.1]? = some pr ∧ x.2 ∈ pr.caps ∧ x.2.kind = k ∧ x.2.mode = m := by
  obtain ⟨pr, hg, hok, hf⟩ := claims_provider h
  have hs := List.find?_some hf
  simp only [Bool.and_eq_true, beq_iff_eq] at hs
  exact ⟨pr, hg, List.mem_of_find?_eq_some hf, hs.1, hs.2⟩

/-! ## claims 的 provider 下标互异 -/

theorem nodup_of_length_le_one {α : Type*} {l : List α} (h : l.length ≤ 1) : l.Nodup := by
  cases l with
  | nil => simp
  | cons a t =>
      cases t with
      | nil => simp
      | cons b u => simp at h

theorem nodup_range : ∀ n : Nat, (List.range n).Nodup
  | 0 => by simp
  | n + 1 => by
      rw [List.range_succ, List.nodup_append]
      refine ⟨nodup_range n, by simp, ?_⟩
      intro a ha b hb
      rw [List.mem_singleton] at hb
      subst hb
      rw [List.mem_range] at ha
      omega

theorem flatMap_pid_nodup_aux (l : List Nat) (hl : l.Nodup) (f : Nat → List (Nat × Cap))
    (hpid : ∀ p x, x ∈ f p → x.1 = p) (hlen : ∀ p, (f p).length ≤ 1) :
    ((l.flatMap f).map Prod.fst).Nodup := by
  induction l with
  | nil => simp
  | cons a t ih =>
      rw [List.nodup_cons] at hl
      rw [List.flatMap_cons, List.map_append, List.nodup_append]
      refine ⟨?_, ih hl.2, ?_⟩
      · exact nodup_of_length_le_one (by rw [List.length_map]; exact hlen a)
      · intro x hx y hy
        rw [List.mem_map] at hx
        obtain ⟨x', hx', rfl⟩ := hx
        rw [hpid a x' hx']
        rw [List.mem_map] at hy
        obtain ⟨y', hy', rfl⟩ := hy
        rw [List.mem_flatMap] at hy'
        obtain ⟨p, hp, hyp⟩ := hy'
        rw [hpid p y' hyp]
        intro hpa
        subst hpa
        exact hl.1 hp

theorem length_le_one_claimsFor (pr : Provider) (p k : Nat) (m : Mode) :
    (claimsFor pr p k m).length ≤ 1 := by
  unfold claimsFor
  by_cases hok : pr.ok = true
  · rw [if_pos hok]
    cases hf : pr.caps.find? (fun c => c.kind == k && c.mode == m) with
    | none => exact Nat.zero_le 1
    | some c =>
        show [(p, c)].length ≤ 1
        simp only [List.length_cons, List.length_nil]
        omega
  · rw [if_neg hok]
    exact Nat.zero_le 1

theorem claims_pid_nodup (env : List Provider) (k : Nat) (m : Mode) :
    ((claims env k m).map Prod.fst).Nodup := by
  unfold claims
  apply flatMap_pid_nodup_aux (List.range env.length) (nodup_range _)
  · intro p x hx
    cases hg : env[p]? with
    | none => simp [hg] at hx
    | some pr =>
        have hx' := (mem_claimsFor_iff pr p k m x).mp (by simpa [hg] using hx)
        exact hx'.1
  · intro p
    cases hg : env[p]? with
    | none => exact Nat.zero_le 1
    | some pr => exact length_le_one_claimsFor pr p k m

theorem claims_pid_ne_of_ne {env : List Provider} {k : Nat} {m : Mode}
    {x y : Nat × Cap} (hx : x ∈ claims env k m) (hy : y ∈ claims env k m) (hne : x ≠ y) :
    x.1 ≠ y.1 := by
  intro hpid
  obtain ⟨pr, hg, hok, hf⟩ := claims_provider hx
  obtain ⟨_, pr2, hg2, hok2, hf2⟩ := (mem_claims_iff env k m y).mp hy
  rw [← hpid] at hg2
  rw [hg] at hg2
  injection hg2 with hpr
  subst hpr
  rw [hf] at hf2
  injection hf2 with hc
  exact hne (Prod.ext_iff.mpr ⟨hpid, hc⟩)

/-! ## resolve 的精确刻画 -/

theorem resolve_eq_unsupported_iff (env : List Provider) (k : Nat) (m : Mode) :
    resolve env k m = .unsupported ↔ claims env k m = [] := by
  unfold resolve
  split
  · rename_i hc; simp [hc]
  · rename_i x hc; simp [hc]
  · rename_i x y xs hc; simp [hc]

theorem resolve_eq_unique_iff (env : List Provider) (k : Nat) (m : Mode) (p : Nat) (c : Cap) :
    resolve env k m = .unique p c ↔ claims env k m = [(p, c)] := by
  unfold resolve
  split
  · rename_i hc; simp [hc]
  · rename_i x hc; simp [hc, Prod.ext_iff]
  · rename_i x y xs hc; simp [hc]

theorem resolve_eq_conflict_iff (env : List Provider) (k : Nat) (m : Mode) :
    resolve env k m = .conflict ↔
      ∃ x ∈ claims env k m, ∃ y ∈ claims env k m, x.1 ≠ y.1 := by
  unfold resolve
  split
  · rename_i hc; simp [hc]
  · rename_i x hc; simp [hc]
  · rename_i x y xs hc
    simp only [true_iff]
    have hc' : claims env k m = x :: y :: xs := hc
    have hnd := claims_pid_nodup env k m
    rw [hc'] at hnd
    rw [List.map_cons, List.nodup_cons] at hnd
    have hxy : x.1 ≠ y.1 := by
      intro heq
      exact hnd.1 (List.mem_map.mpr ⟨y, by simp, heq.symm⟩)
    exact ⟨x, by simp [hc'], y, by simp [hc'], hxy⟩

theorem resolve_conflict_of_two_providers {env : List Provider} {k : Nat} {m : Mode}
    {p q : Nat} {c c' : Cap} (hpq : p ≠ q)
    (hp : (p, c) ∈ claims env k m) (hq : (q, c') ∈ claims env k m) :
    resolve env k m = .conflict := by
  unfold resolve
  split
  · rename_i hc
    simp [hc] at hp
  · rename_i x hc
    simp [hc] at hp hq
    have : p = q := by
      have h1 : (p, c) = (q, c') := hp.trans hq.symm
      exact congrArg Prod.fst h1
    exact absurd this hpq
  · rename_i x y ys hc
    rfl

theorem resolve_unique_mem {env : List Provider} {k : Nat} {m : Mode} {p : Nat} {c : Cap}
    (h : resolve env k m = .unique p c) : (p, c) ∈ claims env k m := by
  have hh := (resolve_eq_unique_iff env k m p c).mp h
  rw [hh]
  simp

theorem resolve_unique_provider {env : List Provider} {k : Nat} {m : Mode} {p : Nat} {c : Cap}
    (h : resolve env k m = .unique p c) :
    ∃ pr, env[p]? = some pr ∧ pr.ok = true ∧ c ∈ pr.caps ∧ c.kind = k ∧ c.mode = m := by
  have hm := resolve_unique_mem h
  obtain ⟨pr, hg, hok, hf⟩ := claims_provider hm
  have hmem := List.mem_of_find?_eq_some hf
  have hs := List.find?_some hf
  simp only [Bool.and_eq_true, beq_iff_eq] at hs
  exact ⟨pr, hg, hok, hmem, hs.1, hs.2⟩

theorem resolve_unique_provider_unique {env : List Provider} {k : Nat} {m : Mode}
    {p : Nat} {c : Cap} (h : resolve env k m = .unique p c)
    {q : Nat} {pr : Provider} (hq : env[q]? = some pr) (hok : pr.ok = true)
    {c' : Cap} (hc' : c' ∈ pr.caps) (hk : c'.kind = k) (hm : c'.mode = m) : q = p := by
  have hclaims := (resolve_eq_unique_iff env k m p c).mp h
  have hex : ∃ c0, pr.caps.find? (fun c => c.kind == k && c.mode == m) = some c0 := by
    cases hf : pr.caps.find? (fun c => c.kind == k && c.mode == m) with
    | some c0 => exact ⟨c0, rfl⟩
    | none =>
        exfalso
        exact ((List.find?_eq_none).mp hf c' hc') (by simp [hk, hm])
  obtain ⟨c0, hc0⟩ := hex
  have hqlen : q < env.length := (List.getElem?_eq_some_iff.mp hq).1
  have hmem : (q, c0) ∈ claims env k m :=
    (mem_claims_iff env k m (q, c0)).mpr ⟨hqlen, pr, hq, hok, hc0⟩
  rw [hclaims] at hmem
  simp only [List.mem_singleton, Prod.mk.injEq] at hmem
  exact hmem.1

/-! ## supports 与唯一 Provider -/

theorem supports_iff (env : List Provider) (c : Cap) :
    supports env c = true ↔ ∃ p, resolve env c.kind c.mode = .unique p c := by
  unfold supports
  split
  · rename_i pid offer h
    simp only [decide_eq_true_eq]
    constructor
    · intro hc; exact ⟨pid, by rw [h, hc]⟩
    · rintro ⟨q, hq⟩
      rw [h] at hq
      cases hq
      rfl
  all_goals
    rename_i hneq
    simp only [Bool.false_eq_true, false_iff, not_exists]
    intro p hp
    exact hneq p c hp

theorem supports_of_unique {env : List Provider} {p : Nat} {offer c : Cap}
    (h : resolve env c.kind c.mode = .unique p offer) (hc : offer = c) :
    supports env c = true := by
  unfold supports
  rw [h]
  simp [hc]

theorem supports_wf {env : List Provider} {c : Cap} (h : supports env c = true) :
    c.wf = true := by
  obtain ⟨p, hp⟩ := (supports_iff env c).mp h
  obtain ⟨pr, _, hok, hc, _, _⟩ := resolve_unique_provider hp
  exact provider_ok_caps_wf hok c hc

theorem unique_support_provider {env : List Provider} {c : Cap} {p : Nat}
    (h : supports env c = true) (hp : resolve env c.kind c.mode = .unique p c) :
    ∀ q pr, env[q]? = some pr → pr.ok = true →
      (∃ c' ∈ pr.caps, c'.kind = c.kind ∧ c'.mode = c.mode) → q = p := by
  intro q pr hq hok hc'
  obtain ⟨c', hc', hk, hm⟩ := hc'
  exact resolve_unique_provider_unique hp hq hok hc' hk hm

theorem unsupported_no_support {env : List Provider} {k : Nat} {m : Mode}
    (h : resolve env k m = .unsupported) (c : Cap) (hk : c.kind = k) (hm : c.mode = m) :
    supports env c = false := by
  unfold supports
  rw [hk, hm, h]

theorem conflict_no_support {env : List Provider} {k : Nat} {m : Mode}
    (h : resolve env k m = .conflict) (c : Cap) (hk : c.kind = k) (hm : c.mode = m) :
    supports env c = false := by
  unfold supports
  rw [hk, hm, h]

/-! ## Status 视图（verified / available）的边界 -/

theorem verified_iff (env : List Provider) :
    verified env ↔ env ≠ [] ∧ allOK env = true ∧ noConflicts env := Iff.rfl

theorem verified_allOK {env : List Provider} (h : verified env) : allOK env = true := h.2.1

theorem verified_noConflicts {env : List Provider} (h : verified env) : noConflicts env := h.2.2

theorem not_verified_nil : ¬ verified ([] : List Provider) := by
  simp [verified]

theorem resolve_nil_env (k : Nat) (m : Mode) : resolve ([] : List Provider) k m = .unsupported := by
  simp [resolve, claims]

theorem supports_nil_env (c : Cap) : supports ([] : List Provider) c = false := by
  simp [supports, resolve_nil_env]

theorem not_available_nil : ¬ available ([] : List Provider) := by
  rintro ⟨k, m, p, c, h⟩
  rw [resolve_nil_env] at h
  cases h

theorem length_ge_two_of_conflict {env : List Provider} {k : Nat} {m : Mode}
    (h : resolve env k m = .conflict) : 2 ≤ (claims env k m).length := by
  unfold resolve at h
  cases hc : claims env k m with
  | nil => rw [hc] at h; simp at h
  | cons x xs =>
      cases xs with
      | nil => rw [hc] at h; simp at h
      | cons y ys => simp

theorem not_verified_of_conflict {env : List Provider} {k : Nat} {m : Mode}
    (h : resolve env k m = .conflict) : ¬ verified env := by
  intro hv
  have hge := length_ge_two_of_conflict h
  have hnc := hv.2.2 k m
  omega

theorem unique_not_conflict {env : List Provider} {k : Nat} {m : Mode} {p : Nat} {c : Cap}
    (h : resolve env k m = .unique p c) : resolve env k m ≠ .conflict := by
  rw [h]
  intro hh
  cases hh

theorem conflict_not_unique {env : List Provider} {k : Nat} {m : Mode} {p : Nat} {c : Cap}
    (h : resolve env k m = .conflict) : resolve env k m ≠ .unique p c := by
  rw [h]
  intro hh
  cases hh

end Ingress
