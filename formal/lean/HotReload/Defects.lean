import HotReload.Safety

-- 通用缺陷引理与正确模型使用同一组类型参数/可判定实例。
set_option linter.unusedSectionVars false

/-!
# 缺陷版本与反例（非空性证据）

正确模型的所有定理都只声明 `HotReload.*` 的 `doX`/`step`/`lts`，本文件在独立
namespace 中定义两个**故意错误**的变体，不改动正确模型：

1. `buggyApply` 的 Apply 守卫漏掉 `Active(p)=g` 检查（其余 jobPlugin/jobOwner/
   done 检查保留）。在具体实例 `P=S=J=Op=Unit, Sigma=Nat, commit n = n+1`、
   `AllowOverlap=true` 上，动作序列
   `attach, submit(1), complete, detach(1), attach, apply(1)` 中旧代 `1` 在
   新代 `2` 已活动时仍提交成功：写入了领域状态、置 `lastWriter=1`，从而违反
   I5（`writer_current`），也直接反驳了“旧代 Apply 无效果”。
2. `buggyUnregister` 漏掉 Active 与 owner 匹配检查，只清“当前非空”的槽。
   上述序列先 attach(1)→detach(1)→attach(2)→register(2)，再用旧 token `1`
   调 `unregister`，会清掉新代 `2` 的资源。这个缺陷不一定会使 `Inv` 为假
   （槽被清空后 owner 仍为 0，I3 仍成立），但它直接违反 I3/I9 的迁移性质
   “旧代 token 不能清掉新代资源”，由 `buggy_unregister_clears_new` 证明。

所有具体值等式用 `decide`（内核归约，不引入 `native_decide` 的额外公理）
或 `#eval` 展示。正确模型在同一动作序列上保持 `Inv` 且 `mem` 不变，见
`correctRun_*` 与 `buggyRun_*` 的对照。
-/

namespace HotReload.Defects

open HotReload

/-! ## 缺陷 A：Apply 跳过 Active 检查 -/

section Generic

variable {P S J Op Sigma : Type*}
variable [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-- 缺陷版 Apply：**故意**漏掉 `s.active p = g`，只检查 jobPlugin/jobOwner/done。 -/
def buggyApply (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) : State P S J Sigma :=
  if g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done then
    { s with
        mem := commit op s.mem
        jobOwner := Function.update s.jobOwner j 0
        jobState := Function.update s.jobState j .idle
        lastWriter := Function.update s.lastWriter p g }
  else s

/-- 缺陷版单步：只有 Apply 分支替换为 `buggyApply`，其余同正确核心。 -/
def buggyApplyStep (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) : Act P S J Op → State P S J Sigma
  | .apply p g j op => buggyApply commit s p g j op
  | a => step allowOverlap commit s a

/-- 缺陷版 LTS。 -/
def buggyApplyLts (allowOverlap : Bool) (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State P S J Sigma) (Act P S J Op) :=
  { Tr := fun s a t => t = buggyApplyStep allowOverlap commit s a }

/-- 缺陷版 LTS 的任意有限执行也对应 `foldl`。 -/
theorem buggyApply_mtr_run (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (acts : List (Act P S J Op)) :
    (buggyApplyLts allowOverlap commit).MTr s acts
      (acts.foldl (buggyApplyStep allowOverlap commit) s) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL (lts := buggyApplyLts allowOverlap commit)
        (s2 := buggyApplyStep allowOverlap commit s a) rfl
        (ih (buggyApplyStep allowOverlap commit s a))

end Generic

/-! ## 具体实例：`Unit` 插件/槽/任务/操作，`Nat` 领域状态，`commit n = n+1` -/

/-- 具体状态类型。 -/
abbrev St0 := State Unit Unit Unit Nat

/-- 具体提交函数：每次提交 `mem := mem + 1`。 -/
def commit0 : Unit → Nat → Nat := fun _ n => n + 1

/-- 具体初始状态：`mem=0`，唯一任务属于唯一插件，其余表清空。 -/
def init0 : St0 := State.init (mem := 0) (jobPlugin := fun _ => ())

/-- 缺陷 A 的反例轨迹（6 步）：
attach(1), submit(job,1), complete(job), detach(1), attach(2), apply(job 属于旧代 1)。

注意 `allowOverlap=true`，第 5 步在旧代 1 仍 Draining 时挂载新代 2。 -/
def traceApply : List (Act Unit Unit Unit Unit) :=
  [.attach (), .submit () 1 (), .complete (), .detach () 1, .attach (),
    .apply () 1 () ()]

/-- 正确模型在同一轨迹上的终点。 -/
def correctRun : St0 := List.foldl (step true commit0) init0 traceApply

/-- 缺陷 A 模型在同一轨迹上的终点。 -/
def buggyRun : St0 := List.foldl (buggyApplyStep true commit0) init0 traceApply

/-- 6 步轨迹在缺陷 A 的 LTS 中真实可达。 -/
theorem buggyRun_reachable :
    (buggyApplyLts (P := Unit) (S := Unit) (J := Unit) (Op := Unit)
      true commit0).MTr init0 traceApply buggyRun := by
  simpa [buggyRun] using
    (buggyApply_mtr_run (P := Unit) (S := Unit) (J := Unit) (Op := Unit) (Sigma := Nat)
      true commit0 init0 traceApply)

/-- 缺陷 A 下第 6 步 Apply 确实成功写入：`mem` 从 0 变成 1。 -/
theorem buggyRun_mem : buggyRun.mem = 1 := by decide

/-- 缺陷 A 下第 6 步 Apply 时的活动代仍是 2（旧代 1 已 Detach）。 -/
theorem buggyRun_active : buggyRun.active () = 2 := by decide

/-- 缺陷 A 下旧代 Apply 把幽灵量 `lastWriter` 置为 1（而不是 0 或活动代 2）。 -/
theorem buggyRun_lastWriter : buggyRun.lastWriter () = 1 := by decide

/-- 缺陷 A 下旧代 Apply 还消费了旧任务（变回 idle）。 -/
theorem buggyRun_jobState : buggyRun.jobState () = .idle := by decide

/-- I5（WriterCurrent）在缺陷 A 下被违反，因此 `Inv` 不成立。 -/
theorem buggyRun_not_inv : ¬ Inv buggyRun := by
  intro h
  have hw := h.writer_current ()
  rw [buggyRun_lastWriter, buggyRun_active] at hw
  rcases hw with h0 | h1 <;> omega

/-- 汇总：缺陷 A 存在真实可达的坏状态，它既违反 I5，又是旧代写入领域状态的反例。 -/
theorem buggy_apply_counterexample :
    (buggyApplyLts (P := Unit) (S := Unit) (J := Unit) (Op := Unit)
      true commit0).MTr init0 traceApply buggyRun ∧
    buggyRun.mem = 1 ∧ buggyRun.mem ≠ 0 ∧
    buggyRun.active () = 2 ∧ buggyRun.lastWriter () = 1 ∧
    ¬ Inv buggyRun := by
  refine ⟨buggyRun_reachable, buggyRun_mem, by decide, buggyRun_active,
    buggyRun_lastWriter, buggyRun_not_inv⟩

/-- 正确模型在同一轨迹上保持不变量。 -/
theorem correctRun_inv : Inv correctRun := by
  have h := mtr_run (P := Unit) (S := Unit) (J := Unit) (Op := Unit) (Sigma := Nat)
    true commit0 init0 traceApply
  exact execution_inv true commit0 h (Inv.init_inv 0 (fun _ => ()))

/-- 正确模型对同一过期 Apply 不写 `mem`、不置旧 `lastWriter`、不消费旧任务。 -/
theorem correctRun_unchanged :
    correctRun.mem = 0 ∧ correctRun.lastWriter () = 0 ∧
    correctRun.jobOwner () = 1 ∧ correctRun.jobState () = .done := by
  decide

/-! ## 缺陷 B：Unregister 跳过 Active 与 owner 匹配检查 -/

section GenericBuggyUnreg

variable {P S J Op Sigma : Type*}
variable [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-- 缺陷版 Unregister：**故意**只要槽非空就清掉，完全不看调用 token 与当前 owner。 -/
def buggyUnregister (s : State P S J Sigma) (p : P) (slot : S) :
    State P S J Sigma :=
  if s.owner p slot ≠ 0 then
    { s with owner := Function.update s.owner p (Function.update (s.owner p) slot 0) }
  else s

/-- 缺陷版单步：只有 Unregister 分支替换为 `buggyUnregister`，其余同正确核心。 -/
def buggyUnregisterStep (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) : Act P S J Op → State P S J Sigma
  | .unregister p _g slot => buggyUnregister s p slot
  | a => step allowOverlap commit s a

end GenericBuggyUnreg

/-- 先正确执行 attach(1), detach(1), attach(2), register(2)，得到新代 2 拥有资源的
不变状态。 -/
def traceResource : List (Act Unit Unit Unit Unit) :=
  [.attach (), .detach () 1, .attach (), .register () 2 ()]

/-- 上述 4 步后的状态（合法、可达、满足 `Inv`）。 -/
def resourceState : St0 := List.foldl (step true commit0) init0 traceResource

theorem resourceState_reachable :
    (lts (P := Unit) (S := Unit) (J := Unit) (Op := Unit) (Sigma := Nat)
      true commit0).MTr init0 traceResource resourceState :=
  mtr_run true commit0 init0 traceResource

theorem resourceState_inv : Inv resourceState :=
  execution_inv true commit0 resourceState_reachable (Inv.init_inv 0 (fun _ => ()))

/-- 资源状态中活动代是 2。 -/
theorem resourceState_active : resourceState.active () = 2 := by decide

/-- 资源槽当前属于新代 2。 -/
theorem resourceState_owner : resourceState.owner () () = 2 := by decide

/-- 正确核心用旧 token 1 注销新代 2 的槽：无效，槽仍属于 2。 -/
theorem correct_unregister_keeps_new :
    (doUnregister resourceState () 1 ()).owner () () = 2 := by decide

/-- 缺陷 B 下旧 token 1 的同一个调用却把新代 2 的槽清成 0。 -/
theorem buggy_unregister_clears_new :
    (buggyUnregister resourceState () ()).owner () () = 0 := by decide

/-- 缺陷 B 的反例：存在满足 `Inv` 的可达状态，其槽由活动代 2 拥有，而旧 token 1
的（缺陷版）注销把该槽清掉。直接否定 I3/I9 的“旧 token 不能清新代资源”。 -/
theorem buggy_unregister_counterexample :
    Inv resourceState ∧ resourceState.active () = 2 ∧
    resourceState.owner () () = 2 ∧
    (buggyUnregister resourceState () ()).owner () () = 0 :=
  ⟨resourceState_inv, resourceState_active, resourceState_owner,
    buggy_unregister_clears_new⟩

/-! ## `#eval` 摘要（编译时打印；不是证明，证明见上面的定理） -/

#eval ("correct(mem,lastWriter,jobState) = ",
  (correctRun.mem, correctRun.lastWriter (), correctRun.jobState ()))
#eval ("buggyApply(mem,active,lastWriter,jobState) = ",
  (buggyRun.mem, buggyRun.active (), buggyRun.lastWriter (), buggyRun.jobState ()))
#eval ("resource(active,owner) / correctUnreg / buggyUnreg = ",
  (resourceState.active (), resourceState.owner () (),
    (doUnregister resourceState () 1 ()).owner () (),
    (buggyUnregister resourceState () ()).owner () ()))

end HotReload.Defects
