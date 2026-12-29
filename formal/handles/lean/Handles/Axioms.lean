import Handles.Core
import Handles.Validity
import Handles.Invariant
import Handles.ActionLemmas
import Handles.Preservation
import Handles.Monotonicity
import Handles.Invalidation
import Handles.Defects

/-!
# 公理审计（`#print axioms`，全部 163 条 theorem）

本文件只打印本文档目录中全部 `theorem` 的公理依赖，不声明新定理、不添加任何
`axiom`。预期结果：每条定理只依赖 Lean 标准公理（`propext`、`Classical.choice`、
`Quot.sound` 的子集）或完全不依赖公理；绝不出现 `sorryAx`、`Lean.ofReduceBool`
（`native_decide` 的标记）或自定义公理。
-/


-- Core.lean (3)
#print axioms Handles.mtr_run
#print axioms Handles.mtr_eq_run
#print axioms Handles.reachable_iff_exists_run

-- Validity.lean (23)
#print axioms Handles.valid_iff
#print axioms Handles.valid_live
#print axioms Handles.valid_gen
#print axioms Handles.valid_epoch
#print axioms Handles.valid_gen_pos
#print axioms Handles.not_valid_of_live_false
#print axioms Handles.not_valid_of_live_false_self
#print axioms Handles.not_valid_of_gen_ne
#print axioms Handles.not_valid_of_epoch_ne
#print axioms Handles.not_valid_of_gen_zero
#print axioms Handles.not_valid_of_current_gen_zero
#print axioms Handles.not_exists_valid_of_live_false
#print axioms Handles.handleOf_eq_none_of_live_false
#print axioms Handles.handleOf_eq_some_of_live
#print axioms Handles.handleOf_eq_none_iff
#print axioms Handles.handleOf_eq_some_iff
#print axioms Handles.handleOf_slot
#print axioms Handles.live_of_handleOf
#print axioms Handles.gen_of_handleOf
#print axioms Handles.epoch_of_handleOf
#print axioms Handles.valid_of_handleOf_of_pos
#print axioms Handles.handleOf_eq_some_of_valid
#print axioms Handles.handleOf_isSome_iff_live

-- Invariant.lean (7)
#print axioms Handles.Inv.gen_pos
#print axioms Handles.Inv.lastWrite_none_or_valid
#print axioms Handles.Inv.valid_of_lastWrite
#print axioms Handles.Inv.handleOf_valid
#print axioms Handles.Inv.handleOf_gen_pos
#print axioms Handles.init_inv
#print axioms Handles.lastWrite_none_or_valid_of_inv

-- ActionLemmas.lean (57)
#print axioms Handles.bind_eq_self_of_live
#print axioms Handles.bind_eq_of_live_false
#print axioms Handles.bind_live_of_live_false
#print axioms Handles.bind_gen_of_live_false
#print axioms Handles.bind_lastWrite_of_live_false
#print axioms Handles.bind_live_of_live_true
#print axioms Handles.bind_gen_of_live_true
#print axioms Handles.bind_lastWrite_of_live_true
#print axioms Handles.bind_live_self
#print axioms Handles.bind_live_of_ne
#print axioms Handles.bind_gen_of_ne
#print axioms Handles.bind_epoch
#print axioms Handles.bind_mem
#print axioms Handles.bind_gen_strict_of_live_false
#print axioms Handles.bind_gen_mono
#print axioms Handles.bind_idem
#print axioms Handles.detach_eq_self_of_not_guard
#print axioms Handles.detach_eq_self_of_live_false
#print axioms Handles.detach_eq_self_of_gen_ne
#print axioms Handles.detach_eq_self_of_zero
#print axioms Handles.detach_eq_of_guard
#print axioms Handles.detach_eq_of_inv
#print axioms Handles.detach_live_self_of_guard
#print axioms Handles.detach_live_of_ne
#print axioms Handles.detach_gen
#print axioms Handles.detach_epoch
#print axioms Handles.detach_mem
#print axioms Handles.detach_lastWrite_of_guard
#print axioms Handles.detach_lastWrite_of_not_guard
#print axioms Handles.detach_live_true_imp
#print axioms Handles.detach_idem
#print axioms Handles.detach_after_rebind_no_effect
#print axioms Handles.newEpoch_live
#print axioms Handles.newEpoch_gen
#print axioms Handles.newEpoch_mem
#print axioms Handles.newEpoch_epoch
#print axioms Handles.newEpoch_lastWrite
#print axioms Handles.newEpoch_epoch_strict
#print axioms Handles.not_valid_newEpoch_of_epoch_eq
#print axioms Handles.not_valid_newEpoch_of_valid
#print axioms Handles.tryUse_eq_self_of_not_valid
#print axioms Handles.tryUse_eq_of_valid
#print axioms Handles.tryUse_eq_self_of_live_false
#print axioms Handles.tryUse_eq_self_of_gen_ne
#print axioms Handles.tryUse_eq_self_of_epoch_ne
#print axioms Handles.tryUse_eq_self_of_gen_zero
#print axioms Handles.tryUse_newEpoch_of_epoch_eq
#print axioms Handles.tryUse_newEpoch_of_valid
#print axioms Handles.tryUse_live
#print axioms Handles.tryUse_gen
#print axioms Handles.tryUse_epoch
#print axioms Handles.tryUse_mem
#print axioms Handles.tryUse_lastWrite
#print axioms Handles.tryUse_mem_of_valid
#print axioms Handles.tryUse_mem_of_not_valid
#print axioms Handles.tryUse_lastWrite_of_valid
#print axioms Handles.tryUse_lastWrite_of_not_valid

-- Preservation.lean (10)
#print axioms Handles.inv_bind
#print axioms Handles.inv_detach
#print axioms Handles.inv_newEpoch
#print axioms Handles.inv_tryUse
#print axioms Handles.inv_step
#print axioms Handles.trInv
#print axioms Handles.mtrInv
#print axioms Handles.execution_inv
#print axioms Handles.run_inv
#print axioms Handles.reachable_inv

-- Monotonicity.lean (8)
#print axioms Handles.gen_step_mono
#print axioms Handles.epoch_step_mono
#print axioms Handles.mtr_gen_mono
#print axioms Handles.mtr_epoch_mono
#print axioms Handles.live_false_to_true_step_gen_lt
#print axioms Handles.live_false_to_true_mtr_gen_lt
#print axioms Handles.previously_valid_gen_lt_of_bind
#print axioms Handles.execution_safety

-- Invalidation.lean (15)
#print axioms Handles.mtr_single_step
#print axioms Handles.valid_of_valid_between_mtr
#print axioms Handles.once_invalid_never_valid
#print axioms Handles.invalidation_permanent
#print axioms Handles.after_detach_never_valid
#print axioms Handles.after_detach_never_valid_canReach
#print axioms Handles.after_newEpoch_never_valid
#print axioms Handles.after_newEpoch_never_valid_canReach
#print axioms Handles.rebind_state_invalid
#print axioms Handles.after_rebind_never_valid
#print axioms Handles.after_rebind_never_valid_canReach
#print axioms Handles.newEpoch_old_handle_no_bypass
#print axioms Handles.Examples.forged_not_valid_init
#print axioms Handles.Examples.forged_valid_after_bind
#print axioms Handles.Examples.never_valid_future_gen_becomes_valid

-- Defects.lean (40)
#print axioms Handles.Defects.noGen_mtr_run
#print axioms Handles.Defects.noEpoch_mtr_run
#print axioms Handles.Defects.detachNoGen_mtr_run
#print axioms Handles.Defects.correctRunNoGen_reachable
#print axioms Handles.Defects.buggyRunNoGen_reachable
#print axioms Handles.Defects.correctRunNoGen_inv
#print axioms Handles.Defects.correctRunNoGen_mem
#print axioms Handles.Defects.correctRunNoGen_lastWrite
#print axioms Handles.Defects.buggyRunNoGen_mem
#print axioms Handles.Defects.buggyRunNoGen_mem_ne
#print axioms Handles.Defects.buggyRunNoGen_lastWrite
#print axioms Handles.Defects.buggyRunNoGen_live
#print axioms Handles.Defects.buggyRunNoGen_gen
#print axioms Handles.Defects.buggyRunNoGen_epoch
#print axioms Handles.Defects.buggyRunNoGen_not_inv
#print axioms Handles.Defects.noGen_counterexample
#print axioms Handles.Defects.correctRunNoEpoch_reachable
#print axioms Handles.Defects.buggyRunNoEpoch_reachable
#print axioms Handles.Defects.correctRunNoEpoch_inv
#print axioms Handles.Defects.correctRunNoEpoch_mem
#print axioms Handles.Defects.correctRunNoEpoch_lastWrite
#print axioms Handles.Defects.correctRunNoEpoch_epoch
#print axioms Handles.Defects.buggyRunNoEpoch_mem
#print axioms Handles.Defects.buggyRunNoEpoch_mem_ne
#print axioms Handles.Defects.buggyRunNoEpoch_lastWrite
#print axioms Handles.Defects.buggyRunNoEpoch_live
#print axioms Handles.Defects.buggyRunNoEpoch_gen
#print axioms Handles.Defects.buggyRunNoEpoch_epoch
#print axioms Handles.Defects.buggyRunNoEpoch_not_inv
#print axioms Handles.Defects.noEpoch_counterexample
#print axioms Handles.Defects.correctRunDetach_reachable
#print axioms Handles.Defects.buggyRunDetach_reachable
#print axioms Handles.Defects.correctRunDetach_inv
#print axioms Handles.Defects.correctRunDetach_live
#print axioms Handles.Defects.correctRunDetach_gen
#print axioms Handles.Defects.correctRunDetach_valid_h2
#print axioms Handles.Defects.buggyRunDetach_live
#print axioms Handles.Defects.buggyRunDetach_gen
#print axioms Handles.Defects.buggyRunDetach_not_valid_h2
#print axioms Handles.Defects.detachNoGen_counterexample
