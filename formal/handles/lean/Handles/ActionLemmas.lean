import Handles.Invariant

set_option linter.unusedSectionVars false

/-!
# 单个动作的守卫、精确效果与框架（SPEC §3、H1–H7、H9）

所有动作都是全函数：守卫不成立时整个状态恒等（stutter）。本文件逐动作给出：

* 无效调用恒等（`*_eq_self_of_*`）以及成功调用的精确守卫；
* 成功调用的写集/框架：哪些字段严格不变、哪些字段按 SPEC 更新；
* `Bind` 的世代严格 `+1` 与“存活时不覆盖”；
* `Detach` 的幂等、旧代 Detach 不影响重新绑定后的新槽位；
* `NewEpoch` 的 epoch 严格 `+1`，旧 epoch 句柄在推进后无效且 `TryUse` 恒等
  （live/gen 仍相同也不能绕过）；
* `TryUse` 的失败恒等（空槽、错代、旧 epoch、`gen = 0` 等）、成功时只改
  `mem`/`lastWrite`、以及 `lastWrite` 的精确条件式。

任意有限执行上的提升（`TrInv`/`MTrInv`、单调性、失效永久）在
`Preservation.lean`、`Monotonicity.lean`、`Invalidation.lean`。
-/

namespace Handles

variable {Slot Sigma Op : Type*} [DecidableEq Slot]

/-! ## `Bind` -/

/-- 槽位仍存活时 `Bind` 是恒等（H6：不覆盖存活对象）。 -/
theorem bind_eq_self_of_live (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = true) : bind s slot = s := by
  simp [bind, h]

/-- 空槽时 `Bind` 的精确结果。 -/
theorem bind_eq_of_live_false (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = false) :
    bind s slot =
      { s with
        live := Function.update s.live slot true
        gen := Function.update s.gen slot (s.gen slot + 1)
        lastWrite := none } := by
  simp [bind, h]

theorem bind_live_of_live_false (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = false) : (bind s slot).live slot = true := by
  simp [bind, h]

theorem bind_gen_of_live_false (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = false) : (bind s slot).gen slot = s.gen slot + 1 := by
  simp [bind, h]

theorem bind_lastWrite_of_live_false (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = false) : (bind s slot).lastWrite = none := by
  simp [bind, h]

theorem bind_live_of_live_true (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = true) : (bind s slot).live slot = true := by
  rw [bind_eq_self_of_live s slot h]; exact h

theorem bind_gen_of_live_true (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = true) : (bind s slot).gen slot = s.gen slot := by
  rw [bind_eq_self_of_live s slot h]

theorem bind_lastWrite_of_live_true (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = true) : (bind s slot).lastWrite = s.lastWrite := by
  rw [bind_eq_self_of_live s slot h]

/-- 成功或失败，`Bind` 之后该槽位都处于存活状态。 -/
theorem bind_live_self (s : State Slot Sigma) (slot : Slot) :
    (bind s slot).live slot = true := by
  cases hb : s.live slot
  · rw [bind_live_of_live_false s slot hb]
  · rw [bind_live_of_live_true s slot hb]

theorem bind_live_of_ne (s : State Slot Sigma) (slot x : Slot) (hx : x ≠ slot) :
    (bind s slot).live x = s.live x := by
  cases hb : s.live slot <;> simp [bind, hb, Function.update, hx]

theorem bind_gen_of_ne (s : State Slot Sigma) (slot x : Slot) (hx : x ≠ slot) :
    (bind s slot).gen x = s.gen x := by
  cases hb : s.live slot <;> simp [bind, hb, Function.update, hx]

/-- `Bind` 不改 `epoch`。 -/
theorem bind_epoch (s : State Slot Sigma) (slot : Slot) :
    (bind s slot).epoch = s.epoch := by
  cases hb : s.live slot <;> simp [bind, hb]

/-- `Bind` 不改领域状态 `mem`。 -/
theorem bind_mem (s : State Slot Sigma) (slot : Slot) :
    (bind s slot).mem = s.mem := by
  cases hb : s.live slot <;> simp [bind, hb]

/-- 空槽上成功 `Bind` 后该槽位世代严格 `+1`（H4）。 -/
theorem bind_gen_strict_of_live_false (s : State Slot Sigma) (slot : Slot)
    (h : s.live slot = false) : s.gen slot < (bind s slot).gen slot := by
  rw [bind_gen_of_live_false s slot h]; omega

/-- `Bind` 不会让任何槽位的世代减小。 -/
theorem bind_gen_mono (s : State Slot Sigma) (slot x : Slot) :
    s.gen x ≤ (bind s slot).gen x := by
  by_cases hx : x = slot
  · subst hx
    cases hb : s.live x
    · rw [bind_gen_of_live_false s x hb]; omega
    · rw [bind_gen_of_live_true s x hb]
  · rw [bind_gen_of_ne s slot x hx]

/-- 重复 `Bind` 幂等：第一次后槽位已存活，第二次被拒绝。 -/
theorem bind_idem (s : State Slot Sigma) (slot : Slot) :
    bind (bind s slot) slot = bind s slot := by
  rw [bind_eq_self_of_live _ _ (bind_live_self s slot)]

/-! ## `Detach` -/

/-- 守卫不成立时 `Detach` 是整个状态恒等（H5）。 -/
theorem detach_eq_self_of_not_guard (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (h : ¬ (s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0)) :
    detach s slot g = s := by
  simp [detach, h]

/-- 空槽上的 `Detach` 无效果。 -/
theorem detach_eq_self_of_live_false (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (h : s.live slot = false) : detach s slot g = s := by
  simp [detach, h]

/-- 世代不匹配（旧代、未来代）的 `Detach` 无效果。 -/
theorem detach_eq_self_of_gen_ne (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (h : s.gen slot ≠ g) : detach s slot g = s := by
  simp [detach, h]

/-- `g = 0` 的 `Detach` 永不生效（对任意状态，含不可达状态）。 -/
theorem detach_eq_self_of_zero (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (h : g = 0) : detach s slot g = s := by
  simp [detach, h]

/-- 成功 `Detach` 的精确结果。 -/
theorem detach_eq_of_guard (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0) :
    detach s slot g =
      { s with
        live := Function.update s.live slot false
        lastWrite := none } := by
  simp [detach, hg]

/-- 在满足 `Inv` 的可达状态下，`Detach` 的守卫就是 SPEC §3.2 的
`live[slot] = true ∧ gen[slot] = g`：额外的 `g ≠ 0` 由 `live ⇒ gen > 0` 自动成立。 -/
theorem detach_eq_of_inv {s : State Slot Sigma} (hi : Inv s) (slot : Slot) (g : Nat)
    (hl : s.live slot = true) (hg : s.gen slot = g) :
    detach s slot g =
      { s with
        live := Function.update s.live slot false
        lastWrite := none } := by
  apply detach_eq_of_guard
  refine ⟨hl, hg, ?_⟩
  have hpos := hi.live_pos slot hl
  omega

theorem detach_live_self_of_guard (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0) :
    (detach s slot g).live slot = false := by
  rw [detach_eq_of_guard s slot g hg]
  simp [Function.update]

theorem detach_live_of_ne (s : State Slot Sigma) (slot : Slot) (g : Nat) (x : Slot)
    (hx : x ≠ slot) : (detach s slot g).live x = s.live x := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0
  · rw [detach_eq_of_guard s slot g hg]
    simp [Function.update, hx]
  · rw [detach_eq_self_of_not_guard s slot g hg]

/-- 无论成功或失败，`Detach` 都不改变 `gen`（H5）。 -/
theorem detach_gen (s : State Slot Sigma) (slot : Slot) (g : Nat) :
    (detach s slot g).gen = s.gen := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0 <;>
    simp [detach, hg]

/-- 无论成功或失败，`Detach` 都不改变 `epoch`。 -/
theorem detach_epoch (s : State Slot Sigma) (slot : Slot) (g : Nat) :
    (detach s slot g).epoch = s.epoch := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0 <;>
    simp [detach, hg]

/-- 无论成功或失败，`Detach` 都不改变领域状态 `mem`。 -/
theorem detach_mem (s : State Slot Sigma) (slot : Slot) (g : Nat) :
    (detach s slot g).mem = s.mem := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0 <;>
    simp [detach, hg]

theorem detach_lastWrite_of_guard (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0) :
    (detach s slot g).lastWrite = none := by
  rw [detach_eq_of_guard s slot g hg]

theorem detach_lastWrite_of_not_guard (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (hg : ¬ (s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0)) :
    (detach s slot g).lastWrite = s.lastWrite := by
  rw [detach_eq_self_of_not_guard s slot g hg]

/-- `Detach` 从不把空槽变成存活：若结果中 `x` 存活，则之前 `x` 也存活。 -/
theorem detach_live_true_imp (s : State Slot Sigma) (slot : Slot) (g : Nat) (x : Slot)
    (h : (detach s slot g).live x = true) : s.live x = true := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0
  · by_cases hx : x = slot
    · subst hx
      rw [detach_live_self_of_guard s x g hg] at h
      cases h
    · rw [detach_live_of_ne s slot g x hx] at h
      exact h
  · rwa [detach_eq_self_of_not_guard s slot g hg] at h

/-- 同一 `(slot, g)` 的重复 `Detach` 幂等。 -/
theorem detach_idem (s : State Slot Sigma) (slot : Slot) (g : Nat) :
    detach (detach s slot g) slot g = detach s slot g := by
  by_cases hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0
  · have hlive : (detach s slot g).live slot = false :=
      detach_live_self_of_guard s slot g hg
    rw [detach_eq_self_of_live_false _ _ _ hlive]
  · rw [detach_eq_self_of_not_guard s slot g hg]
    exact detach_eq_self_of_not_guard s slot g hg

/-- 迟到的旧代 `Detach` 不会清除重新绑定后的新槽位：先用 `g` Detach，再 `Bind`
使世代成为 `g + 1`，随后以旧 `g` Detach 仍为恒等（H5/H6）。 -/
theorem detach_after_rebind_no_effect (s : State Slot Sigma) (slot : Slot) (g : Nat)
    (hg : s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0) :
    detach (bind (detach s slot g) slot) slot g = bind (detach s slot g) slot := by
  apply detach_eq_self_of_gen_ne
  have hlive : (detach s slot g).live slot = false :=
    detach_live_self_of_guard s slot g hg
  rw [bind_gen_of_live_false _ _ hlive, detach_gen, hg.2.1]
  omega

/-! ## `NewEpoch` -/

theorem newEpoch_live (s : State Slot Sigma) : (newEpoch s).live = s.live := rfl

theorem newEpoch_gen (s : State Slot Sigma) : (newEpoch s).gen = s.gen := rfl

theorem newEpoch_mem (s : State Slot Sigma) : (newEpoch s).mem = s.mem := rfl

theorem newEpoch_epoch (s : State Slot Sigma) : (newEpoch s).epoch = s.epoch + 1 := rfl

theorem newEpoch_lastWrite (s : State Slot Sigma) : (newEpoch s).lastWrite = none := rfl

/-- `NewEpoch` 使 epoch 严格增加（模型为 `+1`）。 -/
theorem newEpoch_epoch_strict (s : State Slot Sigma) :
    s.epoch < (newEpoch s).epoch := by
  rw [newEpoch_epoch]; omega

/-- `NewEpoch` 之后所有旧 epoch 句柄失效（不依赖 live/gen）。 -/
theorem not_valid_newEpoch_of_epoch_eq (s : State Slot Sigma) (h : Handle Slot)
    (he : h.epoch = s.epoch) : ¬ Valid h (newEpoch s) := by
  intro hv
  have h1 := hv.2.2.2
  rw [newEpoch_epoch] at h1
  omega

/-- 有效句柄在 `NewEpoch` 之后立即失效。 -/
theorem not_valid_newEpoch_of_valid (s : State Slot Sigma) (h : Handle Slot)
    (hv : Valid h s) : ¬ Valid h (newEpoch s) :=
  not_valid_newEpoch_of_epoch_eq s h hv.2.2.2.symm

/-! ## `TryUse` -/

/-- 任意无效句柄的 `TryUse` 是整个状态恒等（H3）：只有 `Valid` 才能改
`mem`/`lastWrite`。 -/
theorem tryUse_eq_self_of_not_valid (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op) (hv : ¬ Valid h s) :
    tryUse commit s h op = s := by
  simp [tryUse, hv]

/-- 有效句柄的 `TryUse` 精确只改 `mem` 与 `lastWrite`。 -/
theorem tryUse_eq_of_valid (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op) (hv : Valid h s) :
    tryUse commit s h op =
      { s with
        mem := commit op s.mem
        lastWrite := some h } := by
  simp [tryUse, hv]

/-- 空槽上的 `TryUse` 无效果（H3 情形一）。 -/
theorem tryUse_eq_self_of_live_false (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op)
    (hl : s.live h.slot = false) : tryUse commit s h op = s :=
  tryUse_eq_self_of_not_valid commit s h op (not_valid_of_live_false_self hl)

/-- 世代不匹配的 `TryUse` 无效果（H3 情形二：旧代/未来代）。 -/
theorem tryUse_eq_self_of_gen_ne (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op)
    (hg : s.gen h.slot ≠ h.gen) : tryUse commit s h op = s :=
  tryUse_eq_self_of_not_valid commit s h op (not_valid_of_gen_ne hg)

/-- epoch 不匹配的 `TryUse` 无效果（H3 情形三：旧 epoch / 错误 epoch）。 -/
theorem tryUse_eq_self_of_epoch_ne (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op)
    (he : s.epoch ≠ h.epoch) : tryUse commit s h op = s :=
  tryUse_eq_self_of_not_valid commit s h op (not_valid_of_epoch_ne he)

/-- 零代句柄的 `TryUse` 无效果（H3 情形四）。 -/
theorem tryUse_eq_self_of_gen_zero (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op)
    (hg : h.gen = 0) : tryUse commit s h op = s :=
  tryUse_eq_self_of_not_valid commit s h op (not_valid_of_gen_zero hg)

/-- 旧 epoch 句柄在 `NewEpoch` 后的 `TryUse` 是整个状态恒等（不调用 `commit`、
不改 `lastWrite`/表）。 -/
theorem tryUse_newEpoch_of_epoch_eq (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op) (he : h.epoch = s.epoch) :
    tryUse commit (newEpoch s) h op = newEpoch s :=
  tryUse_eq_self_of_not_valid commit (newEpoch s) h op
    (not_valid_newEpoch_of_epoch_eq s h he)

/-- 在 `NewEpoch` 前有效的句柄，其 `TryUse` 在推进后恒等。 -/
theorem tryUse_newEpoch_of_valid (commit : Op → Sigma → Sigma)
    (s : State Slot Sigma) (h : Handle Slot) (op : Op) (hv : Valid h s) :
    tryUse commit (newEpoch s) h op = newEpoch s :=
  tryUse_newEpoch_of_epoch_eq commit s h op hv.2.2.2.symm

/-- 任意动作下 `TryUse` 都不改 `live` 表。 -/
theorem tryUse_live (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) : (tryUse commit s h op).live = s.live := by
  by_cases hv : Valid h s <;> simp [tryUse, hv]

/-- 任意动作下 `TryUse` 都不改 `gen` 表。 -/
theorem tryUse_gen (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) : (tryUse commit s h op).gen = s.gen := by
  by_cases hv : Valid h s <;> simp [tryUse, hv]

/-- 任意动作下 `TryUse` 都不改 `epoch`。 -/
theorem tryUse_epoch (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) : (tryUse commit s h op).epoch = s.epoch := by
  by_cases hv : Valid h s <;> simp [tryUse, hv]

/-- `mem` 的完整条件式：仅当 `Valid h s` 时取 `commit op s.mem`，否则不变。 -/
theorem tryUse_mem (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) :
    (tryUse commit s h op).mem = if Valid h s then commit op s.mem else s.mem := by
  by_cases hv : Valid h s <;> simp [tryUse, hv]

/-- `lastWrite` 的完整条件式：仅当 `Valid h s` 时置为 `some h`，否则不变。 -/
theorem tryUse_lastWrite (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) :
    (tryUse commit s h op).lastWrite =
      if Valid h s then some h else s.lastWrite := by
  by_cases hv : Valid h s <;> simp [tryUse, hv]

theorem tryUse_mem_of_valid (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) (hv : Valid h s) :
    (tryUse commit s h op).mem = commit op s.mem := by
  simp [tryUse, hv]

theorem tryUse_mem_of_not_valid (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) (hv : ¬ Valid h s) :
    (tryUse commit s h op).mem = s.mem := by
  rw [tryUse_eq_self_of_not_valid commit s h op hv]

theorem tryUse_lastWrite_of_valid (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) (hv : Valid h s) :
    (tryUse commit s h op).lastWrite = some h := by
  simp [tryUse, hv]

theorem tryUse_lastWrite_of_not_valid (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) (hv : ¬ Valid h s) :
    (tryUse commit s h op).lastWrite = s.lastWrite := by
  rw [tryUse_eq_self_of_not_valid commit s h op hv]

end Handles
