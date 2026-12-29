import HotReload.Core
import HotReload.Invariant
import HotReload.Preservation
import HotReload.Safety
import HotReload.Defects

/-!
# 公理审计（`#print axioms`）

本文件只打印公理依赖，不声明新定理，覆盖全部 **184 条 theorem/lemma**
（含 `@[simp] theorem`）。预期结果：所有定理只依赖 Lean 标准公理
（如 `propext`、`Classical.choice`、`Quot.sound`）或完全不依赖公理，绝不出现
`sorryAx` 或本文件添加的额外公理。
-/

#print axioms HotReload.Inv.init_inv
#print axioms HotReload.inv_step
#print axioms HotReload.trInv
#print axioms HotReload.mtrInv
#print axioms HotReload.execution_inv
#print axioms HotReload.execution_safety

-- I1 / I3 / I4 / I9：过期 token 无效果
#print axioms HotReload.stale_detach_no_effect
#print axioms HotReload.stale_register_no_effect
#print axioms HotReload.stale_unregister_no_effect
#print axioms HotReload.stale_submit_no_effect
#print axioms HotReload.stale_apply_no_effect
#print axioms HotReload.stale_tryWrite_no_effect
#print axioms HotReload.stale_subscribe_no_effect
#print axioms HotReload.stale_unsubscribe_no_effect
#print axioms HotReload.doDetach_owner_of_owner_ne
#print axioms HotReload.doRegister_owner_of_ne_slot
#print axioms HotReload.doUnregister_owner_of_ne_slot

-- I5 / I6：写者、迟到完成、Apply
#print axioms HotReload.stale_apply_mem_eq
#print axioms HotReload.stale_tryWrite_mem_eq
#print axioms HotReload.stale_tryWrite_lastWriter_eq
#print axioms HotReload.doComplete_frame
#print axioms HotReload.doComplete_mem
#print axioms HotReload.doComplete_jobState_of_pending
#print axioms HotReload.doApply_mem_of_success
#print axioms HotReload.doApply_jobState_of_success
#print axioms HotReload.doApply_lastWriter_of_success

-- I2 / I7：单调性与幂等
#print axioms HotReload.lastGen_step_mono
#print axioms HotReload.mtr_lastGen_mono
#print axioms HotReload.phaseRank_step_mono
#print axioms HotReload.mtr_phaseRank_mono
#print axioms HotReload.dead_step_mono
#print axioms HotReload.mtr_dead_mono
#print axioms HotReload.mtr_draining_or_dead_mono
#print axioms HotReload.retired_never_active_mtr
#print axioms HotReload.detached_never_active_again
#print axioms HotReload.doDetach_idem
#print axioms HotReload.doFinishDrain_idem
#print axioms HotReload.doAttach_idem
#print axioms HotReload.doRegister_idem
#print axioms HotReload.doUnregister_idem
#print axioms HotReload.doSubmit_idem
#print axioms HotReload.doComplete_idem
#print axioms HotReload.doApply_idem
#print axioms HotReload.doReclaimDone_idem

-- I8：回收
#print axioms HotReload.doReclaimDone_eq_self_of_pending
#print axioms HotReload.doReclaimDone_frame
#print axioms HotReload.doReclaimDone_jobState_of_ne

-- 缺陷版本与非空反例
#print axioms HotReload.Defects.buggyRun_reachable
#print axioms HotReload.Defects.buggyRun_not_inv
#print axioms HotReload.Defects.buggy_apply_counterexample
#print axioms HotReload.Defects.correctRun_inv
#print axioms HotReload.Defects.correctRun_unchanged
#print axioms HotReload.Defects.buggy_unregister_counterexample

-- ===== 补充的 theorem/lemma 清单 =====
#print axioms HotReload.Defects.buggyApply_mtr_run
#print axioms HotReload.Defects.buggyRun_active
#print axioms HotReload.Defects.buggyRun_jobState
#print axioms HotReload.Defects.buggyRun_lastWriter
#print axioms HotReload.Defects.buggyRun_mem
#print axioms HotReload.Defects.buggy_unregister_clears_new
#print axioms HotReload.Defects.correct_unregister_keeps_new
#print axioms HotReload.Defects.resourceState_active
#print axioms HotReload.Defects.resourceState_inv
#print axioms HotReload.Defects.resourceState_owner
#print axioms HotReload.Defects.resourceState_reachable
#print axioms HotReload.Inv.active_eq_lastGen
#print axioms HotReload.Inv.active_ne_of_mem_dead
#print axioms HotReload.Inv.active_ne_of_mem_draining
#print axioms HotReload.Inv.active_not_mem_dead
#print axioms HotReload.Inv.active_not_mem_draining
#print axioms HotReload.Inv.jobOwner_eq_zero_iff
#print axioms HotReload.Inv.jobOwner_pos_of_not_idle
#print axioms HotReload.Inv.owner_not_mem_dead
#print axioms HotReload.Inv.owner_not_mem_draining
#print axioms HotReload.Phase.rank_le_max
#print axioms HotReload.active_step_of_active
#print axioms HotReload.doApply_eq_self_of_ne
#print axioms HotReload.doApply_eq_self_of_owner
#print axioms HotReload.doApply_eq_self_of_plugin
#print axioms HotReload.doApply_eq_self_of_state
#print axioms HotReload.doApply_eq_self_of_zero
#print axioms HotReload.doApply_frame
#print axioms HotReload.doApply_jobOwner_of_ne
#print axioms HotReload.doApply_jobOwner_of_success
#print axioms HotReload.doApply_jobState_of_ne
#print axioms HotReload.doApply_lastGen
#print axioms HotReload.doAttach_active_of_success
#print axioms HotReload.doAttach_eq_self_of_active_ne_zero
#print axioms HotReload.doAttach_eq_self_of_no_overlap
#print axioms HotReload.doAttach_frame
#print axioms HotReload.doAttach_lastGen_of_success
#print axioms HotReload.doAttach_lastGen_strict
#print axioms HotReload.doAttach_lastWriter_of_success
#print axioms HotReload.doComplete_eq_self_of_not_pending
#print axioms HotReload.doComplete_lastGen
#print axioms HotReload.doComplete_owner
#print axioms HotReload.doDetach_active_of_success
#print axioms HotReload.doDetach_draining_of_success
#print axioms HotReload.doDetach_eq_self_of_ne
#print axioms HotReload.doDetach_eq_self_of_zero
#print axioms HotReload.doDetach_frame
#print axioms HotReload.doDetach_lastGen
#print axioms HotReload.doDetach_lastWriter_of_success
#print axioms HotReload.doDetach_owner_of_plugin_ne
#print axioms HotReload.doDetach_owner_of_success
#print axioms HotReload.doFinishDrain_dead_of_success
#print axioms HotReload.doFinishDrain_draining_of_success
#print axioms HotReload.doFinishDrain_eq_self_of_not_mem
#print axioms HotReload.doFinishDrain_eq_self_of_zero
#print axioms HotReload.doFinishDrain_frame
#print axioms HotReload.doFinishDrain_lastGen
#print axioms HotReload.doReclaimDone_eq_self_of_owner
#print axioms HotReload.doReclaimDone_eq_self_of_plugin
#print axioms HotReload.doReclaimDone_eq_self_of_state
#print axioms HotReload.doReclaimDone_eq_self_of_zero
#print axioms HotReload.doReclaimDone_jobOwner_of_ne
#print axioms HotReload.doReclaimDone_jobOwner_of_success
#print axioms HotReload.doReclaimDone_jobState_of_success
#print axioms HotReload.doReclaimDone_lastGen
#print axioms HotReload.doRegister_eq_self_of_ne
#print axioms HotReload.doRegister_eq_self_of_occupied
#print axioms HotReload.doRegister_eq_self_of_zero
#print axioms HotReload.doRegister_frame
#print axioms HotReload.doRegister_lastGen
#print axioms HotReload.doRegister_owner_of_plugin_ne
#print axioms HotReload.doRegister_owner_same_of_success
#print axioms HotReload.doSubmit_eq_self_of_ne
#print axioms HotReload.doSubmit_eq_self_of_plugin
#print axioms HotReload.doSubmit_eq_self_of_state
#print axioms HotReload.doSubmit_eq_self_of_zero
#print axioms HotReload.doSubmit_frame
#print axioms HotReload.doSubmit_jobOwner_of_ne
#print axioms HotReload.doSubmit_jobOwner_of_success
#print axioms HotReload.doSubmit_jobState_of_ne
#print axioms HotReload.doSubmit_jobState_of_success
#print axioms HotReload.doSubmit_lastGen
#print axioms HotReload.doTryWrite_eq_self_of_ne
#print axioms HotReload.doTryWrite_eq_self_of_zero
#print axioms HotReload.doTryWrite_frame
#print axioms HotReload.doTryWrite_lastGen
#print axioms HotReload.doTryWrite_lastWriter_of_success
#print axioms HotReload.doTryWrite_mem_of_success
#print axioms HotReload.doUnregister_eq_self_of_ne
#print axioms HotReload.doUnregister_eq_self_of_owner_ne
#print axioms HotReload.doUnregister_eq_self_of_zero
#print axioms HotReload.doUnregister_frame
#print axioms HotReload.doUnregister_lastGen
#print axioms HotReload.doUnregister_owner_of_plugin_ne
#print axioms HotReload.doUnregister_owner_same_of_success
#print axioms HotReload.draining_or_dead_step_mono
#print axioms HotReload.inv_apply
#print axioms HotReload.inv_attach
#print axioms HotReload.inv_complete
#print axioms HotReload.inv_detach
#print axioms HotReload.inv_finishDrain
#print axioms HotReload.inv_reclaimDone
#print axioms HotReload.inv_register
#print axioms HotReload.inv_submit
#print axioms HotReload.inv_tryWrite
#print axioms HotReload.inv_unregister
#print axioms HotReload.mtr_eq_run
#print axioms HotReload.mtr_run
#print axioms HotReload.phaseOf_doApply
#print axioms HotReload.phaseOf_doAttach_of_ne
#print axioms HotReload.phaseOf_doComplete
#print axioms HotReload.phaseOf_doReclaimDone
#print axioms HotReload.phaseOf_doRegister
#print axioms HotReload.phaseOf_doSubmit
#print axioms HotReload.phaseOf_doTryWrite
#print axioms HotReload.phaseOf_doUnregister
#print axioms HotReload.phaseOf_eq_active_iff
#print axioms HotReload.phaseOf_eq_dead_iff
#print axioms HotReload.phaseOf_eq_draining_iff
#print axioms HotReload.phaseOf_eq_unissued_iff
#print axioms HotReload.phaseOf_eq_unissued_of_not_issued
#print axioms HotReload.step_apply
#print axioms HotReload.step_attach
#print axioms HotReload.step_complete
#print axioms HotReload.step_detach
#print axioms HotReload.step_finishDrain
#print axioms HotReload.step_reclaimDone
#print axioms HotReload.step_register
#print axioms HotReload.step_submit
#print axioms HotReload.step_tryWrite
#print axioms HotReload.step_unregister
