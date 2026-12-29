import Handles.Preservation
import Handles.Monotonicity

set_option linter.unusedSectionVars false

/-!
# H8：失效永久（InvalidationPermanent）与不再复活

本文件证明：**曾有效的句柄**一旦失效，在任意未来可达状态都不能再次有效。

核心观察（不需要额外不变量，只用模型的结构性质）：

* `epoch` 沿执行不减（`mtr_epoch_mono`）；
* `gen[slot]` 沿执行不减（`mtr_gen_mono`）；
* 只有成功的 `Bind` 能把槽位从空变为存活，且它使 `gen` 严格 `+1`
  （`live_false_to_true_mtr_gen_lt`）。

于是若 `h` 在 `s` 有效、`s →* u →* t` 且 `h` 在 `t` 有效，则 `u` 中 `epoch` 与
`gen[slot]` 都被两边夹住而等于 `h.epoch`/`h.gen`；若 `u` 中槽位为空，则从 `u`
到 `t` 必须发生一次成功的 `Bind`，使 `gen` 严格增大，矛盾。因此 `u` 中 `h`
仍然有效（`valid_of_valid_between_mtr`）。取逆否即 H8
（`once_invalid_never_valid`）。

注意：H8 只针对**曾有效**的句柄。一个从未有效的“未来世代”伪造句柄可以在之后
的合法 `Bind` 后变为有效（见本文件末尾 `never_valid_future_gen_becomes_valid`）。
模型不声称伪造句柄一开始就永久无效。
-/

namespace Handles

variable {Slot Sigma Op : Type*} [DecidableEq Slot]

/-- 单个动作对应的 CSLib `MTr`。 -/
theorem mtr_single_step (commit : Op → Sigma → Sigma) (s : State Slot Sigma)
    (a : Act Slot Op) :
    (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s [a]
      (step commit s a) :=
  Cslib.LTS.MTr.stepL (lts := lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit)
    rfl Cslib.LTS.MTr.refl

/-- H8 的核心“有效性沿执行凸”：若 `h` 在轨迹两端 `s`、`t` 都有效，且
`s →* u →* t`，则 `h` 在中间状态 `u` 已经有效。 -/
theorem valid_of_valid_between_mtr (commit : Op → Sigma → Sigma)
    {s u t : State Slot Sigma} {acts₁ acts₂ : List (Act Slot Op)}
    (h1 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts₁ u)
    (h2 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr u acts₂ t)
    {hd : Handle Slot} (hs : Valid hd s) (ht : Valid hd t) : Valid hd u := by
  have hgen1 : s.gen hd.slot ≤ u.gen hd.slot := mtr_gen_mono commit h1 hd.slot
  have hgen2 : u.gen hd.slot ≤ t.gen hd.slot := mtr_gen_mono commit h2 hd.slot
  have hep1 : s.epoch ≤ u.epoch := mtr_epoch_mono commit h1
  have hep2 : u.epoch ≤ t.epoch := mtr_epoch_mono commit h2
  have hgenu : u.gen hd.slot = hd.gen := by
    have h1' : hd.gen ≤ u.gen hd.slot := by rwa [hs.2.1] at hgen1
    have h2' : u.gen hd.slot ≤ hd.gen := by rwa [ht.2.1] at hgen2
    omega
  have hepu : u.epoch = hd.epoch := by
    have h1' : hd.epoch ≤ u.epoch := by rwa [hs.2.2.2] at hep1
    have h2' : u.epoch ≤ hd.epoch := by rwa [ht.2.2.2] at hep2
    omega
  have hliveu : u.live hd.slot = true := by
    by_cases hu : u.live hd.slot = true
    · exact hu
    · have huf : u.live hd.slot = false := by cases h : u.live hd.slot <;> simp_all
      have hstrict : u.gen hd.slot < t.gen hd.slot :=
        live_false_to_true_mtr_gen_lt commit h2 huf ht.1
      rw [hgenu, ht.2.1] at hstrict
      omega
  exact ⟨hliveu, hgenu, hs.2.2.1, hepu⟩

/-- H8 的主形式：若 `h` 在 `s` 曾有效、`s →* u →* t` 且 `h` 在 `u` 已失效，则
`h` 在任意未来可达状态 `t` 都不可能再次有效。 -/
theorem once_invalid_never_valid (commit : Op → Sigma → Sigma)
    {s u t : State Slot Sigma} {acts₁ acts₂ : List (Act Slot Op)}
    (h1 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts₁ u)
    (h2 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr u acts₂ t)
    {hd : Handle Slot} (hs : Valid hd s) (hu : ¬ Valid hd u) : ¬ Valid hd t := by
  intro ht
  exact hu (valid_of_valid_between_mtr commit h1 h2 hs ht)

/-- H8 的别名（便于按 SPEC 名称引用）。 -/
theorem invalidation_permanent (commit : Op → Sigma → Sigma)
    {s u t : State Slot Sigma} {acts₁ acts₂ : List (Act Slot Op)}
    (h1 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s acts₁ u)
    (h2 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr u acts₂ t)
    {hd : Handle Slot} (hs : Valid hd s) (hu : ¬ Valid hd u) : ¬ Valid hd t :=
  once_invalid_never_valid commit h1 h2 hs hu

/-! ## 三种具体失效动作之后的永久失效 -/

/-- 曾有效的句柄在当前世代被成功 `Detach` 后，任意未来可达状态都不能再有效。 -/
theorem after_detach_never_valid (commit : Op → Sigma → Sigma)
    {s : State Slot Sigma} {hd : Handle Slot} (hv : Valid hd s)
    {acts : List (Act Slot Op)} {t : State Slot Sigma}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr
      (detach s hd.slot hd.gen) acts t) : ¬ Valid hd t := by
  have hg : s.live hd.slot = true ∧ s.gen hd.slot = hd.gen ∧ hd.gen ≠ 0 :=
    ⟨hv.1, hv.2.1, by have hpos := hv.2.2.1; omega⟩
  have hnot : ¬ Valid hd (detach s hd.slot hd.gen) := by
    intro hv'
    have hlx := hv'.1
    rw [detach_live_self_of_guard s hd.slot hd.gen hg] at hlx
    cases hlx
  exact once_invalid_never_valid commit
    (mtr_single_step commit s (.detach hd.slot hd.gen)) h hv hnot

/-- `after_detach_never_valid` 的 `CanReach`（任意未来可达状态）形式。 -/
theorem after_detach_never_valid_canReach (commit : Op → Sigma → Sigma)
    {s : State Slot Sigma} {hd : Handle Slot} (hv : Valid hd s) {t : State Slot Sigma}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).CanReach
      (detach s hd.slot hd.gen) t) : ¬ Valid hd t := by
  obtain ⟨acts, hmtr⟩ := h
  exact after_detach_never_valid commit hv hmtr

/-- 曾有效的句柄在 `NewEpoch` 之后，任意未来可达状态都不能再有效。 -/
theorem after_newEpoch_never_valid (commit : Op → Sigma → Sigma)
    {s : State Slot Sigma} {hd : Handle Slot} (hv : Valid hd s)
    {acts : List (Act Slot Op)} {t : State Slot Sigma}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr
      (newEpoch s) acts t) : ¬ Valid hd t := by
  have hnot : ¬ Valid hd (newEpoch s) := not_valid_newEpoch_of_valid s hd hv
  exact once_invalid_never_valid commit (mtr_single_step commit s .newEpoch) h hv hnot

/-- `after_newEpoch_never_valid` 的 `CanReach` 形式。 -/
theorem after_newEpoch_never_valid_canReach (commit : Op → Sigma → Sigma)
    {s : State Slot Sigma} {hd : Handle Slot} (hv : Valid hd s) {t : State Slot Sigma}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).CanReach (newEpoch s) t) :
    ¬ Valid hd t := by
  obtain ⟨acts, hmtr⟩ := h
  exact after_newEpoch_never_valid commit hv hmtr

/-- 用旧代句柄自身 `Detach` 再 `Bind`（即“重 Bind 换代”）之后，旧句柄立即失效
（即使 `gen` 已变为 `h.gen + 1 ≠ h.gen`）。 -/
theorem rebind_state_invalid (s : State Slot Sigma) {hd : Handle Slot} (hv : Valid hd s) :
    ¬ Valid hd (bind (detach s hd.slot hd.gen) hd.slot) := by
  have hg : s.live hd.slot = true ∧ s.gen hd.slot = hd.gen ∧ hd.gen ≠ 0 :=
    ⟨hv.1, hv.2.1, by have hpos := hv.2.2.1; omega⟩
  have hlive : (detach s hd.slot hd.gen).live hd.slot = false :=
    detach_live_self_of_guard s hd.slot hd.gen hg
  intro hv'
  have hgen := hv'.2.1
  have hgnew : (bind (detach s hd.slot hd.gen) hd.slot).gen hd.slot = hd.gen + 1 := by
    rw [bind_gen_of_live_false _ _ hlive, detach_gen, hv.2.1]
  rw [hgnew] at hgen
  omega

/-- 曾有效的句柄在“Detach 当前代 → 重 Bind 换代”之后，任意未来可达状态都不能再有效。 -/
theorem after_rebind_never_valid (commit : Op → Sigma → Sigma)
    {s : State Slot Sigma} {hd : Handle Slot} (hv : Valid hd s)
    {acts : List (Act Slot Op)} {t : State Slot Sigma}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr
      (bind (detach s hd.slot hd.gen) hd.slot) acts t) : ¬ Valid hd t := by
  have hnot : ¬ Valid hd (bind (detach s hd.slot hd.gen) hd.slot) :=
    rebind_state_invalid s hv
  have hd1 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s
      [Act.detach hd.slot hd.gen] (detach s hd.slot hd.gen) :=
    mtr_single_step commit s (.detach hd.slot hd.gen)
  have hb1 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr
      (detach s hd.slot hd.gen) [Act.bind hd.slot]
      (bind (detach s hd.slot hd.gen) hd.slot) :=
    mtr_single_step commit (detach s hd.slot hd.gen) (.bind hd.slot)
  have h12 : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).MTr s
      [Act.detach hd.slot hd.gen, Act.bind hd.slot]
      (bind (detach s hd.slot hd.gen) hd.slot) := by
    have hc := Cslib.LTS.MTr.comp
      (lts := lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit) hd1 hb1
    simpa using hc
  exact once_invalid_never_valid commit h12 h hv hnot

/-- `after_rebind_never_valid` 的 `CanReach` 形式。 -/
theorem after_rebind_never_valid_canReach (commit : Op → Sigma → Sigma)
    {s : State Slot Sigma} {hd : Handle Slot} (hv : Valid hd s) {t : State Slot Sigma}
    (h : (lts (Slot := Slot) (Sigma := Sigma) (Op := Op) commit).CanReach
      (bind (detach s hd.slot hd.gen) hd.slot) t) : ¬ Valid hd t := by
  obtain ⟨acts, hmtr⟩ := h
  exact after_rebind_never_valid commit hv hmtr

/-- H7 的强化：`NewEpoch` 之后旧句柄的 `live` 与 `gen` 仍与当前表匹配（没有
Detach/重 Bind），但 epoch 已不匹配，因此它必然无效，且 `TryUse` 对整个状态恒等。
live/gen 相同不能绕过 epoch 检查。 -/
theorem newEpoch_old_handle_no_bypass (commit : Op → Sigma → Sigma)
    {s : State Slot Sigma} {hd : Handle Slot} (hv : Valid hd s) (op : Op) :
    (newEpoch s).live hd.slot = true ∧ (newEpoch s).gen hd.slot = hd.gen ∧
      ¬ Valid hd (newEpoch s) ∧ tryUse commit (newEpoch s) hd op = newEpoch s := by
  refine ⟨?_, ?_, not_valid_newEpoch_of_valid s hd hv,
    tryUse_newEpoch_of_valid commit s hd op hv⟩
  · rw [newEpoch_live]; exact hv.1
  · rw [newEpoch_gen]; exact hv.2.1

/-! ## 注意：“曾有效”前提不可去掉 -/

namespace Examples

/-- 具体小实例：唯一槽位 `Unit`，领域状态 `Nat`，初始 `mem = 0`。 -/
abbrev St := State Unit Nat

def init0 : St := State.init (Slot := Unit) (Sigma := Nat) (0 : Nat)

/-- 一个伪造的“未来世代”句柄：`gen = 1`，但初始状态的当前世代是 0。 -/
def forgedFuture : Handle Unit := { slot := (), gen := 1, epoch := 0 }

theorem forged_not_valid_init : ¬ Valid forgedFuture init0 := by decide

theorem forged_valid_after_bind : Valid forgedFuture (bind init0 ()) := by decide

/-- 一个从未有效的未来世代句柄可以在一次合法 `Bind` 之后变为有效。因此 H8 必须
限定在“曾在某状态有效”的句柄上；不能声称任意伪造句柄一开始就永久无效。 -/
theorem never_valid_future_gen_becomes_valid :
    ¬ Valid forgedFuture init0 ∧ Valid forgedFuture (bind init0 ()) :=
  ⟨forged_not_valid_init, forged_valid_after_bind⟩

end Examples

end Handles
