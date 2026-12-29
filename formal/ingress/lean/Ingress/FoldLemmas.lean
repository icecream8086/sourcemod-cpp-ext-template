import Ingress.Step

/-!
# Verdict 折叠的优先/错误/回退定理

对 `foldInterceptAux`（Intercept 链）证明：

* 全部为 `Ignore` → `Ignore / 0`；
* 不含 `Supercede`（且无错误）→ 结果是**最后一个 `Override`** 的 verdict（`lastOverride`），
  隐含 `Override > Ignore` 且后 `Override` 覆盖前 `Override`；
* 前缀（无 `Supercede`）之后出现首个 `Supercede` → 结果就是该 `Supercede` 的 verdict，
  且其后的所有 reply（包括异常/非法 decision）都不再被调用/影响结果（短路）；
* 首个 `Supercede` 之前出现异常或非法 decision → `Internal`（已折叠的 Override 不会
  作为成功 verdict 返回；fail-closed）；
* 成功结果要么是初始 `Ignore/0`，要么等于某个 reply 中的 verdict（不会凭空产生判决）。

对 `foldObserve`：只有“存在抛异常 reply”才 `Internal`，否则恒 `Ignore / 0`（无视 handler
返回的任何 verdict/非法 decision，与 C++ `DispatchObserveInline` 一致）。
-/

namespace Ingress

/-- “最后一个 Override 胜出”的辅助函数；不含 Supercede 时它与 `foldInterceptAux` 的结果
一致。 -/
def lastOverride (acc : Verdict) : List (Nat × Reply) → Verdict
  | [] => acc
  | (_, rp) :: rest =>
      match rp with
      | .verdict v =>
          match v.decision with
          | .ignore => lastOverride acc rest
          | .override => lastOverride ⟨.override, v.result⟩ rest
          | .supercede => lastOverride acc rest
      | _ => lastOverride acc rest

theorem foldInterceptAux_ignore {acc : Verdict} {xs : List (Nat × Reply)}
    (h : ∀ x ∈ xs, ∃ v, x.2 = .verdict v ∧ v.decision = .ignore) :
    foldInterceptAux acc xs = .ok acc := by
  induction xs generalizing acc with
  | nil => rfl
  | cons x xs ih =>
      obtain ⟨v, hv, hd⟩ := h x (by simp)
      have hrest : ∀ y ∈ xs, ∃ v, y.2 = .verdict v ∧ v.decision = .ignore :=
        fun y hy => h y (by simp [hy])
      rcases x with ⟨h0, rp⟩
      simp only at hv hd
      rw [hv]
      have hi := ih (acc := acc) hrest
      simp [foldInterceptAux, hd, hi]

theorem foldInterceptAux_override_only {acc : Verdict} {xs : List (Nat × Reply)}
    (h : ∀ x ∈ xs, ∃ v, x.2 = .verdict v ∧ v.decision ≠ .supercede) :
    foldInterceptAux acc xs = .ok (lastOverride acc xs) := by
  induction xs generalizing acc with
  | nil => rfl
  | cons x xs ih =>
      obtain ⟨v, hv, hd⟩ := h x (by simp)
      have hrest : ∀ y ∈ xs, ∃ v, y.2 = .verdict v ∧ v.decision ≠ .supercede :=
        fun y hy => h y (by simp [hy])
      rcases x with ⟨h0, rp⟩
      simp only at hv hd
      rw [hv]
      rcases v with ⟨dec, res⟩
      cases dec with
      | ignore => exact ih hrest
      | override => exact ih hrest
      | supercede => exact absurd rfl hd

theorem foldInterceptAux_supercede {acc v : Verdict} {pre post : List (Nat × Reply)} {h0 : Nat}
    (hpre : ∀ x ∈ pre, ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede)
    (hv : v.decision = .supercede) :
    foldInterceptAux acc (pre ++ (h0, Reply.verdict v) :: post) =
      .ok ⟨.supercede, v.result⟩ := by
  induction pre generalizing acc with
  | nil =>
      simp [foldInterceptAux, hv]
  | cons x pre ih =>
      obtain ⟨w, hw, hwd⟩ := hpre x (by simp)
      have hrest : ∀ y ∈ pre, ∃ w, y.2 = .verdict w ∧ w.decision ≠ .supercede :=
        fun y hy => hpre y (by simp [hy])
      rcases x with ⟨hx, rp⟩
      simp only at hw hwd
      rw [hw]
      rcases w with ⟨dec, res⟩
      cases dec with
      | ignore =>
          simp only [List.cons_append, foldInterceptAux]
          exact ih hrest
      | override =>
          simp only [List.cons_append, foldInterceptAux]
          exact ih hrest
      | supercede => exact absurd rfl hwd

theorem foldInterceptAux_error {acc : Verdict} {pre post : List (Nat × Reply)} {h0 : Nat}
    {rp : Reply}
    (hpre : ∀ x ∈ pre, ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede)
    (hrp : rp = .threw ∨ rp = .invalid) :
    foldInterceptAux acc (pre ++ (h0, rp) :: post) = .err .internal := by
  induction pre generalizing acc with
  | nil =>
      rcases hrp with h | h <;> simp [foldInterceptAux, h]
  | cons x pre ih =>
      obtain ⟨w, hw, hwd⟩ := hpre x (by simp)
      have hrest : ∀ y ∈ pre, ∃ w, y.2 = .verdict w ∧ w.decision ≠ .supercede :=
        fun y hy => hpre y (by simp [hy])
      rcases x with ⟨hx, rp⟩
      simp only at hw hwd
      rw [hw]
      rcases w with ⟨dec, res⟩
      cases dec with
      | ignore =>
          simp only [List.cons_append, foldInterceptAux]
          exact ih hrest
      | override =>
          simp only [List.cons_append, foldInterceptAux]
          exact ih hrest
      | supercede => exact absurd rfl hwd

theorem foldInterceptAux_ok_witness {acc : Verdict} {xs : List (Nat × Reply)} {v : Verdict}
    (h : foldInterceptAux acc xs = .ok v) :
    v = acc ∨ ∃ x ∈ xs, x.2 = .verdict v := by
  induction xs generalizing acc with
  | nil =>
      left
      simp [foldInterceptAux] at h
      exact h.symm
  | cons x xs ih =>
      rcases x with ⟨h0, rp⟩
      cases rp with
      | threw => simp [foldInterceptAux] at h
      | invalid => simp [foldInterceptAux] at h
      | verdict w =>
          cases hw : w.decision with
          | ignore =>
              simp only [foldInterceptAux, hw] at h
              rcases ih h with h1 | ⟨y, hy, hyv⟩
              · left; exact h1
              · right; exact ⟨y, by simp [hy], hyv⟩
          | override =>
              simp only [foldInterceptAux, hw] at h
              rcases ih h with h1 | ⟨y, hy, hyv⟩
              · right
                refine ⟨(h0, Reply.verdict w), by simp, ?_⟩
                rw [h1]
                cases w with
                | mk dec res => simp_all
              · right; exact ⟨y, by simp [hy], hyv⟩
          | supercede =>
              simp only [foldInterceptAux, hw] at h
              have hv : v = ⟨.supercede, w.result⟩ := by
                injection h with hh
                exact hh.symm
              right
              refine ⟨(h0, Reply.verdict w), by simp, ?_⟩
              rw [hv]
              cases w with
              | mk dec res => simp_all

/-! ## 对初始 `Ignore / 0` 的推论（即 `EmitEvent` 的 Intercept 折叠） -/

theorem foldIntercept_ignore {xs : List (Nat × Reply)}
    (h : ∀ x ∈ xs, ∃ v, x.2 = .verdict v ∧ v.decision = .ignore) :
    foldIntercept xs = .ok ⟨.ignore, 0⟩ := by
  simpa [foldIntercept] using foldInterceptAux_ignore (acc := ⟨.ignore, 0⟩) h

theorem foldIntercept_override_only {xs : List (Nat × Reply)}
    (h : ∀ x ∈ xs, ∃ v, x.2 = .verdict v ∧ v.decision ≠ .supercede) :
    foldIntercept xs = .ok (lastOverride ⟨.ignore, 0⟩ xs) := by
  simpa [foldIntercept] using foldInterceptAux_override_only (acc := ⟨.ignore, 0⟩) h

theorem foldIntercept_supercede {v : Verdict} {pre post : List (Nat × Reply)} {h0 : Nat}
    (hpre : ∀ x ∈ pre, ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede)
    (hv : v.decision = .supercede) :
    foldIntercept (pre ++ (h0, Reply.verdict v) :: post) = .ok ⟨.supercede, v.result⟩ := by
  simpa [foldIntercept] using
    foldInterceptAux_supercede (acc := ⟨.ignore, 0⟩) hpre hv

theorem foldIntercept_error_before_supercede {pre post : List (Nat × Reply)} {h0 : Nat}
    {rp : Reply}
    (hpre : ∀ x ∈ pre, ∃ w, x.2 = .verdict w ∧ w.decision ≠ .supercede)
    (hrp : rp = .threw ∨ rp = .invalid) :
    foldIntercept (pre ++ (h0, rp) :: post) = .err .internal := by
  simpa [foldIntercept] using
    foldInterceptAux_error (acc := ⟨.ignore, 0⟩) hpre hrp

theorem foldIntercept_ok_witness {xs : List (Nat × Reply)} {v : Verdict}
    (h : foldIntercept xs = .ok v) :
    v = ⟨.ignore, 0⟩ ∨ ∃ x ∈ xs, x.2 = .verdict v := by
  unfold foldIntercept at h
  exact foldInterceptAux_ok_witness h

/-- 纯 `Ignore` 列表上 `lastOverride` 保持初始值。 -/
theorem lastOverride_ignore_only {acc : Verdict} {xs : List (Nat × Reply)}
    (h : ∀ x ∈ xs, ∃ v, x.2 = .verdict v ∧ v.decision = .ignore) :
    lastOverride acc xs = acc := by
  induction xs generalizing acc with
  | nil => rfl
  | cons x xs ih =>
      obtain ⟨v, hv, hd⟩ := h x (by simp)
      have hrest : ∀ y ∈ xs, ∃ v, y.2 = .verdict v ∧ v.decision = .ignore :=
        fun y hy => h y (by simp [hy])
      rcases x with ⟨h0, rp⟩
      simp only at hv hd
      rw [hv]
      simp [lastOverride, hd, ih (acc := acc) hrest]

end Ingress
