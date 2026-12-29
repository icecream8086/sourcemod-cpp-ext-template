import ApplyBridge.Core
import ApplyBridge.Invariant
import ApplyBridge.Safety
import ApplyBridge.Examples
import ApplyBridge.Defects

/-!
# 公理审计（`#print axioms`，全量）

本文件汇总本项目全部 `theorem`/`lemma`
（不含本文件）的公理依赖；不声明新定理、不添加任何 `axiom`。预期每条只依赖 Lean
三条标准公理（`propext`、`Classical.choice`、`Quot.sound`）的子集或完全不依赖
公理；不出现 `sorryAx`、`Lean.ofReduceBool`（`native_decide` 的标记）或自定义公理。
每个定理声明应与源码中的 `theorem`/`lemma` 一一对应；只应出现 Lean 标准公理或无公理。
-/

-- Core.lean (3)
#print axioms ApplyBridge.mtr_run_new
#print axioms ApplyBridge.mtr_eq_run_new
#print axioms ApplyBridge.reachable_iff_exists_run_new

-- Invariant.lean (8)
#print axioms ApplyBridge.Inv.applyMem
#print axioms ApplyBridge.Inv.recordWrite
#print axioms ApplyBridge.Inv.recordCommit
#print axioms ApplyBridge.Inv.recordSideEffects
#print axioms ApplyBridge.init_inv
#print axioms ApplyBridge.inv_stepNew
#print axioms ApplyBridge.runNew_inv
#print axioms ApplyBridge.reachable_inv

-- Safety.lean (35)
#print axioms ApplyBridge.validate_of_gate_reject
#print axioms ApplyBridge.validate_of_gate_pass_zero
#print axioms ApplyBridge.validate_of_gate_pass_nonzero
#print axioms ApplyBridge.stepNew_rejected
#print axioms ApplyBridge.stepNew_accepted
#print axioms ApplyBridge.stepOld_gate_reject
#print axioms ApplyBridge.stepOld_gate_pass_some
#print axioms ApplyBridge.stepOld_gate_pass_none
#print axioms ApplyBridge.stepNew_gate_reject_identity
#print axioms ApplyBridge.stepNew_gate_pass_zero
#print axioms ApplyBridge.stepNew_domain_reject_identity
#print axioms ApplyBridge.stepNew_not_validatePass
#print axioms ApplyBridge.stepNew_ok_iff_validatePass
#print axioms ApplyBridge.stepNew_ok_implies_validatePass
#print axioms ApplyBridge.stepNew_changes_implies_validatePass
#print axioms ApplyBridge.stepNew_apply_only_after_validate
#print axioms ApplyBridge.stepNew_reject_zero_change
#print axioms ApplyBridge.stepNew_no_change_of_not_validatePass
#print axioms ApplyBridge.bridge_gate_pass_success
#print axioms ApplyBridge.bridge_success_iff
#print axioms ApplyBridge.bridge_success_states_eq
#print axioms ApplyBridge.bridge_failure_identity_and_category
#print axioms ApplyBridge.bridge_old_new_agree
#print axioms ApplyBridge.old_gate_error_kind_table
#print axioms ApplyBridge.gate_error_mapping_matches_old
#print axioms ApplyBridge.gate_reject_cold_mapping_agrees
#print axioms ApplyBridge.domain_failure_category_agrees
#print axioms ApplyBridge.domain_rejected_cold_formatter
#print axioms ApplyBridge.old_domain_failure_kind
#print axioms ApplyBridge.commit_success_job_fields
#print axioms ApplyBridge.commit_success_other_jobs
#print axioms ApplyBridge.commit_success_ghosts
#print axioms ApplyBridge.commit_success_frame
#print axioms ApplyBridge.write_success_ghosts_and_jobs
#print axioms ApplyBridge.write_success_frame

-- Examples.lean (37)
#print axioms ApplyBridge.demo_domainSpec
#print axioms ApplyBridge.gate_init_write
#print axioms ApplyBridge.validate_init_write
#print axioms ApplyBridge.gate_init_commit
#print axioms ApplyBridge.validate_init_commit
#print axioms ApplyBridge.gate_stale_init
#print axioms ApplyBridge.wWrite_eq
#print axioms ApplyBridge.step_write_eq
#print axioms ApplyBridge.wWrite_mem
#print axioms ApplyBridge.gate_write_then_commit
#print axioms ApplyBridge.validate_write_then_commit
#print axioms ApplyBridge.gate_stale_after_write
#print axioms ApplyBridge.wCommit_eq
#print axioms ApplyBridge.step_commit_eq
#print axioms ApplyBridge.wCommit_mem
#print axioms ApplyBridge.wSeq_eq
#print axioms ApplyBridge.wSeq_mem
#print axioms ApplyBridge.wSeq_eq_run
#print axioms ApplyBridge.wWrite_reachable
#print axioms ApplyBridge.wCommit_reachable
#print axioms ApplyBridge.wSeq_reachable
#print axioms ApplyBridge.wWrite_inv
#print axioms ApplyBridge.wCommit_inv
#print axioms ApplyBridge.wSeq_inv
#print axioms ApplyBridge.wWrite_ghosts_jobs
#print axioms ApplyBridge.wCommit_job_reset
#print axioms ApplyBridge.wCommit_other_job_preserved
#print axioms ApplyBridge.wCommit_ghosts
#print axioms ApplyBridge.wSeq_job_reset
#print axioms ApplyBridge.wSeq_ghosts
#print axioms ApplyBridge.wReject_identity
#print axioms ApplyBridge.gate_domainFail
#print axioms ApplyBridge.validate_domainFail
#print axioms ApplyBridge.wDomainReject_identity
#print axioms ApplyBridge.demo_domain_cold_kind_matches_old
#print axioms ApplyBridge.demo_old_new_agree_write
#print axioms ApplyBridge.positive_and_reject_witness

-- Defects.lean (16)
#print axioms ApplyBridge.defectApply_before_validate_write_reject
#print axioms ApplyBridge.defectGhost_before_validate_write_reject
#print axioms ApplyBridge.defectApply_stale_eval
#print axioms ApplyBridge.defectGhost_stale_eval
#print axioms ApplyBridge.wWrite_lastCommit
#print axioms ApplyBridge.wWrite_lastWriter
#print axioms ApplyBridge.defectApply_mem
#print axioms ApplyBridge.defectApply_not_identity
#print axioms ApplyBridge.defectGhost_lastCommit
#print axioms ApplyBridge.defectGhost_lastWriter
#print axioms ApplyBridge.defectGhost_not_identity
#print axioms ApplyBridge.defect_apply_before_validate_counterexample
#print axioms ApplyBridge.defect_apply_before_validate_violates_zero_change
#print axioms ApplyBridge.defect_ghost_before_validate_counterexample
#print axioms ApplyBridge.defect_ghost_before_validate_violates_zero_change
#print axioms ApplyBridge.main_model_reject_zero_change
