import Cslib.Foundations.Semantics.LTS.Basic

/-!
# TaskExecutor / 取消 / TaskScope 抽象模型：核心类型与单步语义

本文件是 `formal/tasks/SPEC.md` 的 Lean 4 抽象模型的基础层。它建模第三阶段 C++
`WorkerPool`（`TaskExecutor`）所暴露的**可观察运行期状态机**：

* 池状态 `Running / Stopping / Stopped`；
* 有界 FIFO 队列（`NoDup`）；
* 每个任务 id 唯一的状态 `Queued / Running / Succeeded / Failed / Cancelled`；
* per-task 取消请求标记 `cancelReq` 与根取消标记 `rootCancel`；
* `TaskScope` 成员集合（`scopes`）与只增不复用的分配计数器 `nextId`。

**明确不是 C++ refinement。** 抽象模型不建模线程、锁、`std::atomic` 内存序、条件变量、
真实阻塞的 `Join`、callable 捕获/异常内容、引用计数、C++ 析构顺序/UB、`TaskScope` 的
RAII 作用域生命周期、物理时间/调度器，也不连接任何 C++ 代码。整数上界为无界 `Nat`，
不证机器位宽/回绕/耗尽。状态字段与 C++ 的具体对应及边界见 `SPEC.md`。

建模约定（均与 C++ 可观察行为的手工抽象对应，见 `SPEC.md`）：

* 动作 `Submit(tid)`：仅 `Running` 且 id 不存在且队列未满时可成功；失败返回
  `ErrorFull` / `ErrorStopped` / `ErrorAlreadyExists` 且状态恒等。成功时入队尾
  `Queued`、清空该 id 的取消标记、`nextId := max nextId (tid+1)`。
* `Begin(tid)`：worker 只从**队首**取任务（C++ `queue_.front()`）。仅当 `tid` 是队首时
  才可能发生；若 `ObserveCancel s tid = cancelReq tid || rootCancel` 则直接
  `Queued → Cancelled`（不执行 callable），否则 `Queued → Running`。否则
  `ErrorNotQueued` 且状态恒等。（设计 §10.3 写 `Begin(tid)`；FIFO 取队首是相对设计的
  具体化，不改变 T1–T7 的证明对象。）
* `FinishOk(tid)` / `FinishFail(tid)`：仅 `Running → Succeeded/Failed`；其它前置状态返回
  `ErrorNotRunning` 且状态恒等（T2/T3）。
* `RequestCancel(tid)`：对非终态任务置 `cancelReq tid := true`；终态任务为 no-op
  （连 `cancelReq` 也不改）；未知 id 为 no-op（C++ 中只能由有效句柄/TaskScope 成员发起）。
* `Stop`：仅 `Running` 时有可见效果：原队列中所有任务一对一置 `Cancelled`、清空队列、
  `rootCancel := true`，池状态按是否存在 `Running` 任务置 `Stopping` 或 `Stopped`；
  在 `Stopping/Stopped` 上为 no-op（C++ `RequestStop()` 幂等）。
* `Join`：仅当池不是 `Running` 且不存在 `Running` 任务时把池置为 `Stopped`；其它情况
  在抽象中为 stutter（真实 C++ `Join()` 会阻塞等待；阻塞/等待时间/调度不在模型内，见
  `SPEC.md` T7 与边界）。`Join` 从不改任务状态。
* `ScopeAdd(scope, tid)`：**相对设计 §10.3 动作清单的补充**。对应 C++
  `TaskScope::Submit`（成功入池后保存句柄）与 `TaskScope::Adopt`（接管已有句柄）：仅把
  一个已存在的任务 id 加入 scope 成员集合（去重），不改任何任务状态/取消标记。没有该
  动作时所有 scope 恒为空、T6 空真；因此必须加入（见 `SPEC.md` §2/§8）。
* `ScopeClose(scope)`：对 scope 的每个**非终态**成员置 `cancelReq := true`（终态成员连
  `cancelReq` 也不改）；清空该 scope 的成员集合；其它 scope 与非成员不受影响；可重复调用
  （幂等）。对应 `TaskScope::CancelAll()` / 析构的可见取消效果；不建模 RAII 析构时序。
* `DropHandle(tid)`：丢弃一个观察句柄，不改变任何任务状态/取消请求（C++ `Detach`/析构
  只放弃观察；任务继续）。模型中是纯 stutter 动作。
-/

namespace Tasks

/-! ## 基础取值类型 -/

/-- 池状态（C++ `WorkerPool` 的运行/停止中/已停止）。 -/
inductive PoolState where
  | running
  | stopping
  | stopped
  deriving DecidableEq, Repr

/-- 任务五态（C++ `TaskStatus`）。 -/
inductive TaskState where
  | queued
  | running
  | succeeded
  | failed
  | cancelled
  deriving DecidableEq, Repr

/-- 终态谓词：成功、失败、取消。 -/
def terminal : TaskState → Bool
  | .succeeded => true
  | .failed => true
  | .cancelled => true
  | _ => false

/-- 任务错误分类（C++ `ErrorKind` 的模型子集）。 -/
inductive Error where
  | full
  | stopped
  | alreadyExists
  | notQueued
  | notRunning
  | noSuchTask
  deriving DecidableEq, Repr

/-- 命令结果：`ok` 或显式 `err`（C++ `Result<T>`）。 -/
inductive Res (α : Type) where
  | ok (v : α)
  | err (e : Error)
  deriving DecidableEq, Repr

/-- 抽象运行期状态。 -/
structure State where
  /-- 池状态。 -/
  pool : PoolState
  /-- 有界 FIFO 队列（队首是下一个可 `Begin` 的任务）。 -/
  queue : List Nat
  /-- 队列容量（创建后不变）。 -/
  cap : Nat
  /-- 任务 id → 状态（`none` = 从未提交）。 -/
  tasks : Nat → Option TaskState
  /-- 每任务取消请求标记（只在任务存在时可为 `true`）。 -/
  cancelReq : Nat → Bool
  /-- 根取消标记（`Stop` 置 `true`，只增不减）。 -/
  rootCancel : Bool
  /-- `TaskScope` 成员集合：scope → task ids（无重复）。 -/
  scopes : Nat → List Nat
  /-- 分配计数器：所有存在任务 id 都 `< nextId`，只增不减。 -/
  nextId : Nat

/-- 初始状态：池 `Running`、空队列、无任务/无取消/无 scope、`nextId = 0`。 -/
def State.init (cap : Nat) : State :=
  { pool := .running, queue := [], cap := cap, tasks := fun _ => none,
    cancelReq := fun _ => false, rootCancel := false, scopes := fun _ => [],
    nextId := 0 }

/-- 观察取消谓词：`ObserveCancel(t) = cancelReq(t) || rootCancel`（SPEC T4）。 -/
def ObserveCancel (s : State) (t : Nat) : Bool := s.cancelReq t || s.rootCancel

/-- 扫描 `[0, nextId)` 中是否存在 `Running` 任务（`Inv` 保证这是全部已分配 id 的界）。 -/
def anyRunning (s : State) : Bool :=
  (List.range s.nextId).any (fun t =>
    match s.tasks t with
    | some .running => true
    | _ => false)

/-! ## 状态更新辅助函数 -/

/-- 设置某任务的状态，其余字段不变。 -/
def setTask (s : State) (t : Nat) (st : TaskState) : State :=
  { s with tasks := fun u => if u = t then some st else s.tasks u }

/-- 置某任务的取消请求（只改 `cancelReq`）。 -/
def addCancel (s : State) (t : Nat) : State :=
  { s with cancelReq := fun u => if u = t then true else s.cancelReq u }

/-! ## 动作语义（全函数 + 显式错误） -/

/-- `Submit(tid)`。检查顺序：池非 `Running` → `ErrorStopped`；id 已存在 →
`ErrorAlreadyExists`；队列满 → `ErrorFull`；否则入队尾 `Queued`。 -/
def submitExec (s : State) (tid : Nat) : Res Unit × State :=
  if s.pool = .running then
    if (s.tasks tid).isSome then
      (.err .alreadyExists, s)
    else if s.cap ≤ s.queue.length then
      (.err .full, s)
    else
      let s1 := { s with queue := s.queue ++ [tid], nextId := max s.nextId (tid + 1) }
      let s2 := setTask s1 tid .queued
      (.ok (), { s2 with cancelReq := fun u => if u = tid then false else s.cancelReq u })
  else (.err .stopped, s)

/-- `Begin(tid)`：仅队首任务可开始。见文件头约定。 -/
def beginExec (s : State) (tid : Nat) : Res Unit × State :=
  match s.queue with
  | t :: rest =>
      if t = tid then
        let s1 := { s with queue := rest }
        if ObserveCancel s tid then
          (.ok (), setTask s1 tid .cancelled)
        else
          (.ok (), setTask s1 tid .running)
      else (.err .notQueued, s)
  | [] => (.err .notQueued, s)

/-- `FinishOk(tid)`：仅 `Running → Succeeded`；其它状态 `ErrorNotRunning` 且恒等。 -/
def finishOkExec (s : State) (tid : Nat) : Res Unit × State :=
  match s.tasks tid with
  | some .running => (.ok (), setTask s tid .succeeded)
  | _ => (.err .notRunning, s)

/-- `FinishFail(tid)`：仅 `Running → Failed`；其它状态 `ErrorNotRunning` 且恒等。 -/
def finishFailExec (s : State) (tid : Nat) : Res Unit × State :=
  match s.tasks tid with
  | some .running => (.ok (), setTask s tid .failed)
  | _ => (.err .notRunning, s)

/-- `RequestCancel(tid)`：非终态任务置 `cancelReq tid`；终态/未知 id 为 no-op。 -/
def requestCancelExec (s : State) (tid : Nat) : Res Unit × State :=
  match s.tasks tid with
  | some st => if terminal st then (.ok (), s) else (.ok (), addCancel s tid)
  | none => (.ok (), s)

/-- `ScopeAdd(scope, tid)`：把一个已存在的任务 id 加入 scope 成员（去重）。 -/
def scopeAddExec (s : State) (scope tid : Nat) : Res Unit × State :=
  match s.tasks tid with
  | some _ =>
      if tid ∈ s.scopes scope then (.ok (), s)
      else
        (.ok (), { s with scopes := fun sc =>
          if sc = scope then tid :: s.scopes scope else s.scopes sc })
  | none => (.err .noSuchTask, s)

/-- `ScopeClose` 对单个任务的取消条件：成员且任务未终态。 -/
def scopeCancelFlag (s : State) (members : List Nat) (u : Nat) : Bool :=
  decide (u ∈ members) &&
    (match s.tasks u with
     | some st => !terminal st
     | none => false)

/-- `ScopeClose(scope)`：只对当前非终态成员置取消请求，并清空该 scope。 -/
def scopeCloseExec (s : State) (scope : Nat) : Res Unit × State :=
  let members := s.scopes scope
  (.ok (), { s with
    cancelReq := fun u => s.cancelReq u || scopeCancelFlag s members u
    scopes := fun sc => if sc = scope then [] else s.scopes sc })

/-- `Stop`：清空队列并把原队列任务全部置 `Cancelled`，`rootCancel := true`；
若池已非 `Running` 则 no-op。 -/
def stopExec (s : State) : Res Unit × State :=
  if s.pool = .running then
    let q := s.queue
    (.ok (), { s with
      pool := (if anyRunning s then .stopping else .stopped)
      queue := []
      tasks := fun u => if u ∈ q then some .cancelled else s.tasks u
      rootCancel := true })
  else (.ok (), s)

/-- `Join`：仅当池非 `Running` 且无 `Running` 任务时把池置为 `Stopped`；不改任何任务。 -/
def joinExec (s : State) : Res Unit × State :=
  if s.pool ≠ .running ∧ anyRunning s = false then
    (.ok (), { s with pool := .stopped })
  else (.ok (), s)

/-- `DropHandle(tid)`：丢弃观察句柄，无状态效果。 -/
def dropHandleExec (s : State) (_tid : Nat) : Res Unit × State := (.ok (), s)

/-! ## 动作标签、单步全函数与 CSLib `LTS`/`MTr` -/

/-- 动作标签（设计 §10.3 的动作清单 + 为 T6 非空真而必需的 `scopeAdd`）。 -/
inductive Act where
  | submit (tid : Nat)
  | begin (tid : Nat)
  | finishOk (tid : Nat)
  | finishFail (tid : Nat)
  | requestCancel (tid : Nat)
  | stop
  | join
  | scopeAdd (scope tid : Nat)
  | scopeClose (scope : Nat)
  | dropHandle (tid : Nat)
  deriving DecidableEq, Repr

/-- 单步返回 `(结果, 新状态)`。 -/
def exec (s : State) : Act → Res Unit × State
  | .submit tid => submitExec s tid
  | .begin tid => beginExec s tid
  | .finishOk tid => finishOkExec s tid
  | .finishFail tid => finishFailExec s tid
  | .requestCancel tid => requestCancelExec s tid
  | .stop => stopExec s
  | .join => joinExec s
  | .scopeAdd scope tid => scopeAddExec s scope tid
  | .scopeClose scope => scopeCloseExec s scope
  | .dropHandle tid => dropHandleExec s tid

/-- 单步全函数（结果丢弃，只保留新状态）。 -/
def step (s : State) (a : Act) : State := (exec s a).2

/-- 标记迁移系统：标签是 `Act`，转移是 `step` 后的确定性状态。 -/
def lts : Cslib.LTS State Act :=
  { Tr := fun s a t => t = step s a }

/-- 顺序执行一个动作列表（`foldl`）。 -/
def run (s : State) (acts : List Act) : State :=
  acts.foldl step s

/-- 有限可达：存在动作列表，CSLib `MTr`。 -/
def Reachable (s0 t : State) : Prop :=
  ∃ acts : List Act, lts.MTr s0 acts t

/-- 任意动作列表对应 CSLib `MTr` 的一步，终点为 `run` 的结果。 -/
theorem mtr_run (s : State) (acts : List Act) : lts.MTr s acts (run s acts) := by
  induction acts generalizing s with
  | nil => exact Cslib.LTS.MTr.refl
  | cons a as ih =>
      exact Cslib.LTS.MTr.stepL (lts := lts) (s2 := step s a) rfl (ih (step s a))

/-- 确定性模型下 `MTr` 的终点唯一等于 `run`。 -/
theorem mtr_eq_run {s t : State} {acts : List Act} (h : lts.MTr s acts t) :
    t = run s acts := by
  induction h with
  | refl => rfl
  | stepL htr _ ih =>
      cases htr
      simpa [run] using ih

/-- 可达 ↔ 存在动作列表使终点等于 `run`。 -/
theorem reachable_iff_exists_run {s0 t : State} :
    Reachable s0 t ↔ ∃ acts : List Act, t = run s0 acts := by
  constructor
  · rintro ⟨acts, h⟩
    exact ⟨acts, mtr_eq_run h⟩
  · rintro ⟨acts, rfl⟩
    exact ⟨acts, mtr_run s0 acts⟩

end Tasks
