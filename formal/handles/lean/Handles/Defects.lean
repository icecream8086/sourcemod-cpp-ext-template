import Handles.Invalidation

set_option linter.unusedSectionVars false

/-!
# 缺陷版本与非空反例（SPEC §6 验收）

本文件在独立命名空间 `Handles.Defects` 中定义三个**故意错误**的变体，不改动正确
模型 `Handles.*` 的任何定义/定理：

1. `tryUseNoGen`：`TryUse` 跳过 `gen[slot] = h.gen` 相等检查（仍检查 `live`、
   `h.gen > 0` 与 epoch）。旧代句柄在槽位重绑（gen 由 1 变 2）后仍能写入 `mem`
   并污染 `lastWrite`。
2. `tryUseNoEpoch`：`TryUse` 跳过 epoch 检查（保留 live、gen 相等与 `gen > 0`）。
   `NewEpoch` 后旧 epoch 句柄仍能写入 `mem` 并污染 `lastWrite`。
3. `detachNoGen`：`Detach` 跳过 `gen[slot] = g` 匹配（保留 `live` 与 `g ≠ 0`）。
   旧代 Detach 会清掉重新绑定后的新槽位，使当前有效句柄 `h2` 失效。

每个缺陷都有一个具体小实例：`Slot = Unit`、`Op = Unit`、`Sigma = Nat`、
`commit0 _ n = n + 1`、初始 `State.init 0`。反例轨迹均从该合法初态出发，在缺陷
`LTS` 中由 `MTr` 真实可达（泛型 `*_mtr_run` 引理把 `foldl` 结果与 `MTr` 对应），
并以 `by decide`（内核归约，不引入 `native_decide`）证明具体字段值。最后一个
`#eval` 只用于在构建日志中打印反例数值，不参与任何证明。
-/

namespace Handles.Defects

open Handles

/-! ## 泛型缺陷定义 -/

section Generic

variable {Slot Sigma Op : Type*} [DecidableEq Slot]

/-! ### 缺陷 A：`TryUse` 跳过世代相等检查 -/

/-- 缺陷版有效性：跳过 `gen[slot] = h.gen`，其余条件（live、`gen > 0`、epoch）保留。 -/
abbrev validNoGen (h : Handle Slot) (s : State Slot Sigma) : Prop :=
  s.live h.slot = true ∧ 0 < h.gen ∧ s.epoch = h.epoch

/-- 缺陷版 `TryUse`：使用 `validNoGen` 作为守卫。 -/
def tryUseNoGen (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) : State Slot Sigma :=
  if validNoGen h s then
    { s with mem := commit op s.mem, lastWrite := some h }
  else s

/-- 缺陷版单步：只有 `tryUse` 分支替换为 `tryUseNoGen`。 -/
def noGenStep (commit : Op → Sigma → Sigma) (s : State Slot Sigma) :
    Act Slot Op → State Slot Sigma
  | .tryUse h op => tryUseNoGen commit s h op
  | a => step commit s a

/-- 缺陷版 LTS。 -/
def noGenLts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State Slot Sigma) (Act Slot Op) :=
  { Tr := fun s a t => t = noGenStep commit s a }

/-- 缺陷版 LTS 的任意有限执行都对应 `foldl`。 -/
theorem noGen_mtr_run (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (acts : List (Act Slot Op)) :
    (noGenLts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts
      (acts.foldl (noGenStep commit) s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL
        (lts := noGenLts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit)
        (s2 := noGenStep commit s a) rfl (ih (noGenStep commit s a))

/-! ### 缺陷 B：`TryUse` 跳过 epoch 检查 -/

/-- 缺陷版有效性：跳过 `epoch = h.epoch`，保留 live、gen 相等与 `gen > 0`。 -/
abbrev validNoEpoch (h : Handle Slot) (s : State Slot Sigma) : Prop :=
  s.live h.slot = true ∧ s.gen h.slot = h.gen ∧ 0 < h.gen

/-- 缺陷版 `TryUse`：使用 `validNoEpoch` 作为守卫。 -/
def tryUseNoEpoch (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (h : Handle Slot) (op : Op) : State Slot Sigma :=
  if validNoEpoch h s then
    { s with mem := commit op s.mem, lastWrite := some h }
  else s

/-- 缺陷版单步：只有 `tryUse` 分支替换为 `tryUseNoEpoch`。 -/
def noEpochStep (commit : Op → Sigma → Sigma) (s : State Slot Sigma) :
    Act Slot Op → State Slot Sigma
  | .tryUse h op => tryUseNoEpoch commit s h op
  | a => step commit s a

/-- 缺陷版 LTS。 -/
def noEpochLts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State Slot Sigma) (Act Slot Op) :=
  { Tr := fun s a t => t = noEpochStep commit s a }

/-- 缺陷版 LTS 的任意有限执行都对应 `foldl`。 -/
theorem noEpoch_mtr_run (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (acts : List (Act Slot Op)) :
    (noEpochLts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts
      (acts.foldl (noEpochStep commit) s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL
        (lts := noEpochLts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit)
        (s2 := noEpochStep commit s a) rfl (ih (noEpochStep commit s a))

/-! ### 缺陷 C：`Detach` 跳过世代匹配检查 -/

/-- 缺陷版 `Detach`：只检查 `live[slot] = true ∧ g ≠ 0`，**不检查** `gen[slot] = g`。 -/
def detachNoGen (s : State Slot Sigma) (slot : Slot) (g : Nat) : State Slot Sigma :=
  if s.live slot = true ∧ g ≠ 0 then
    { s with
        live := Function.update s.live slot false
        lastWrite := none }
  else s

/-- 缺陷版单步：只有 `detach` 分支替换为 `detachNoGen`。 -/
def detachNoGenStep (commit : Op → Sigma → Sigma) (s : State Slot Sigma) :
    Act Slot Op → State Slot Sigma
  | .detach slot g => detachNoGen s slot g
  | a => step commit s a

/-- 缺陷版 LTS。 -/
def detachNoGenLts (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State Slot Sigma) (Act Slot Op) :=
  { Tr := fun s a t => t = detachNoGenStep commit s a }

/-- 缺陷版 LTS 的任意有限执行都对应 `foldl`。 -/
theorem detachNoGen_mtr_run (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (acts : List (Act Slot Op)) :
    (detachNoGenLts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts
      (acts.foldl (detachNoGenStep commit) s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL
        (lts := detachNoGenLts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit)
        (s2 := detachNoGenStep commit s a) rfl (ih (detachNoGenStep commit s a))

end Generic

/-! ## 具体小实例 -/

/-- 具体状态类型：唯一槽位 `Unit`，领域状态 `Nat`。 -/
abbrev St := State Unit Nat

/-- 具体提交函数：每次提交 `mem := mem + 1`。 -/
def commit0 : Unit → Nat → Nat := fun _ n => n + 1

/-- 具体合法初态：`live = false`、`gen = 0`、`epoch = 0`、`mem = 0`、`lastWrite = none`。 -/
def init0 : St := State.init (Slot := Unit) (Sigma := Nat) (0 : Nat)

/-- 代数 1、epoch 0 的句柄（在初始状态下无效；`Bind` 后成为当前有效句柄）。 -/
def h1 : Handle Unit := { slot := (), gen := 1, epoch := 0 }

/-- 代数 2、epoch 0 的句柄（重 Bind 后成为当前有效句柄）。 -/
def h2 : Handle Unit := { slot := (), gen := 2, epoch := 0 }

/-! ## 缺陷 A（`TryUse` 漏 gen 检查）的反例

轨迹（5 步）：

```text
bind; tryUse(h1); detach(1); bind; tryUse(h1)
```

前 4 步在正确模型与缺陷模型中完全相同（都是合法操作），此时槽位存活、`gen = 2`、
`epoch = 0`、`mem = 1`。第 5 步用已过期的 `h1`（`gen = 1`）：

* 正确模型：`gen[()] = 2 ≠ 1`，`TryUse` 整个状态恒等，`mem` 仍为 1、`lastWrite`
  仍为 `none`；
* 缺陷 `tryUseNoGen`：只检查 live/epoch/`gen > 0`，全部满足，于是提交 `mem := 2`
  并把 `lastWrite` 置为 `some h1`；但 `h1` 在当前状态**无效**，因此 `Inv` 被违反。
-/

def traceNoGen : List (Act Unit Unit) :=
  [.bind (), .tryUse h1 (), .detach () 1, .bind (), .tryUse h1 ()]

def correctRunNoGen : St :=
  traceNoGen.foldl (step (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0) init0

def buggyRunNoGen : St :=
  traceNoGen.foldl (noGenStep (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0) init0

theorem correctRunNoGen_reachable :
    (lts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoGen
      correctRunNoGen :=
  mtr_run (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0 init0 traceNoGen

theorem buggyRunNoGen_reachable :
    (noGenLts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoGen
      buggyRunNoGen := by
  simpa [buggyRunNoGen] using
    noGen_mtr_run (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0 init0 traceNoGen

theorem correctRunNoGen_inv : Inv correctRunNoGen :=
  execution_inv (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0
    correctRunNoGen_reachable (init_inv (0 : Nat))

/-- 正确模型在同一轨迹上：第 5 步被拒绝，`mem` 仍为 1（只发生过第 2 步的合法提交）。 -/
theorem correctRunNoGen_mem : correctRunNoGen.mem = 1 := by decide

theorem correctRunNoGen_lastWrite : correctRunNoGen.lastWrite = none := by decide

/-- 缺陷 A 下：旧代句柄 `h1` 在第 2 次 `Bind` 之后仍写入 `mem`（从 1 变 2）。 -/
theorem buggyRunNoGen_mem : buggyRunNoGen.mem = 2 := by decide

theorem buggyRunNoGen_mem_ne : buggyRunNoGen.mem ≠ 1 := by decide

/-- 缺陷 A 下：幽灵量被过期的 `h1` 污染。 -/
theorem buggyRunNoGen_lastWrite : buggyRunNoGen.lastWrite = some h1 := by decide

theorem buggyRunNoGen_live : buggyRunNoGen.live () = true := by decide

theorem buggyRunNoGen_gen : buggyRunNoGen.gen () = 2 := by decide

theorem buggyRunNoGen_epoch : buggyRunNoGen.epoch = 0 := by decide

/-- 缺陷 A 的可达坏状态违反 `Inv`：`lastWrite = some h1`，但 `h1.gen = 1 ≠ 2 = gen[()]`。 -/
theorem buggyRunNoGen_not_inv : ¬ Inv buggyRunNoGen := by
  intro h
  have hw : buggyRunNoGen.lastWrite = some h1 := by decide
  have hv : Valid h1 buggyRunNoGen := h.lastWrite_valid h1 hw
  have hg : buggyRunNoGen.gen h1.slot = h1.gen := hv.2.1
  have hrg : buggyRunNoGen.gen () = 2 := by decide
  have h1g : h1.gen = 1 := rfl
  rw [hrg, h1g] at hg
  omega

/-- 缺陷 A 的反例汇总：缺陷 LTS 中从合法初态 5 步可达的状态确实被旧代句柄写入，
违反 `Inv`；正确模型在同一轨迹上保持 `Inv` 且 `mem = 1`、`lastWrite = none`。 -/
theorem noGen_counterexample :
    (noGenLts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoGen
        buggyRunNoGen ∧
      buggyRunNoGen.mem = 2 ∧ buggyRunNoGen.mem ≠ 1 ∧
      buggyRunNoGen.lastWrite = some h1 ∧ ¬ Inv buggyRunNoGen ∧
      (lts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoGen
        correctRunNoGen ∧
      Inv correctRunNoGen ∧
      correctRunNoGen.mem = 1 ∧ correctRunNoGen.lastWrite = none :=
  ⟨buggyRunNoGen_reachable, buggyRunNoGen_mem, buggyRunNoGen_mem_ne,
    buggyRunNoGen_lastWrite, buggyRunNoGen_not_inv,
    correctRunNoGen_reachable, correctRunNoGen_inv,
    correctRunNoGen_mem, correctRunNoGen_lastWrite⟩

/-! ## 缺陷 B（`TryUse` 漏 epoch 检查）的反例

轨迹（4 步）：

```text
bind; tryUse(h1); newEpoch; tryUse(h1)
```

前 3 步在正确模型与缺陷模型中相同，此时 `live[()] = true`、`gen[()] = 1`、
`epoch = 1`、`mem = 1`。第 4 步用旧 epoch 0 的 `h1`（其 live 与 gen 仍匹配！）：

* 正确模型：epoch 不匹配，`TryUse` 整个状态恒等，`mem` 仍为 1、`lastWrite = none`；
* 缺陷 `tryUseNoEpoch`：跳过 epoch 检查，live=true、gen 相等、`gen > 0` 全满足，
  于是提交 `mem := 2`、`lastWrite := some h1`；但 `h1.epoch = 0 ≠ 1`，因此 `h1`
  当前无效，`Inv` 被违反。
-/

def traceNoEpoch : List (Act Unit Unit) :=
  [.bind (), .tryUse h1 (), .newEpoch, .tryUse h1 ()]

def correctRunNoEpoch : St :=
  traceNoEpoch.foldl (step (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0) init0

def buggyRunNoEpoch : St :=
  traceNoEpoch.foldl (noEpochStep (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0) init0

theorem correctRunNoEpoch_reachable :
    (lts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoEpoch
      correctRunNoEpoch :=
  mtr_run (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0 init0 traceNoEpoch

theorem buggyRunNoEpoch_reachable :
    (noEpochLts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoEpoch
      buggyRunNoEpoch := by
  simpa [buggyRunNoEpoch] using
    noEpoch_mtr_run (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0 init0 traceNoEpoch

theorem correctRunNoEpoch_inv : Inv correctRunNoEpoch :=
  execution_inv (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0
    correctRunNoEpoch_reachable (init_inv (0 : Nat))

theorem correctRunNoEpoch_mem : correctRunNoEpoch.mem = 1 := by decide

theorem correctRunNoEpoch_lastWrite : correctRunNoEpoch.lastWrite = none := by decide

theorem correctRunNoEpoch_epoch : correctRunNoEpoch.epoch = 1 := by decide

/-- 缺陷 B 下：旧 epoch 句柄在 `NewEpoch` 之后仍写入 `mem`（从 1 变 2）。 -/
theorem buggyRunNoEpoch_mem : buggyRunNoEpoch.mem = 2 := by decide

theorem buggyRunNoEpoch_mem_ne : buggyRunNoEpoch.mem ≠ 1 := by decide

theorem buggyRunNoEpoch_lastWrite : buggyRunNoEpoch.lastWrite = some h1 := by decide

/-- `NewEpoch` 不改变 live/gen：句柄 `h1` 的 live 与 gen 仍匹配当前表。 -/
theorem buggyRunNoEpoch_live : buggyRunNoEpoch.live () = true := by decide

theorem buggyRunNoEpoch_gen : buggyRunNoEpoch.gen () = 1 := by decide

theorem buggyRunNoEpoch_epoch : buggyRunNoEpoch.epoch = 1 := by decide

/-- 缺陷 B 的可达坏状态违反 `Inv`：`lastWrite = some h1`，但 `h1.epoch = 0 ≠ 1`。 -/
theorem buggyRunNoEpoch_not_inv : ¬ Inv buggyRunNoEpoch := by
  intro h
  have hw : buggyRunNoEpoch.lastWrite = some h1 := by decide
  have hv : Valid h1 buggyRunNoEpoch := h.lastWrite_valid h1 hw
  have he : buggyRunNoEpoch.epoch = h1.epoch := hv.2.2.2
  have hre : buggyRunNoEpoch.epoch = 1 := by decide
  have h1e : h1.epoch = 0 := rfl
  rw [hre, h1e] at he
  omega

/-- 缺陷 B 的反例汇总：即使 live 与 gen 仍匹配，旧 epoch 句柄在缺陷模型下仍写入
`mem` 并污染 `lastWrite`，违反 `Inv`；正确模型在同一轨迹上保持 `Inv`、拒绝该调用。 -/
theorem noEpoch_counterexample :
    (noEpochLts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoEpoch
        buggyRunNoEpoch ∧
      buggyRunNoEpoch.mem = 2 ∧ buggyRunNoEpoch.mem ≠ 1 ∧
      buggyRunNoEpoch.lastWrite = some h1 ∧ ¬ Inv buggyRunNoEpoch ∧
      buggyRunNoEpoch.live () = true ∧ buggyRunNoEpoch.gen () = 1 ∧
      buggyRunNoEpoch.epoch = 1 ∧
      (lts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceNoEpoch
        correctRunNoEpoch ∧
      Inv correctRunNoEpoch ∧
      correctRunNoEpoch.mem = 1 ∧ correctRunNoEpoch.lastWrite = none :=
  ⟨buggyRunNoEpoch_reachable, buggyRunNoEpoch_mem, buggyRunNoEpoch_mem_ne,
    buggyRunNoEpoch_lastWrite, buggyRunNoEpoch_not_inv,
    buggyRunNoEpoch_live, buggyRunNoEpoch_gen, buggyRunNoEpoch_epoch,
    correctRunNoEpoch_reachable, correctRunNoEpoch_inv,
    correctRunNoEpoch_mem, correctRunNoEpoch_lastWrite⟩

/-! ## 缺陷 C（`Detach` 漏 gen 检查）的反例

轨迹（4 步）：

```text
bind; detach(1); bind; detach(1)
```

前 3 步在正确模型与缺陷模型中相同（第 2 步 `gen = 1` 与 `g = 1` 匹配，两者都
成功），此时槽位存活、`gen = 2`、`epoch = 0`，`h2 = {(), 2, 0}` 是当前有效句柄。
第 4 步是迟到的旧代 `detach(1)`：

* 正确模型：`gen[()] = 2 ≠ 1`，`Detach` 整个状态恒等；`live = true`、`h2` 仍有效；
* 缺陷 `detachNoGen`：只检查 `live = true ∧ g ≠ 0`，于是把新代槽位清成
  `live = false`；`h2` 立即失效，且 `lastWrite` 被清空。槽位仍存活时当前有效句柄
  被旧代 Detach 杀掉，直接违反 H5（旧代 Detach 不得清除新 Bind 的槽位）。
-/

def traceDetach : List (Act Unit Unit) :=
  [.bind (), .detach () 1, .bind (), .detach () 1]

def correctRunDetach : St :=
  traceDetach.foldl (step (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0) init0

def buggyRunDetach : St :=
  traceDetach.foldl (detachNoGenStep (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0) init0

theorem correctRunDetach_reachable :
    (lts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceDetach
      correctRunDetach :=
  mtr_run (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0 init0 traceDetach

theorem buggyRunDetach_reachable :
    (detachNoGenLts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceDetach
      buggyRunDetach := by
  simpa [buggyRunDetach] using
    detachNoGen_mtr_run (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0 init0 traceDetach

theorem correctRunDetach_inv : Inv correctRunDetach :=
  execution_inv (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0
    correctRunDetach_reachable (init_inv (0 : Nat))

theorem correctRunDetach_live : correctRunDetach.live () = true := by decide

theorem correctRunDetach_gen : correctRunDetach.gen () = 2 := by decide

theorem correctRunDetach_valid_h2 : Valid h2 correctRunDetach := by decide

theorem buggyRunDetach_live : buggyRunDetach.live () = false := by decide

theorem buggyRunDetach_gen : buggyRunDetach.gen () = 2 := by decide

theorem buggyRunDetach_not_valid_h2 : ¬ Valid h2 buggyRunDetach := by decide

/-- 缺陷 C 的反例汇总：正确模型下第 4 步旧代 Detach 是恒等（槽仍存活、h2 仍有效）；
缺陷 `detachNoGen` 下同一轨迹把存活的新代槽位清空，使当前有效句柄 `h2` 失效。 -/
theorem detachNoGen_counterexample :
    (detachNoGenLts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceDetach
        buggyRunDetach ∧
      correctRunDetach.live () = true ∧ correctRunDetach.gen () = 2 ∧
      (lts (Slot := Unit) (Sigma := Nat) (Op := Unit) commit0).MTr init0 traceDetach
        correctRunDetach ∧
      Inv correctRunDetach ∧
      buggyRunDetach.live () = false ∧ buggyRunDetach.gen () = 2 ∧
      Valid h2 correctRunDetach ∧ ¬ Valid h2 buggyRunDetach :=
  ⟨buggyRunDetach_reachable,
    correctRunDetach_live, correctRunDetach_gen,
    correctRunDetach_reachable, correctRunDetach_inv,
    buggyRunDetach_live, buggyRunDetach_gen,
    correctRunDetach_valid_h2, buggyRunDetach_not_valid_h2⟩

/-! ## `#eval` 摘要（只打印；证明见上面的定理） -/

#eval ("noGen: correct(mem,lastWrite) / buggy(mem,lastWrite,live,gen) = ",
  (correctRunNoGen.mem, correctRunNoGen.lastWrite),
  (buggyRunNoGen.mem, buggyRunNoGen.lastWrite, buggyRunNoGen.live (), buggyRunNoGen.gen ()))

#eval ("noEpoch: correct(mem,lastWrite,epoch) / buggy(mem,lastWrite,live,gen,epoch) = ",
  (correctRunNoEpoch.mem, correctRunNoEpoch.lastWrite, correctRunNoEpoch.epoch),
  (buggyRunNoEpoch.mem, buggyRunNoEpoch.lastWrite, buggyRunNoEpoch.live (),
    buggyRunNoEpoch.gen (), buggyRunNoEpoch.epoch))

#eval ("detachNoGen: correct(live,gen,valid h2) / buggy(live,gen,valid h2) = ",
  (correctRunDetach.live (), correctRunDetach.gen (),
    decide (Valid h2 correctRunDetach)),
  (buggyRunDetach.live (), buggyRunDetach.gen (),
    decide (Valid h2 buggyRunDetach)))

end Handles.Defects
