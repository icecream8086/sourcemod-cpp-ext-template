import Cslib.Foundations.Semantics.LTS.Basic

/-!
# 热重载会话核心：状态与迁移

本文件是 `formal/hot-reload/SPEC.md` 的 Lean 4 抽象模型（第 2、3 节）。
它**不是** C++ 实现，也不建模引擎 Hook、SourceMod VM、线程或内存模型；它只建模
SPEC 中的抽象表、代次/令牌守卫与纯提交函数。

参数化：

* `P`：`PluginId`，可独立热重载的插件身份；
* `S`：`Slot`，插件内资源槽（Hook/Timer/订阅等共用同一命名空间）；
* `J`：`Job`，有界任务槽；
* `Op`：提交操作，可为空类型（对应 SPEC 的“op 可为空”）；
* `Sigma`：领域持久状态，完全抽象，只有纯函数 `commit : Op → Sigma → Sigma` 能改写它。

`AllowOverlap : Bool` 是策略参数，只影响 `Attach` 的前置条件。

每个动作都是一个**全函数** `doX : State → State`：守卫成立时按 SPEC 更新，否则原样
返回（stutter）。因此任意动作序列都有定义，LTS 的转移关系取 `t = step s a`。
“无效调用无副作用”在证明中表现为相应动作函数退化为恒等。
-/

namespace HotReload

/-! ## 会话阶段与任务状态 -/

/-- 一个代次可能处于的阶段。`unissued` 不是 SPEC 中的会话阶段，而是模型对
“尚未签发的代次（0 或大于 lastGen）”的标记，便于陈述阶段单调性。 -/
inductive Phase where
  | unissued
  | active
  | draining
  | dead
  deriving DecidableEq, Repr, Inhabited

/-- 阶段的全序秩：`unissued < active < draining < dead`。 -/
def Phase.rank : Phase → Nat
  | .unissued => 0
  | .active => 1
  | .draining => 2
  | .dead => 3

inductive JobState where
  | idle
  | pending
  | done
  deriving DecidableEq, Repr, Inhabited

/-! ## 抽象状态

`owner p slot` 是 `owner[p,slot] ∈ Gen ∪ {0}`；`active p` 是 `Active(p)`；
`lastGen p` 是 `lastGen(p)`；`draining p` / `dead p` 是处于 Draining / Dead 的
代次集合（0 永不出现）；`jobOwner`、`jobState` 是任务表；`jobPlugin` 是任务的
静态归属（SPEC 中没有任何迁移改写它）。

`lastWriter` 是验证/诊断用的**幽灵量**：它不参与任何守卫，只被 Attach/Detach 清零，
被成功的 Apply/TryWrite 置为提交代。幽灵量放在状态里只是为了做归纳证明。
-/
structure State (P S J Sigma : Type*) where
  mem : Sigma
  active : P → Nat
  lastGen : P → Nat
  draining : P → Finset Nat
  dead : P → Finset Nat
  owner : P → S → Nat
  jobPlugin : J → P
  jobOwner : J → Nat
  jobState : J → JobState
  lastWriter : P → Nat

/-- 初始状态：没有任何已签发代次、资源或任务记录；领域状态由调用者给出，
任务到插件的静态归属也由调用者给出。 -/
def State.init {P S J Sigma : Type*} (mem : Sigma) (jobPlugin : J → P) :
    State P S J Sigma where
  mem := mem
  active := fun _ => 0
  lastGen := fun _ => 0
  draining := fun _ => ∅
  dead := fun _ => ∅
  owner := fun _ _ => 0
  jobPlugin := jobPlugin
  jobOwner := fun _ => 0
  jobState := fun _ => .idle
  lastWriter := fun _ => 0

variable {P S J Op Sigma : Type*}
variable [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-! ## 动作函数（SPEC §3） -/

/-- `Attach(p)`：仅当 `Active(p)=0`，且在 `AllowOverlap=false` 时没有 Draining
会话，才签发 `g' = lastGen(p)+1` 作为新的活动代，并把 `lastWriter(p)` 清 0。 -/
def doAttach (allowOverlap : Bool) (s : State P S J Sigma) (p : P) : State P S J Sigma :=
  if s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅) then
    let g' := s.lastGen p + 1
    { s with
        active := Function.update s.active p g'
        lastGen := Function.update s.lastGen p g'
        lastWriter := Function.update s.lastWriter p 0 }
  else s

/-- `Detach(p,g)`：仅当 `g ≠ 0` 且 `Active(p)=g` 时生效。清 `Active(p)` 与
`lastWriter(p)`，只清 `owner[p,·]=g` 的槽（保留其他代次），并把 `g` 记为
Draining；任务记录与领域状态不动。 -/
def doDetach (s : State P S J Sigma) (p : P) (g : Nat) : State P S J Sigma :=
  if g ≠ 0 ∧ s.active p = g then
    { s with
        active := Function.update s.active p 0
        lastWriter := Function.update s.lastWriter p 0
        draining := Function.update s.draining p (insert g (s.draining p))
        owner := Function.update s.owner p
          (fun slot => if s.owner p slot = g then 0 else s.owner p slot) }
  else s

/-- `FinishDrain(p,g)`：仅当 `g` 是 `p` 的 Draining 代次时把 `g` 移到 Dead。 -/
def doFinishDrain (s : State P S J Sigma) (p : P) (g : Nat) : State P S J Sigma :=
  if g ≠ 0 ∧ g ∈ s.draining p then
    { s with
        draining := Function.update s.draining p ((s.draining p).erase g)
        dead := Function.update s.dead p (insert g (s.dead p)) }
  else s

/-- `Register(p,g,slot)`：仅当 `g` 非 0、`Active(p)=g` 且槽为空时占用槽。 -/
def doRegister (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    State P S J Sigma :=
  if g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0 then
    { s with owner := Function.update s.owner p (Function.update (s.owner p) slot g) }
  else s

/-- `Unregister(p,g,slot)`：仅当 `g` 非 0、`Active(p)=g` 且槽属于 `g` 时清空槽。 -/
def doUnregister (s : State P S J Sigma) (p : P) (g : Nat) (slot : S) :
    State P S J Sigma :=
  if g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g then
    { s with owner := Function.update s.owner p (Function.update (s.owner p) slot 0) }
  else s

/-- `Submit(p,g,j)`：仅当 `g` 非 0、`Active(p)=g`、`jobPlugin(j)=p` 且任务空闲时，
把任务置为 `pending`，目标代次记为 `g`。 -/
def doSubmit (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    State P S J Sigma :=
  if g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle then
    { s with
        jobOwner := Function.update s.jobOwner j g
        jobState := Function.update s.jobState j .pending }
  else s

/-- `Complete(j)`：worker 完成事件。仅当 `pending` 时改为 `done`，保留
`jobOwner`；不检查令牌，也不触碰领域状态或资源表。 -/
def doComplete (s : State P S J Sigma) (j : J) : State P S J Sigma :=
  if s.jobState j = .pending then
    { s with jobState := Function.update s.jobState j .done }
  else s

/-- `Apply(p,g,j,op)`：仅当 `g` 非 0、`Active(p)=g`、`jobPlugin(j)=p`、
`jobOwner(j)=g`、`jobState(j)=done` 同时成立时，原子地提交 `op`、把任务清回
`idle`、owner 清 0，并把 `lastWriter(p)` 置为 `g`。 -/
def doApply (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) : State P S J Sigma :=
  if g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
      s.jobState j = .done then
    { s with
        mem := commit op s.mem
        jobOwner := Function.update s.jobOwner j 0
        jobState := Function.update s.jobState j .idle
        lastWriter := Function.update s.lastWriter p g }
  else s

/-- `ReclaimDone(p,g,j)`：仅当 `g` 非 0、`jobPlugin(j)=p`、`jobOwner(j)=g` 且
`jobState(j)=done` 时把任务清回 `idle`、owner 清 0。pending 永不可回收。 -/
def doReclaimDone (s : State P S J Sigma) (p : P) (g : Nat) (j : J) :
    State P S J Sigma :=
  if g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done then
    { s with
        jobOwner := Function.update s.jobOwner j 0
        jobState := Function.update s.jobState j .idle }
  else s

/-- `TryWrite(p,g,op)`：仅当 `g` 非 0 且 `Active(p)=g` 时提交 `op` 并记
`lastWriter(p)=g`；否则完全无效果。 -/
def doTryWrite (commit : Op → Sigma → Sigma) (s : State P S J Sigma)
    (p : P) (g : Nat) (op : Op) : State P S J Sigma :=
  if g ≠ 0 ∧ s.active p = g then
    { s with
        mem := commit op s.mem
        lastWriter := Function.update s.lastWriter p g }
  else s

/-! ## 动作标签与 LTS -/

/-- 所有核心动作。`subscribe`/`unsubscribe` 不是独立迁移：SPEC 中的订阅与
Hook/Timer 一样是资源槽，经 `register`/`unregister` 守卫。 -/
inductive Act (P S J Op : Type*) where
  | attach (p : P)
  | detach (p : P) (g : Nat)
  | finishDrain (p : P) (g : Nat)
  | register (p : P) (g : Nat) (slot : S)
  | unregister (p : P) (g : Nat) (slot : S)
  | submit (p : P) (g : Nat) (j : J)
  | complete (j : J)
  | apply (p : P) (g : Nat) (j : J) (op : Op)
  | reclaimDone (p : P) (g : Nat) (j : J)
  | tryWrite (p : P) (g : Nat) (op : Op)
  deriving DecidableEq, Repr, Inhabited

/-- 单步全函数：把动作分派到对应的 `doX`。 -/
def step (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) : Act P S J Op → State P S J Sigma
  | .attach p => doAttach allowOverlap s p
  | .detach p g => doDetach s p g
  | .finishDrain p g => doFinishDrain s p g
  | .register p g slot => doRegister s p g slot
  | .unregister p g slot => doUnregister s p g slot
  | .submit p g j => doSubmit s p g j
  | .complete j => doComplete s j
  | .apply p g j op => doApply commit s p g j op
  | .reclaimDone p g j => doReclaimDone s p g j
  | .tryWrite p g op => doTryWrite commit s p g op

/-- 热重载核心的标记迁移系统：标签是动作，转移是“执行该全函数后的状态”。 -/
def lts (allowOverlap : Bool) (commit : Op → Sigma → Sigma) :
    Cslib.LTS (State P S J Sigma) (Act P S J Op) :=
  { Tr := fun s a t => t = step allowOverlap commit s a }

/-- 顺序执行一个动作列表（`foldl`）。 -/
def run (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (acts : List (Act P S J Op)) : State P S J Sigma :=
  acts.foldl (step allowOverlap commit) s

/-- 从一个状态出发到终点 `t` 的可达关系（存在有限动作列表）。 -/
def Reachable (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s0 t : State P S J Sigma) : Prop :=
  ∃ acts : List (Act P S J Op), (lts allowOverlap commit).MTr s0 acts t

/-- 任意动作列表都对应 CSLib `MTr` 的一步，终点为 `run` 的结果。 -/
theorem mtr_run (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    (s : State P S J Sigma) (acts : List (Act P S J Op)) :
    (lts allowOverlap commit).MTr s acts (run allowOverlap commit s acts) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL (lts := lts allowOverlap commit)
        (s2 := step allowOverlap commit s a) rfl (ih (step allowOverlap commit s a))

/-- `MTr` 的终点等于对动作列表做 `foldl` 的结果（确定性模型）。 -/
theorem mtr_eq_run (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) :
    t = run allowOverlap commit s acts := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [run] using ih

end HotReload

/-! 备注：`step` 是全函数，因而任意动作列表（包括任意数量的无效调用）都能在
CSLib `LTS` 中形成 `MTr` 轨迹；`Preservation.lean` 对所有这样的轨迹证明 `Inv`。 -/
