import Unified.Core
import Unified.Invariant
import Unified.Preservation
import Unified.Safety
import Unified.Refinement
import Unified.Defects
import Unified.Nonvacuity
import HotReload.Preservation
import Handles.Preservation
import Callbacks.Invariant

/-!
# Real import / API check log

`#check` confirms that the three projections target the actual imported old
state types, old `step`/`lts` functions, old invariant structures and old
preservation theorems, not renamed copies.
-/

-- Real old HotReload API
#check HotReload.State
#check HotReload.step
#check HotReload.lts
#check HotReload.run
#check HotReload.Inv
#check HotReload.Inv.init_inv
#check HotReload.mtrInv
#check HotReload.execution_inv

-- Real old Handles API
#check Handles.State
#check Handles.step
#check Handles.lts
#check Handles.run
#check Handles.Inv
#check Handles.init_inv
#check Handles.run_inv
#check Handles.mtrInv

-- Real old Callbacks API and its Composition dependency
#check Callbacks.State
#check Callbacks.step
#check Callbacks.lts
#check Callbacks.run
#check Callbacks.Inv
#check Callbacks.CompletionSound
#check Callbacks.run_inv
#check Callbacks.mtrInv
#check Composition.State
#check Composition.step

-- Projections and refinement theorems
#check Unified.projectHotReload
#check Unified.projectHandles
#check Unified.projectCallbacks
#check Unified.project_init_hot
#check Unified.project_init_handles
#check Unified.project_init_callbacks
#check Unified.step_sim_hot
#check Unified.step_sim_handles
#check Unified.step_sim_callbacks
#check Unified.run_projection_hot
#check Unified.run_projection_handles
#check Unified.run_projection_callbacks
#check Unified.project_mtr_simulation_hot
#check Unified.project_mtr_simulation_handles
#check Unified.project_mtr_simulation_callbacks
#check Unified.projected_hot_inv
#check Unified.projected_handles_inv
#check Unified.projected_callbacks_inv
#check Unified.projection_invariant_hot
#check Unified.projection_invariant_handles
#check Unified.projection_invariant_callbacks
#check Unified.project_reachable_hot_inv
#check Unified.project_reachable_handles_inv
#check Unified.project_reachable_callbacks_inv
#check Unified.projected_callbacks_completionSound

-- Unified safety and defects
#check Unified.Inv
#check Unified.init_inv
#check Unified.inv_step
#check Unified.trInv
#check Unified.mtrInv
#check Unified.execution_inv
#check Unified.run_inv
#check Unified.reachable_inv
#check Unified.exec_fst_eq_self_of_error
#check Unified.only_successful_commit_or_direct_write_changes_mem
#check Unified.complete_changes_iff_guard
#check Unified.complete_done_no_effect
#check Unified.zero_ticket_complete_no_effect
#check Unified.ignoreTicket_buggy_not_completionSound
#check Unified.skipHandle_buggy_not_inv
#check Unified.skipSession_buggy_not_inv
