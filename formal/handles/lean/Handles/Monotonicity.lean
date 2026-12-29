import Handles.Preservation

set_option linter.unusedSectionVars false

/-!
# 单调性：单步与任意有限执行（H4、H7、H8 的基础）

* `gen_step_mono` / `mtr_gen_mono`：`gen[slot]` 单步与任意有限执行不减；
* `epoch_step_mono` / `mtr_epoch_mono`：`epoch` 单步与任意有限执行不减；
* `live_false_to_true_step_gen_lt` / `live_false_to_true_mtr_gen_lt`：只有成功的
  `Bind` 能把槽位从空变为存活，并且它使 `gen` 严格增加；因此一个空槽变成存活时，
  其当前世代严格大于此前的任何世代；
* `previously_valid_gen_lt_of_bind`：任一曾在 `s` 有效的句柄，其 `gen` 严格小于
  之后任意时刻在空槽上成功 `Bind` 得到的新 `gen`（H4 的“严格大于此前所有已签发
  到该槽的 gen”）。

单调性经 CSLib `Cslib.LTS.mtrInv_of_trInv` 从单步提升到任意 `MTr`。
-/

namespace Handles

variable {Slot Sigma Op : Type*} [DecidableEq Slot]

/-! ## 单步单调 -/

theorem gen_step_mono (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (a : Act Slot Op) (x : Slot) : s.gen x ≤ (step commit s a).gen x := by
  cases a with
  | bind slot => exact bind_gen_mono s slot x
  | detach slot g =>
      show s.gen x ≤ (detach s slot g).gen x
      rw [detach_gen]
  | newEpoch =>
      show s.gen x ≤ (newEpoch s).gen x
      rw [newEpoch_gen]
  | tryUse h op =>
      show s.gen x ≤ (tryUse commit s h op).gen x
      rw [tryUse_gen]

theorem epoch_step_mono (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (a : Act Slot Op) : s.epoch ≤ (step commit s a).epoch := by
  cases a with
  | bind slot =>
      show s.epoch ≤ (bind s slot).epoch
      rw [bind_epoch]
  | detach slot g =>
      show s.epoch ≤ (detach s slot g).epoch
      rw [detach_epoch]
  | newEpoch =>
      show s.epoch ≤ (newEpoch s).epoch
      rw [newEpoch_epoch]
      omega
  | tryUse h op =>
      show s.epoch ≤ (tryUse commit s h op).epoch
      rw [tryUse_epoch]

/-! ## 任意有限执行单调（经 `TrInv` → `MTrInv`） -/

theorem mtr_gen_mono (commit : Op → Sigma → Sigma)
    {s t : State Slot Sigma} {acts : List (Act Slot Op)}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts t) (x : Slot) :
    s.gen x ≤ t.gen x := by
  have htr : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).TrInv
      (fun u => s.gen x ≤ u.gen x) := by
    intro u a v huv hu
    have hv : v = step commit u a := huv
    rw [hv]
    exact le_trans hu (gen_step_mono commit u a x)
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h le_rfl

theorem mtr_epoch_mono (commit : Op → Sigma → Sigma)
    {s t : State Slot Sigma} {acts : List (Act Slot Op)}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts t) :
    s.epoch ≤ t.epoch := by
  have htr : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).TrInv
      (fun u => s.epoch ≤ u.epoch) := by
    intro u a v huv hu
    have hv : v = step commit u a := huv
    rw [hv]
    exact le_trans hu (epoch_step_mono commit u a)
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h le_rfl

/-- 单步：槽位从空变为存活时，`gen` 严格增加。 -/
theorem live_false_to_true_step_gen_lt (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (a : Act Slot Op) {x : Slot}
    (hfalse : s.live x = false) (htrue : (step commit s a).live x = true) :
    s.gen x < (step commit s a).gen x := by
  cases a with
  | bind slot =>
      change s.gen x < (bind s slot).gen x
      change (bind s slot).live x = true at htrue
      by_cases hxs : x = slot
      · subst hxs
        rw [bind_gen_of_live_false s x hfalse]
        omega
      · have ht : s.live x = true := by
          rw [← bind_live_of_ne s slot x hxs]
          exact htrue
        rw [hfalse] at ht
        cases ht
  | detach slot g =>
      have ht : s.live x = true := detach_live_true_imp s slot g x htrue
      rw [hfalse] at ht
      cases ht
  | newEpoch =>
      change (newEpoch s).live x = true at htrue
      rw [newEpoch_live] at htrue
      rw [hfalse] at htrue
      cases htrue
  | tryUse hd op =>
      change s.gen x < (tryUse commit s hd op).gen x
      change (tryUse commit s hd op).live x = true at htrue
      rw [tryUse_live] at htrue
      rw [hfalse] at htrue
      cases htrue

/-- 任意有限执行：若槽位在起点为空、在终点存活，则终点的 `gen` 严格大于起点。 -/
theorem live_false_to_true_mtr_gen_lt (commit : Op → Sigma → Sigma)
    {s t : State Slot Sigma} {acts : List (Act Slot Op)}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts t) {x : Slot}
    (hfalse : s.live x = false) (htrue : t.live x = true) :
    s.gen x < t.gen x := by
  have htr : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).TrInv
      (fun u => s.gen x ≤ u.gen x ∧ (u.live x = true → s.gen x < u.gen x)) := by
    intro u a v huv hprop
    obtain ⟨hle, hlt⟩ := hprop
    have hv : v = step commit u a := huv
    rw [hv]
    refine ⟨le_trans hle (gen_step_mono commit u a x), ?_⟩
    intro hvt
    by_cases hut : u.live x = true
    · exact lt_of_lt_of_le (hlt hut) (gen_step_mono commit u a x)
    · have huf : u.live x = false := by cases hu : u.live x <;> simp_all
      have hstep := live_false_to_true_step_gen_lt commit u a huf hvt
      omega
  have hbase : s.gen x ≤ s.gen x ∧ (s.live x = true → s.gen x < s.gen x) := by
    refine ⟨le_rfl, ?_⟩
    intro hs
    rw [hfalse] at hs
    cases hs
  have hres := Cslib.LTS.mtrInv_of_trInv
    (lts := lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit)
    htr s acts t h hbase
  exact hres.2 htrue

/-- H4：任一曾在 `s` 有效的句柄，其 `gen` 严格小于之后在空槽上成功 `Bind` 后
该槽位的新 `gen`（新世代永不复用旧世代）。 -/
theorem previously_valid_gen_lt_of_bind (commit : Op → Sigma → Sigma)
    {s t : State Slot Sigma} {acts : List (Act Slot Op)}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts t)
    {hd : Handle Slot} (hv : Valid hd s) (hempty : t.live hd.slot = false) :
    hd.gen < (bind t hd.slot).gen hd.slot := by
  have h1 : s.gen hd.slot ≤ t.gen hd.slot := mtr_gen_mono commit h hd.slot
  have h2 : t.gen hd.slot < (bind t hd.slot).gen hd.slot :=
    bind_gen_strict_of_live_false t hd.slot hempty
  rw [hv.2.1] at h1
  omega

/-- 任意有限执行的合并安全结论：保持 `Inv`，`epoch` 不减，所有槽位 `gen` 不减。 -/
theorem execution_safety (commit : Op → Sigma → Sigma)
    {s t : State Slot Sigma} {acts : List (Act Slot Op)}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts t)
    (hs : Inv s) :
    Inv t ∧ s.epoch ≤ t.epoch ∧ ∀ x : Slot, s.gen x ≤ t.gen x :=
  ⟨execution_inv commit h hs, mtr_epoch_mono commit h, fun x => mtr_gen_mono commit h x⟩

end Handles
