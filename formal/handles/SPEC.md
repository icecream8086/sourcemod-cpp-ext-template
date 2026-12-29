# 世代句柄与回合 epoch 协议（形式化规格）

> 状态：形式规格；本目录只做抽象建模与机器检查，不接 CMake。
> 范围：SourceMod-only 的 C++ 域运行时中，实体/玩家引用的跨帧有效性，以及
> 回合/地图切换时旧句柄和迟到异步结果的失效规则。机器模型在
> `formal/handles/lean/`（Lean 4 + CSLib）与 `formal/handles/tla/`
> （PlusCal/TLA+；TLC + Apalache）。本文是两者共同的人类可读契约。

## 1. 目标与非目标

### 目标

在游戏主线程串行的前提下，用一个由内核签发的**世代句柄（generation handle）**
引用实体/玩家槽位：

- `Handle = { slot : SlotId, gen : Gen, epoch : Epoch }`；
- 句柄只在 `slot` 槽位当前存活、当前世代等于 `gen`、当前回合 `epoch` 等于
  `epoch` 时有效；
- 槽位销毁/复用、回合/地图切换后，旧句柄必须被拒绝、不能产生任何状态副作用；
  并且一旦旧句柄失效，就不可能再重新变成有效；
- 迟到的异步完成/回调携带的旧句柄，同样在使用点重新校验后才能提交；
- 不依赖裸 `CBaseEntity*`、edict 指针或仅凭引擎槽位下标；引擎的串号/世代只作为
  绑定层输入，内核维护并核查自己签发的世代。

### 非目标

- 不证明 SourceMod/引擎自身、C++ 内存安全、ABI、gamedata、Build ID、线程/
  内存模型或真实游戏 tick 时序；
- 不证明业务操作（`commit`）的领域语义、原子事务或异常安全；
- 不证明活性（实体可能永不销毁、异步操作可能永不返回）；
- 不定义实体/玩家的具体引擎 API；`SlotId` 是抽象键，是否包含实体/玩家命名空间
  由具体实现编码（见 §5）；
- 不取代 `formal/hot-reload` 的插件会话协议：两者正交，可组合使用。插件会话
  决定“哪一代插件能调用内核”；本协议决定“调用时这个实体/玩家引用还指不指
  向原来那个对象、是否处于当前回合”。

## 2. 抽象状态与术语

- `Slot : Type`：槽位键。不可变、唯一；**命名空间（实体/玩家/其他引用域）必须
  折进 `Slot` 或由其类型/构造函数强制区分**，不同引用域不得共享同一 Slot 值。
  模型对 `Slot` 不赋予任何引擎语义。
- `Gen = Nat`：世代。初始为 0；每次成功 `Bind(s)` 后严格递增，永不复用。`live`
  为真时 `gen > 0`。
- `Epoch = Nat`：当前回合/地图代次。初始为 0；`NewEpoch()` 严格增加（模型为
  `+1`）。句柄携带签发时的 epoch。
- `Handle`：结构 `{ slot : Slot, gen : Gen, epoch : Epoch }`。由内核签发；句柄值
  不要求保密，但不得由调用方修改内部字段来“续命”（实现用值对象/只读包装）。
- 状态：
  - `live : Slot → Bool`：槽位当前是否有存活对象；
  - `gen : Slot → Gen`：该槽位当前（或最后一次）世代；初始 0；
  - `epoch : Epoch`：当前回合/地图代次；
  - `mem : Sigma`：抽象领域持久状态；由纯提交函数更新；
  - 验证/诊断幽灵量 `lastWrite : Option Handle` 或等价量：**生效的**
    Bind/Detach 与每次（成功）NewEpoch 清空；无效调用不改变它；成功提交设为
    本次提交的句柄。它不参与任何业务守卫，只用于模型检查“旧句柄是否真的写了
    状态”。（实现可只保留调试统计；不是业务 API。）
- 纯函数 `commit : Op → Sigma → Sigma` 表示受控提交（`Op` 可为空类型）。

**有效谓词**：

```text
Valid(h, s)  ⇔  live[h.slot] = true
             ∧  gen[h.slot] = h.gen
             ∧  h.gen > 0
             ∧  epoch = h.epoch
```

其中 `epoch` 为当前状态字段。注意：只校验 slot/generation/live 而不校验 epoch
是不够的；只校验 epoch 而不校验 generation/live 也不够。

## 3. 操作与迁移规则

所有操作在游戏主线程串行执行；worker/异步完成不直接改这些表，只把携带
`(handle, payload)` 的完成事件送到主线程安全点后调用 `TryUse`。无效调用的结果
必须是**整个核心状态完全不变**（stutter），或返回等价的错误；不允许部分写入。

### 3.1 `Bind(s)`：槽位进入新对象生命周期

- 前置：`live[s] = false`（槽位当前应为空）；
- 效果：`gen[s] := gen[s] + 1`；`live[s] := true`；`lastWrite := none`；
  其余槽/`epoch`/`mem` 不变；
- 若 `live[s] = true`：无效果（错误拒绝）。**不允许**静默覆盖仍存活的槽位，
  因为那会在旧对象仍被视为存活时使其句柄失效；引擎复用槽位前必须先给出当前
  代的 `Detach`。
- 签发：`HandleOf(s)` 在 `live[s]` 时返回 `{slot=s, gen=gen[s], epoch=epoch}`，
  否则返回失败/空值。纯读操作不改变状态。
- 版本耗尽（整数上限）必须 fail-closed：拒绝 Bind 并保持无效/降级，不能回绕
  复用旧 gen。抽象模型用无界 `Nat`，不建模回绕（见 §5）。

### 3.2 `Detach(s, g)`：销毁/离开当前对象

- 仅当 `live[s] = true ∧ gen[s] = g`：
  - `live[s] := false`；`gen[s]` 保持不变；`lastWrite := none`；
  - 不改变 `epoch`、`mem` 或其他槽。
- 若槽位为空、g 不匹配（含旧代/未来代/0）、或该槽已绑定新代：**无效果**。
  迟到的旧代销毁回调不能杀掉新绑定对象。
- 真实引擎销毁/离线回调在 binding 层必须带上能识别原对象代次的 `g`（例如由
  已捕获的有效句柄/引擎串号验证得到）；不能只按槽位下标无条件 Detach。

### 3.3 `NewEpoch()`：回合/地图切换

- `epoch := epoch + 1`；`lastWrite := none`；其他字段（`live`/`gen`/`mem`）不变。
- 所有旧 epoch 句柄立即失效（`Valid` 中的 epoch 相等条件）；重新获取句柄必须
  用 `HandleOf(s)` 取当前 epoch 的值。
- 不自动递减/重置 `gen`；新回合的对象若复用槽位仍由 Bind 递增 gen。
- 若旧 epoch 的异步结果迟到，其 `TryUse` 必须被拒绝；不能因为 live/gen 仍相同
  而写入。抽象模型中 `epoch` 无界增长；具体整数上限同样须 fail-closed/不能在
  回绕后重新有效（见 §5）。

### 3.4 `TryUse(h, op)` / 迟到的异步完成

- 若 `Valid(h, s)`：
  - `mem := commit(op, mem)`；`lastWrite := some h`；
  - 其他表不变；返回成功。
- 若无效（槽位空、gen 不匹配/旧代、epoch 旧、gen=0 等）：**无效果**；不得调用
  `commit`，不得改变 `lastWrite`/表/epoch，返回错误/丢弃。
- 同一个有效句柄可被多次合法使用，直到槽位被 Detach、重新 Bind 或 NewEpoch
  才失效；`TryUse` 本身不使句柄失效。
- 迟到的异步完成必须携带其原始句柄（或等价 `(slot,gen,epoch)` 快照）；不能
  在完成时重新用 slot 当前状态拼一个新句柄再提交。`TryUse` 的成功必须发生在
  提交点/主线程，不能由 worker 直接调用。
- 纯读取（若实现暴露）使用同一 `Valid` 语义；读也不能把无效句柄当有效返回数据。

### 3.5 `Valid` 是纯判据，不是资源操作

- 不要求引用计数/手动释放句柄；句柄是轻量值。资源生命周期由槽位表和具体
  引擎对象管理；
- 由 `Valid` 保证的只有“身份匹配”。具体对象存活的内存语义仍由引擎/绑定层
  和 C++ 对象生命周期负责（不把裸实体指针装进句柄）。

## 4. 安全不变量（验证目标）

- **H1 当前有效性（ValidCurrent）**：句柄有效当且仅当
  `live[slot] ∧ gen[slot]=h.gen ∧ epoch=h.epoch ∧ h.gen>0`。所有成功操作只在
  `Valid` 时才能改变 `mem`/`lastWrite`。
- **H2 签发有效（IssuedValid）**：`HandleOf(s)` 成功返回的句柄满足 `Valid`，
  且 `slot=s`；`live[s]=false` 时不存在有效句柄指向 `s`。
- **H3 无效使用无副作用（InvalidUseNoEffect）**：对任意无效句柄，`TryUse` 是
  整个状态恒等；未完成的异步/迟到结果不能写入 `mem`，不能设置 `lastWrite`，
  不能影响其他槽/代/epoch。
- **H4 世代单调与不复用（GenerationMonotone）**：`gen[s]` 只增不减；每次成功
  Bind 后严格大于此前所有已签发到该槽的 gen；槽位空时不会自动改变 gen；
  不会用同一个 gen 重新激活旧对象。`live[s] ⇒ gen[s]>0`。
- **H5 Detach 精确（DetachExact）**：只有当前 `live[s] ∧ gen[s]=g` 的 Detach
  才改变状态；旧代/重复/错误 g 的 Detach 无效果；Detach 不改 gen/epoch/mem/
  其他槽；旧代 Detach 不能清除新 Bind 的槽位。
- **H6 生命周期不覆盖（NoLiveOverwrite）**：`live[s]=true` 时 `Bind(s)` 无效；
  不会在未 Detach 当前代的情况下签发下一代并让旧句柄鬼握新对象。
- **H7 epoch 单调与跨回合隔离（EpochMonotone）**：`epoch` 只增不减；
  `NewEpoch` 后所有旧 epoch 句柄一律无效；旧 epoch 的 `TryUse` 不能写 `mem`
  或 `lastWrite`；live/gen 相同也不足以绕过 epoch。
- **H8 失效永久（InvalidationPermanent）**：对任意曾在某状态有效的句柄 h，
  一旦后续状态使其无效（Detach、重新 Bind 使 gen 改变、NewEpoch 等），
  任意未来可达状态都不能再次使 h 有效。旧句柄不会因槽位复用/回绕/回合推进
  而“复活”。
- **H9 迟到提交可审计（WriterCurrent）**：在任一可达状态，若
  `lastWrite = some h`，则 `Valid(h, s)` 成立（或 lastWrite=none）；生效的
  Bind/Detach 与每次成功 NewEpoch 后 lastWrite 被清空，无效调用保持原值。
  结合 H3/H7，这给出“只有当前有效句柄能设置最近提交”的状态后果，可用缺陷
  配置反证。

不变量对任意有限执行成立；Lean 参数化证明覆盖任意 `Slot/Op/Sigma/commit`。
TLA+ 在显式有限实例上做可达状态检查与反例发现。

## 5. 实现/环境假设与边界（不由 Lean/TLA+ 证明）

1. **主线程串行**：核心表只由游戏主线程调用/修改；worker/定时器/引擎回调先
   入队，在安全点由主线程调用 `TryUse`/`Detach`。模型不证明线程安全/内存模型；
   C++ 实现需 strict/ABI/sanitizer 及真实运行测试。
2. **引擎回调可信度**：Bind/Detach 事件来自 binding 层；binding 必须先确认
   引擎对象身份（引擎 serial/实际生命周期、Build ID/gamedata 校验），再向内核
   提供槽位和原代次。模型假设绑定层不会把旧对象的销毁错误报成新对象销毁，
   也不假设内核能凭裸槽位下标识别引擎复用。模型不证明引擎自身的 serial 行为。
3. **Slot 命名空间**：`Slot` 必须唯一且包含引用域（实体/玩家/其他）。不同
   对象类别不得共用同槽位而期望类型系统之外的保护；具体实现用强类型 newtype
   或 tag 保证。
4. **整数边界**：Lean 使用无界 `Nat`；现实 C++ 的 gen/epoch 有固定位宽。实现
   必须使用足够宽的无符号类型，并在 gen/epoch 达到上限时 fail-closed（拒绝
   Bind/NewEpoch 或整体降级并使全部旧句柄失效），**不得回绕后重新有效**。
   该回绕失败模式不在无界 Nat 模型中。
5. **句柄不是保密凭证**：`Valid` 只保证 `(slot,gen,epoch)` 与当前表匹配；不防
   伪造/内存破坏 token。句柄字段在 C++ 中只读封装；由类型/ABI 测试保证。
6. **领域提交语义**：`commit` 是任意纯函数，模型不证明领域不变量、原子性、
   异常安全/失败回滚；真实耦合的引擎写操作需另行审计/测试。
7. **无活性**：对象可能永不 Detach，异步可能永不返回；模型只证明安全性，不证明
   最终销毁/回收/句柄数量有界（`Slot`/`Gen`/`Epoch` 在 Lean 中为任意抽象类型/
   无界 Nat；TLA 有限实例为界）。
8. **与热重载模型关系**：本协议不包含插件会话代次/任务表/资源吊销；组合时
   会话协议先校验 token，业务再用本协议校验实体句柄；两套证明不自动给出组合
   实现，需要未来的组合契约/测试。

## 6. 机器模型与验收

| 规格 | Lean 4 + CSLib（`formal/handles/lean/`） | PlusCal/TLA+（`formal/handles/tla/`） |
|---|---|---|
| 状态/迁移 | 参数化 `Slot/Op/Sigma/commit` 的纯状态机 + `Valid` 谓词；真实 `Cslib.LTS`/`MTr` 承载任意有限执行 | PlusCal `Bind/Detach/NewEpoch/TryUse`；有限 `Slots`、`MaxGen`、`MaxEpoch`；显式 skip 无效调用 |
| H1–H9 | 归纳/单步证明 + 任意有限执行；H8 永久失效、H4/H7 单调性、H3/H5/H6 无效果/精确性、H9 幽灵量 | 可达状态不变量（有效写者/范围/任务等）+ 动作守卫/显式 skip；TLC 穷尽实例，Apalache 有界/缩小实例 |
| 非空反例 | 至少 2 个缺陷版本及具体反例：`TryUse` 漏 gen 检查；`TryUse` 漏 epoch 检查（可加 Detach 漏 gen） | 至少 2 个缺陷配置：`DefectNoGenCheck`、`DefectNoEpochCheck`，正常配置必过、缺陷配置 invariant violated（TLC/Apalache） |
| 参数/界 | `Slot` 任意（`DecidableEq`）、`Op/Sigma` 任意、`commit` 任意纯函数；无界 Nat 抽象，整数回绕不在范围 | 有限常量如 Slots={s1,s2,...}、Gen/Epoch 界，须在 RESULTS 明示；不把有界结论外推为无限模型 |

验证与边界：

- Lean 4 工程（`lean/`）按参数化状态机证明 H1–H9，并检查任意有限执行、非空反例与
  缺陷版本；`Handles/Axioms.lean` 全部定理只依赖 Lean 标准公理子集，无 `sorry`、
  自定义 `axiom` 或 `native_decide`。在工程目录运行 `lake build` 与
  `lake env lean Handles/Axioms.lean`（`cslib` path 需按本机调整）。
- PlusCal/TLA+ 工程（`tla/`）对有限实例做 TLC 穷尽与 Apalache 有界检查；完整实例
  与缩小实例的范围、正确/缺陷配置与结果见 `tla/README.md` 和 `tla/RESULTS.md`。
- 模型不证明 C++ 实现、内存/线程模型、ABI、机器整数回绕或活性；TLA+ 的有限域结论
  不能外推为无限模型或真实实现证明。把手柄与热重载组合时仍需单独的提交契约和测试。
