import Progress.Basic
import Progress.StepLemmas
import Progress.Liveness
import Progress.Examples
import Progress.Counterexamples

/-!
# Axiom audit for the Progress library

This module only prints `#print axioms` for every declaration of the `Progress`
library (theorems, definitions and the decidable `Enabled` instance).  It declares no
theorem, axiom or definition of its own.  Only standard axioms or no axioms
should appear in the output.
-/

-- ===== Progress.Basic =====
#print axioms Progress.Executes
#print axioms Progress.Enabled
#print axioms Progress.WeakFair
#print axioms Progress.WorkerFair
#print axioms Progress.EventuallyFrom
#print axioms Progress.executes_zero
#print axioms Progress.executes_step
#print axioms Progress.eventuallyFrom_iff
#print axioms Progress.enabled_iff_reply_ok
#print axioms Progress.enabled_iff_exists_exec_ok
#print axioms Progress.enabled_of_reply_ok
#print axioms Progress.not_enabled_of_reply_error
#print axioms Progress.decidableEnabled
#print axioms Progress.exists_error_of_not_enabled
#print axioms Progress.step_eq_self_of_not_enabled
#print axioms Progress.weakFair_apply

-- ===== Progress.StepLemmas =====
#print axioms Progress.enabled_attach_iff
#print axioms Progress.enabled_detachSession_iff
#print axioms Progress.enabled_finishDrain_iff
#print axioms Progress.enabled_register_iff
#print axioms Progress.enabled_unregister_iff
#print axioms Progress.enabled_bind_iff
#print axioms Progress.enabled_detachHandle_iff
#print axioms Progress.enabled_newEpoch_iff
#print axioms Progress.enabled_submit_iff
#print axioms Progress.enabled_complete_iff
#print axioms Progress.enabled_reclaimDone_iff
#print axioms Progress.enabled_tryCommit_iff
#print axioms Progress.step_ne_self_of_enabled
#print axioms Progress.job_fields_frame_of_done_to_done
#print axioms Progress.job_fields_eq_of_done_all
#print axioms Progress.jobTicket_step_of_pending
#print axioms Progress.jobState_step_of_pending
#print axioms Progress.pending_step_eq_done_iff
#print axioms Progress.complete_step_jobState_done
#print axioms Progress.active_attach_step_pos
#print axioms Progress.draining_step_subset_of_active_zero
#print axioms Progress.sessGen_step_eq_of_active_zero_next_zero
#print axioms Progress.TryCommitGate
#print axioms Progress.StableTryCommitGate
#print axioms Progress.tryCommitGate_imp_guard
#print axioms Progress.enabled_tryCommit_of_gate
#print axioms Progress.enabled_tryCommit_of_stableGate
#print axioms Progress.tryCommit_step_frame
#print axioms Progress.tryCommit_effect_of_gate
#print axioms Progress.tryCommit_after_commit_error

-- ===== Progress.Liveness =====
#print axioms Progress.workerCompletionLiveness
#print axioms Progress.workerCompletionLiveness_eventually
#print axioms Progress.exists_selected_enabled_until
#print axioms Progress.CommitPost
#print axioms Progress.commitOutcome
#print axioms Progress.tryCommitGate_at_of_guard_payload
#print axioms Progress.commitLiveness_select
#print axioms Progress.commitLiveness_continuousEnabled_vacuous
#print axioms Progress.commitLiveness_until_taken
#print axioms Progress.commitLiveness_of_stableGate_vacuous
#print axioms Progress.not_stably_enabled_tryCommit_of_weakFair
#print axioms Progress.not_stably_enabled_attach_of_weakFair
#print axioms Progress.not_stably_enabled_finishDrain_of_weakFair
#print axioms Progress.worker_then_commit
#print axioms Progress.drainAttachLiveness
#print axioms Progress.drainAttachLiveness_of_inv
#print axioms Progress.drainAttachLiveness_of_reachable
#print axioms Progress.drainAttachLiveness_of_all
#print axioms Progress.reclaimLiveness

-- ===== Progress.Examples =====
#print axioms Progress.trajectory
#print axioms Progress.trajectory_zero
#print axioms Progress.trajectory_succ
#print axioms Progress.trajectory_executes
#print axioms Progress.demoCommit
#print axioms Progress.DemoState
#print axioms Progress.demoCfg
#print axioms Progress.demoInit
#print axioms Progress.demoH1
#print axioms Progress.demoH2
#print axioms Progress.allDisabled_of_profile
#print axioms Progress.demoCmd
#print axioms Progress.demoSt
#print axioms Progress.demo_executes
#print axioms Progress.demoSt17_active
#print axioms Progress.demoSt17_sessGen
#print axioms Progress.demoSt17_draining
#print axioms Progress.demoSt17_epoch
#print axioms Progress.demoSt17_live
#print axioms Progress.demoSt17_gen
#print axioms Progress.demoSt17_job
#print axioms Progress.demoSt17_allDisabled
#print axioms Progress.demoCmd_eq_default
#print axioms Progress.demoSt17_step_attach
#print axioms Progress.demoSt_ge17
#print axioms Progress.demo_pending_iff
#print axioms Progress.demo_workerFair
#print axioms Progress.demo_weakFair
#print axioms Progress.demoSt4_pending
#print axioms Progress.demoSt4_ticket
#print axioms Progress.demoSt5_done
#print axioms Progress.demoSt5_payload
#print axioms Progress.demoSt5_owner
#print axioms Progress.demoSt5_mem
#print axioms Progress.demoSt6_mem
#print axioms Progress.demoSt6_lastCommit
#print axioms Progress.demoSt6_job
#print axioms Progress.demoSt6_ticket
#print axioms Progress.demoSt7_active
#print axioms Progress.demoSt7_sessGen
#print axioms Progress.demoSt7_draining
#print axioms Progress.demoSt8_draining
#print axioms Progress.demoSt8_active
#print axioms Progress.demoSt8_sessGen
#print axioms Progress.demoSt9_active
#print axioms Progress.demoSt9_sessGen
#print axioms Progress.demoSt10_pending
#print axioms Progress.demoSt10_ticket
#print axioms Progress.demoSt11_done
#print axioms Progress.demoSt12_job
#print axioms Progress.demoSt12_owner
#print axioms Progress.demoSt12_ticket
#print axioms Progress.demo_workerCompletion_apply
#print axioms Progress.demo_workerCompletion_witness
#print axioms Progress.demo_gate_5
#print axioms Progress.demo_commit_stable_to_taken
#print axioms Progress.demo_commit_apply
#print axioms Progress.demo_commit_witness
#print axioms Progress.demo_commit_mem_decide
#print axioms Progress.demo_drain_setup
#print axioms Progress.demo_drain_then_attach
#print axioms Progress.demo_drain_apply
#print axioms Progress.demo_drain_witness
#print axioms Progress.demo_reclaim_apply
#print axioms Progress.demo_reclaim_via_commit
#print axioms Progress.overlapCfg
#print axioms Progress.overlapCmd
#print axioms Progress.overlapSt
#print axioms Progress.overlap_executes
#print axioms Progress.overlapSt11_active
#print axioms Progress.overlapSt11_sessGen
#print axioms Progress.overlapSt11_draining
#print axioms Progress.overlapSt11_epoch
#print axioms Progress.overlapSt11_live
#print axioms Progress.overlapSt11_gen
#print axioms Progress.overlapSt11_job
#print axioms Progress.overlapSt11_allDisabled
#print axioms Progress.overlapCmd_eq_default
#print axioms Progress.overlapSt11_step_attach
#print axioms Progress.overlapSt_ge11
#print axioms Progress.overlap_weakFair
#print axioms Progress.overlapSt3_active
#print axioms Progress.overlapSt3_sessGen
#print axioms Progress.overlapSt3_draining
#print axioms Progress.overlapSt4_active
#print axioms Progress.overlapSt4_sessGen
#print axioms Progress.overlap_attach_while_draining
#print axioms Progress.overlap_drain_apply

-- ===== Progress.Counterexamples =====
#print axioms Progress.nfCfg
#print axioms Progress.nfCmd
#print axioms Progress.nfSt
#print axioms Progress.nf_init_newEpoch_disabled
#print axioms Progress.nfSt_eq_init
#print axioms Progress.nf_attach_enabled
#print axioms Progress.nf_not_weakFair
#print axioms Progress.nf_active_zero
#print axioms Progress.nf_no_attach
#print axioms Progress.fdCfg
#print axioms Progress.fdCmd
#print axioms Progress.fdSt
#print axioms Progress.fdSt2_active
#print axioms Progress.fdSt2_sessGen
#print axioms Progress.fdSt2_draining
#print axioms Progress.fdSt2_attach_disabled
#print axioms Progress.fdCmd_eq_default
#print axioms Progress.fdSt_ge2
#print axioms Progress.fd_finishDrain_enabled
#print axioms Progress.fd_not_weakFair_finish
#print axioms Progress.fd_weakFair_attach
#print axioms Progress.fd_active_zero_forever
#print axioms Progress.fd_no_attach
#print axioms Progress.nwCfg
#print axioms Progress.nwH1
#print axioms Progress.nwCmd
#print axioms Progress.nwSt
#print axioms Progress.nwSt3_job
#print axioms Progress.nwSt3_ticket
#print axioms Progress.nwSt3_newEpoch_disabled
#print axioms Progress.nwCmd_eq_default
#print axioms Progress.nwSt_ge3
#print axioms Progress.nw_pending_forever
#print axioms Progress.nw_no_done
#print axioms Progress.nw_not_workerFair
#print axioms Progress.brCfg
#print axioms Progress.brH1
#print axioms Progress.brCmd
#print axioms Progress.brSt
#print axioms Progress.brSt8_active
#print axioms Progress.brSt8_sessGen
#print axioms Progress.brSt8_draining
#print axioms Progress.brSt8_epoch
#print axioms Progress.brSt8_live
#print axioms Progress.brSt8_gen
#print axioms Progress.brSt8_job
#print axioms Progress.brSt8_allDisabled
#print axioms Progress.brCmd_eq_default
#print axioms Progress.brSt_ge8
#print axioms Progress.br_pending_iff
#print axioms Progress.br_workerFair
#print axioms Progress.br_weakFair
#print axioms Progress.brSt3_job
#print axioms Progress.brSt4_done
#print axioms Progress.brSt4_try_enabled
#print axioms Progress.brSt5_try_disabled
#print axioms Progress.br_never_commit
#print axioms Progress.br_no_commit
#print axioms Progress.broken_gate_counterexample
