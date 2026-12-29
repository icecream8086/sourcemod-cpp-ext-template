import Cslib.Foundations.Semantics.LTS.Basic

/-!
# 世代句柄与回合 epoch 的核心模型（`formal/handles/SPEC.md` §2–§3）

本文件是 `formal/handles/SPEC.md` 的 Lean 4 + CSLib 抽象模型。它**不是** C++ 实现，
也不建模引擎对象、SourceMod VM、线程或内存模型；它只建模 SPEC 中的槽位表、世代、
回合 epoch、纯提交函数与幽灵量 `lastWrite`。

参数化：

* `Slot`：槽位键，只要求 `DecidableEq`（不假定非空或有限）；
* `Sigma`：领域持久状态，完全抽象；
* `Op`：提交操作，可以为空类型；
* `commit : Op → Sigma → Sigma`：任意纯全函数（不假定领域不变量）。

`Handle Slot` 是 `{ slot : Slot, gen : Nat, epoch : Nat }`。所有动作都是**全函数**
`State → State`：守卫成立时按 SPEC 更新，否则原样返回（stutter）。因此任意动作
序列（包括任意无效调用）都有定义，LTS 的转移关系取 `t = step commit s a`。
-/

namespace Handles

/-- 内核签发的世代句柄：槽位、世代（`> 0` 时有效）与签发时的 epoch。 -/
structure Handle (Slot : Type*) where
  slot : Slot
  gen : Nat
  epoch : Nat
  deriving DecidableEq, Repr

/-- 抽象状态：`live`、`gen`、`epoch`、领域状态 `mem`，以及验证/诊断幽灵量
`lastWrite`（不参与任何业务守卫；只被成功的 `TryUse` 设置，被生命周期动作清空）。 -/
structure State (Slot Sigma : Type*) where
  live : Slot → Bool
  gen : Slot → Nat
  epoch : Nat
  mem : Sigma
  lastWrite : Option (Handle Slot)

/-- 初始状态：所有槽位为空、`gen` 全为 0、`epoch = 0`、`lastWrite = none`；领域
状态由调用者给出。 -/
def State.init {Slot Sigma : Type*} (mem : Sigma) : State Slot Sigma where
  live := fun _ => false
  gen := fun _ => 0
  epoch := 0
  mem := mem
  lastWrite := none

variable {Slot Sigma Op : Type*} [DecidableEq Slot]

/-- 有效谓词（SPEC §2）：`live[slot] ∧ gen[slot] = h.gen ∧ h.gen > 0 ∧ epoch = h.epoch`。 -/
def Valid (h : Handle Slot) (s : State Slot Sigma) : Prop :=
  s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen ∧ s.epoch = h.epoch

/-- `Valid` 的可判定实例（供 `tryUse` 的 `if` 与具体小实例上的 `decide` 使用）。 -/
instance decidableValid (h : Handle Slot) (s : State Slot Sigma) : Decidable (Valid h s) := by
  unfold Valid
  infer_instance

/-! ## 动作全函数（SPEC §3） -/

/-- `Bind(slot)`：仅当槽位为空（`live[slot] = false`）时成功：`live[slot] := true`、
`gen[slot] := gen[slot] + 1`、`lastWrite := none`。槽位仍存活时**整个状态不变**
（不静默覆盖、不签发下一代）。 -/
def bind (s : State Slot Sigma) (slot : Slot) : State Slot Sigma :=
  if s.live slot = false then
    { s with
        live := Function.update s.live slot true
        gen := Function.update s.gen slot (s.gen slot + 1)
        lastWrite := none }
  else s

/-- `Detach(slot, g)`：仅当 `live[slot] = true ∧ gen[slot] = g` 且 `g ≠ 0` 时成功：
`live[slot] := false`、`lastWrite := none`；`gen`、`epoch`、`mem` 与其他槽不变。
`g ≠ 0` 在可达状态上由不变量 `live ⇒ gen > 0` 自动成立，这里显式写出是为了让
“0 永不 Detach” 对任意状态（包括不可达状态）都成立。失败时整个状态不变。 -/
def detach (s : State Slot Sigma) (slot : Slot) (g : Nat) : State Slot Sigma :=
  if s.live slot = true ∧ s.gen slot = g ∧ g ≠ 0 then
    { s with
        live := Function.update s.live slot false
        lastWrite := none }
  else s

/-- `NewEpoch()`：`epoch := epoch + 1`、`lastWrite := none`；`live`、`gen`、`mem`
不变。 -/
def newEpoch (s : State Slot Sigma) : State Slot Sigma :=
  { s with epoch := s.epoch + 1, lastWrite := none }

/-- `TryUse(h, op)`（迟到异步完成也在主线程安全点调用它）：仅当 `Valid h s` 时
`mem := commit op mem`、`lastWrite := some h`；否则整个状态恒等（不调用 `commit`、
不改任何字段）。 -/
def tryUse (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) : State Slot Sigma :=
  if Valid h s then
    { s with
        mem := commit op s.mem
        lastWrite := some h }
  else s

/-- `HandleOf(slot)`：纯读。`live[slot] = true` 时返回
`{ slot := slot, gen := gen[slot], epoch := epoch }`，否则返回 `none`。不检查
`gen > 0`；在不变量下 `live ⇒ gen > 0`，所以成功返回值必满足 `Valid`。 -/
def handleOf (s : State Slot Sigma) (slot : Slot) : Option (Handle Slot) :=
  if s.live slot = true then
    some { slot := slot, gen := s.gen slot, epoch := s.epoch }
  else none

/-! ## 动作标签、单步分派、LTS 与有限执行 -/

/-- 所有核心动作标签。`tryUse` 的参数是 `(h, op)`，携带原始句柄（不重新按槽位
拼装句柄）。 -/
inductive Act (Slot Op : Type*) where
  | bind (slot : Slot)
  | detach (slot : Slot) (gen : Nat)
  | newEpoch
  | tryUse (h : Handle Slot) (op : Op)

/-- 单步全函数：把动作分派到对应的 `bind`/`detach`/`newEpoch`/`tryUse`。 -/
def step (commit : Op → Sigma → Sigma) (s : State Slot Sigma) :
    Act Slot Op → State Slot Sigma
  | .bind slot => bind s slot
  | .detach slot g => detach s slot g
  | .newEpoch => newEpoch s
  | .tryUse h op => tryUse commit s h op

/-- 核心动作系统的标记迁移系统（`Cslib.LTS`）：标签是 `Act`，转移是执行全函数
`step` 后的状态。 -/
def lts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State Slot Sigma) (Act Slot Op) :=
  { Tr := fun s a t => t = step commit s a }

/-- 顺序执行一个动作列表（`foldl`）。 -/
def run (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (acts : List (Act Slot Op)) : State Slot Sigma :=
  acts.foldl (step commit) s

/-- 从一个状态出发到终点 `t` 的可达关系（存在有限动作列表）。 -/
def Reachable (commit : Op → Sigma → Sigma) (s0 t : State Slot Sigma) : Prop :=
  ∃ acts : List (Act Slot Op), (lts commit).MTr s0 acts t

/-- 任意动作列表都对应 CSLib `MTr` 的一步，终点为 `run` 的结果。 -/
theorem mtr_run (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (acts : List (Act Slot Op)) :
    (lts commit).MTr s acts (run commit s acts) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL (lts := lts commit)
        (s2 := step commit s a) rfl (ih (step commit s a))

/-- `MTr` 的终点等于对动作列表做 `foldl` 的结果（确定性模型）。 -/
theorem mtr_eq_run (commit : Op → Sigma → Sigma)
    {s t : State Slot Sigma} {acts : List (Act Slot Op)}
    (h : (lts commit).MTr s acts t) : t = run commit s acts := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [run] using ih

/-- 任意有限可达状态等于某个动作列表的 `foldl`。 -/
theorem reachable_iff_exists_run (commit : Op → Sigma → Sigma)
    {s0 t : State Slot Sigma} :
    Reachable commit s0 t ↔ ∃ acts : List (Act Slot Op), t = run commit s0 acts := by
  constructor
  · rintro ⟨acts, h⟩
    exact ⟨acts, mtr_eq_run commit h⟩
  · rintro ⟨acts, rfl⟩
    exact ⟨acts, mtr_run commit s0 acts⟩

end Handles
