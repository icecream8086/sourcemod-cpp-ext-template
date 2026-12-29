import Tasks.Core
import Tasks.Invariant
import Tasks.Safety
import Tasks.Examples
import Tasks.Defects

/-!
# 公理审计（`#print axioms`，全量）

本文件汇总本项目全部 `theorem`/`lemma`
（不含本文件）的公理依赖；不声明新定理、不添加任何 `axiom`。预期每条只依赖 Lean
三条标准公理（`propext`、`Classical.choice`、`Quot.sound`）的子集或完全不依赖
公理；不出现 `sorryAx`、`Lean.ofReduceBool`（`native_decide` 的标记）或自定义公理。
每个定理声明应与源码中的 `theorem`/`lemma` 一一对应；只应出现 Lean 标准公理或无公理。
-/

-- Core.lean (3)
#print axioms Tasks.mtr_run
#print axioms Tasks.mtr_eq_run
#print axioms Tasks.reachable_iff_exists_run

-- Invariant.lean (35)
#print axioms Tasks.terminal_false_of_not_true
#print axioms Tasks.submit_ok_eq
#print axioms Tasks.submit_stopped_eq
#print axioms Tasks.submit_dup_eq
#print axioms Tasks.submit_full_eq
#print axioms Tasks.begin_nil_eq
#print axioms Tasks.begin_ne_eq
#print axioms Tasks.begin_cancelled_eq
#print axioms Tasks.begin_running_eq
#print axioms Tasks.finishOk_running_eq
#print axioms Tasks.finishOk_not_running_eq
#print axioms Tasks.finishFail_running_eq
#print axioms Tasks.finishFail_not_running_eq
#print axioms Tasks.requestCancel_terminal_eq
#print axioms Tasks.requestCancel_active_eq
#print axioms Tasks.requestCancel_none_eq
#print axioms Tasks.init_inv
#print axioms Tasks.Inv.of_controls_equal
#print axioms Tasks.inv_requestCancel
#print axioms Tasks.inv_scopeAdd
#print axioms Tasks.inv_scopeClose
#print axioms Tasks.inv_dropHandle
#print axioms Tasks.inv_submit
#print axioms Tasks.inv_begin_aux
#print axioms Tasks.inv_begin
#print axioms Tasks.inv_finishOk
#print axioms Tasks.inv_finishFail
#print axioms Tasks.inv_stop
#print axioms Tasks.inv_join
#print axioms Tasks.inv_step
#print axioms Tasks.trInv
#print axioms Tasks.mtrInv
#print axioms Tasks.execution_inv
#print axioms Tasks.run_inv
#print axioms Tasks.reachable_inv

-- Safety.lean (51)
#print axioms Tasks.t1_reachable
#print axioms Tasks.t1_run
#print axioms Tasks.running_not_mem_queue
#print axioms Tasks.terminal_not_mem_queue
#print axioms Tasks.t2_terminal_absorbed
#print axioms Tasks.t2_begin_nonhead_identity
#print axioms Tasks.t2_finishOk_wrong_state_identity
#print axioms Tasks.t2_finishFail_wrong_state_identity
#print axioms Tasks.t2_requestCancel_terminal_identity
#print axioms Tasks.t3_cancelled_only_from_queued
#print axioms Tasks.t3_succeeded_only_from_running
#print axioms Tasks.t3_failed_only_from_running
#print axioms Tasks.t4_requestCancel_isolation
#print axioms Tasks.t4_requestCancel_active
#print axioms Tasks.t4_rootCancel_visible
#print axioms Tasks.t4_stop_rootCancel
#print axioms Tasks.t4_scopeClose_nonmember
#print axioms Tasks.t4_scopeClose_tasks
#print axioms Tasks.t4_scopeClose_rootCancel
#print axioms Tasks.t4_scopeClose_member_active
#print axioms Tasks.t5_submit_stopped_identity
#print axioms Tasks.t5_submit_full_identity
#print axioms Tasks.t5_submit_already_exists_identity
#print axioms Tasks.t5_submit_ok_effect
#print axioms Tasks.t5_nextId_mono
#print axioms Tasks.t5_submit_preserves_other_tasks
#print axioms Tasks.t5_submit_id_lt_nextId
#print axioms Tasks.t6_scopeAdd_tasks
#print axioms Tasks.t6_scopeAdd_cancelReq
#print axioms Tasks.t6_scopeAdd_rootCancel
#print axioms Tasks.t6_scopeAdd_member
#print axioms Tasks.t6_scopeClose_tasks_unchanged
#print axioms Tasks.t6_scopeClose_terminal_member
#print axioms Tasks.t6_scopeClose_removes
#print axioms Tasks.t6_scopeClose_other_scope
#print axioms Tasks.t6_scopeClose_idem_cancelReq
#print axioms Tasks.t6_scopeClose_idem_scopes
#print axioms Tasks.t6_scopeClose_idem_tasks
#print axioms Tasks.t6_scopeClose_idem_rootCancel
#print axioms Tasks.t6_scopeClose_idem_queue
#print axioms Tasks.t6_scopeClose_idem_pool
#print axioms Tasks.t6_scopeClose_idem_nextId
#print axioms Tasks.t7_stop_clears_queue
#print axioms Tasks.t7_stop_cancels_queued
#print axioms Tasks.t7_stop_preserves_terminal
#print axioms Tasks.t7_stop_pool
#print axioms Tasks.t7_join_tasks_unchanged
#print axioms Tasks.t7_join_stops
#print axioms Tasks.t7_join_running_noop
#print axioms Tasks.t7_join_busy_noop
#print axioms Tasks.t7_dropHandle_noop

-- Examples.lean (48)
#print axioms Tasks.wOk_reachable
#print axioms Tasks.wOk_inv
#print axioms Tasks.wOk_task
#print axioms Tasks.wOk_queue
#print axioms Tasks.wOk_nextId
#print axioms Tasks.wOk_no_cancel
#print axioms Tasks.wOk_pool
#print axioms Tasks.wOk_t1
#print axioms Tasks.wCancel_reachable
#print axioms Tasks.wCancel_inv
#print axioms Tasks.wCancel_task
#print axioms Tasks.wCancel_flag
#print axioms Tasks.wCancel_root
#print axioms Tasks.wCancel_pool
#print axioms Tasks.wIso_reachable
#print axioms Tasks.wIso_inv
#print axioms Tasks.wIso_tasks
#print axioms Tasks.wIso_cancel
#print axioms Tasks.wIso_queue
#print axioms Tasks.wScopePre_reachable
#print axioms Tasks.wScope_reachable
#print axioms Tasks.wScope_inv
#print axioms Tasks.wScope_members_before
#print axioms Tasks.wScope_cancel
#print axioms Tasks.wScope_tasks_unchanged
#print axioms Tasks.wScope_removed
#print axioms Tasks.wScopeTwice_cancel
#print axioms Tasks.wStopPre_reachable
#print axioms Tasks.wStopPre_state
#print axioms Tasks.wStop_inv
#print axioms Tasks.wStop_queue
#print axioms Tasks.wStop_cancelled
#print axioms Tasks.wStop_running
#print axioms Tasks.wStop_pool
#print axioms Tasks.wStop_root
#print axioms Tasks.wJoinBusy_inv
#print axioms Tasks.wJoinBusy_pool
#print axioms Tasks.wJoinBusy_running
#print axioms Tasks.wStopped_reachable
#print axioms Tasks.wStopped_inv
#print axioms Tasks.wStopped_pool
#print axioms Tasks.wStopped_tasks
#print axioms Tasks.wStopped_queue
#print axioms Tasks.wScopePre_finishOk_error
#print axioms Tasks.wOk_finishOk_error
#print axioms Tasks.wOk_submit_full
#print axioms Tasks.wStopped_submit_rejected
#print axioms Tasks.wStopPre_begin_nonhead

-- Defects.lean (9)
#print axioms Tasks.defect_sharedCancel_counterexample
#print axioms Tasks.defect_sharedCancel_violates_t4
#print axioms Tasks.defect_stopKeepsQueue_counterexample
#print axioms Tasks.defect_stopKeepsQueue_violates_t7
#print axioms Tasks.defect_doubleFinish_from_queued
#print axioms Tasks.defect_doubleFinish_violates_t3
#print axioms Tasks.defect_doubleFinish_terminal
#print axioms Tasks.defect_scopeCancelsAll_counterexample
#print axioms Tasks.defect_scopeCancelsAll_violates_t6
