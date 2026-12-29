import Handles.Core

-- 通用模型的所有引理共享同一组类型参数/可判定实例；部分引理用不到 DecidableEq，
-- 这里关闭的仅是“未使用 section 变量”的风格 linter，不影响任何正确性检查。
set_option linter.unusedSectionVars false

/-!
# 有效性、无效原因与 `HandleOf`（SPEC §2、§3.1、H1/H2）

本文件只放与不变量无关的谓词/读取引理：`Valid` 的展开、各条件失败时必无效、
`HandleOf` 的精确返回值和“成功签发 ⇒ 有效（在 `gen > 0` 的前提下；可达状态由
`live ⇒ gen > 0` 的不变量自动提供）”。有效性在任意有限执行下的保持见
`Preservation.lean` 与 `Invalidation.lean`。
-/

namespace Handles

variable {Slot Sigma : Type*} [DecidableEq Slot]

/-! ## `Valid` 的展开与必要条件 -/

/-- `Valid` 就是 SPEC 的四条件合取（定义展开）。 -/
theorem valid_iff (h : Handle Slot) (s : State Slot Sigma) :
    Valid h s ↔
      s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen ∧ s.epoch = h.epoch :=
  Iff.rfl

theorem valid_live {s : State Slot Sigma} {h : Handle Slot} (hv : Valid h s) :
    s.live h.slot = true := hv.1

theorem valid_gen {s : State Slot Sigma} {h : Handle Slot} (hv : Valid h s) :
    s.gen h.slot = h.gen := hv.2.1

theorem valid_epoch {s : State Slot Sigma} {h : Handle Slot} (hv : Valid h s) :
    s.epoch = h.epoch := hv.2.2.2

/-- 有效句柄的世代严格为正。 -/
theorem valid_gen_pos {s : State Slot Sigma} {h : Handle Slot} (hv : Valid h s) :
    0 < h.gen := hv.2.2.1

/-! ## 每个失败条件都足以推出无效 -/

/-- `live[slot] = false` 时不存在指向该槽位的有效句柄。 -/
theorem not_valid_of_live_false {s : State Slot Sigma} {slot : Slot}
    (hl : s.live slot = false) {h : Handle Slot} (hs : h.slot = slot) : ¬ Valid h s := by
  intro hv
  have h1 : s.live h.slot = true := hv.1
  rw [hs, hl] at h1
  cases h1

theorem not_valid_of_live_false_self {s : State Slot Sigma} {h : Handle Slot}
    (hl : s.live h.slot = false) : ¬ Valid h s :=
  not_valid_of_live_false hl rfl

/-- 当前世代与句柄世代不等时无效（旧代、未来代都覆盖）。 -/
theorem not_valid_of_gen_ne {s : State Slot Sigma} {h : Handle Slot}
    (hg : s.gen h.slot ≠ h.gen) : ¬ Valid h s :=
  fun hv => hg hv.2.1

/-- 当前 epoch 与句柄 epoch 不等时无效。 -/
theorem not_valid_of_epoch_ne {s : State Slot Sigma} {h : Handle Slot}
    (he : s.epoch ≠ h.epoch) : ¬ Valid h s :=
  fun hv => he hv.2.2.2

/-- `h.gen = 0` 的句柄无效（零代永远不是有效句柄）。 -/
theorem not_valid_of_gen_zero {s : State Slot Sigma} {h : Handle Slot}
    (hg : h.gen = 0) : ¬ Valid h s := by
  intro hv
  have hpos := hv.2.2.1
  omega

/-- 槽位当前世代为 0 时指向它的句柄无效。 -/
theorem not_valid_of_current_gen_zero {s : State Slot Sigma} {h : Handle Slot}
    (hg : s.gen h.slot = 0) : ¬ Valid h s := by
  intro hv
  have h1 := hv.2.1
  have hpos := hv.2.2.1
  omega

/-- `live[slot] = false` 时不存在任何指向 `slot` 的有效句柄（H2 的“无”). -/
theorem not_exists_valid_of_live_false {s : State Slot Sigma} {slot : Slot}
    (hl : s.live slot = false) :
    ¬ ∃ h : Handle Slot, h.slot = slot ∧ Valid h s := by
  rintro ⟨h, hs, hv⟩
  exact not_valid_of_live_false hl hs hv

/-! ## `HandleOf`：纯读的精确取值 -/

theorem handleOf_eq_none_of_live_false (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = false) : handleOf s slot = none := by
  simp [handleOf, h]

theorem handleOf_eq_some_of_live (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = true) :
    handleOf s slot = some { slot := slot, gen := s.gen slot, epoch := s.epoch } := by
  simp [handleOf, h]

theorem handleOf_eq_none_iff (s : State Slot Sigma) (slot : Slot) :
    handleOf s slot = none ↔ s.live slot = false := by
  cases hb : s.live slot <;> simp [handleOf, hb]

/-- `HandleOf s slot = some h` 的精确刻画：槽位存活，且 `h` 三个字段就是当前
`slot`、`gen[slot]`、`epoch`。该刻画本身不要求 `gen > 0`。 -/
theorem handleOf_eq_some_iff (s : State Slot Sigma) (slot : Slot) (h : Handle Slot) :
    handleOf s slot = some h ↔
      s.live slot = true ∧ h.slot = slot ∧ h.gen = s.gen slot ∧ h.epoch = s.epoch := by
  unfold handleOf
  split_ifs with hb
  · constructor
    · intro heq
      injection heq with heq
      cases heq
      exact ⟨hb, rfl, rfl, rfl⟩
    · rintro ⟨_, hs, hg, he⟩
      cases h with
      | mk hslot hgen hepoch =>
        dsimp only at hs hg he
        subst hs
        subst hg
        subst he
        rfl
  · constructor
    · intro heq
      cases heq
    · rintro ⟨hl, _⟩
      exact absurd hl hb

/-- `HandleOf` 成功返回的句柄，其槽位就是入参槽位。 -/
theorem handleOf_slot {s : State Slot Sigma} {slot : Slot} {h : Handle Slot}
    (he : handleOf s slot = some h) : h.slot = slot :=
  ((handleOf_eq_some_iff s slot h).mp he).2.1

theorem live_of_handleOf {s : State Slot Sigma} {slot : Slot} {h : Handle Slot}
    (he : handleOf s slot = some h) : s.live slot = true :=
  ((handleOf_eq_some_iff s slot h).mp he).1

theorem gen_of_handleOf {s : State Slot Sigma} {slot : Slot} {h : Handle Slot}
    (he : handleOf s slot = some h) : h.gen = s.gen slot :=
  ((handleOf_eq_some_iff s slot h).mp he).2.2.1

theorem epoch_of_handleOf {s : State Slot Sigma} {slot : Slot} {h : Handle Slot}
    (he : handleOf s slot = some h) : h.epoch = s.epoch :=
  ((handleOf_eq_some_iff s slot h).mp he).2.2.2

/-- 只要当前槽位的世代为正，`HandleOf` 成功返回的句柄就满足 `Valid`
（可达状态由 `Inv.live_pos` 提供 `0 < s.gen slot`）。 -/
theorem valid_of_handleOf_of_pos {s : State Slot Sigma} {slot : Slot} {h : Handle Slot}
    (he : handleOf s slot = some h) (hpos : 0 < s.gen slot) : Valid h s := by
  obtain ⟨hl, hslot, hgen, hep⟩ := (handleOf_eq_some_iff s slot h).mp he
  refine ⟨?_, ?_, ?_, ?_⟩
  · rw [hslot]; exact hl
  · rw [hslot, hgen]
  · rw [hgen]; exact hpos
  · exact hep.symm

/-- 任意有效句柄都能被 `HandleOf` 在它的槽位上原样取回。 -/
theorem handleOf_eq_some_of_valid {s : State Slot Sigma} {h : Handle Slot}
    (hv : Valid h s) : handleOf s h.slot = some h := by
  rw [handleOf_eq_some_of_live s h.slot hv.1]
  simp [hv.2.1, hv.2.2.2]

/-- `HandleOf` 成功当且仅当槽位存活（不附加其它条件）。 -/
theorem handleOf_isSome_iff_live (s : State Slot Sigma) (slot : Slot) :
    (handleOf s slot).isSome = true ↔ s.live slot = true := by
  cases hb : s.live slot <;> simp [handleOf, hb]

end Handles
