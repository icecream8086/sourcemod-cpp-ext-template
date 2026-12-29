import Tasks.Safety

/-!
# 正例可达见证（非空真）

在容量 3 的初始状态 `s0` 上给出真实可达执行（`run` + CSLib `MTr`，由 `mtr_run` 见证），
并用内核 `decide` 检查具体状态投影（不使用 `native_decide`）：

1. 成功路径：`Submit → Begin → FinishOk`；
2. 取消路径：`Submit → RequestCancel → Begin`（`Begin` 观察到取消直接 `Cancelled`，不运行）；
3. 隔离：`RequestCancel(1)` 后任务 2 仍可 `Begin → Running`，`cancelReq 2 = false`；
4. `ScopeClose`：只取消 scope 成员、非成员保持 `cancelReq = false`，重复关闭幂等；
5. `Stop → Join`：`Stop` 清空队列并把原队列任务全部 `Cancelled`，运行中任务保持
   `Running`，`Join` 在仍 `Running` 时等待、在无 `Running` 时转 `Stopped`；
6. T2 失败前置状态恒等：对 `Queued` 任务调用 `FinishOk` 返回 `ErrorNotRunning` 且状态不变。
-/

namespace Tasks

def s0 : State := State.init 3

/-! ## 1. 成功路径 -/

def wOk : State := run s0 [.submit 1, .begin 1, .finishOk 1]

theorem wOk_reachable : Reachable s0 wOk :=
  ⟨[.submit 1, .begin 1, .finishOk 1], mtr_run s0 [.submit 1, .begin 1, .finishOk 1]⟩

theorem wOk_inv : Inv wOk := run_inv 3 [.submit 1, .begin 1, .finishOk 1]

theorem wOk_task : wOk.tasks 1 = some .succeeded := by decide
theorem wOk_queue : wOk.queue = [] := by decide
theorem wOk_nextId : wOk.nextId = 2 := by decide
theorem wOk_no_cancel : wOk.cancelReq 1 = false ∧ wOk.rootCancel = false := by decide
theorem wOk_pool : wOk.pool = .running := by decide
theorem wOk_t1 : T1 wOk := t1_reachable wOk_reachable

/-! ## 2. 取消路径（per-task 取消，`Begin` 见取消） -/

def wCancel : State := run s0 [.submit 1, .requestCancel 1, .begin 1]

theorem wCancel_reachable : Reachable s0 wCancel :=
  ⟨[.submit 1, .requestCancel 1, .begin 1],
    mtr_run s0 [.submit 1, .requestCancel 1, .begin 1]⟩

theorem wCancel_inv : Inv wCancel :=
  run_inv 3 [.submit 1, .requestCancel 1, .begin 1]

theorem wCancel_task : wCancel.tasks 1 = some .cancelled := by decide
theorem wCancel_flag : wCancel.cancelReq 1 = true := by decide
theorem wCancel_root : wCancel.rootCancel = false := by decide
theorem wCancel_pool : wCancel.pool = .running := by decide

/-! ## 3. 取消隔离：任务 1 取消不影响任务 2 -/

def wIso : State :=
  run s0 [.submit 1, .submit 2, .requestCancel 1, .begin 1, .begin 2]

theorem wIso_reachable : Reachable s0 wIso :=
  ⟨[.submit 1, .submit 2, .requestCancel 1, .begin 1, .begin 2],
    mtr_run s0 [.submit 1, .submit 2, .requestCancel 1, .begin 1, .begin 2]⟩

theorem wIso_inv : Inv wIso :=
  run_inv 3 [.submit 1, .submit 2, .requestCancel 1, .begin 1, .begin 2]

theorem wIso_tasks :
    wIso.tasks 1 = some .cancelled ∧ wIso.tasks 2 = some .running := by decide
theorem wIso_cancel :
    wIso.cancelReq 1 = true ∧ wIso.cancelReq 2 = false := by decide
theorem wIso_queue : wIso.queue = [] := by decide

/-! ## 4. `ScopeClose`：只取消成员；非成员不受影响 -/

def wScopePre : State :=
  run s0 [.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2]

def wScope : State :=
  run s0 [.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2, .scopeClose 7]

theorem wScopePre_reachable : Reachable s0 wScopePre :=
  ⟨[.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2],
    mtr_run s0 [.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2]⟩

theorem wScope_reachable : Reachable s0 wScope :=
  ⟨[.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2, .scopeClose 7],
    mtr_run s0 [.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2,
      .scopeClose 7]⟩

theorem wScope_inv : Inv wScope :=
  run_inv 3 [.submit 1, .submit 2, .submit 3, .scopeAdd 7 1, .scopeAdd 7 2,
    .scopeClose 7]

theorem wScope_members_before :
    1 ∈ wScopePre.scopes 7 ∧ 2 ∈ wScopePre.scopes 7 ∧ 3 ∉ wScopePre.scopes 7 := by
  decide
theorem wScope_cancel :
    wScope.cancelReq 1 = true ∧ wScope.cancelReq 2 = true ∧ wScope.cancelReq 3 = false := by
  decide
theorem wScope_tasks_unchanged :
    wScope.tasks 1 = some .queued ∧ wScope.tasks 2 = some .queued ∧
      wScope.tasks 3 = some .queued := by decide
theorem wScope_removed : wScope.scopes 7 = [] := by decide

def wScopeTwice : State :=
  run s0 [.submit 1, .submit 2, .scopeAdd 7 1, .scopeClose 7, .scopeClose 7]

theorem wScopeTwice_cancel :
    wScopeTwice.cancelReq 1 = true ∧ wScopeTwice.cancelReq 2 = false := by decide

/-! ## 5. `Stop → Join`：清队列、保留运行任务、无 Running 后转 Stopped -/

def wStopPre : State :=
  run s0 [.submit 1, .submit 2, .submit 3, .begin 1]

def wStop : State :=
  run s0 [.submit 1, .submit 2, .submit 3, .begin 1, .stop]

theorem wStopPre_reachable : Reachable s0 wStopPre :=
  ⟨[.submit 1, .submit 2, .submit 3, .begin 1],
    mtr_run s0 [.submit 1, .submit 2, .submit 3, .begin 1]⟩

theorem wStopPre_state :
    wStopPre.queue = [2, 3] ∧ wStopPre.tasks 1 = some .running ∧
      wStopPre.tasks 2 = some .queued ∧ wStopPre.tasks 3 = some .queued := by
  decide

theorem wStop_inv : Inv wStop :=
  run_inv 3 [.submit 1, .submit 2, .submit 3, .begin 1, .stop]

theorem wStop_queue : wStop.queue = [] := by decide
theorem wStop_cancelled :
    wStop.tasks 2 = some .cancelled ∧ wStop.tasks 3 = some .cancelled := by decide
theorem wStop_running : wStop.tasks 1 = some .running := by decide
theorem wStop_pool : wStop.pool = .stopping := by decide
theorem wStop_root : wStop.rootCancel = true := by decide

def wJoinBusy : State :=
  run s0 [.submit 1, .submit 2, .submit 3, .begin 1, .stop, .join]

theorem wJoinBusy_inv : Inv wJoinBusy :=
  run_inv 3 [.submit 1, .submit 2, .submit 3, .begin 1, .stop, .join]
theorem wJoinBusy_pool : wJoinBusy.pool = .stopping := by decide
theorem wJoinBusy_running : wJoinBusy.tasks 1 = some .running := by decide

def wStopped : State :=
  run s0 [.submit 1, .submit 2, .submit 3, .begin 1, .stop, .finishOk 1, .join]

theorem wStopped_reachable : Reachable s0 wStopped :=
  ⟨[.submit 1, .submit 2, .submit 3, .begin 1, .stop, .finishOk 1, .join],
    mtr_run s0 [.submit 1, .submit 2, .submit 3, .begin 1, .stop, .finishOk 1, .join]⟩

theorem wStopped_inv : Inv wStopped :=
  run_inv 3 [.submit 1, .submit 2, .submit 3, .begin 1, .stop, .finishOk 1, .join]

theorem wStopped_pool : wStopped.pool = .stopped := by decide
theorem wStopped_tasks :
    wStopped.tasks 1 = some .succeeded ∧ wStopped.tasks 2 = some .cancelled ∧
      wStopped.tasks 3 = some .cancelled := by decide
theorem wStopped_queue : wStopped.queue = [] := by decide

/-! ## 6. T2：错误前置状态恒等（具体实例） -/

theorem wScopePre_finishOk_error :
    (finishOkExec wScopePre 1).1 = .err .notRunning ∧
      (finishOkExec wScopePre 1).2.tasks 1 = some .queued := by
  decide

theorem wOk_finishOk_error :
    (finishOkExec wOk 1).1 = .err .notRunning ∧
      (finishOkExec wOk 1).2.tasks 1 = some .succeeded := by
  decide

theorem wOk_submit_full :
    (submitExec wOk 4).1 = .ok () := by decide

theorem wStopped_submit_rejected :
    (submitExec wStopped 9).1 = .err .stopped ∧
      (submitExec wStopped 9).2.queue = [] := by
  decide

theorem wStopPre_begin_nonhead :
    (beginExec wStopPre 3).1 = .err .notQueued ∧
      (beginExec wStopPre 3).2.tasks 3 = some .queued := by
  decide

end Tasks
