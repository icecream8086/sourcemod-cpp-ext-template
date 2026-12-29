import Handles.Validity

set_option linter.unusedSectionVars false

/-!
# 状态不变量（SPEC §4 的单状态部分）

`Inv s` 只包含两条对任意状态可检查的约束：

* `live_pos`：`live[slot] = true → 0 < gen[slot]`（H4 的边界条件；排除“存活但
  世代为 0”的不可解释状态）；
* `lastWrite_valid`：`lastWrite = some h → Valid h s`（H9；`lastWrite = none` 平凡）。

其余安全性质（无效调用恒等、成功写集的框架、`gen`/`epoch` 单调、失效永久）是
迁移性质，分别在 `ActionLemmas.lean`、`Monotonicity.lean`、`Invalidation.lean`
中证明，并由 `Preservation.lean` 的归纳不变式覆盖任意有限可达执行。
-/

namespace Handles

variable {Slot Sigma : Type*} [DecidableEq Slot]

/-- 状态 `s` 的安全不变量。 -/
structure Inv (s : State Slot Sigma) : Prop where
  /-- 存活槽位的世代严格为正。 -/
  live_pos : ∀ slot, s.live slot = true → 0 < s.gen slot
  /-- 幽灵量 `lastWrite` 若为 `some h`，则 `h` 在当前状态仍然有效。 -/
  lastWrite_valid : ∀ h, s.lastWrite = some h → Valid h s

namespace Inv

/-- 存活槽位的当前世代为正（`live_pos` 的逐点形式）。 -/
theorem gen_pos {s : State Slot Sigma} (h : Inv s) {slot : Slot}
    (hl : s.live slot = true) : 0 < s.gen slot :=
  h.live_pos slot hl

/-- `lastWrite` 要么是 `none`，要么是某个在当前状态有效的句柄（H9 的析取形式）。 -/
theorem lastWrite_none_or_valid {s : State Slot Sigma} (h : Inv s) :
    s.lastWrite = none ∨ ∃ hd : Handle Slot, s.lastWrite = some hd ∧ Valid hd s := by
  cases hw : s.lastWrite with
  | none => exact Or.inl rfl
  | some hd => exact Or.inr ⟨hd, rfl, h.lastWrite_valid hd hw⟩

/-- `lastWrite = some hd` 时 `hd` 有效（`lastWrite_valid` 的命名别名）。 -/
theorem valid_of_lastWrite {s : State Slot Sigma} (h : Inv s) {hd : Handle Slot}
    (hw : s.lastWrite = some hd) : Valid hd s :=
  h.lastWrite_valid hd hw

/-- H2 在可达状态下的形式：`HandleOf` 成功即返回有效句柄。 -/
theorem handleOf_valid {s : State Slot Sigma} (h : Inv s) {slot : Slot} {hd : Handle Slot}
    (he : handleOf s slot = some hd) : Valid hd s := by
  have hl : s.live slot = true := live_of_handleOf he
  exact valid_of_handleOf_of_pos he (h.live_pos slot hl)

/-- 可达状态中成功签发的句柄的世代严格为正。 -/
theorem handleOf_gen_pos {s : State Slot Sigma} (h : Inv s) {slot : Slot} {hd : Handle Slot}
    (he : handleOf s slot = some hd) : 0 < hd.gen :=
  (h.handleOf_valid he).2.2.1

end Inv

/-- 初始状态满足 `Inv`：没有存活槽位（`live_pos` 空真），`lastWrite = none`。 -/
theorem init_inv (mem : Sigma) : Inv (State.init (Slot := Slot) mem) := by
  refine ⟨?_, ?_⟩
  · intro slot hl
    simp [State.init] at hl
  · intro h hw
    simp [State.init] at hw

/-- 不变量对可达状态成立时，`lastWrite` 一定为空或指向当前有效句柄。 -/
theorem lastWrite_none_or_valid_of_inv {s : State Slot Sigma} (h : Inv s) :
    s.lastWrite = none ∨ ∃ hd : Handle Slot, s.lastWrite = some hd ∧ Valid hd s :=
  h.lastWrite_none_or_valid

end Handles
