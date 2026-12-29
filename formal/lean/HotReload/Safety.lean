import HotReload.Preservation

-- 通用模型的所有引理都在同一组类型参数/可判定实例下陈述；未用到的实例参数是
-- 为保持签名一致而保留的，关闭该风格 linter（不影响任何正确性检查）。
set_option linter.unusedSectionVars false

/-!
# 单步安全性质与任意有限执行的推论（SPEC §4 / §3.1–3.6）

`Preservation.lean` 证明了所有可达状态满足 `Inv`。本文件把 SPEC 的 I1–I9 中
“这一次调用到底做了什么”的部分写成关于动作函数的等式与框架引理：

* 过期/重复/错误 token 的调用退化为恒等（`*_eq_self_of_*`），因此不改领域状态、
  不清新代资源、不消费别人的任务（I1、I3、I6、I9）。
* 成功的 Attach/Detach/Apply/TryWrite 对 `lastGen`、`lastWriter`、`mem`、任务表
  的影响是精确给出的（I2、I5、I6）。
* 重复 Detach/FinishDrain 等是幂等的（I7、I9）。
* `lastGen` 单步不减；离开 Active 的代次不会重新成为活动代（I2、I7）。
* Detach/ReclaimDone 的框架引理说明它们只影响归属自己的对象（I3、I8）。
-/

namespace HotReload

variable {P S J Op Sigma : Type*}
variable [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-! ## `step` 的分派等式 -/

@[simp] theorem step_attach (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) :
    step allowOverlap commit s (.attach p) = doAttach allowOverlap s p := rfl

@[simp] theorem step_detach (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) :
    step allowOverlap commit s (.detach p g) = doDetach s p g := rfl

@[simp] theorem step_finishDrain (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) :
    step allowOverlap commit s (.finishDrain p g) = doFinishDrain s p g := rfl

@[simp] theorem step_register (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    step allowOverlap commit s (.register p g slot) = doRegister s p g slot := rfl

@[simp] theorem step_unregister (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    step allowOverlap commit s (.unregister p g slot) = doUnregister s p g slot := rfl

@[simp] theorem step_submit (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    step allowOverlap commit s (.submit p g j) = doSubmit s p g j := rfl

@[simp] theorem step_complete (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (j : J) :
    step allowOverlap commit s (.complete j) = doComplete s j := rfl

@[simp] theorem step_apply (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) (op : Op) :
    step allowOverlap commit s (.apply p g j op) = doApply commit s p g j op := rfl

@[simp] theorem step_reclaimDone (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    step allowOverlap commit s (.reclaimDone p g j) = doReclaimDone s p g j := rfl

@[simp] theorem step_tryWrite (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (op : Op) :
    step allowOverlap commit s (.tryWrite p g op) = doTryWrite commit s p g op := rfl

/-! ## 无效调用的恒等律（I9 失败卫生） -/

/-! ### Attach -/

theorem doAttach_eq_self_of_active_ne_zero (allowOverlap : Bool) (s : State P S J Sigma) (p : P)
    (h : s.active p ≠ 0) : doAttach allowOverlap s p = s := by
  simp [doAttach, h]

theorem doAttach_eq_self_of_no_overlap (s : State P S J Sigma) (p : P)
    (h : allowOverlap = false) (hne : s.draining p ≠ ∅) :
    doAttach allowOverlap s p = s := by
  simp [doAttach, h, hne]

/-! ### Detach -/

theorem doDetach_eq_self_of_ne (s : State P S J Sigma) (p : P) (g : Nat)
    (h : s.active p ≠ g) : doDetach s p g = s := by
  simp [doDetach, h]

theorem doDetach_eq_self_of_zero (s : State P S J Sigma) (p : P) (g : Nat)
    (h : g = 0) : doDetach s p g = s := by
  simp [doDetach, h]

/-! ### FinishDrain -/

theorem doFinishDrain_eq_self_of_not_mem (s : State P S J Sigma) (p : P) (g : Nat)
    (h : g ∉ s.draining p) : doFinishDrain s p g = s := by
  simp [doFinishDrain, h]

theorem doFinishDrain_eq_self_of_zero (s : State P S J Sigma) (p : P) (g : Nat)
    (h : g = 0) : doFinishDrain s p g = s := by
  simp [doFinishDrain, h]

/-! ### Register -/

theorem doRegister_eq_self_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : s.active p ≠ g) : doRegister s p g slot = s := by
  simp [doRegister, h]

theorem doRegister_eq_self_of_zero (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : g = 0) : doRegister s p g slot = s := by
  simp [doRegister, h]

theorem doRegister_eq_self_of_occupied (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : s.owner p slot ≠ 0) : doRegister s p g slot = s := by
  simp [doRegister, h]

/-! ### Unregister -/

theorem doUnregister_eq_self_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : s.active p ≠ g) : doUnregister s p g slot = s := by
  simp [doUnregister, h]

theorem doUnregister_eq_self_of_zero (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : g = 0) : doUnregister s p g slot = s := by
  simp [doUnregister, h]

theorem doUnregister_eq_self_of_owner_ne (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : s.owner p slot ≠ g) : doUnregister s p g slot = s := by
  simp [doUnregister, h]

/-! ### Submit -/

theorem doSubmit_eq_self_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.active p ≠ g) : doSubmit s p g j = s := by
  simp [doSubmit, h]

theorem doSubmit_eq_self_of_zero (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : g = 0) : doSubmit s p g j = s := by
  simp [doSubmit, h]

theorem doSubmit_eq_self_of_plugin (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobPlugin j ≠ p) : doSubmit s p g j = s := by
  simp [doSubmit, h]

theorem doSubmit_eq_self_of_state (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j ≠ .idle) : doSubmit s p g j = s := by
  simp [doSubmit, h]

/-! ### Complete -/

theorem doComplete_eq_self_of_not_pending (s : State P S J Sigma) (j : J)
    (h : s.jobState j ≠ .pending) : doComplete s j = s := by
  simp [doComplete, h]

/-! ### Apply -/

theorem doApply_eq_self_of_ne (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : s.active p ≠ g) :
    doApply commit s p g j op = s := by
  simp [doApply, h]

theorem doApply_eq_self_of_zero (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : g = 0) :
    doApply commit s p g j op = s := by
  simp [doApply, h]

theorem doApply_eq_self_of_plugin (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : s.jobPlugin j ≠ p) :
    doApply commit s p g j op = s := by
  simp [doApply, h]

theorem doApply_eq_self_of_owner (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : s.jobOwner j ≠ g) :
    doApply commit s p g j op = s := by
  simp [doApply, h]

theorem doApply_eq_self_of_state (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : s.jobState j ≠ .done) :
    doApply commit s p g j op = s := by
  simp [doApply, h]

/-! ### ReclaimDone -/

theorem doReclaimDone_eq_self_of_zero (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : g = 0) : doReclaimDone s p g j = s := by
  simp [doReclaimDone, h]

theorem doReclaimDone_eq_self_of_plugin (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobPlugin j ≠ p) : doReclaimDone s p g j = s := by
  simp [doReclaimDone, h]

theorem doReclaimDone_eq_self_of_owner (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobOwner j ≠ g) : doReclaimDone s p g j = s := by
  simp [doReclaimDone, h]

theorem doReclaimDone_eq_self_of_state (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j ≠ .done) : doReclaimDone s p g j = s := by
  simp [doReclaimDone, h]

/-- pending 任务永不可回收（I8），即使 owner 匹配。 -/
theorem doReclaimDone_eq_self_of_pending (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.jobState j = .pending) : doReclaimDone s p g j = s := by
  simp [doReclaimDone, h]

/-! ### TryWrite -/

theorem doTryWrite_eq_self_of_ne (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) (h : s.active p ≠ g) :
    doTryWrite commit s p g op = s := by
  simp [doTryWrite, h]

theorem doTryWrite_eq_self_of_zero (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) (h : g = 0) :
    doTryWrite commit s p g op = s := by
  simp [doTryWrite, h]

/-! ### 组合形式：过期 token 的“完全无效果”总定理

这些定理把上面的守卫引理按 SPEC 的“错误 token / 错代 / 重复”场景直接组合，
结论是**整个状态**回到了原状态（不只是领域状态）。 -/

/-- 非当前活动代（含 0 与旧代）的 Detach 是恒等（I1/I7/I9）。 -/
theorem stale_detach_no_effect (s : State P S J Sigma) (p : P) (g : Nat)
    (h : s.active p ≠ g) : doDetach s p g = s :=
  doDetach_eq_self_of_ne s p g h

/-- 非当前活动代（含 0 与旧代）的 Register 是恒等（I1/I4/I9）。 -/
theorem stale_register_no_effect (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : s.active p ≠ g) : doRegister s p g slot = s :=
  doRegister_eq_self_of_ne s p g slot h

/-- 非当前活动代（含 0 与旧代）的 Unregister 是恒等；不会清新代资源（I1/I7/I9）。 -/
theorem stale_unregister_no_effect (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : s.active p ≠ g) : doUnregister s p g slot = s :=
  doUnregister_eq_self_of_ne s p g slot h

/-- 非当前活动代的 Submit 是恒等（I1/I9）。 -/
theorem stale_submit_no_effect (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (h : s.active p ≠ g) : doSubmit s p g j = s :=
  doSubmit_eq_self_of_ne s p g j h

/-- 非当前活动代的 Apply 是恒等（不写 `mem`、不消费任务；I6）。 -/
theorem stale_apply_no_effect (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : s.active p ≠ g) :
    doApply commit s p g j op = s :=
  doApply_eq_self_of_ne commit s p g j op h

/-- 非当前活动代的 TryWrite 是恒等（不写 `mem`、不改 `lastWriter`；I5/I6）。 -/
theorem stale_tryWrite_no_effect (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) (h : s.active p ≠ g) :
    doTryWrite commit s p g op = s :=
  doTryWrite_eq_self_of_ne commit s p g op h

/-- 过期 token 的 Apply 不改变领域状态（直接推论）。 -/
theorem stale_apply_mem_eq (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) (h : s.active p ≠ g) :
    (doApply commit s p g j op).mem = s.mem := by
  rw [stale_apply_no_effect commit s p g j op h]

/-- 过期 token 的 TryWrite 不改变领域状态（直接推论）。 -/
theorem stale_tryWrite_mem_eq (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) (h : s.active p ≠ g) :
    (doTryWrite commit s p g op).mem = s.mem := by
  rw [stale_tryWrite_no_effect commit s p g op h]

/-- 过期 token 的 TryWrite 不改变幽灵量 `lastWriter`。 -/
theorem stale_tryWrite_lastWriter_eq (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) (h : s.active p ≠ g) :
    (doTryWrite commit s p g op).lastWriter = s.lastWriter := by
  rw [stale_tryWrite_no_effect commit s p g op h]

/-! 订阅（Subscribe）在 SPEC §3.4 中与 Hook/Timer 共用资源槽，因此“旧代 Subscribe
无效果”就是 `register` 的过期 token 恒等律。下面给出以订阅命名的直接推论，
避免读者误以为模型漏掉了订阅。 -/

/-- 过期 token 的订阅（= Register 资源槽）无效果。 -/
theorem stale_subscribe_no_effect (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) (h : s.active p ≠ g) :
    step allowOverlap commit s (.register p g slot) = s := by
  rw [step_register, stale_register_no_effect s p g slot h]

/-- 过期 token 的退订（= Unregister 资源槽）无效果。 -/
theorem stale_unsubscribe_no_effect (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) (h : s.active p ≠ g) :
    step allowOverlap commit s (.unregister p g slot) = s := by
  rw [step_unregister, stale_unregister_no_effect s p g slot h]

/-! ## 成功调用的精确效果与框架引理 -/

/-! ### Attach：只签发新身份，不触碰资源、任务与领域状态 -/

theorem doAttach_active_of_success (allowOverlap : Bool) (s : State P S J Sigma) (p : P)
    (hg : s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅)) :
    (doAttach allowOverlap s p).active p = s.lastGen p + 1 := by
  simp [doAttach, hg]

theorem doAttach_lastGen_of_success (allowOverlap : Bool) (s : State P S J Sigma) (p : P)
    (hg : s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅)) :
    (doAttach allowOverlap s p).lastGen p = s.lastGen p + 1 := by
  simp [doAttach, hg]

theorem doAttach_lastWriter_of_success (allowOverlap : Bool) (s : State P S J Sigma) (p : P)
    (hg : s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅)) :
    (doAttach allowOverlap s p).lastWriter p = 0 := by
  simp [doAttach, hg]

/-- Attach 的框架：领域状态、资源、Draining/Dead 与任务表都不变。 -/
theorem doAttach_frame (allowOverlap : Bool) (s : State P S J Sigma) (p : P) :
    (doAttach allowOverlap s p).mem = s.mem ∧
    (doAttach allowOverlap s p).owner = s.owner ∧
    (doAttach allowOverlap s p).draining = s.draining ∧
    (doAttach allowOverlap s p).dead = s.dead ∧
    (doAttach allowOverlap s p).jobPlugin = s.jobPlugin ∧
    (doAttach allowOverlap s p).jobOwner = s.jobOwner ∧
    (doAttach allowOverlap s p).jobState = s.jobState := by
  by_cases hg : s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅) <;>
    simp [doAttach, hg]

/-! ### Detach：只清自己的资源并把自己标为 Draining -/

theorem doDetach_active_of_success (s : State P S J Sigma) (p : P) (g : Nat)
    (hg : g ≠ 0 ∧ s.active p = g) : (doDetach s p g).active p = 0 := by
  simp [doDetach, hg]

theorem doDetach_lastWriter_of_success (s : State P S J Sigma) (p : P) (g : Nat)
    (hg : g ≠ 0 ∧ s.active p = g) : (doDetach s p g).lastWriter p = 0 := by
  simp [doDetach, hg]

theorem doDetach_draining_of_success (s : State P S J Sigma) (p : P) (g : Nat)
    (hg : g ≠ 0 ∧ s.active p = g) :
    (doDetach s p g).draining p = insert g (s.draining p) := by
  simp [doDetach, hg]

theorem doDetach_owner_of_success (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (hg : g ≠ 0 ∧ s.active p = g) :
    (doDetach s p g).owner p slot = if s.owner p slot = g then 0 else s.owner p slot := by
  simp [doDetach, hg]

/-- Detach 保留任何 owner 不等于自己的槽（包括 0 与其它代次）。 -/
theorem doDetach_owner_of_owner_ne (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (h : s.owner p slot ≠ g) :
    (doDetach s p g).owner p slot = s.owner p slot := by
  by_cases hg : g ≠ 0 ∧ s.active p = g
  · simp [doDetach, hg, h]
  · simp [doDetach, hg]

theorem doDetach_owner_of_plugin_ne (s : State P S J Sigma) (p q : P) (g : Nat) (slot : S)
    (hq : q ≠ p) :
    (doDetach s p g).owner q slot = s.owner q slot := by
  by_cases hg : g ≠ 0 ∧ s.active p = g
  · simp [doDetach, hg, Function.update, hq]
  · simp [doDetach, hg]

/-- Detach 的框架：领域状态、`lastGen`、Dead 与任务表不变。 -/
theorem doDetach_frame (s : State P S J Sigma) (p : P) (g : Nat) :
    (doDetach s p g).mem = s.mem ∧
    (doDetach s p g).lastGen = s.lastGen ∧
    (doDetach s p g).dead = s.dead ∧
    (doDetach s p g).jobPlugin = s.jobPlugin ∧
    (doDetach s p g).jobOwner = s.jobOwner ∧
    (doDetach s p g).jobState = s.jobState := by
  by_cases hg : g ≠ 0 ∧ s.active p = g <;> simp [doDetach, hg]

/-! ### FinishDrain：只做 Draining → Dead -/

theorem doFinishDrain_draining_of_success (s : State P S J Sigma) (p : P) (g : Nat)
    (hg : g ≠ 0 ∧ g ∈ s.draining p) :
    (doFinishDrain s p g).draining p = (s.draining p).erase g := by
  simp [doFinishDrain, hg]

theorem doFinishDrain_dead_of_success (s : State P S J Sigma) (p : P) (g : Nat)
    (hg : g ≠ 0 ∧ g ∈ s.draining p) :
    (doFinishDrain s p g).dead p = insert g (s.dead p) := by
  simp [doFinishDrain, hg]

/-- FinishDrain 的框架：领域状态、活动代、`lastGen`、资源与任务表不变。 -/
theorem doFinishDrain_frame (s : State P S J Sigma) (p : P) (g : Nat) :
    (doFinishDrain s p g).mem = s.mem ∧
    (doFinishDrain s p g).active = s.active ∧
    (doFinishDrain s p g).lastGen = s.lastGen ∧
    (doFinishDrain s p g).owner = s.owner ∧
    (doFinishDrain s p g).jobPlugin = s.jobPlugin ∧
    (doFinishDrain s p g).jobOwner = s.jobOwner ∧
    (doFinishDrain s p g).jobState = s.jobState ∧
    (doFinishDrain s p g).lastWriter = s.lastWriter := by
  by_cases hg : g ≠ 0 ∧ g ∈ s.draining p <;> simp [doFinishDrain, hg]

/-! ### Register / Unregister：资源槽的精确效果 -/

theorem doRegister_owner_same_of_success (s : State P S J Sigma) (p : P) (g : Nat) (slot : S)
    (hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0) :
    (doRegister s p g slot).owner p slot = g := by
  simp [doRegister, hg, Function.update]

theorem doRegister_owner_of_ne_slot (s : State P S J Sigma) (p : P) (g : Nat) (slot sl : S)
    (h : sl ≠ slot) : (doRegister s p g slot).owner p sl = s.owner p sl := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0
  · simp [doRegister, hg, Function.update, h]
  · simp [doRegister, hg]

theorem doRegister_owner_of_plugin_ne (s : State P S J Sigma) (p q : P) (g : Nat)
    (slot : S) (sl : S) (h : q ≠ p) :
    (doRegister s p g slot).owner q sl = s.owner q sl := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0
  · simp [doRegister, hg, Function.update, h]
  · simp [doRegister, hg]

theorem doRegister_frame (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    (doRegister s p g slot).mem = s.mem ∧
    (doRegister s p g slot).active = s.active ∧
    (doRegister s p g slot).lastGen = s.lastGen ∧
    (doRegister s p g slot).draining = s.draining ∧
    (doRegister s p g slot).dead = s.dead ∧
    (doRegister s p g slot).jobPlugin = s.jobPlugin ∧
    (doRegister s p g slot).jobOwner = s.jobOwner ∧
    (doRegister s p g slot).jobState = s.jobState ∧
    (doRegister s p g slot).lastWriter = s.lastWriter := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0 <;> simp [doRegister, hg]

theorem doUnregister_owner_same_of_success (s : State P S J Sigma) (p : P) (g : Nat)
    (slot : S) (hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g) :
    (doUnregister s p g slot).owner p slot = 0 := by
  simp [doUnregister, hg, Function.update]

theorem doUnregister_owner_of_ne_slot (s : State P S J Sigma) (p : P) (g : Nat)
    (slot sl : S) (h : sl ≠ slot) :
    (doUnregister s p g slot).owner p sl = s.owner p sl := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g
  · simp [doUnregister, hg, Function.update, h]
  · simp [doUnregister, hg]

theorem doUnregister_owner_of_plugin_ne (s : State P S J Sigma) (p q : P) (g : Nat)
    (slot sl : S) (h : q ≠ p) :
    (doUnregister s p g slot).owner q sl = s.owner q sl := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g
  · simp [doUnregister, hg, Function.update, h]
  · simp [doUnregister, hg]

theorem doUnregister_frame (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    (doUnregister s p g slot).mem = s.mem ∧
    (doUnregister s p g slot).active = s.active ∧
    (doUnregister s p g slot).lastGen = s.lastGen ∧
    (doUnregister s p g slot).draining = s.draining ∧
    (doUnregister s p g slot).dead = s.dead ∧
    (doUnregister s p g slot).jobPlugin = s.jobPlugin ∧
    (doUnregister s p g slot).jobOwner = s.jobOwner ∧
    (doUnregister s p g slot).jobState = s.jobState ∧
    (doUnregister s p g slot).lastWriter = s.lastWriter := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g <;> simp [doUnregister, hg]

/-! ### Submit：只重置任务表的一行 -/

theorem doSubmit_jobOwner_of_success (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle) :
    (doSubmit s p g j).jobOwner j = g := by
  simp [doSubmit, hg, Function.update]

theorem doSubmit_jobState_of_success (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle) :
    (doSubmit s p g j).jobState j = .pending := by
  simp [doSubmit, hg, Function.update]

theorem doSubmit_jobOwner_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (j j' : J)
    (h : j' ≠ j) : (doSubmit s p g j).jobOwner j' = s.jobOwner j' := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle <;>
    simp [doSubmit, hg, Function.update, h]

theorem doSubmit_jobState_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (j j' : J)
    (h : j' ≠ j) : (doSubmit s p g j).jobState j' = s.jobState j' := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle <;>
    simp [doSubmit, hg, Function.update, h]

theorem doSubmit_frame (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (doSubmit s p g j).mem = s.mem ∧
    (doSubmit s p g j).active = s.active ∧
    (doSubmit s p g j).lastGen = s.lastGen ∧
    (doSubmit s p g j).draining = s.draining ∧
    (doSubmit s p g j).dead = s.dead ∧
    (doSubmit s p g j).owner = s.owner ∧
    (doSubmit s p g j).jobPlugin = s.jobPlugin ∧
    (doSubmit s p g j).lastWriter = s.lastWriter := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle <;>
    simp [doSubmit, hg]

/-! ### Complete：迟到完成只改 `jobState j` -/

theorem doComplete_jobState_of_pending (s : State P S J Sigma) (j : J)
    (h : s.jobState j = .pending) : (doComplete s j).jobState j = .done := by
  simp [doComplete, h, Function.update]

/-- Complete 的框架：除 `jobState j` 外，所有字段（含 `mem`、资源、`jobOwner`、
`lastWriter` 与其它任务的状态）逐字不变。 -/
theorem doComplete_frame (s : State P S J Sigma) (j : J) :
    (doComplete s j).mem = s.mem ∧
    (doComplete s j).active = s.active ∧
    (doComplete s j).lastGen = s.lastGen ∧
    (doComplete s j).draining = s.draining ∧
    (doComplete s j).dead = s.dead ∧
    (doComplete s j).owner = s.owner ∧
    (doComplete s j).jobPlugin = s.jobPlugin ∧
    (doComplete s j).jobOwner = s.jobOwner ∧
    (doComplete s j).lastWriter = s.lastWriter ∧
    (∀ j' : J, j' ≠ j → (doComplete s j).jobState j' = s.jobState j') := by
  by_cases hp : s.jobState j = .pending
  · have hst : doComplete s j = { s with jobState := Function.update s.jobState j .done } := by
      simp [doComplete, hp]
    rw [hst]
    refine ⟨rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl, ?_⟩
    intro j' hj'
    simp [Function.update, hj']
  · have hst : doComplete s j = s := by simp [doComplete, hp]
    rw [hst]
    exact ⟨rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl, rfl, fun _ _ => rfl⟩

/-- 迟到 Complete 不改变领域状态。 -/
theorem doComplete_mem (s : State P S J Sigma) (j : J) :
    (doComplete s j).mem = s.mem :=
  (doComplete_frame s j).1

/-- 迟到 Complete 不改变任何资源 owner。 -/
theorem doComplete_owner (s : State P S J Sigma) (j : J) :
    (doComplete s j).owner = s.owner :=
  (doComplete_frame s j).2.2.2.2.2.1

/-! ### Apply：成功时原子提交并消费任务；失败时恒等 -/

theorem doApply_mem_of_success (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op)
    (hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
      s.jobState j = .done) :
    (doApply commit s p g j op).mem = commit op s.mem := by
  simp [doApply, hg]

theorem doApply_jobOwner_of_success (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op)
    (hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
      s.jobState j = .done) :
    (doApply commit s p g j op).jobOwner j = 0 := by
  simp [doApply, hg, Function.update]

theorem doApply_jobState_of_success (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op)
    (hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
      s.jobState j = .done) :
    (doApply commit s p g j op).jobState j = .idle := by
  simp [doApply, hg, Function.update]

theorem doApply_lastWriter_of_success (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op)
    (hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
      s.jobState j = .done) :
    (doApply commit s p g j op).lastWriter p = g := by
  simp [doApply, hg, Function.update]

theorem doApply_jobOwner_of_ne (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j j' : J) (op : Op) (h : j' ≠ j) :
    (doApply commit s p g j op).jobOwner j' = s.jobOwner j' := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
    s.jobState j = .done <;> simp [doApply, hg, Function.update, h]

theorem doApply_jobState_of_ne (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j j' : J) (op : Op) (h : j' ≠ j) :
    (doApply commit s p g j op).jobState j' = s.jobState j' := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
    s.jobState j = .done <;> simp [doApply, hg, Function.update, h]

theorem doApply_frame (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    (doApply commit s p g j op).active = s.active ∧
    (doApply commit s p g j op).lastGen = s.lastGen ∧
    (doApply commit s p g j op).draining = s.draining ∧
    (doApply commit s p g j op).dead = s.dead ∧
    (doApply commit s p g j op).owner = s.owner ∧
    (doApply commit s p g j op).jobPlugin = s.jobPlugin := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
    s.jobState j = .done <;> simp [doApply, hg]

/-! ### ReclaimDone：只回收自己的 done 任务 -/

theorem doReclaimDone_jobOwner_of_success (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done) :
    (doReclaimDone s p g j).jobOwner j = 0 := by
  simp [doReclaimDone, hg, Function.update]

theorem doReclaimDone_jobState_of_success (s : State P S J Sigma) (p : P) (g : Nat) (j : J)
    (hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done) :
    (doReclaimDone s p g j).jobState j = .idle := by
  simp [doReclaimDone, hg, Function.update]

theorem doReclaimDone_jobOwner_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (j j' : J)
    (h : j' ≠ j) : (doReclaimDone s p g j).jobOwner j' = s.jobOwner j' := by
  by_cases hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done <;>
    simp [doReclaimDone, hg, Function.update, h]

theorem doReclaimDone_jobState_of_ne (s : State P S J Sigma) (p : P) (g : Nat) (j j' : J)
    (h : j' ≠ j) : (doReclaimDone s p g j).jobState j' = s.jobState j' := by
  by_cases hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done <;>
    simp [doReclaimDone, hg, Function.update, h]

/-- ReclaimDone 的框架：领域状态、资源、活动代、生命周期、`lastWriter` 都不变。 -/
theorem doReclaimDone_frame (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (doReclaimDone s p g j).mem = s.mem ∧
    (doReclaimDone s p g j).active = s.active ∧
    (doReclaimDone s p g j).lastGen = s.lastGen ∧
    (doReclaimDone s p g j).draining = s.draining ∧
    (doReclaimDone s p g j).dead = s.dead ∧
    (doReclaimDone s p g j).owner = s.owner ∧
    (doReclaimDone s p g j).jobPlugin = s.jobPlugin ∧
    (doReclaimDone s p g j).lastWriter = s.lastWriter := by
  by_cases hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done <;>
    simp [doReclaimDone, hg]

/-! ### TryWrite：只在当前代上提交并记幽灵量 -/

theorem doTryWrite_mem_of_success (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) (hg : g ≠ 0 ∧ s.active p = g) :
    (doTryWrite commit s p g op).mem = commit op s.mem := by
  simp [doTryWrite, hg]

theorem doTryWrite_lastWriter_of_success (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (p : P) (g : Nat) (op : Op) (hg : g ≠ 0 ∧ s.active p = g) :
    (doTryWrite commit s p g op).lastWriter p = g := by
  simp [doTryWrite, hg]

theorem doTryWrite_frame (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) :
    (doTryWrite commit s p g op).active = s.active ∧
    (doTryWrite commit s p g op).lastGen = s.lastGen ∧
    (doTryWrite commit s p g op).draining = s.draining ∧
    (doTryWrite commit s p g op).dead = s.dead ∧
    (doTryWrite commit s p g op).owner = s.owner ∧
    (doTryWrite commit s p g op).jobPlugin = s.jobPlugin ∧
    (doTryWrite commit s p g op).jobOwner = s.jobOwner ∧
    (doTryWrite commit s p g op).jobState = s.jobState := by
  by_cases hg : g ≠ 0 ∧ s.active p = g <;> simp [doTryWrite, hg]

/-! ## 幂等性（I7 / I9） -/

/-- 重复 Attach 是幂等的：成功挂载后 `Active(p) ≠ 0`，第二次 Attach 无效。 -/
theorem doAttach_idem (allowOverlap : Bool) (s : State P S J Sigma) (p : P) :
    doAttach allowOverlap (doAttach allowOverlap s p) p = doAttach allowOverlap s p := by
  by_cases hg : s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅)
  · have hact := doAttach_active_of_success allowOverlap s p hg
    have hne : (doAttach allowOverlap s p).active p ≠ 0 := by rw [hact]; omega
    rw [doAttach_eq_self_of_active_ne_zero allowOverlap (doAttach allowOverlap s p) p hne]
  · have hst : doAttach allowOverlap s p = s := by simp [doAttach, hg]
    rw [hst, hst]

/-- 重复 Detach 是幂等的（有效一次后 `Active(p)=0`，后续同 token 无效）。 -/
theorem doDetach_idem (s : State P S J Sigma) (p : P) (g : Nat) :
    doDetach (doDetach s p g) p g = doDetach s p g := by
  by_cases hg : g ≠ 0 ∧ s.active p = g
  · have h1 := doDetach_active_of_success s p g hg
    have hne : (doDetach s p g).active p ≠ g := by
      rw [h1]; intro h; exact hg.1 h.symm
    rw [doDetach_eq_self_of_ne (doDetach s p g) p g hne]
  · by_cases hg0 : g = 0
    · rw [doDetach_eq_self_of_zero s p g hg0, doDetach_eq_self_of_zero s p g hg0]
    · have hne : s.active p ≠ g := fun h => hg ⟨hg0, h⟩
      rw [doDetach_eq_self_of_ne s p g hne, doDetach_eq_self_of_ne s p g hne]

/-- 重复 FinishDrain 是幂等的：成功一次后 `g` 已不在 Draining。 -/
theorem doFinishDrain_idem (s : State P S J Sigma) (p : P) (g : Nat) :
    doFinishDrain (doFinishDrain s p g) p g = doFinishDrain s p g := by
  by_cases hg : g ≠ 0 ∧ g ∈ s.draining p
  · have hmem : g ∉ (doFinishDrain s p g).draining p := by
      rw [doFinishDrain_draining_of_success s p g hg]
      simp
    rw [doFinishDrain_eq_self_of_not_mem (doFinishDrain s p g) p g hmem]
  · have hst : doFinishDrain s p g = s := by
      by_cases hg0 : g = 0
      · exact doFinishDrain_eq_self_of_zero s p g hg0
      · exact doFinishDrain_eq_self_of_not_mem s p g (fun hm => hg ⟨hg0, hm⟩)
    rw [hst, hst]

/-- 对同一 token、同一槽重复 Register 是幂等的：第二次因槽已占用而无效。 -/
theorem doRegister_idem (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    doRegister (doRegister s p g slot) p g slot = doRegister s p g slot := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0
  · have hown : (doRegister s p g slot).owner p slot ≠ 0 := by
      rw [doRegister_owner_same_of_success s p g slot hg]
      exact hg.1
    rw [doRegister_eq_self_of_occupied (doRegister s p g slot) p g slot hown]
  · have hst : doRegister s p g slot = s := by
      by_cases hg0 : g = 0
      · exact doRegister_eq_self_of_zero s p g slot hg0
      · by_cases hact : s.active p = g
        · have hown : s.owner p slot ≠ 0 := fun h0 => hg ⟨hg0, hact, h0⟩
          exact doRegister_eq_self_of_occupied s p g slot hown
        · exact doRegister_eq_self_of_ne s p g slot hact
    rw [hst, hst]

/-- 对同一 token、同一槽重复 Unregister 是幂等的：第二次因槽已空而无效。 -/
theorem doUnregister_idem (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    doUnregister (doUnregister s p g slot) p g slot = doUnregister s p g slot := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g
  · have hown : (doUnregister s p g slot).owner p slot ≠ g := by
      rw [doUnregister_owner_same_of_success s p g slot hg]
      omega
    rw [doUnregister_eq_self_of_owner_ne (doUnregister s p g slot) p g slot hown]
  · have hst : doUnregister s p g slot = s := by
      by_cases hg0 : g = 0
      · exact doUnregister_eq_self_of_zero s p g slot hg0
      · by_cases hact : s.active p = g
        · have hown : s.owner p slot ≠ g := fun h0 => hg ⟨hg0, hact, h0⟩
          exact doUnregister_eq_self_of_owner_ne s p g slot hown
        · exact doUnregister_eq_self_of_ne s p g slot hact
    rw [hst, hst]

/-- 对同一任务重复 Submit 是幂等的：第二次因任务已 pending 而无效。 -/
theorem doSubmit_idem (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    doSubmit (doSubmit s p g j) p g j = doSubmit s p g j := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle
  · have hne : (doSubmit s p g j).jobState j ≠ .idle := by
      rw [doSubmit_jobState_of_success s p g j hg]
      simp
    rw [doSubmit_eq_self_of_state (doSubmit s p g j) p g j hne]
  · have hst : doSubmit s p g j = s := by
      by_cases hg0 : g = 0
      · exact doSubmit_eq_self_of_zero s p g j hg0
      · by_cases hact : s.active p = g
        · by_cases hp : s.jobPlugin j = p
          · have hstate : s.jobState j ≠ .idle := fun hi => hg ⟨hg0, hact, hp, hi⟩
            exact doSubmit_eq_self_of_state s p g j hstate
          · exact doSubmit_eq_self_of_plugin s p g j hp
        · exact doSubmit_eq_self_of_ne s p g j hact
    rw [hst, hst]

/-- 对同一任务重复 Complete 是幂等的：第二次因任务已 done 而无效。 -/
theorem doComplete_idem (s : State P S J Sigma) (j : J) :
    doComplete (doComplete s j) j = doComplete s j := by
  by_cases hp : s.jobState j = .pending
  · have hne : (doComplete s j).jobState j ≠ .pending := by
      rw [doComplete_jobState_of_pending s j hp]
      simp
    rw [doComplete_eq_self_of_not_pending (doComplete s j) j hne]
  · rw [doComplete_eq_self_of_not_pending s j hp, doComplete_eq_self_of_not_pending s j hp]

/-- 对同一任务、同一 token 重复 Apply 是幂等的：成功后任务变回 idle，不能二次提交。 -/
theorem doApply_idem (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    doApply commit (doApply commit s p g j op) p g j op = doApply commit s p g j op := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
      s.jobState j = .done
  · have hne : (doApply commit s p g j op).jobState j ≠ .done := by
      rw [doApply_jobState_of_success commit s p g j op hg]
      simp
    rw [doApply_eq_self_of_state commit (doApply commit s p g j op) p g j op hne]
  · have hst : doApply commit s p g j op = s := by
      by_cases hg0 : g = 0
      · exact doApply_eq_self_of_zero commit s p g j op hg0
      · by_cases hact : s.active p = g
        · by_cases hpl : s.jobPlugin j = p
          · by_cases hown : s.jobOwner j = g
            · have hstate : s.jobState j ≠ .done := fun hd => hg ⟨hg0, hact, hpl, hown, hd⟩
              exact doApply_eq_self_of_state commit s p g j op hstate
            · exact doApply_eq_self_of_owner commit s p g j op hown
          · exact doApply_eq_self_of_plugin commit s p g j op hpl
        · exact doApply_eq_self_of_ne commit s p g j op hact
    rw [hst, hst]

/-- 对同一 done 任务重复 ReclaimDone 是幂等的：成功后任务变回 idle（非 done）。 -/
theorem doReclaimDone_idem (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    doReclaimDone (doReclaimDone s p g j) p g j = doReclaimDone s p g j := by
  by_cases hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done
  · have hne : (doReclaimDone s p g j).jobState j ≠ .done := by
      rw [doReclaimDone_jobState_of_success s p g j hg]
      simp
    rw [doReclaimDone_eq_self_of_state (doReclaimDone s p g j) p g j hne]
  · have hst : doReclaimDone s p g j = s := by
      by_cases hg0 : g = 0
      · exact doReclaimDone_eq_self_of_zero s p g j hg0
      · by_cases hpl : s.jobPlugin j = p
        · by_cases hown : s.jobOwner j = g
          · have hstate : s.jobState j ≠ .done := fun hd => hg ⟨hg0, hpl, hown, hd⟩
            exact doReclaimDone_eq_self_of_state s p g j hstate
          · exact doReclaimDone_eq_self_of_owner s p g j hown
        · exact doReclaimDone_eq_self_of_plugin s p g j hpl
    rw [hst, hst]

/-! ## 代次与阶段的单调性（I2 / I7） -/

/-! ### `lastGen` 只增 -/

theorem doDetach_lastGen (s : State P S J Sigma) (p : P) (g : Nat) :
    (doDetach s p g).lastGen = s.lastGen := (doDetach_frame s p g).2.1

theorem doFinishDrain_lastGen (s : State P S J Sigma) (p : P) (g : Nat) :
    (doFinishDrain s p g).lastGen = s.lastGen := (doFinishDrain_frame s p g).2.2.1

theorem doRegister_lastGen (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    (doRegister s p g slot).lastGen = s.lastGen := (doRegister_frame s p g slot).2.2.1

theorem doUnregister_lastGen (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    (doUnregister s p g slot).lastGen = s.lastGen := (doUnregister_frame s p g slot).2.2.1

theorem doSubmit_lastGen (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (doSubmit s p g j).lastGen = s.lastGen := (doSubmit_frame s p g j).2.2.1

theorem doComplete_lastGen (s : State P S J Sigma) (j : J) :
    (doComplete s j).lastGen = s.lastGen := (doComplete_frame s j).2.2.1

theorem doApply_lastGen (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    (doApply commit s p g j op).lastGen = s.lastGen := (doApply_frame commit s p g j op).2.1

theorem doReclaimDone_lastGen (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    (doReclaimDone s p g j).lastGen = s.lastGen := (doReclaimDone_frame s p g j).2.2.1

theorem doTryWrite_lastGen (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) :
    (doTryWrite commit s p g op).lastGen = s.lastGen :=
  (doTryWrite_frame commit s p g op).2.1

/-- 成功的 Attach 把 `lastGen(p)` 严格增加 1。 -/
theorem doAttach_lastGen_strict (allowOverlap : Bool) (s : State P S J Sigma) (p : P)
    (hg : s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅)) :
    s.lastGen p < (doAttach allowOverlap s p).lastGen p := by
  rw [doAttach_lastGen_of_success allowOverlap s p hg]
  omega

/-- 单步不会让任何插件的 `lastGen` 减小（I2）。 -/
theorem lastGen_step_mono (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (a : Act P S J Op) (p : P) :
    s.lastGen p ≤ (step allowOverlap commit s a).lastGen p := by
  cases a with
  | attach q =>
      by_cases hg : s.active q = 0 ∧ (allowOverlap = true ∨ s.draining q = ∅)
      · by_cases hq : p = q
        · subst hq
          rw [step_attach, doAttach_lastGen_of_success allowOverlap s p hg]
          omega
        · simp [step_attach, doAttach, hg, Function.update, hq]
      · simp [step_attach, doAttach, hg]
  | detach q g => simp [doDetach_lastGen]
  | finishDrain q g => simp [doFinishDrain_lastGen]
  | register q g slot => simp [doRegister_lastGen]
  | unregister q g slot => simp [doUnregister_lastGen]
  | submit q g j => simp [doSubmit_lastGen]
  | complete j => simp [doComplete_lastGen]
  | apply q g j op => simp [doApply_lastGen]
  | reclaimDone q g j => simp [doReclaimDone_lastGen]
  | tryWrite q g op => simp [doTryWrite_lastGen]

/-- 任意有限执行的终点 `lastGen` 不小于起点（用 CSLib `MTrInv` 提升）。 -/
theorem mtr_lastGen_mono (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) (p : P) :
    s.lastGen p ≤ t.lastGen p := by
  have htr : (lts (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      allowOverlap commit).TrInv (fun u => s.lastGen p ≤ u.lastGen p) := by
    intro u a v huv hu
    have hv : v = step allowOverlap commit u a := huv
    rw [hv]
    exact le_trans hu (lastGen_step_mono allowOverlap commit u a p)
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h le_rfl

/-! ### Dead 只增；Draining/Dead 的并集只增 -/

/-- 单步不会把任何代次从 Dead 移走（I7）。 -/
theorem dead_step_mono (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (a : Act P S J Op) {p : P} {g : Nat}
    (h : g ∈ s.dead p) : g ∈ (step allowOverlap commit s a).dead p := by
  cases a with
  | attach q =>
      by_cases hg : s.active q = 0 ∧ (allowOverlap = true ∨ s.draining q = ∅) <;>
        simpa [step_attach, doAttach, hg] using h
  | detach q g0 =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 <;>
        simpa [step_detach, doDetach, hg] using h
  | finishDrain q g0 =>
      by_cases hg : g0 ≠ 0 ∧ g0 ∈ s.draining q
      · by_cases hq : q = p
        · subst hq
          have hmem : g ∈ insert g0 (s.dead q) := Finset.mem_insert_of_mem h
          simpa [step_finishDrain, doFinishDrain, hg] using hmem
        · have hpq : p ≠ q := fun h => hq h.symm
          simpa [step_finishDrain, doFinishDrain, hg, Function.update, hpq] using h
      · simpa [step_finishDrain, doFinishDrain, hg] using h
  | register q g0 slot =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.owner q slot = 0 <;>
        simpa [step_register, doRegister, hg] using h
  | unregister q g0 slot =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.owner q slot = g0 <;>
        simpa [step_unregister, doUnregister, hg] using h
  | submit q g0 j =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.jobPlugin j = q ∧ s.jobState j = .idle <;>
        simpa [step_submit, doSubmit, hg] using h
  | complete j =>
      by_cases hp : s.jobState j = .pending <;>
        simpa [step_complete, doComplete, hp] using h
  | apply q g0 j op =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.jobPlugin j = q ∧ s.jobOwner j = g0 ∧
          s.jobState j = .done <;>
        simpa [step_apply, doApply, hg] using h
  | reclaimDone q g0 j =>
      by_cases hg : g0 ≠ 0 ∧ s.jobPlugin j = q ∧ s.jobOwner j = g0 ∧ s.jobState j = .done <;>
        simpa [step_reclaimDone, doReclaimDone, hg] using h
  | tryWrite q g0 op =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 <;>
        simpa [step_tryWrite, doTryWrite, hg] using h

/-- 单步不会把代次移出 Draining/Dead 的并集：Draining 至多转入 Dead。 -/
theorem draining_or_dead_step_mono (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (a : Act P S J Op) {p : P} {g : Nat}
    (h : g ∈ s.draining p ∨ g ∈ s.dead p) :
    g ∈ (step allowOverlap commit s a).draining p ∨
      g ∈ (step allowOverlap commit s a).dead p := by
  cases a with
  | attach q =>
      by_cases hg : s.active q = 0 ∧ (allowOverlap = true ∨ s.draining q = ∅) <;>
        simpa [step_attach, doAttach, hg] using h
  | detach q g0 =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0
      · by_cases hq : q = p
        · subst hq
          rcases h with hd | hdd
          · left
            simpa [step_detach, doDetach, hg, Function.update] using
              (Finset.mem_insert_of_mem (s := s.draining q) hd)
          · right; simpa [step_detach, doDetach, hg] using hdd
        · rcases h with hd | hdd
          · left
            have hpq : p ≠ q := fun h => hq h.symm
            simpa [step_detach, doDetach, hg, Function.update, hpq] using hd
          · right; simpa [step_detach, doDetach, hg] using hdd
      · simpa [step_detach, doDetach, hg] using h
  | finishDrain q g0 =>
      by_cases hg : g0 ≠ 0 ∧ g0 ∈ s.draining q
      · by_cases hq : q = p
        · subst hq
          rcases h with hd | hdd
          · by_cases heq : g = g0
            · right
              have hmem : g ∈ insert g0 (s.dead q) := by
                rw [heq]; exact Finset.mem_insert_self g0 (s.dead q)
              simpa [step_finishDrain, doFinishDrain, hg] using hmem
            · left
              have hmem : g ∈ (s.draining q).erase g0 := Finset.mem_erase.mpr ⟨heq, hd⟩
              simpa [step_finishDrain, doFinishDrain, hg] using hmem
          · right
            have hmem : g ∈ insert g0 (s.dead q) := Finset.mem_insert_of_mem hdd
            simpa [step_finishDrain, doFinishDrain, hg] using hmem
        · rcases h with hd | hdd
          · left
            have hpq : p ≠ q := fun h => hq h.symm
            simpa [step_finishDrain, doFinishDrain, hg, Function.update, hpq] using hd
          · right
            have hpq : p ≠ q := fun h => hq h.symm
            simpa [step_finishDrain, doFinishDrain, hg, Function.update, hpq] using hdd
      · simpa [step_finishDrain, doFinishDrain, hg] using h
  | register q g0 slot =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.owner q slot = 0 <;>
        simpa [step_register, doRegister, hg] using h
  | unregister q g0 slot =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.owner q slot = g0 <;>
        simpa [step_unregister, doUnregister, hg] using h
  | submit q g0 j =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.jobPlugin j = q ∧ s.jobState j = .idle <;>
        simpa [step_submit, doSubmit, hg] using h
  | complete j =>
      by_cases hp : s.jobState j = .pending <;>
        simpa [step_complete, doComplete, hp] using h
  | apply q g0 j op =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 ∧ s.jobPlugin j = q ∧ s.jobOwner j = g0 ∧
          s.jobState j = .done <;>
        simpa [step_apply, doApply, hg] using h
  | reclaimDone q g0 j =>
      by_cases hg : g0 ≠ 0 ∧ s.jobPlugin j = q ∧ s.jobOwner j = g0 ∧ s.jobState j = .done <;>
        simpa [step_reclaimDone, doReclaimDone, hg] using h
  | tryWrite q g0 op =>
      by_cases hg : g0 ≠ 0 ∧ s.active q = g0 <;>
        simpa [step_tryWrite, doTryWrite, hg] using h

/-- 任意有限执行的终点 Dead 集合包含起点的 Dead 集合。 -/
theorem mtr_dead_mono (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) {p : P} {g : Nat}
    (hmem : g ∈ s.dead p) : g ∈ t.dead p := by
  have htr : (lts (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      allowOverlap commit).TrInv (fun u => g ∈ u.dead p) := by
    intro u a v huv hu
    have hv : v = step allowOverlap commit u a := huv
    rw [hv]
    exact dead_step_mono allowOverlap commit u a hu
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h hmem

/-- 任意有限执行的终点稳定保持 `draining ∪ dead` 的成员资格。 -/
theorem mtr_draining_or_dead_mono (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) {p : P} {g : Nat}
    (hmem : g ∈ s.draining p ∨ g ∈ s.dead p) :
    g ∈ t.draining p ∨ g ∈ t.dead p := by
  have htr : (lts (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      allowOverlap commit).TrInv
      (fun u => g ∈ u.draining p ∨ g ∈ u.dead p) := by
    intro u a v huv hu
    have hv : v = step allowOverlap commit u a := huv
    rw [hv]
    exact draining_or_dead_step_mono allowOverlap commit u a hu
  exact Cslib.LTS.mtrInv_of_trInv htr s acts t h hmem

/-- 一旦某代离开 Active（进入 Draining/Dead），任何后续有限执行中它都不会重新
成为活动代（旧代不可复活；I2/I7）。 -/
theorem retired_never_active_mtr (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) {p : P} {g : Nat}
    (hs : Inv s) (hret : g ∈ s.draining p ∨ g ∈ s.dead p) : t.active p ≠ g := by
  have ht_inv : Inv t := execution_inv allowOverlap commit h hs
  rcases mtr_draining_or_dead_mono allowOverlap commit h hret with hd | hdd
  · exact ht_inv.draining_ne_active p g hd
  · exact ht_inv.dead_ne_active p g hdd

/-- 有效 Detach 之后，旧代 `g` 在任意后续有限执行中都不会再次成为活动代。 -/
theorem detached_never_active_again (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s : State P S J Sigma} {p : P} {g : Nat} (hs : Inv s)
    (hg : g ≠ 0 ∧ s.active p = g) {acts : List (Act P S J Op)} {t : State P S J Sigma}
    (h : (lts allowOverlap commit).MTr (doDetach s p g) acts t) : t.active p ≠ g := by
  have hinv : Inv (doDetach s p g) := inv_detach hs p g
  have hmem : g ∈ (doDetach s p g).draining p := by
    rw [doDetach_draining_of_success s p g hg]
    simp
  exact retired_never_active_mtr allowOverlap commit h hinv (Or.inl hmem)

/-- 任意有限执行保持 `lastGen` 单调且不变量成立（合并入口）。 -/
theorem execution_safety (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) (hs : Inv s) :
    Inv t ∧ ∀ p, s.lastGen p ≤ t.lastGen p :=
  ⟨execution_inv allowOverlap commit h hs, fun p => mtr_lastGen_mono allowOverlap commit h p⟩

/-! ### 阶段不变与阶段秩单调（I7） -/

/-- Register 不改变任何插件的阶段（不触碰 active/draining/dead）。 -/
theorem phaseOf_doRegister (s : State P S J Sigma) (p q : P) (g h : Nat) (slot : S) :
    phaseOf (doRegister s p g slot) q h = phaseOf s q h := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0 <;>
    simp [phaseOf, doRegister, hg]

theorem phaseOf_doUnregister (s : State P S J Sigma) (p q : P) (g h : Nat) (slot : S) :
    phaseOf (doUnregister s p g slot) q h = phaseOf s q h := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g <;>
    simp [phaseOf, doUnregister, hg]

theorem phaseOf_doSubmit (s : State P S J Sigma) (p q : P) (g h : Nat) (j : J) :
    phaseOf (doSubmit s p g j) q h = phaseOf s q h := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle <;>
    simp [phaseOf, doSubmit, hg]

theorem phaseOf_doComplete (s : State P S J Sigma) (q : P) (h : Nat) (j : J) :
    phaseOf (doComplete s j) q h = phaseOf s q h := by
  by_cases hp : s.jobState j = .pending <;> simp [phaseOf, doComplete, hp]

theorem phaseOf_doApply (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p q : P) (g h : Nat) (j : J) (op : Op) :
    phaseOf (doApply commit s p g j op) q h = phaseOf s q h := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
    s.jobState j = .done <;> simp [phaseOf, doApply, hg]

theorem phaseOf_doReclaimDone (s : State P S J Sigma) (p q : P) (g h : Nat) (j : J) :
    phaseOf (doReclaimDone s p g j) q h = phaseOf s q h := by
  by_cases hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done <;>
    simp [phaseOf, doReclaimDone, hg]

theorem phaseOf_doTryWrite (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p q : P) (g h : Nat) (op : Op) :
    phaseOf (doTryWrite commit s p g op) q h = phaseOf s q h := by
  by_cases hg : g ≠ 0 ∧ s.active p = g <;> simp [phaseOf, doTryWrite, hg]

/-- 对其它插件执行 Attach 不改变本插件的阶段。 -/
theorem phaseOf_doAttach_of_ne (allowOverlap : Bool) (s : State P S J Sigma)
    (p q : P) (g : Nat) (hq : q ≠ p) :
    phaseOf (doAttach allowOverlap s q) p g = phaseOf s p g := by
  have hpq : p ≠ q := fun h => hq h.symm
  by_cases hg : s.active q = 0 ∧ (allowOverlap = true ∨ s.draining q = ∅) <;>
    simp [phaseOf, doAttach, hg, Function.update, hpq]

/-- 一个当前的活动代在单步后要么仍是活动代，要么已经进入 Draining；
不可能跳到另一个活动代，也不会直接消失。 -/
theorem active_step_of_active (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (a : Act P S J Op) (p : P) (g : Nat)
    (hact : s.active p = g) (hg0 : g ≠ 0) :
    (step allowOverlap commit s a).active p = g ∨
      g ∈ (step allowOverlap commit s a).draining p := by
  cases a with
  | attach q =>
      by_cases hq : q = p
      · subst q
        have hfail : ¬ (g = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅)) := by
          intro h; exact hg0 h.1
        left
        simp [step_attach, doAttach, hfail, hact]
      · have hpq : p ≠ q := fun h => hq h.symm
        by_cases hg : s.active q = 0 ∧ (allowOverlap = true ∨ s.draining q = ∅)
        · left; simp [step_attach, doAttach, hg, Function.update, hpq, hact]
        · left; simp [step_attach, doAttach, hg, hact]
  | detach q g0 =>
      by_cases hq : q = p
      · subst q
        by_cases hgg : g0 = g
        · subst g0
          right
          have hguard : g ≠ 0 ∧ s.active p = g := ⟨hg0, hact⟩
          rw [step_detach, doDetach_draining_of_success s p g hguard]
          simp
        · have hfail : ¬ (g0 ≠ 0 ∧ g = g0) := by
            intro h; exact hgg h.2.symm
          left
          simp [step_detach, doDetach, hfail, hact]
      · have hpq : p ≠ q := fun h => hq h.symm
        by_cases hg : g0 ≠ 0 ∧ s.active q = g0
        · left; simp [step_detach, doDetach, hg, Function.update, hpq, hact]
        · left; simp [step_detach, doDetach, hg, hact]
  | finishDrain q g0 =>
      left
      rw [step_finishDrain, (doFinishDrain_frame s q g0).2.1]
      exact hact
  | register q g0 slot =>
      left
      rw [step_register, (doRegister_frame s q g0 slot).2.1]
      exact hact
  | unregister q g0 slot =>
      left
      rw [step_unregister, (doUnregister_frame s q g0 slot).2.1]
      exact hact
  | submit q g0 j =>
      left
      rw [step_submit, (doSubmit_frame s q g0 j).2.1]
      exact hact
  | complete j =>
      left
      rw [step_complete, (doComplete_frame s j).2.1]
      exact hact
  | apply q g0 j op =>
      left
      rw [step_apply, (doApply_frame commit s q g0 j op).1]
      exact hact
  | reclaimDone q g0 j =>
      left
      rw [step_reclaimDone, (doReclaimDone_frame s q g0 j).2.1]
      exact hact
  | tryWrite q g0 op =>
      left
      rw [step_tryWrite, (doTryWrite_frame commit s q g0 op).1]
      exact hact

/-- 阶段秩单步单调：`unissued < active < draining < dead` 只会前进，不会后退。 -/
theorem phaseRank_step_mono {s : State P S J Sigma} (h : Inv s) (allowOverlap : Bool)
    (commit : Op → Sigma → Sigma) (a : Act P S J Op) (p : P) (g : Nat) :
    (phaseOf s p g).rank ≤ (phaseOf (step allowOverlap commit s a) p g).rank := by
  have ht_inv : Inv (step allowOverlap commit s a) := inv_step h allowOverlap commit a
  cases hφ : phaseOf s p g with
  | unissued => exact Nat.zero_le _
  | draining =>
      have hd := (phaseOf_eq_draining_iff h p g).mp hφ
      rcases draining_or_dead_step_mono allowOverlap commit s a (p := p) (g := g)
          (Or.inl hd) with hd' | hdd'
      · have htφ : phaseOf (step allowOverlap commit s a) p g = .draining :=
          (phaseOf_eq_draining_iff ht_inv p g).mpr hd'
        simp [htφ, Phase.rank]
      · have htφ : phaseOf (step allowOverlap commit s a) p g = .dead :=
          (phaseOf_eq_dead_iff ht_inv p g).mpr hdd'
        simp [htφ, Phase.rank]
  | dead =>
      have hdd := (phaseOf_eq_dead_iff h p g).mp hφ
      have hdd' := dead_step_mono allowOverlap commit s a hdd
      have htφ : phaseOf (step allowOverlap commit s a) p g = .dead :=
        (phaseOf_eq_dead_iff ht_inv p g).mpr hdd'
      simp [htφ, Phase.rank]
  | active =>
      have hact := (phaseOf_eq_active_iff (s := s) (p := p) (g := g)).mp hφ
      rcases active_step_of_active allowOverlap commit s a p g hact.1 hact.2 with hstay | hdr
      · have htφ : phaseOf (step allowOverlap commit s a) p g = .active :=
          (phaseOf_eq_active_iff (s := step allowOverlap commit s a) (p := p) (g := g)).mpr
            ⟨hstay, hact.2⟩
        simp [htφ, Phase.rank]
      · have htφ : phaseOf (step allowOverlap commit s a) p g = .draining :=
          (phaseOf_eq_draining_iff ht_inv p g).mpr hdr
        simp [htφ, Phase.rank]

/-- 任意有限执行保持阶段秩单调（旧代不能复活、Dead 不能回到 Draining/Active）。 -/
theorem mtr_phaseRank_mono (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) (hs : Inv s) (p : P) (g : Nat) :
    (phaseOf s p g).rank ≤ (phaseOf t p g).rank := by
  have htr : (lts (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      allowOverlap commit).TrInv
      (fun u => Inv u ∧ (phaseOf s p g).rank ≤ (phaseOf u p g).rank) := by
    intro u a v huv hu
    have hv : v = step allowOverlap commit u a := huv
    rw [hv]
    exact ⟨inv_step hu.1 allowOverlap commit a,
      le_trans hu.2 (phaseRank_step_mono hu.1 allowOverlap commit a p g)⟩
  exact (Cslib.LTS.mtrInv_of_trInv htr s acts t h ⟨hs, le_rfl⟩).2

end HotReload
