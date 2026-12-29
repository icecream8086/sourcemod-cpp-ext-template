import Cslib.Foundations.Semantics.LTS.Basic

/-!
# EngineIngress 抽象模型：核心数据类型与 Provider capability 视图

本文件是 `formal/ingress/SPEC.md` 的 Lean 4 抽象模型的基础层（SDK-free、游戏无关）。
它建模 `EngineIngress` 的**运行期协议状态机**所需的类型、能力解析（唯一 Provider 规则）、
安装计划校验与状态查询辅助函数；不建模 C++ ABI、真实引擎 hook、线程、内存或业务语义。

类型约定（与 C++ 的对应见 `SPEC.md` / `README.md`）：

* `EventKind`、`HookPointId`、`SessionGeneration`、`InstallGeneration` 统一抽象为 `Nat`；
  `0` 表示 C++ 中的 invalid（`EventKind{0}` / `HookPointId{}` / 世代 0）。`HandlerId`
  为抽象自然数（实际是调用方拥有的指针）；`ProviderId` 是 `Env` 列表下标
  （注册顺序，0 起）。`ProviderId` 在 C++ 中也可为 0，这里不把 0 当无效。
* `Mode` 只有 `observe` / `intercept` 两个构造子；C++ 枚举的非法底层字节值不在模型内
  （`IsWellFormedMode` 的 false 分支仅由“非类型化枚举值”触发，见边界说明）。
* `Event` 只保留 `(token, kind, mode, payload)`；`payload` 是抽象值。`arg_count` /
  `data_size` 的越界检查、`args[4]` / `data[64]` 的机器宽度与逐字节内容不建模
  （所有“格式正确”的事件视为满足这两个上界；越界事件的拒绝只作为模型外边界披露）。
* Provider 的 `Status()` / `Capabilities()` 结果抽象为静态表 `Env = List Provider`；
  抛异常/未验证/不可用/malformed 的能力上报统一折叠为 `Provider.ok = false`
  （见 `Provider.ok` 与 `View.lean` 的定理）。Provider 的 Install/Uninstall 调用结果是
  每步的非确定性输入（`Nat → Bool`），不是环境的一部分。
-/

namespace Ingress

/-- 拆分 Bool 合取（避免依赖 `Bool.and_eq_true` 的投影写法）。 -/
theorem bool_and_mp {a b : Bool} (h : (a && b) = true) : a = true ∧ b = true := by
  simpa [Bool.and_eq_true] using h

/-! ## 基础取值类型 -/

/-- 事件模式：`Observe`（只通知）或 `Intercept`（可返回 verdict 影响原调用）。 -/
inductive Mode where
  | observe
  | intercept
  deriving DecidableEq, Repr

/-- capability = `(event_kind, mode, synchronous)`（C++ `IngressCapability`）。 -/
structure Cap where
  kind : Nat
  mode : Mode
  sync : Bool
  deriving DecidableEq, Repr

/-- `Subscribe` 使用的形状检查：只要非零 kind（模式在模型中总是合法）。
对应 C++ `Subscribe` 的 `!event_kind.valid() || !IsWellFormedMode(mode)`。 -/
def Cap.shapeWF (c : Cap) : Bool := c.kind != 0

/-- capability 良构：非零 kind 且 `Intercept` 必须 `synchronous=true`。
对应 C++ `IsWellFormedCapability`。 -/
def Cap.wf (c : Cap) : Bool := c.kind != 0 && ((c.mode == Mode.observe) || c.sync = true)

/-- `HookToken = (point, session, install)`，三段都必须非零（C++ `HookToken::valid()`）。 -/
structure Token where
  point : Nat
  session : Nat
  install : Nat
  deriving DecidableEq, Repr

def Token.valid (t : Token) : Bool := t.point != 0 && t.session != 0 && t.install != 0

/-- 事件信封的模型投影；`payload` 抽象任意载荷/诊断字段（不参与 runtime 校验）。 -/
structure Event where
  token : Token
  kind : Nat
  mode : Mode
  payload : Nat
  deriving DecidableEq, Repr

/-- 事件良构（模型内）：token 三段非零且 kind 非零。C++ 还检查模式枚举值与
`arg_count` / `data_size` 上界，这些不在模型内（见模块头与 SPEC 边界）。 -/
def Event.wf (e : Event) : Bool := e.token.valid && (e.kind != 0)

/-- Intercept 判决：`ignore` / `override` / `supercede`（C++ `IngressDecision`）。 -/
inductive Decision where
  | ignore
  | override
  | supercede
  deriving DecidableEq, Repr

/-- verdict = `(decision, result)`（`result : Nat` 抽象 `uint64_t` 标量，不证位宽）。 -/
structure Verdict where
  decision : Decision
  result : Nat
  deriving DecidableEq, Repr

/-- 抽象 handler 的一次调用结果：正常 verdict、抛异常、或返回非法 decision 值。 -/
inductive Reply where
  | verdict (v : Verdict)
  | threw
  | invalid
  deriving DecidableEq, Repr

/-- 错误分类（C++ `ErrorKind` 的模型子集）：`providerError` 抽象具体 provider 错误种类。 -/
inductive Err where
  | invalidArgument
  | conflict
  | permission
  | notFound
  | internal
  | providerError
  deriving DecidableEq, Repr

/-- 命令返回值：`ok` 或 `err`（C++ `Result<T>`）。 -/
inductive Res (α : Type) where
  | ok (v : α)
  | err (e : Err)
  deriving DecidableEq, Repr

/-! ## Provider 静态表与 capability 解析（唯一主 Provider 规则） -/

/-- Provider 的静态报告：`Status()` 两个布尔与 `Capabilities()` 列表。 -/
structure Provider where
  verified : Bool
  available : Bool
  caps : List Cap
  deriving DecidableEq, Repr

/-- `Status().verified && Status().available`。 -/
def Provider.usable (p : Provider) : Bool := p.verified && p.available

/-- 能力报告格式正确：每项 `Cap.wf`，且同一 `(kind, mode)` 不出现两种 `sync` 值
（C++ `ComputeCapabilityView` 的 malformed 检查）。 -/
def Provider.capsWF (p : Provider) : Bool :=
  p.caps.all Cap.wf &&
    p.caps.all (fun c => p.caps.all (fun c' =>
      !((c.kind == c'.kind) && (c.mode == c'.mode)) || (c.sync == c'.sync)))

/-- Provider 被 runtime 信任（其所有声明计入 claims）的充要条件。 -/
def Provider.ok (p : Provider) : Bool := p.usable && p.capsWF

/-- 一个 `(kind, mode)` 的 claim：同一 provider 至多贡献一条（取 `find?` 的首个同键
capability；`Provider.ok` 保证同键 sync 唯一，因此与 C++ 的 `provider_claims` map 等价）。 -/
def claimsFor (pr : Provider) (p k : Nat) (m : Mode) : List (Nat × Cap) :=
  if pr.ok then
    match pr.caps.find? (fun c => c.kind == k && c.mode == m) with
    | some c => [(p, c)]
    | none => []
  else []

/-- 所有可信 Provider 对 `(k, m)` 的 claim（按注册顺序）。 -/
def claims (env : List Provider) (k : Nat) (m : Mode) : List (Nat × Cap) :=
  (List.range env.length).flatMap (fun p =>
    match env[p]? with
    | some pr => claimsFor pr p k m
    | none => [])

/-- 单个 `(kind, mode)` 的解析结果（C++ `CapabilityResolution`）。 -/
inductive Resolution where
  | unsupported
  | unique (pid : Nat) (cap : Cap)
  | conflict
  deriving DecidableEq, Repr

/-- 唯一主 Provider 解析：0 个 claim → 不支持；1 个 → 唯一；≥2 个 → 冲突。 -/
def resolve (env : List Provider) (k : Nat) (m : Mode) : Resolution :=
  match claims env k m with
  | [] => .unsupported
  | x :: [] => .unique x.1 x.2
  | _ :: _ :: _ => .conflict

/-- 该 capability 是否可被安装：恰好被唯一 Provider 声明，且 `(kind, mode, sync)` 完全一致。 -/
def supports (env : List Provider) (c : Cap) : Bool :=
  match resolve env c.kind c.mode with
  | .unique _ offer => decide (offer = c)
  | _ => false

/-- 所有已注册 Provider 都可信（`Status().verified` 的一部分）。 -/
def allOK (env : List Provider) : Bool := env.all Provider.ok

/-- 任一 `(kind, mode)` 都没有被多个可信 Provider 同时声明（`Status().verified` 的一部分）。 -/
def noConflicts (env : List Provider) : Prop :=
  ∀ k m, (claims env k m).length ≤ 1

/-- `Status().verified` 的模型形式：至少一个 provider、全部可信、无冲突。 -/
def verified (env : List Provider) : Prop :=
  env ≠ [] ∧ allOK env = true ∧ noConflicts env

/-- `Status().available` 的模型形式：存在唯一可用的 capability。 -/
def available (env : List Provider) : Prop :=
  ∃ k m p c, resolve env k m = .unique p c

/-! ## 安装计划（provider 分组） -/

/-- 一个 provider 分组：provider 下标与分配给它的 capability 列表。 -/
structure Group where
  pid : Nat
  caps : List Cap
  deriving DecidableEq, Repr

/-- 合法安装计划：请求能力良构、无重复；每个分组非空；分组内每个 capability 属于请求，
且解析到该 provider 的唯一 offer 并与之完全相等（含 sync 位）；每个请求 capability 至少
落在一个分组中；provider 下标不重复且严格递增（= C++ 按注册顺序调用/逆序回滚）。 -/
def PlanOK (env : List Provider) (req : List Cap) (plan : List Group) : Prop :=
  (∀ c ∈ req, c.wf = true) ∧
  req.Nodup ∧
  (∀ g ∈ plan, g.caps ≠ [] ∧
    ∀ c ∈ g.caps, c ∈ req ∧
      ∃ offer, resolve env c.kind c.mode = .unique g.pid offer ∧ offer = c) ∧
  (∀ c ∈ req, ∃ g ∈ plan, c ∈ g.caps) ∧
  (plan.map Group.pid).Nodup ∧
  plan.Pairwise (fun a b => a.pid < b.pid)

/-- 分组内单个 capability 是否合法（`PlanOK` 的逐项检查）。 -/
def groupCapOK (env : List Provider) (req : List Cap) (g : Group) (c : Cap) : Bool :=
  decide (c ∈ req) &&
  match resolve env c.kind c.mode with
  | .unique pid offer => (pid == g.pid) && decide (offer = c)
  | _ => false

/-- 单个分组是否合法（`PlanOK` 的逐组检查）。 -/
def planGroupOK (env : List Provider) (req : List Cap) (g : Group) : Bool :=
  decide (g.caps ≠ []) && g.caps.all (groupCapOK env req g)

/-- 每个请求 capability 是否都落入了某个分组（`PlanOK` 的覆盖检查）。 -/
def planCover (req : List Cap) (plan : List Group) : Bool :=
  req.all (fun c => plan.any (fun g => g.caps.any (fun c' => decide (c' = c))))

theorem planGroupOK_imp (env : List Provider) (req : List Cap) (g : Group)
    (h : planGroupOK env req g = true) :
    g.caps ≠ [] ∧ ∀ c ∈ g.caps, c ∈ req ∧
      ∃ offer, resolve env c.kind c.mode = .unique g.pid offer ∧ offer = c := by
  unfold planGroupOK at h
  obtain ⟨hne, hall⟩ := bool_and_mp h
  refine ⟨by simpa using hne, ?_⟩
  intro c hc
  obtain ⟨hmem, hmatch⟩ := bool_and_mp (List.all_eq_true.mp hall c hc)
  refine ⟨by simpa using hmem, ?_⟩
  cases hr : resolve env c.kind c.mode with
  | unsupported => rw [hr] at hmatch; simp at hmatch
  | conflict => rw [hr] at hmatch; simp at hmatch
  | unique pid offer =>
      rw [hr] at hmatch
      simp only [Bool.and_eq_true, beq_iff_eq, decide_eq_true_eq] at hmatch
      exact ⟨offer, by rw [hmatch.1], hmatch.2⟩

theorem planCover_imp (req : List Cap) (plan : List Group) (h : planCover req plan = true) :
    ∀ c ∈ req, ∃ g ∈ plan, c ∈ g.caps := by
  unfold planCover at h
  intro c hc
  obtain ⟨g, hg, hgc⟩ := List.any_eq_true.mp (List.all_eq_true.mp h c hc)
  obtain ⟨c', hc', hdec⟩ := List.any_eq_true.mp hgc
  simp only [decide_eq_true_eq] at hdec
  exact ⟨g, hg, by rw [← hdec]; exact hc'⟩

/-- `PlanOK` 的可执行守卫（C++ 中由实现确定性计算分组；这里把“实现选了一个合法计划”
作为动作参数，见 SPEC 的建模说明）。逐项检查都是有限可判定条件。 -/
def planCheck (env : List Provider) (req : List Cap) (plan : List Group) : Bool :=
  req.all Cap.wf &&
  decide req.Nodup &&
  plan.all (planGroupOK env req) &&
  planCover req plan &&
  decide ((plan.map Group.pid).Nodup) &&
  decide (plan.Pairwise (fun a b => a.pid < b.pid))

theorem planCheck_true_imp_PlanOK (env : List Provider) (req : List Cap) (plan : List Group)
    (h : planCheck env req plan = true) : PlanOK env req plan := by
  unfold planCheck at h
  simp only [Bool.and_eq_true, decide_eq_true_eq] at h
  obtain ⟨⟨⟨⟨⟨hreq, hnodup⟩, hplan⟩, hcover⟩, hpids⟩, hpw⟩ := h
  refine ⟨List.all_eq_true.mp hreq, hnodup, ?_, planCover_imp req plan hcover, hpids, hpw⟩
  intro g hg
  exact planGroupOK_imp env req g (List.all_eq_true.mp hplan g hg)

/-! ## 运行期状态 -/

/-- 一个 hook point 的记录：token、安装的 capability（若 Quarantined，为请求列表）、
provider 分组（活跃安装为完整计划；安装回滚失败隔离时为已尝试前缀）、订阅、是否活跃。 -/
structure Record where
  token : Token
  caps : List Cap
  groups : List Group
  subs : List (Cap × Nat)
  active : Bool
  deriving DecidableEq, Repr

/-- 抽象 runtime 状态：静态 provider 表、全局安装代次、代次上界、队列容量、hook 记录表、
有界 FIFO 队列。`hooks p = none` 即 C++ 的 Idle；`some r, r.active = true` 即 Installed；
`some r, r.active = false` 即 Quarantined。`in_dispatch_` 标志与重入调用抽象为独立的
stuttering 步骤（见 `Step.lean` 的 `Act.reentrant`）。 -/
structure State where
  env : List Provider
  gen : Nat
  maxGen : Nat
  capacity : Nat
  hooks : Nat → Option Record
  queue : List Event

/-- 初始状态：无记录、空队列、`gen = 0`。 -/
def State.init (env : List Provider) (capacity maxGen : Nat) : State :=
  { env := env, gen := 0, maxGen := maxGen, capacity := capacity,
    hooks := fun _ => none, queue := [] }

/-! ## 查询辅助函数 -/

/-- C++ `FindActiveByToken`：按 `token.point` 查记录，要求 `active = true` 且 token 完全相等
（包含 session 与 install 代次）。 -/
def findActive (s : State) (tok : Token) : Option Record :=
  match s.hooks tok.point with
  | none => none
  | some r =>
      if r.active = true then
        if r.token = tok then some r else none
      else none

/-- C++ `FindCapability`：按 `(kind, mode)` 在记录的已安装 capability 列表里取首个匹配。 -/
def findCap (r : Record) (kind : Nat) (mode : Mode) : Option Cap :=
  r.caps.find? (fun c => decide (c.kind = kind ∧ c.mode = mode))

/-- 某 token 是否为某 hook point 的当前活跃安装（纯读谓词）。 -/
def IsActive (s : State) (tok : Token) : Prop :=
  ∃ r, s.hooks tok.point = some r ∧ r.active = true ∧ r.token = tok

theorem findActive_some_iff (s : State) (tok : Token) (r : Record) :
    findActive s tok = some r ↔
      s.hooks tok.point = some r ∧ r.active = true ∧ r.token = tok := by
  unfold findActive
  cases h : s.hooks tok.point with
  | none => simp
  | some r0 =>
      by_cases ha : r0.active = true <;> by_cases ht : r0.token = tok <;>
        simp [ha, ht]
      all_goals
        intro hEq
        subst hEq
        simp_all

theorem findActive_isActive {s : State} {tok : Token} :
    (∃ r, findActive s tok = some r) ↔ IsActive s tok := by
  constructor
  · rintro ⟨r, h⟩
    have h' := (findActive_some_iff s tok r).mp h
    exact ⟨r, h'.1, h'.2.1, h'.2.2⟩
  · rintro ⟨r, h1, h2, h3⟩
    exact ⟨r, (findActive_some_iff s tok r).mpr ⟨h1, h2, h3⟩⟩

theorem findActive_eq_none_iff (s : State) (tok : Token) :
    findActive s tok = none ↔ ¬ IsActive s tok := by
  constructor
  · intro h ha
    obtain ⟨r, hr, h1, h2⟩ := ha
    have : findActive s tok = some r := (findActive_some_iff s tok r).mpr ⟨hr, h1, h2⟩
    rw [h] at this
    cases this
  · intro h
    cases hf : findActive s tok with
    | none => rfl
    | some r =>
        have := (findActive_some_iff s tok r).mp hf
        exact absurd ⟨r, this.1, this.2.1, this.2.2⟩ h

/-- capability 列表的 key 唯一性：同一 `(kind, mode)` 至多一个 capability（可含不同 sync
的 Observe 请求在安装时已被精确匹配拒绝，见 `Install` 语义）。 -/
def KeyUnique (caps : List Cap) : Prop :=
  ∀ c1 ∈ caps, ∀ c2 ∈ caps, c1.kind = c2.kind → c1.mode = c2.mode → c1 = c2

theorem findCap_some_imp {r : Record} {k : Nat} {m : Mode} {c : Cap}
    (h : findCap r k m = some c) : c ∈ r.caps ∧ c.kind = k ∧ c.mode = m := by
  unfold findCap at h
  have h1 := List.find?_some h
  have h2 := List.mem_of_find?_eq_some h
  simp only [decide_eq_true_eq] at h1
  exact ⟨h2, h1.1, h1.2⟩

theorem findCap_some_of_mem {r : Record} {k : Nat} {m : Mode} {c : Cap}
    (hkey : KeyUnique r.caps) (hm : c ∈ r.caps) (hk : c.kind = k) (hmm : c.mode = m) :
    findCap r k m = some c := by
  unfold findCap
  cases hf : r.caps.find? (fun c => decide (c.kind = k ∧ c.mode = m)) with
  | none =>
      have hnone := (List.find?_eq_none).mp hf
      exact absurd (by simp [hk, hmm]) (hnone c hm)
  | some c' =>
      have h' := findCap_some_imp (r := r) (k := k) (m := m) (c := c') hf
      have heq : c' = c := hkey c' h'.1 c hm (by rw [h'.2.1, hk]) (by rw [h'.2.2, hmm])
      rw [heq]

theorem findCap_eq_none_iff (r : Record) (k : Nat) (m : Mode) :
    findCap r k m = none ↔ ∀ c ∈ r.caps, c.kind ≠ k ∨ c.mode ≠ m := by
  unfold findCap
  rw [List.find?_eq_none]
  constructor
  · intro h c hc
    by_cases hk : c.kind = k
    · by_cases hm : c.mode = m
      · exact absurd (by simp [hk, hm]) (h c hc)
      · exact Or.inr hm
    · exact Or.inl hk
  · intro h c hc hp
    simp only [decide_eq_true_eq] at hp
    rcases h c hc with hk | hm
    · exact hk hp.1
    · exact hm hp.2

end Ingress
