import Handles.Invariant
import Handles.ActionLemmas

set_option linter.unusedSectionVars false

/-!
# 不变量归纳：初始状态、单步保持与任意有限执行（H1–H9 的可达性部分）

每个动作一个 `inv_*` 引理，由守卫分情况并逐字段检查；因为动作是全函数，无效调用
造成的 stutter 也同时被覆盖。随后用 CSLib：

* `LTS.TrInv` 表达“单步保持 `Inv`”（`trInv`）；
* `Cslib.LTS.mtrInv_of_trInv` 把单步不变提升为任意有限执行 `MTrInv`（`mtrInv`）；
* `execution_inv` 是从任意满足 `Inv` 的状态出发、沿任意 `MTr` 到达的状态仍满足
  `Inv` 的应用形式（初始状态由 `init_inv` 提供）。
-/

namespace Handles

variable {Slot Sigma Op : Type*} [DecidableEq Slot]

/-! ## 单动作保持 -/

theorem inv_bind {s : State Slot Sigma} (h : Inv s) (slot : Slot) :
    Inv (bind s slot) := by
  by_cases hb : s.live slot = true
  · rw [bind_eq_self_of_live s slot hb]
    exact h
  · have hbf : s.live slot = false := by
      cases h' : s.live slot <;> simp_all
    refine ⟨?_, ?_⟩
    · intro x hx
      by_cases hxs : x = slot
      · subst hxs
        rw [bind_gen_of_live_false s x hbf]
        omega
      · have hx' : s.live x = true := by
          rw [← bind_live_of_ne s slot x hxs]
          exact hx
        rw [bind_gen_of_ne s slot x hxs]
        exact h.live_pos x hx'
    · intro hd hw
      rw [bind_lastWrite_of_live_false s slot hbf] at hw
      cases hw

theorem inv_detach {s : State Slot Sigma} (h : Inv s) (slot : Slot) (g : Nat) :
    Inv (detach s slot g) := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0
  · refine ⟨?_, ?_⟩
    · intro x hx
      by_cases hxs : x = slot
      · subst hxs
        rw [detach_live_self_of_guard s x g hg] at hx
        cases hx
      · have hx' : s.live x = true := by
          rw [← detach_live_of_ne s slot g x hxs]
          exact hx
        rw [detach_gen]
        exact h.live_pos x hx'
    · intro hd hw
      rw [detach_lastWrite_of_guard s slot g hg] at hw
      cases hw
  · rw [detach_eq_self_of_not_guard s slot g hg]
    exact h

theorem inv_newEpoch {s : State Slot Sigma} (h : Inv s) : Inv (newEpoch s) := by
  refine ⟨?_, ?_⟩
  · intro slot hl
    rw [newEpoch_live] at hl
    rw [newEpoch_gen]
    exact h.live_pos slot hl
  · intro hd hw
    rw [newEpoch_lastWrite] at hw
    cases hw

theorem inv_tryUse {s : State Slot Sigma} (h : Inv s) (commit : Op → Sigma → Sigma)
    (hd : Handle Slot) (op : Op) : Inv (tryUse commit s hd op) := by
  by_cases hv : Valid hd s
  · refine ⟨?_, ?_⟩
    · intro x hx
      rw [tryUse_live] at hx
      rw [tryUse_gen]
      exact h.live_pos x hx
    · intro h' hw
      rw [tryUse_lastWrite_of_valid commit s hd op hv] at hw
      cases hw
      exact ⟨by rw [tryUse_live]; exact hv.1,
        by rw [tryUse_gen]; exact hv.2.1,
        hv.2.2.1,
        by rw [tryUse_epoch]; exact hv.2.2.2⟩
  · rw [tryUse_eq_self_of_not_valid commit s hd op hv]
    exact h

/-- 每个核心动作（含无效调用的 stutter）都保持 `Inv`。 -/
theorem inv_step {s : State Slot Sigma} (h : Inv s) (commit : Op → Sigma → Sigma)
    (a : Act Slot Op) : Inv (step commit s a) := by
  cases a with
  | bind slot => exact inv_bind h slot
  | detach slot g => exact inv_detach h slot g
  | newEpoch => exact inv_newEpoch h
  | tryUse hd op => exact inv_tryUse h commit hd op

/-! ## CSLib `TrInv` / `MTrInv` 与任意有限执行 -/

/-- 单步关系保持不变量（CSLib `LTS.TrInv`）。 -/
theorem trInv (commit : Op → Sigma → Sigma) :
    (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).TrInv
      (Inv (Slot := Slot) (Sigma := Sigma)) := by
  intro s1 a s2 htr hs
  have hs2 : s2 = step commit s1 a := htr
  rw [hs2]
  exact inv_step hs commit a

/-- 任意有限执行保持不变量（CSLib `LTS.MTrInv`，由 `mtrInv_of_trInv` 提升）。 -/
theorem mtrInv (commit : Op → Sigma → Sigma) :
    (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTrInv
      (Inv (Slot := Slot) (Sigma := Sigma)) :=
  Cslib.LTS.mtrInv_of_trInv (trInv (Slot := Slot) (Sigma := Sigma) (Op := Op) commit)

/-- 从满足 `Inv` 的状态出发，沿任意有限 `MTr` 到达的状态仍满足 `Inv`。 -/
theorem execution_inv (commit : Op → Sigma → Sigma)
    {s t : State Slot Sigma} {acts : List (Act Slot Op)}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts t)
    (hs : Inv s) : Inv t :=
  mtrInv (Slot := Slot) (Sigma := Sigma) (Op := Op) commit s acts t h hs

/-- 从 `State.init` 出发沿任意有限动作列表执行，终点满足 `Inv`。 -/
theorem run_inv (commit : Op → Sigma → Sigma) (mem : Sigma) (acts : List (Act Slot Op)) :
    Inv (run (Slot := Slot) (Sigma := Sigma) (Op := Op) commit
      (State.init (Slot := Slot) (Sigma := Sigma) mem) acts) :=
  execution_inv (Slot := Slot) (Sigma := Sigma) (Op := Op) commit
    (mtr_run (Slot := Slot) (Sigma := Sigma) (Op := Op) commit
      (State.init (Slot := Slot) (Sigma := Sigma) mem) acts) (init_inv mem)

/-- 任意从 `State.init` 可达的状态都满足 `Inv`（SPEC 验收的“任意有限执行”形式）。 -/
theorem reachable_inv (commit : Op → Sigma → Sigma) {mem : Sigma}
    {t : State Slot Sigma} (h : Reachable (Slot := Slot) (Sigma := Sigma) (Op := Op) commit
      (State.init mem) t) : Inv t := by
  obtain ⟨acts, hmtr⟩ := h
  exact execution_inv commit hmtr (init_inv mem)

end Handles
