import HotReload.Core

/-!
# 安全不变量（SPEC §4 的 I1–I9）

`Inv s` 是单状态不变量。它不是逐条照抄 SPEC 的文字，而是把 I1–I9 中可以在一个
状态上检查的部分拆成字段；涉及“成功/失败调用做什么”的部分（I6、I8、I9 的
守卫语义）是迁移性质，在 `Safety.lean` 中以单步定理给出，并由
`Preservation.lean` 的归纳不变式覆盖所有可达状态。

字段与 SPEC 条目的对应：

* `active_zero_or_lastGen`、`draining_pos_le`、`dead_pos_le`、
  `draining_ne_active`、`dead_ne_active`、`draining_dead_disjoint`、
  `accounted`：I2 / I7。每个已签发代次恰处于 Active、Draining、Dead 之一，
  `Active(p)` 只能为 0 或 `lastGen(p)`。
* `owner_current`：I3（也给出 I1 的资源侧“只有当前代能占用槽”）。
* `writer_current`：I5。
* `idle_jobOwner`、`nonidle_jobOwner`、`jobOwner_le_lastGen`：I6 / I8 的
  任务表簿记：`jobOwner = 0 ↔ jobState = idle`，且非零 owner 是 `jobPlugin`
  已签发的代次。
-/

namespace HotReload

/-- 阶段秩的全序：`unissued < active < draining < dead`。 -/
theorem Phase.rank_le_max (φ : Phase) : φ.rank ≤ 3 := by
  cases φ <;> simp [Phase.rank]

/-- 状态 `s` 的安全不变量。 -/
structure Inv {P S J Sigma : Type*} (s : State P S J Sigma) : Prop where
  /-- I2：活动代要么不存在（0），要么就是最新签发代。 -/
  active_zero_or_lastGen : ∀ p, s.active p = 0 ∨ s.active p = s.lastGen p
  /-- I3：非零资源 owner 必须等于该插件当前活动代；Draining/Dead 不拥有资源。 -/
  owner_current : ∀ p slot, s.owner p slot ≠ 0 → s.active p = s.owner p slot
  /-- I5：`lastWriter` 是 0 或当前活动代。 -/
  writer_current : ∀ p, s.lastWriter p = 0 ∨ s.lastWriter p = s.active p
  /-- I6/I8：空闲任务没有 owner。 -/
  idle_jobOwner : ∀ j, s.jobState j = .idle → s.jobOwner j = 0
  /-- I6/I8：非空闲任务必有非零 owner（pending 与 done 都保留目标代次）。 -/
  nonidle_jobOwner : ∀ j, s.jobState j ≠ .idle → s.jobOwner j ≠ 0
  /-- I6/I8：任务 owner 是所属插件已经签发过的代次。 -/
  jobOwner_le_lastGen : ∀ j, s.jobOwner j ≠ 0 → s.jobOwner j ≤ s.lastGen (s.jobPlugin j)
  /-- I7：Draining 代次是正的已签发代次。 -/
  draining_pos_le : ∀ p g, g ∈ s.draining p → 0 < g ∧ g ≤ s.lastGen p
  /-- I7：Dead 代次是正的已签发代次。 -/
  dead_pos_le : ∀ p g, g ∈ s.dead p → 0 < g ∧ g ≤ s.lastGen p
  /-- I7：活动代不在 Draining。 -/
  draining_ne_active : ∀ p g, g ∈ s.draining p → s.active p ≠ g
  /-- I7：活动代不在 Dead。 -/
  dead_ne_active : ∀ p g, g ∈ s.dead p → s.active p ≠ g
  /-- I7：Draining 与 Dead 不交。 -/
  draining_dead_disjoint : ∀ p g, g ∈ s.draining p → g ∉ s.dead p
  /-- I2/I7：每个 `0 < g ≤ lastGen(p)` 的已签发代次恰处于 active/draining/dead。 -/
  accounted : ∀ p g, 0 < g → g ≤ s.lastGen p →
      g = s.active p ∨ g ∈ s.draining p ∨ g ∈ s.dead p

namespace Inv

variable {P S J Sigma : Type*}

/-- 非零活动代等于 `lastGen`。 -/
theorem active_eq_lastGen {s : State P S J Sigma} (h : Inv s) {p : P}
    (hne : s.active p ≠ 0) : s.active p = s.lastGen p := by
  rcases h.active_zero_or_lastGen p with h0 | hl
  · exact absurd h0 hne
  · exact hl

/-- Draining 代次不等于当前活动代。 -/
theorem active_ne_of_mem_draining {s : State P S J Sigma} (h : Inv s) {p : P} {g : Nat}
    (hmem : g ∈ s.draining p) : s.active p ≠ g :=
  h.draining_ne_active p g hmem

/-- Dead 代次不等于当前活动代。 -/
theorem active_ne_of_mem_dead {s : State P S J Sigma} (h : Inv s) {p : P} {g : Nat}
    (hmem : g ∈ s.dead p) : s.active p ≠ g :=
  h.dead_ne_active p g hmem

/-- 当前活动代不会出现在 Draining 集合里。 -/
theorem active_not_mem_draining {s : State P S J Sigma} (h : Inv s) (p : P) :
    s.active p ∉ s.draining p := by
  intro hmem
  exact h.draining_ne_active p (s.active p) hmem rfl

/-- 当前活动代不会出现在 Dead 集合里。 -/
theorem active_not_mem_dead {s : State P S J Sigma} (h : Inv s) (p : P) :
    s.active p ∉ s.dead p := by
  intro hmem
  exact h.dead_ne_active p (s.active p) hmem rfl

/-- 非零资源 owner 不在 Draining 中（Draining 代不拥有资源）。 -/
theorem owner_not_mem_draining {s : State P S J Sigma} (h : Inv s) {p : P} {slot : S}
    (hne : s.owner p slot ≠ 0) : s.owner p slot ∉ s.draining p := by
  intro hmem
  have hact := h.owner_current p slot hne
  exact h.draining_ne_active p (s.owner p slot) hmem hact

/-- 非零资源 owner 不在 Dead 中（Dead 代不拥有资源）。 -/
theorem owner_not_mem_dead {s : State P S J Sigma} (h : Inv s) {p : P} {slot : S}
    (hne : s.owner p slot ≠ 0) : s.owner p slot ∉ s.dead p := by
  intro hmem
  have hact := h.owner_current p slot hne
  exact h.dead_ne_active p (s.owner p slot) hmem hact

/-- 任务 owner 为 0 当且仅当任务空闲。 -/
theorem jobOwner_eq_zero_iff {s : State P S J Sigma} (h : Inv s) (j : J) :
    s.jobOwner j = 0 ↔ s.jobState j = .idle := by
  constructor
  · intro h0
    by_cases hi : s.jobState j = .idle
    · exact hi
    · exact absurd h0 (h.nonidle_jobOwner j hi)
  · exact h.idle_jobOwner j

/-- 非空闲任务的 owner 为正。 -/
theorem jobOwner_pos_of_not_idle {s : State P S J Sigma} (h : Inv s) {j : J}
    (hne : s.jobState j ≠ .idle) : 0 < s.jobOwner j :=
  Nat.pos_of_ne_zero (h.nonidle_jobOwner j hne)

/-- 初始状态满足不变量（对任意类型参数、任意领域初始状态与静态 jobPlugin）。 -/
theorem init_inv {P S J Sigma : Type*} (mem : Sigma) (jobPlugin : J → P) :
    Inv (State.init (S := S) mem jobPlugin) := by
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro p; exact Or.inl rfl
  · intro p slot hne; simp [State.init] at hne
  · intro p; exact Or.inl rfl
  · intro j _; rfl
  · intro j hne; simp [State.init] at hne
  · intro j hne; simp [State.init] at hne
  · intro p g hmem; simp [State.init] at hmem
  · intro p g hmem; simp [State.init] at hmem
  · intro p g hmem; simp [State.init] at hmem
  · intro p g hmem; simp [State.init] at hmem
  · intro p g hmem; simp [State.init] at hmem
  · intro p g h0 hle; simp [State.init] at hle; omega

end Inv

/-- “阶段”的当前取值：`unissued` 表示 0 或尚未签发的代次。这是纯定义，不增加
状态；它只用于陈述阶段单调性（I7）。 -/
def phaseOf {P S J Sigma : Type*} (s : State P S J Sigma) (p : P) (g : Nat) : Phase :=
  if s.active p = g ∧ g ≠ 0 then .active
  else if g ∈ s.draining p then .draining
  else if g ∈ s.dead p then .dead
  else .unissued

/-- 在不变状态下，`phaseOf` 精确解码三类会话集合。 -/
theorem phaseOf_eq_active_iff {P S J Sigma : Type*} {s : State P S J Sigma}
    (p : P) (g : Nat) : phaseOf s p g = .active ↔ s.active p = g ∧ g ≠ 0 := by
  unfold phaseOf
  split_ifs with h1 h2 h3
  · exact ⟨fun _ => h1, fun _ => rfl⟩
  · constructor
    · intro hcon; cases hcon
    · intro h1'; exact absurd h1' h1
  · constructor
    · intro hcon; cases hcon
    · intro h1'; exact absurd h1' h1
  · constructor
    · intro hcon; cases hcon
    · intro h1'; exact absurd h1' h1

theorem phaseOf_eq_draining_iff {P S J Sigma : Type*} {s : State P S J Sigma} (h : Inv s)
    (p : P) (g : Nat) : phaseOf s p g = .draining ↔ g ∈ s.draining p := by
  unfold phaseOf
  split_ifs with h1 h2 h3
  · constructor
    · intro hcon; cases hcon
    · intro hmem
      have hne := h.draining_ne_active p g hmem
      exact absurd h1.1 hne
  · exact ⟨fun _ => h2, fun _ => rfl⟩
  · constructor
    · intro hcon; cases hcon
    · intro hmem
      exact (h.draining_dead_disjoint p g hmem) h3
  · constructor
    · intro hcon; cases hcon
    · intro hmem; exact absurd hmem h2

theorem phaseOf_eq_dead_iff {P S J Sigma : Type*} {s : State P S J Sigma} (h : Inv s)
    (p : P) (g : Nat) : phaseOf s p g = .dead ↔ g ∈ s.dead p := by
  unfold phaseOf
  split_ifs with h1 h2 h3
  · constructor
    · intro hcon; cases hcon
    · intro hmem
      have hne := h.dead_ne_active p g hmem
      exact absurd h1.1 hne
  · constructor
    · intro hcon; cases hcon
    · intro hmem
      exact (h.draining_dead_disjoint p g h2) hmem
  · constructor
    · intro _; exact h3
    · intro _; rfl
  · constructor
    · intro hcon; cases hcon
    · intro hmem; exact absurd hmem h3

/-- 未签发（0 或大于 lastGen）的代次阶段为 `unissued`。 -/
theorem phaseOf_eq_unissued_of_not_issued {P S J Sigma : Type*} {s : State P S J Sigma}
    (h : Inv s) {p : P} {g : Nat} (hnot : g = 0 ∨ s.lastGen p < g) :
    phaseOf s p g = .unissued := by
  unfold phaseOf
  split_ifs with h1 h2 h3
  · rcases hnot with rfl | hlt
    · exact absurd rfl h1.2
    · have hne : s.active p ≠ 0 := by omega
      have hact := h.active_eq_lastGen hne
      omega
  · rcases hnot with rfl | hlt
    · have := (h.draining_pos_le p 0 h2).1; omega
    · have := (h.draining_pos_le p g h2).2; omega
  · rcases hnot with rfl | hlt
    · have := (h.dead_pos_le p 0 h3).1; omega
    · have := (h.dead_pos_le p g h3).2; omega
  · rfl

/-- 在不变状态下，`unissued` 恰好对应 0 与尚未签发的代次。 -/
theorem phaseOf_eq_unissued_iff {P S J Sigma : Type*} {s : State P S J Sigma} (h : Inv s)
    (p : P) (g : Nat) : phaseOf s p g = .unissued ↔ g = 0 ∨ s.lastGen p < g := by
  constructor
  · intro hφ
    by_cases hg0 : g = 0
    · exact Or.inl hg0
    · by_cases hgt : s.lastGen p < g
      · exact Or.inr hgt
      · exfalso
        have hle : g ≤ s.lastGen p := by omega
        have h0 : 0 < g := Nat.pos_of_ne_zero hg0
        rcases h.accounted p g h0 hle with ha | hd | hdd
        · have hcon := (phaseOf_eq_active_iff (s := s) (p := p) (g := g)).mpr ⟨ha.symm, hg0⟩
          rw [hφ] at hcon
          cases hcon
        · have hcon := (phaseOf_eq_draining_iff h p g).mpr hd
          rw [hφ] at hcon
          cases hcon
        · have hcon := (phaseOf_eq_dead_iff h p g).mpr hdd
          rw [hφ] at hcon
          cases hcon
  · rintro (rfl | hlt)
    · exact phaseOf_eq_unissued_of_not_issued h (Or.inl rfl)
    · exact phaseOf_eq_unissued_of_not_issued h (Or.inr hlt)

end HotReload
