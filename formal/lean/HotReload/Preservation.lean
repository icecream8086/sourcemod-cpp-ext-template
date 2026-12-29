import HotReload.Invariant

-- 通用模型的所有引理都在同一组类型参数/可判定实例下陈述；未用到的实例参数是
-- 为保持签名一致而保留的，关闭该风格 linter（不影响任何正确性检查）。
set_option linter.unusedSectionVars false

/-!
# 不变量归纳：初始状态与每个迁移保持 `Inv`

每个动作一个 `inv_*` 引理，均由守卫分情况并逐字段检查。因为所有动作都是全函数
（无效调用为 stutter），这里也同时覆盖了“无效调用不破坏不变量”。

最后把单步保持提升为 CSLib `LTS.TrInv`，再经 CSLib 的
`Cslib.LTS.mtrInv_of_trInv` 提升为任意有限执行 `MTr` 的保持定理。
-/

namespace HotReload

variable {P S J Op Sigma : Type*}
variable [DecidableEq P] [DecidableEq S] [DecidableEq J]

/-! ## Attach -/

theorem inv_attach {s : State P S J Sigma} (h : Inv s) (allowOverlap : Bool) (p : P) :
    Inv (doAttach allowOverlap s p) := by
  by_cases hg : s.active p = 0 ∧ (allowOverlap = true ∨ s.draining p = ∅)
  · have hact : s.active p = 0 := hg.1
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q
      by_cases hq : q = p
      · subst hq; exact Or.inr (by simp [doAttach, hg])
      · simpa [doAttach, hg, Function.update, hq] using h.active_zero_or_lastGen q
    · intro q slot hown
      have hown' : s.owner q slot ≠ 0 := by simpa [doAttach, hg] using hown
      by_cases hq : q = p
      · subst hq
        have hcur := h.owner_current q slot hown'
        rw [hact] at hcur
        exact (hown' hcur.symm).elim
      · simpa [doAttach, hg, Function.update, hq] using h.owner_current q slot hown'
    · intro q
      by_cases hq : q = p
      · subst hq; exact Or.inl (by simp [doAttach, hg])
      · simpa [doAttach, hg, Function.update, hq] using h.writer_current q
    · intro j hidle
      simpa [doAttach, hg] using h.idle_jobOwner j (by simpa [doAttach, hg] using hidle)
    · intro j hne
      simpa [doAttach, hg] using h.nonidle_jobOwner j (by simpa [doAttach, hg] using hne)
    · intro j hj
      have hj' : s.jobOwner j ≠ 0 := by simpa [doAttach, hg] using hj
      by_cases hjp : s.jobPlugin j = p
      · have hle := h.jobOwner_le_lastGen j hj'
        rw [hjp] at hle
        simp [doAttach, hg, Function.update, hjp]
        omega
      · simpa [doAttach, hg, Function.update, hjp] using h.jobOwner_le_lastGen j hj'
    · intro q g' hmem
      have hmem' : g' ∈ s.draining q := by simpa [doAttach, hg] using hmem
      by_cases hq : q = p
      · subst hq
        have hb := h.draining_pos_le q g' hmem'
        simp [doAttach, hg, Function.update]
        exact ⟨hb.1, by omega⟩
      · simpa [doAttach, hg, Function.update, hq] using h.draining_pos_le q g' hmem'
    · intro q g' hmem
      have hmem' : g' ∈ s.dead q := by simpa [doAttach, hg] using hmem
      by_cases hq : q = p
      · subst hq
        have hb := h.dead_pos_le q g' hmem'
        simp [doAttach, hg, Function.update]
        exact ⟨hb.1, by omega⟩
      · simpa [doAttach, hg, Function.update, hq] using h.dead_pos_le q g' hmem'
    · intro q g' hmem hEq
      have hmem' : g' ∈ s.draining q := by simpa [doAttach, hg] using hmem
      by_cases hq : q = p
      · subst hq
        have hb := h.draining_pos_le q g' hmem'
        simp [doAttach, hg, Function.update] at hEq
        omega
      · have hEq' : s.active q = g' := by
          simpa [doAttach, hg, Function.update, hq] using hEq
        exact h.draining_ne_active q g' hmem' hEq'
    · intro q g' hmem hEq
      have hmem' : g' ∈ s.dead q := by simpa [doAttach, hg] using hmem
      by_cases hq : q = p
      · subst hq
        have hb := h.dead_pos_le q g' hmem'
        simp [doAttach, hg, Function.update] at hEq
        omega
      · have hEq' : s.active q = g' := by
          simpa [doAttach, hg, Function.update, hq] using hEq
        exact h.dead_ne_active q g' hmem' hEq'
    · intro q g' hmem hnot
      have hmem' : g' ∈ s.draining q := by simpa [doAttach, hg] using hmem
      have hnot' : g' ∈ s.dead q := by simpa [doAttach, hg] using hnot
      exact h.draining_dead_disjoint q g' hmem' hnot'
    · intro q g' h0 hle
      by_cases hq : q = p
      · subst hq
        have hle' : g' ≤ s.lastGen q + 1 := by
          simpa [doAttach, hg, Function.update] using hle
        by_cases heq : g' = s.lastGen q + 1
        · left; simp [doAttach, hg, heq]
        · have hlt : g' ≤ s.lastGen q := by omega
          rcases h.accounted q g' h0 hlt with ha | hd | hdd
          · rw [hact] at ha; omega
          · right; left; simpa [doAttach, hg] using hd
          · right; right; simpa [doAttach, hg] using hdd
      · have hle'' : g' ≤ s.lastGen q := by
          simpa [doAttach, hg, Function.update, hq] using hle
        rcases h.accounted q g' h0 hle'' with ha | hd | hdd
        · left; simpa [doAttach, hg, Function.update, hq] using ha
        · right; left; simpa [doAttach, hg, Function.update, hq] using hd
        · right; right; simpa [doAttach, hg, Function.update, hq] using hdd
  · have hst : doAttach allowOverlap s p = s := by simp [doAttach, hg]
    rw [hst]; exact h

/-! ## Detach -/

theorem inv_detach {s : State P S J Sigma} (h : Inv s) (p : P) (g : Nat) :
    Inv (doDetach s p g) := by
  by_cases hg : g ≠ 0 ∧ s.active p = g
  · have hg0 : g ≠ 0 := hg.1
    have hact : s.active p = g := hg.2
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q
      by_cases hq : q = p
      · subst hq; exact Or.inl (by simp [doDetach, hg])
      · simpa [doDetach, hg, Function.update, hq] using h.active_zero_or_lastGen q
    · intro q slot hown
      by_cases hq : q = p
      · subst hq
        have hne_g : s.owner q slot ≠ g := by
          intro heq
          apply hown
          simp [doDetach, hg, Function.update, heq]
        have hne0 : s.owner q slot ≠ 0 := by
          intro heq
          apply hown
          simp [doDetach, hg, Function.update, heq]
        have hcur := h.owner_current q slot hne0
        rw [hact] at hcur
        exact (hne_g hcur.symm).elim
      · have hown' : s.owner q slot ≠ 0 := by
          simpa [doDetach, hg, Function.update, hq] using hown
        simpa [doDetach, hg, Function.update, hq] using h.owner_current q slot hown'
    · intro q
      by_cases hq : q = p
      · subst hq; exact Or.inl (by simp [doDetach, hg])
      · simpa [doDetach, hg, Function.update, hq] using h.writer_current q
    · intro j hidle
      simpa [doDetach, hg] using h.idle_jobOwner j (by simpa [doDetach, hg] using hidle)
    · intro j hne
      simpa [doDetach, hg] using h.nonidle_jobOwner j (by simpa [doDetach, hg] using hne)
    · intro j hj
      have hj' : s.jobOwner j ≠ 0 := by simpa [doDetach, hg] using hj
      simpa [doDetach, hg] using h.jobOwner_le_lastGen j hj'
    · intro q h' hmem
      by_cases hq : q = p
      · subst hq
        have hmem' : h' ∈ insert g (s.draining q) := by
          simpa [doDetach, hg, Function.update] using hmem
        rcases Finset.mem_insert.mp hmem' with heqg | hmem''
        · have hlast : h' = s.lastGen q := by
            have hne : s.active q ≠ 0 := by omega
            have hactq := h.active_eq_lastGen hne
            omega
          simp [doDetach, hg]
          constructor <;> omega
        · have hb := h.draining_pos_le q h' hmem''
          simpa [doDetach, hg] using hb
      · have hmem' : h' ∈ s.draining q := by
          simpa [doDetach, hg, Function.update, hq] using hmem
        simpa [doDetach, hg, Function.update, hq] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doDetach, hg] using hmem
      simpa [doDetach, hg] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      by_cases hq : q = p
      · subst hq
        have hmem' : h' = g ∨ h' ∈ s.draining q := by
          simpa [doDetach, hg, Function.update, Finset.mem_insert] using hmem
        have hEq' : (0 : Nat) = h' := by
          simpa [doDetach, hg, Function.update] using hEq
        rcases hmem' with rfl | hmem''
        · omega
        · have hb := h.draining_pos_le q h' hmem''
          omega
      · have hmem' : h' ∈ s.draining q := by
          simpa [doDetach, hg, Function.update, hq] using hmem
        have hEq' : s.active q = h' := by
          simpa [doDetach, hg, Function.update, hq] using hEq
        exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doDetach, hg] using hmem
      by_cases hq : q = p
      · subst hq
        have hEq' : (0 : Nat) = h' := by
          simpa [doDetach, hg, Function.update] using hEq
        have hb := h.dead_pos_le q h' hmem'
        omega
      · have hEq' : s.active q = h' := by
          simpa [doDetach, hg, Function.update, hq] using hEq
        exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      by_cases hq : q = p
      · subst hq
        have hnot' : h' ∈ s.dead q := by simpa [doDetach, hg] using hnot
        have hmem' : h' = g ∨ h' ∈ s.draining q := by
          simpa [doDetach, hg, Function.update, Finset.mem_insert] using hmem
        rcases hmem' with rfl | hmem''
        · exact h.dead_ne_active q h' hnot' hact
        · exact h.draining_dead_disjoint q h' hmem'' hnot'
      · have hmem' : h' ∈ s.draining q := by
          simpa [doDetach, hg, Function.update, hq] using hmem
        have hnot' : h' ∈ s.dead q := by simpa [doDetach, hg] using hnot
        exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doDetach, hg] using hle
      by_cases hq : q = p
      · subst hq
        by_cases heq : h' = g
        · right; left; simp [doDetach, hg, Function.update, heq]
        · rcases h.accounted q h' h0 hle' with ha | hd | hdd
          · rw [hact] at ha; omega
          · right; left
            simpa [doDetach, hg, Function.update] using
              (Finset.mem_insert_of_mem (s := s.draining q) hd)
          · right; right; simpa [doDetach, hg] using hdd
      · rcases h.accounted q h' h0 hle' with ha | hd | hdd
        · left; simpa [doDetach, hg, Function.update, hq] using ha
        · right; left; simpa [doDetach, hg, Function.update, hq] using hd
        · right; right; simpa [doDetach, hg] using hdd
  · have hst : doDetach s p g = s := by simp [doDetach, hg]
    rw [hst]; exact h

/-! ## FinishDrain -/

theorem inv_finishDrain {s : State P S J Sigma} (h : Inv s) (p : P) (g : Nat) :
    Inv (doFinishDrain s p g) := by
  by_cases hg : g ≠ 0 ∧ g ∈ s.draining p
  · have hmem : g ∈ s.draining p := hg.2
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doFinishDrain, hg] using h.active_zero_or_lastGen q
    · intro q slot hown
      have hown' : s.owner q slot ≠ 0 := by simpa [doFinishDrain, hg] using hown
      simpa [doFinishDrain, hg] using h.owner_current q slot hown'
    · intro q; simpa [doFinishDrain, hg] using h.writer_current q
    · intro j hidle
      simpa [doFinishDrain, hg] using h.idle_jobOwner j
        (by simpa [doFinishDrain, hg] using hidle)
    · intro j hne
      simpa [doFinishDrain, hg] using h.nonidle_jobOwner j
        (by simpa [doFinishDrain, hg] using hne)
    · intro j hj
      have hj' : s.jobOwner j ≠ 0 := by simpa [doFinishDrain, hg] using hj
      simpa [doFinishDrain, hg] using h.jobOwner_le_lastGen j hj'
    · intro q h' hmem'
      by_cases hq : q = p
      · subst hq
        simp [doFinishDrain, hg, Function.update, Finset.mem_erase] at hmem'
        have hb := h.draining_pos_le q h' hmem'.2
        simpa [doFinishDrain, hg] using hb
      · have hmem'' : h' ∈ s.draining q := by
          simpa [doFinishDrain, hg, Function.update, hq] using hmem'
        simpa [doFinishDrain, hg] using h.draining_pos_le q h' hmem''
    · intro q h' hmem'
      by_cases hq : q = p
      · subst hq
        have hmem'' : h' = g ∨ h' ∈ s.dead q := by
          simpa [doFinishDrain, hg, Function.update, Finset.mem_insert] using hmem'
        rcases hmem'' with rfl | hmem'''
        · simpa [doFinishDrain, hg] using h.draining_pos_le q h' hmem
        · simpa [doFinishDrain, hg] using h.dead_pos_le q h' hmem'''
      · have hmem'' : h' ∈ s.dead q := by
          simpa [doFinishDrain, hg, Function.update, hq] using hmem'
        simpa [doFinishDrain, hg] using h.dead_pos_le q h' hmem''
    · intro q h' hmem' hEq
      have hEq' : s.active q = h' := by simpa [doFinishDrain, hg] using hEq
      have hmem'' : h' ∈ s.draining q := by
        by_cases hq : q = p
        · subst hq
          simp [doFinishDrain, hg, Function.update, Finset.mem_erase] at hmem'
          exact hmem'.2
        · simpa [doFinishDrain, hg, Function.update, hq] using hmem'
      exact h.draining_ne_active q h' hmem'' hEq'
    · intro q h' hmem' hEq
      have hEq' : s.active q = h' := by simpa [doFinishDrain, hg] using hEq
      by_cases hq : q = p
      · subst hq
        have hmem'' : h' = g ∨ h' ∈ s.dead q := by
          simpa [doFinishDrain, hg, Function.update, Finset.mem_insert] using hmem'
        rcases hmem'' with rfl | hmem'''
        · simpa [doFinishDrain, hg] using h.draining_ne_active q h' hmem hEq'
        · simpa [doFinishDrain, hg] using h.dead_ne_active q h' hmem''' hEq'
      · have hmem'' : h' ∈ s.dead q := by
          simpa [doFinishDrain, hg, Function.update, hq] using hmem'
        simpa [doFinishDrain, hg] using h.dead_ne_active q h' hmem'' hEq'
    · intro q h' hmem' hnot'
      by_cases hq : q = p
      · subst hq
        have hmem'' : h' ≠ g ∧ h' ∈ s.draining q := by
          simpa [doFinishDrain, hg, Function.update, Finset.mem_erase] using hmem'
        have hnot'' : h' = g ∨ h' ∈ s.dead q := by
          simpa [doFinishDrain, hg, Function.update, Finset.mem_insert] using hnot'
        rcases hnot'' with rfl | hnot'''
        · exact hmem''.1 rfl
        · exact h.draining_dead_disjoint q h' hmem''.2 hnot'''
      · have hmem'' : h' ∈ s.draining q := by
          simpa [doFinishDrain, hg, Function.update, hq] using hmem'
        have hnot'' : h' ∈ s.dead q := by
          simpa [doFinishDrain, hg, Function.update, hq] using hnot'
        exact h.draining_dead_disjoint q h' hmem'' hnot''
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doFinishDrain, hg] using hle
      by_cases hq : q = p
      · subst hq
        by_cases heq : h' = g
        · right; right; simp [doFinishDrain, hg, Function.update, heq]
        · rcases h.accounted q h' h0 hle' with ha | hd | hdd
          · left; simpa [doFinishDrain, hg] using ha
          · right; left
            simpa [doFinishDrain, hg, Function.update] using
              (Finset.mem_erase.mpr ⟨heq, hd⟩ : h' ∈ (s.draining q).erase g)
          · right; right
            simpa [doFinishDrain, hg, Function.update] using
              (Finset.mem_insert_of_mem (s := s.dead q) hdd)
      · rcases h.accounted q h' h0 hle' with ha | hd | hdd
        · left; simpa [doFinishDrain, hg] using ha
        · right; left; simpa [doFinishDrain, hg, Function.update, hq] using hd
        · right; right; simpa [doFinishDrain, hg, Function.update, hq] using hdd
  · have hst : doFinishDrain s p g = s := by simp [doFinishDrain, hg]
    rw [hst]; exact h

/-! ## Register -/

theorem inv_register {s : State P S J Sigma} (h : Inv s) (p : P) (g : Nat) (slot : S) :
    Inv (doRegister s p g slot) := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = 0
  · have hact : s.active p = g := hg.2.1
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doRegister, hg] using h.active_zero_or_lastGen q
    · intro q sl hown
      by_cases hq : q = p
      · subst hq
        by_cases hsl : sl = slot
        · subst hsl
          simp [doRegister, hg, Function.update]
        · have hown' : s.owner q sl ≠ 0 := by
            intro hz
            apply hown
            simp [doRegister, hg, Function.update, hsl, hz]
          simpa [doRegister, hg, Function.update, hsl] using h.owner_current q sl hown'
      · have hown' : s.owner q sl ≠ 0 := by
          intro hz
          apply hown
          simp [doRegister, hg, Function.update, hq, hz]
        simpa [doRegister, hg, Function.update, hq] using h.owner_current q sl hown'
    · intro q; simpa [doRegister, hg] using h.writer_current q
    · intro j hidle
      simpa [doRegister, hg] using h.idle_jobOwner j
        (by simpa [doRegister, hg] using hidle)
    · intro j hne
      simpa [doRegister, hg] using h.nonidle_jobOwner j
        (by simpa [doRegister, hg] using hne)
    · intro j hj
      have hj' : s.jobOwner j ≠ 0 := by simpa [doRegister, hg] using hj
      simpa [doRegister, hg] using h.jobOwner_le_lastGen j hj'
    · intro q h' hmem
      have hmem' : h' ∈ s.draining q := by simpa [doRegister, hg] using hmem
      simpa [doRegister, hg] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doRegister, hg] using hmem
      simpa [doRegister, hg] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.draining q := by simpa [doRegister, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doRegister, hg] using hEq
      exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doRegister, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doRegister, hg] using hEq
      exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      have hmem' : h' ∈ s.draining q := by simpa [doRegister, hg] using hmem
      have hnot' : h' ∈ s.dead q := by simpa [doRegister, hg] using hnot
      exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doRegister, hg] using hle
      rcases h.accounted q h' h0 hle' with ha | hd | hdd
      · left; simpa [doRegister, hg] using ha
      · right; left; simpa [doRegister, hg] using hd
      · right; right; simpa [doRegister, hg] using hdd
  · have hst : doRegister s p g slot = s := by simp [doRegister, hg]
    rw [hst]; exact h

/-! ## Unregister -/

theorem inv_unregister {s : State P S J Sigma} (h : Inv s) (p : P) (g : Nat) (slot : S) :
    Inv (doUnregister s p g slot) := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.owner p slot = g
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doUnregister, hg] using h.active_zero_or_lastGen q
    · intro q sl hown
      by_cases hq : q = p
      · subst hq
        by_cases hsl : sl = slot
        · subst hsl
          exact (hown (by simp [doUnregister, hg, Function.update])).elim
        · have hown' : s.owner q sl ≠ 0 := by
            intro hz
            apply hown
            simp [doUnregister, hg, Function.update, hsl, hz]
          simpa [doUnregister, hg, Function.update, hsl] using h.owner_current q sl hown'
      · have hown' : s.owner q sl ≠ 0 := by
          intro hz
          apply hown
          simp [doUnregister, hg, Function.update, hq, hz]
        simpa [doUnregister, hg, Function.update, hq] using h.owner_current q sl hown'
    · intro q; simpa [doUnregister, hg] using h.writer_current q
    · intro j hidle
      simpa [doUnregister, hg] using h.idle_jobOwner j
        (by simpa [doUnregister, hg] using hidle)
    · intro j hne
      simpa [doUnregister, hg] using h.nonidle_jobOwner j
        (by simpa [doUnregister, hg] using hne)
    · intro j hj
      have hj' : s.jobOwner j ≠ 0 := by simpa [doUnregister, hg] using hj
      simpa [doUnregister, hg] using h.jobOwner_le_lastGen j hj'
    · intro q h' hmem
      have hmem' : h' ∈ s.draining q := by simpa [doUnregister, hg] using hmem
      simpa [doUnregister, hg] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doUnregister, hg] using hmem
      simpa [doUnregister, hg] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.draining q := by simpa [doUnregister, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doUnregister, hg] using hEq
      exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doUnregister, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doUnregister, hg] using hEq
      exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      have hmem' : h' ∈ s.draining q := by simpa [doUnregister, hg] using hmem
      have hnot' : h' ∈ s.dead q := by simpa [doUnregister, hg] using hnot
      exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doUnregister, hg] using hle
      rcases h.accounted q h' h0 hle' with ha | hd | hdd
      · left; simpa [doUnregister, hg] using ha
      · right; left; simpa [doUnregister, hg] using hd
      · right; right; simpa [doUnregister, hg] using hdd
  · have hst : doUnregister s p g slot = s := by simp [doUnregister, hg]
    rw [hst]; exact h

/-! ## Submit -/

theorem inv_submit {s : State P S J Sigma} (h : Inv s) (p : P) (g : Nat) (j : J) :
    Inv (doSubmit s p g j) := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobState j = .idle
  · have hg0 : g ≠ 0 := hg.1
    have hact : s.active p = g := hg.2.1
    have hjp : s.jobPlugin j = p := hg.2.2.1
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doSubmit, hg] using h.active_zero_or_lastGen q
    · intro q slot hown
      have hown' : s.owner q slot ≠ 0 := by simpa [doSubmit, hg] using hown
      simpa [doSubmit, hg] using h.owner_current q slot hown'
    · intro q; simpa [doSubmit, hg] using h.writer_current q
    · intro j' hidle
      by_cases hj : j' = j
      · subst hj
        have hnp : (doSubmit s p g j').jobState j' = .pending := by
          simp [doSubmit, hg, Function.update]
        rw [hnp] at hidle
        cases hidle
      · have hidle' : s.jobState j' = .idle := by
          simpa [doSubmit, hg, Function.update, hj] using hidle
        simpa [doSubmit, hg, Function.update, hj] using h.idle_jobOwner j' hidle'
    · intro j' hne
      by_cases hj : j' = j
      · subst hj
        have hpos : (doSubmit s p g j').jobOwner j' = g := by
          simp [doSubmit, hg, Function.update]
        rw [hpos]; exact hg0
      · have hne' : s.jobState j' ≠ .idle := by
          simpa [doSubmit, hg, Function.update, hj] using hne
        simpa [doSubmit, hg, Function.update, hj] using h.nonidle_jobOwner j' hne'
    · intro j' hj
      by_cases hjj : j' = j
      · subst hjj
        have hpos : (doSubmit s p g j').jobOwner j' = g := by
          simp [doSubmit, hg, Function.update]
        rw [hpos]
        have hlast : g ≤ s.lastGen (s.jobPlugin j') := by
          rw [hjp]
          have hne : s.active p ≠ 0 := by omega
          have := h.active_eq_lastGen hne
          omega
        simpa [doSubmit, hg, hjp] using hlast
      · have hj' : s.jobOwner j' ≠ 0 := by
          simpa [doSubmit, hg, Function.update, hjj] using hj
        simpa [doSubmit, hg, Function.update, hjj] using h.jobOwner_le_lastGen j' hj'
    · intro q h' hmem
      have hmem' : h' ∈ s.draining q := by simpa [doSubmit, hg] using hmem
      simpa [doSubmit, hg] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doSubmit, hg] using hmem
      simpa [doSubmit, hg] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.draining q := by simpa [doSubmit, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doSubmit, hg] using hEq
      exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doSubmit, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doSubmit, hg] using hEq
      exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      have hmem' : h' ∈ s.draining q := by simpa [doSubmit, hg] using hmem
      have hnot' : h' ∈ s.dead q := by simpa [doSubmit, hg] using hnot
      exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doSubmit, hg] using hle
      rcases h.accounted q h' h0 hle' with ha | hd | hdd
      · left; simpa [doSubmit, hg] using ha
      · right; left; simpa [doSubmit, hg] using hd
      · right; right; simpa [doSubmit, hg] using hdd
  · have hst : doSubmit s p g j = s := by simp [doSubmit, hg]
    rw [hst]; exact h

/-! ## Complete -/

theorem inv_complete {s : State P S J Sigma} (h : Inv s) (j : J) :
    Inv (doComplete s j) := by
  by_cases hp : s.jobState j = .pending
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doComplete, hp] using h.active_zero_or_lastGen q
    · intro q slot hown
      have hown' : s.owner q slot ≠ 0 := by simpa [doComplete, hp] using hown
      simpa [doComplete, hp] using h.owner_current q slot hown'
    · intro q; simpa [doComplete, hp] using h.writer_current q
    · intro j' hidle
      by_cases hj : j' = j
      · subst hj
        have hdone : (doComplete s j').jobState j' = .done := by
          simp [doComplete, hp, Function.update]
        rw [hdone] at hidle
        cases hidle
      · have hidle' : s.jobState j' = .idle := by
          simpa [doComplete, hp, Function.update, hj] using hidle
        simpa [doComplete, hp, Function.update, hj] using h.idle_jobOwner j' hidle'
    · intro j' hne
      by_cases hj : j' = j
      · subst hj
        have hpos : s.jobOwner j' ≠ 0 := h.nonidle_jobOwner j' (by simp [hp])
        simpa [doComplete, hp, Function.update] using hpos
      · have hne' : s.jobState j' ≠ .idle := by
          simpa [doComplete, hp, Function.update, hj] using hne
        simpa [doComplete, hp, Function.update, hj] using h.nonidle_jobOwner j' hne'
    · intro j' hj
      have hj' : s.jobOwner j' ≠ 0 := by simpa [doComplete, hp] using hj
      simpa [doComplete, hp] using h.jobOwner_le_lastGen j' hj'
    · intro q h' hmem
      have hmem' : h' ∈ s.draining q := by simpa [doComplete, hp] using hmem
      simpa [doComplete, hp] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doComplete, hp] using hmem
      simpa [doComplete, hp] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.draining q := by simpa [doComplete, hp] using hmem
      have hEq' : s.active q = h' := by simpa [doComplete, hp] using hEq
      exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doComplete, hp] using hmem
      have hEq' : s.active q = h' := by simpa [doComplete, hp] using hEq
      exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      have hmem' : h' ∈ s.draining q := by simpa [doComplete, hp] using hmem
      have hnot' : h' ∈ s.dead q := by simpa [doComplete, hp] using hnot
      exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doComplete, hp] using hle
      rcases h.accounted q h' h0 hle' with ha | hd | hdd
      · left; simpa [doComplete, hp] using ha
      · right; left; simpa [doComplete, hp] using hd
      · right; right; simpa [doComplete, hp] using hdd
  · have hst : doComplete s j = s := by simp [doComplete, hp]
    rw [hst]; exact h

/-! ## Apply -/

theorem inv_apply {s : State P S J Sigma} (h : Inv s) (commit : Op → Sigma → Sigma)
    (p : P) (g : Nat) (j : J) (op : Op) :
    Inv (doApply commit s p g j op) := by
  by_cases hg : g ≠ 0 ∧ s.active p = g ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧
      s.jobState j = .done
  · have hact : s.active p = g := hg.2.1
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doApply, hg] using h.active_zero_or_lastGen q
    · intro q slot hown
      have hown' : s.owner q slot ≠ 0 := by simpa [doApply, hg] using hown
      simpa [doApply, hg] using h.owner_current q slot hown'
    · intro q
      by_cases hq : q = p
      · subst hq
        right
        simp [doApply, hg, Function.update]
      · simpa [doApply, hg, Function.update, hq] using h.writer_current q
    · intro j' hidle
      by_cases hj : j' = j
      · subst hj; simp [doApply, hg, Function.update]
      · have hidle' : s.jobState j' = .idle := by
          simpa [doApply, hg, Function.update, hj] using hidle
        have := h.idle_jobOwner j' hidle'
        simpa [doApply, hg, Function.update, hj] using this
    · intro j' hne
      by_cases hj : j' = j
      · subst hj
        have hnow : (doApply commit s p g j' op).jobState j' = .idle := by
          simp [doApply, hg, Function.update]
        rw [hnow] at hne
        exact absurd rfl hne
      · have hne' : s.jobState j' ≠ .idle := by
          simpa [doApply, hg, Function.update, hj] using hne
        have := h.nonidle_jobOwner j' hne'
        simpa [doApply, hg, Function.update, hj] using this
    · intro j' hj
      by_cases hjj : j' = j
      · subst hjj
        have hzero : (doApply commit s p g j' op).jobOwner j' = 0 := by
          simp [doApply, hg, Function.update]
        rw [hzero] at hj
        exact absurd rfl hj
      · have hj' : s.jobOwner j' ≠ 0 := by
          simpa [doApply, hg, Function.update, hjj] using hj
        simpa [doApply, hg, Function.update, hjj] using h.jobOwner_le_lastGen j' hj'
    · intro q h' hmem
      have hmem' : h' ∈ s.draining q := by simpa [doApply, hg] using hmem
      simpa [doApply, hg] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doApply, hg] using hmem
      simpa [doApply, hg] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.draining q := by simpa [doApply, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doApply, hg] using hEq
      exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doApply, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doApply, hg] using hEq
      exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      have hmem' : h' ∈ s.draining q := by simpa [doApply, hg] using hmem
      have hnot' : h' ∈ s.dead q := by simpa [doApply, hg] using hnot
      exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doApply, hg] using hle
      rcases h.accounted q h' h0 hle' with ha | hd | hdd
      · left; simpa [doApply, hg] using ha
      · right; left; simpa [doApply, hg] using hd
      · right; right; simpa [doApply, hg] using hdd
  · have hst : doApply commit s p g j op = s := by simp [doApply, hg]
    rw [hst]; exact h

/-! ## ReclaimDone -/

theorem inv_reclaimDone {s : State P S J Sigma} (h : Inv s) (p : P) (g : Nat) (j : J) :
    Inv (doReclaimDone s p g j) := by
  by_cases hg : g ≠ 0 ∧ s.jobPlugin j = p ∧ s.jobOwner j = g ∧ s.jobState j = .done
  · refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doReclaimDone, hg] using h.active_zero_or_lastGen q
    · intro q slot hown
      have hown' : s.owner q slot ≠ 0 := by simpa [doReclaimDone, hg] using hown
      simpa [doReclaimDone, hg] using h.owner_current q slot hown'
    · intro q; simpa [doReclaimDone, hg] using h.writer_current q
    · intro j' hidle
      by_cases hj : j' = j
      · subst hj; simp [doReclaimDone, hg, Function.update]
      · have hidle' : s.jobState j' = .idle := by
          simpa [doReclaimDone, hg, Function.update, hj] using hidle
        have := h.idle_jobOwner j' hidle'
        simpa [doReclaimDone, hg, Function.update, hj] using this
    · intro j' hne
      by_cases hj : j' = j
      · subst hj
        have hnow : (doReclaimDone s p g j').jobState j' = .idle := by
          simp [doReclaimDone, hg, Function.update]
        rw [hnow] at hne
        exact absurd rfl hne
      · have hne' : s.jobState j' ≠ .idle := by
          simpa [doReclaimDone, hg, Function.update, hj] using hne
        have := h.nonidle_jobOwner j' hne'
        simpa [doReclaimDone, hg, Function.update, hj] using this
    · intro j' hj
      by_cases hjj : j' = j
      · subst hjj
        have hzero : (doReclaimDone s p g j').jobOwner j' = 0 := by
          simp [doReclaimDone, hg, Function.update]
        rw [hzero] at hj
        exact absurd rfl hj
      · have hj' : s.jobOwner j' ≠ 0 := by
          simpa [doReclaimDone, hg, Function.update, hjj] using hj
        simpa [doReclaimDone, hg, Function.update, hjj] using h.jobOwner_le_lastGen j' hj'
    · intro q h' hmem
      have hmem' : h' ∈ s.draining q := by simpa [doReclaimDone, hg] using hmem
      simpa [doReclaimDone, hg] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doReclaimDone, hg] using hmem
      simpa [doReclaimDone, hg] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.draining q := by simpa [doReclaimDone, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doReclaimDone, hg] using hEq
      exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doReclaimDone, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doReclaimDone, hg] using hEq
      exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      have hmem' : h' ∈ s.draining q := by simpa [doReclaimDone, hg] using hmem
      have hnot' : h' ∈ s.dead q := by simpa [doReclaimDone, hg] using hnot
      exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doReclaimDone, hg] using hle
      rcases h.accounted q h' h0 hle' with ha | hd | hdd
      · left; simpa [doReclaimDone, hg] using ha
      · right; left; simpa [doReclaimDone, hg] using hd
      · right; right; simpa [doReclaimDone, hg] using hdd
  · have hst : doReclaimDone s p g j = s := by simp [doReclaimDone, hg]
    rw [hst]; exact h

/-! ## TryWrite -/

theorem inv_tryWrite {s : State P S J Sigma} (h : Inv s) (commit : Op → Sigma → Sigma)
    (p : P) (g : Nat) (op : Op) :
    Inv (doTryWrite commit s p g op) := by
  by_cases hg : g ≠ 0 ∧ s.active p = g
  · have hact : s.active p = g := hg.2
    refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
    · intro q; simpa [doTryWrite, hg] using h.active_zero_or_lastGen q
    · intro q slot hown
      have hown' : s.owner q slot ≠ 0 := by simpa [doTryWrite, hg] using hown
      simpa [doTryWrite, hg] using h.owner_current q slot hown'
    · intro q
      by_cases hq : q = p
      · subst hq
        right
        simp [doTryWrite, hg, Function.update]
      · simpa [doTryWrite, hg, Function.update, hq] using h.writer_current q
    · intro j hidle
      simpa [doTryWrite, hg] using h.idle_jobOwner j
        (by simpa [doTryWrite, hg] using hidle)
    · intro j hne
      simpa [doTryWrite, hg] using h.nonidle_jobOwner j
        (by simpa [doTryWrite, hg] using hne)
    · intro j hj
      have hj' : s.jobOwner j ≠ 0 := by simpa [doTryWrite, hg] using hj
      simpa [doTryWrite, hg] using h.jobOwner_le_lastGen j hj'
    · intro q h' hmem
      have hmem' : h' ∈ s.draining q := by simpa [doTryWrite, hg] using hmem
      simpa [doTryWrite, hg] using h.draining_pos_le q h' hmem'
    · intro q h' hmem
      have hmem' : h' ∈ s.dead q := by simpa [doTryWrite, hg] using hmem
      simpa [doTryWrite, hg] using h.dead_pos_le q h' hmem'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.draining q := by simpa [doTryWrite, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doTryWrite, hg] using hEq
      exact h.draining_ne_active q h' hmem' hEq'
    · intro q h' hmem hEq
      have hmem' : h' ∈ s.dead q := by simpa [doTryWrite, hg] using hmem
      have hEq' : s.active q = h' := by simpa [doTryWrite, hg] using hEq
      exact h.dead_ne_active q h' hmem' hEq'
    · intro q h' hmem hnot
      have hmem' : h' ∈ s.draining q := by simpa [doTryWrite, hg] using hmem
      have hnot' : h' ∈ s.dead q := by simpa [doTryWrite, hg] using hnot
      exact h.draining_dead_disjoint q h' hmem' hnot'
    · intro q h' h0 hle
      have hle' : h' ≤ s.lastGen q := by simpa [doTryWrite, hg] using hle
      rcases h.accounted q h' h0 hle' with ha | hd | hdd
      · left; simpa [doTryWrite, hg] using ha
      · right; left; simpa [doTryWrite, hg] using hd
      · right; right; simpa [doTryWrite, hg] using hdd
  · have hst : doTryWrite commit s p g op = s := by simp [doTryWrite, hg]
    rw [hst]; exact h

/-! ## 单步与任意有限执行 -/

/-- 每个核心动作（包括无效调用造成的 stutter）都保持 `Inv`。 -/
theorem inv_step {s : State P S J Sigma} (h : Inv s) (allowOverlap : Bool)
    (commit : Op → Sigma → Sigma) (a : Act P S J Op) :
    Inv (step allowOverlap commit s a) := by
  cases a with
  | attach p => exact inv_attach h allowOverlap p
  | detach p g => exact inv_detach h p g
  | finishDrain p g => exact inv_finishDrain h p g
  | register p g slot => exact inv_register h p g slot
  | unregister p g slot => exact inv_unregister h p g slot
  | submit p g j => exact inv_submit h p g j
  | complete j => exact inv_complete h j
  | apply p g j op => exact inv_apply h commit p g j op
  | reclaimDone p g j => exact inv_reclaimDone h p g j
  | tryWrite p g op => exact inv_tryWrite h commit p g op

/-- 单步关系保持不变量（CSLib `LTS.TrInv`）。 -/
theorem trInv (allowOverlap : Bool) (commit : Op → Sigma → Sigma) :
    (lts (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      allowOverlap commit).TrInv
      (Inv (P := P) (S := S) (J := J) (Sigma := Sigma)) := by
  intro s1 a s2 htr hs
  have hs2 : s2 = step allowOverlap commit s1 a := htr
  rw [hs2]
  exact inv_step hs allowOverlap commit a

/-- 任意有限执行保持不变量（CSLib `LTS.MTrInv`，由 `mtrInv_of_trInv` 提升）。 -/
theorem mtrInv (allowOverlap : Bool) (commit : Op → Sigma → Sigma) :
    (lts (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
      allowOverlap commit).MTrInv
      (Inv (P := P) (S := S) (J := J) (Sigma := Sigma)) :=
  Cslib.LTS.mtrInv_of_trInv (trInv (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
    allowOverlap commit)

/-- 从满足 `Inv` 的状态出发，任意有限 `MTr` 执行到达的状态仍满足 `Inv`。 -/
theorem execution_inv (allowOverlap : Bool) (commit : Op → Sigma → Sigma)
    {s t : State P S J Sigma} {acts : List (Act P S J Op)}
    (h : (lts allowOverlap commit).MTr s acts t) (hs : Inv s) : Inv t :=
  mtrInv (P := P) (S := S) (J := J) (Op := Op) (Sigma := Sigma)
    allowOverlap commit s acts t h hs

end HotReload
