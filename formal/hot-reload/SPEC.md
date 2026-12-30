# 插件热重载会话核心协议（形式化规格）

> 状态：形式化模型与实现契约。薄壳会话门控子集已由
> `include/template_ext/shell_session.h` 与 `src/binding/sourcemod_plugin_bridge.*`
> 实现并接入组合根；完整的 C++ 域会话/资源/任务协议运行时尚未落地。
> 范围：SourceMod-only 的 C++ 内核/域运行时与薄 Pawn 插件壳之间的热重载边界。
> 边界前提：凡能由 C++ 直接完成的引擎 native 与操作都放进 C++ 绑定；Pawn 只保留
> 无法由 C++ 完成或不宜由 C++ 完成的 SourceMod 插件级集成。
> 两份机器模型：`formal/lean/`（Lean 4.37 + CSLib）与 `formal/tla/`
> （PlusCal/TLA+；TLC 2.19 与 Apalache 0.63）。本文是它们共同的人类可读契约。
> 本文“通用/参数化”仅指数学模型中资源、任务和状态类型可替换，不引入额外框架。

## 1. 目标与非目标

重逻辑、持久状态与能由 C++ 直接完成的引擎 native/操作归 C++ 域所有；Pawn 插件
只保留无法或不宜由 C++ 完成的 SourceMod 插件级集成（命令、菜单、配置等易失控制壳
及插件生态对接）。
热重载时必须同时保证：

1. 旧会话已注册的 Hook/Timer/订阅/任务，不会在新代会话生效后继续产生副作用；
2. 持久状态不会半新半旧：旧会话的迟到完成不能写入新代状态；新代资源不会被
   旧会话的注销/清理误删。

RAII 负责“谁申请的资源由谁释放”；本协议补的是**跨会话/跨代的身份与提交守卫**。
面向实现时，热重载作为一个可选的独立组件接入 CMake：其源码/目标与验证组件可被
整体裁掉或关闭，不进入核心模板的默认构建依赖；本规格本身不要求动态插件注册表、
包管理器或重型协调器。

不在本协议内：SourceMod VM、引擎 Hook 行为、gamedata/Build ID 校验、C++ 内存
模型/ABI、领域业务逻辑、真实 srcds 时序证明。它们由绑定层、strict/sanitizer、
ABI 门禁和真实服测试负责。

## 2. 抽象状态与术语

- `PluginId`：一个可独立热重载的插件身份。
- `Gen = Nat`：会话代次，正整数；新代严格大于该插件所有旧代，永不复用。
- `token = (plugin, generation)`：某一代会话的凭据。
- `Active(p) ∈ Gen ∪ {0}`：插件 `p` 当前唯一的活动会话代次（0 = 无）。
- `lastGen(p) ∈ Nat`：`p` 已经签发过的最大代次。
- 会话阶段：`Active → Draining → Dead`；Draining/Dead 只留代数记录，无写/注册权限。
- `slot : Slot` 命名空间限定在 `p` 内；`owner[p,slot] ∈ Gen ∪ {0}`。
- `j : Job` 是有界任务槽；`jobPlugin[j]`、`jobOwner[j]`（目标代次，0 = 无）、
  `jobState[j] ∈ idle | pending | done`。
- 域持久状态 `σ`；`commit(op) : σ → σ` 是纯/受控状态转换（`op` 可为空）。
- `AllowOverlap : Bool`：纯策略参数，决定旧代仍 Draining 时是否允许挂新代。
- `lastWriter(p)`：验证/诊断用幽灵量；初始 0，Attach/Detach 时清 0，成功提交时
  置为提交代。

所有槽/任务标识在各自命名空间内唯一。以下“无效调用”必须完全无副作用（或返回
错误/丢弃），不得部分写入。

## 3. 核心迁移规则

所有操作在游戏主线程串行执行；异步 worker 只产生完成事件，经主线程安全点调用。

### 3.1 Attach：挂新代会话

`Attach(p)`：

- 前置：`Active(p) = 0`；
- 若 `AllowOverlap = false`：`p` 不得仍有 Draining 会话（需先 `FinishDrain`）；
- 若 `AllowOverlap = true`：允许旧代仍 Draining 时先挂新代；
- 令 `g' = lastGen(p) + 1`；更新 `lastGen(p) := g'`、`Active(p) := g'`，
  并把 `lastWriter(p) := 0`。

Attach 只签发新身份，不迁移旧代的易失资源；旧代资源只按 Detach 的归属规则清理。

### 3.2 Detach：冻结并撤销旧会话

`Detach(p, g)`：

- 若 `Active(p) ≠ g`：无效果（迟到/重复/旧代 Detach 绝不能冻结新代）；
- 否则：
  - 令 `Active(p) := 0`、`lastWriter(p) := 0`；
  - 清空所有满足 `owner[p,slot] = g` 的资源槽（旧会话的 RAII 守卫失效/析构）；
    **不能**清掉其他代的槽；
  - 将会话 `(p,g)` 标为 Draining；
  - 保留该代 pending/done 任务记录；允许以后迟到 Complete，但迟到结果不能写状态。

同一有效 token 重复 Detach 必须幂等；旧代 Detach 对新代必须无效果。

### 3.3 FinishDrain：收尾

`FinishDrain(p, g)`：

- 仅当 `(p,g)` 为 Draining 时改为 Dead；Dead 不得回到 Draining/Active；
- 只能由 core 在排空协议完成后调用；重复调用无效果；其他代 token 不能推进它。

Dead 会话的 pending 任务以后仍可完成成 done，但只是任务表记录，不能改领域状态/资源。
注意：机器模型只检查 `(p,g)` 当前是否 Draining；它不证明“调用者一定是 core”
或“排空协议已经完成/没有 pending”。该调用时序属于实现契约与活性假设，不由
单线程安全不变量覆盖。

### 3.4 资源槽 Register / Unregister

`Register(p, g, s)`：

- 仅当 `Active(p) = g` 且 `owner[p,s] = 0` 时成功，置 `owner[p,s] := g`；
- 槽已占用、旧代/非活动代、0 代均拒绝且不覆盖原 owner。

`Unregister(p, g, s)`：

- 仅当 `Active(p) = g` 且 `owner[p,s] = g` 时置 `owner[p,s] := 0`；
- 槽为空、属于其他代、旧代 token 均无效果；同名 slot 永远不能清理新代资源。

具体 Hook/Timer/订阅的引擎安装/卸载在守卫通过后由实现执行；RAII 析构调用
`Unregister`/`Detach`，所以部分安装失败时所有权表仍能回到一致状态。

### 3.5 任务 Submit / Complete / Apply / ReclaimDone

`Submit(p, g, j)`：

- 仅当 `Active(p) = g`、`jobState[j] = idle`、`jobPlugin[j] = p` 时成功；
- 置 `jobOwner[j] := g`、`jobState[j] := pending`。否则无效果。

`Complete(j)`（worker 完成事件在后序主线程执行）：

- 仅当 `jobState[j] = pending` 时改为 `done`，保留 `jobOwner[j]`；
- 可在原会话 Draining/Dead 后任意迟到发生；只改任务状态，绝不直接写 `σ` 或资源表。

`Apply(p, g, j, op)`：

- 仅当 `Active(p) = g`、`jobPlugin[j] = p`、`jobOwner[j] = g`、
  `jobState[j] = done` 时成功；
- 原子地执行 `commit(op)`、置 `lastWriter(p) := g`、清 `jobState[j] := idle`、
  `jobOwner[j] := 0`；
- 其余情况一律无效果；重复消费同一个 done job 不可再次提交。

`ReclaimDone(p, g, j)`：

- 仅当 `jobPlugin[j] = p`、`jobOwner[j] = g`、`jobState[j] = done` 时可回收为
  `idle` 且 owner 清 0；pending 绝不可回收/复用。
- 回收只清理归属任务，不能清除或消费其他代的任务；旧代完成记录可安全回收。

### 3.6 同步写入 TryWrite

`TryWrite(p, g, op)`：

- 仅当 `Active(p) = g` 时执行 `commit(op)`，并把 `lastWriter(p) := g`；
- 否则无效果，不得改变 `σ` 或 `lastWriter`。

### 3.7 策略参数 AllowOverlap

`AllowOverlap` 只控制 Attach 是否需等旧代排空；两种取值下全部安全不变量必须成立。
Lean 模型对参数化策略证明；TLA+ 分别以 TRUE/FALSE 配置检查。

## 4. 安全不变量

- **I1 单一活动写者（SingleActive）**：`Active(p)` 至多一个非零代；只有
  `Active(p)` 对应 token 能成功 Register/Unregister/Submit/Apply/TryWrite。
- **I2 代次单调（GenerationMonotone）**：`lastGen(p)` 只增；新附着代严格大于旧
  `lastGen(p)`；旧代不能重新 Active；Active 要么为 0，要么等于 `lastGen(p)`。
- **I3 资源归属当前（ResourceOwnerCurrent）**：对任意 `p,s`，
  `owner[p,s] ≠ 0 ⇒ Active(p) = owner[p,s]`。Draining/Dead 代不拥有资源；
  新代资源不会被旧代 Detach/Unregister 清除。
- **I4 资源槽独占（ResourceExclusive）**：每个 `(p,s)` 最多一个 owner；
  冲突 Register 不覆盖；成功 Unregister 只清匹配 token 自己且已存在的槽。
- **I5 写者当前（WriterCurrent）**：`lastWriter(p) ≠ 0 ⇒ lastWriter(p) = Active(p)`；
  成功提交置为提交代；Attach/Detach 后不残留旧代写者标记。
- **I6 迟到结果不污染（StaleApplyNoEffect）**：Complete 只把 pending 变 done；
  Apply 必须同时匹配活动代、owner token、done 才可提交；旧代/重复/未完成/错误
  owner 的 Apply 不改变领域状态，也不消费其他任务。
- **I7 生命周期单调（LifecycleMonotone）**：会话只能 Active→Draining→Dead；
  Dead 不能回 Draining/Active；Draining 与 Dead 不交；Detach 只对当前 Active 代
  有效；重复 Detach/FinishDrain 幂等；排空完成后旧代不再拥有任何资源。
- **I8 回收安全（ReclaimSafe）**：仅自身 done 任务可回收；pending 不可回收/复用；
  旧代回收不改变新代任务与 `σ`。
- **I9 失败卫生（FailureHygiene）**：冲突 Register、空槽/错代 Unregister、
  错误 token 的 Submit/Apply/Detach、重复 FinishDrain 均不产生部分写入或二次清理。

这些不变量对单步和任意有限执行成立；TLA+ 另检查所有允许交错与两种策略配置下的
可达状态。

## 5. 实现/环境假设（不是 Lean/TLA+ 的证明内容）

以下条件必须由 C++ 实现、绑定层、测试和工具链兑现；模型证明只在这些条件下成立：

1. 核心表只在游戏主线程调用；worker 不直接写表/领域状态，只投递完成事件；
2. token/owner 的 C++ 表示有类型、整数不溢出且不伪造；Pawn/native 边界不暴露
   可写裸指针或变化中的容器；
3. `slot`/`job` 标识唯一；任务队列与 pending 数有界；
4. `commit(op)` 在主线程受控执行、不抛异常穿出边界；领域业务不变量由域自己建模/测试；
5. Hook/Timer/订阅的实际安装/卸载具有幂等性，且注销在主线程发生；每个订阅必须
   一一映射到资源槽（或自行保持等价的所有权约束），模型不另建订阅/回调专表；
   引擎/gamedata/Build ID 校验留在绑定层；真实 srcds 加载、卸载与压力测试另行执行；
6. 不证明活性：worker 可能永不 Complete，pending 任务可能占槽；模型证明的是
   安全性（迟到/乱序/重复不写坏状态），不是最终排空。

## 6. 形式模型映射与验收

| 规格条目 | Lean 4 + CSLib（`formal/lean/`） | PlusCal/TLA+（`formal/tla/`） |
|---|---|---|
| 状态/迁移 | 参数化 `CoreState`，归纳迁移/总函数；用 CSLib `LTS`/`MTr` 承载任意有限执行 | PlusCal 算法生成 TLA+；固定有限 `Plugins/Slots/Jobs` 供 Apalache/TLC 穷尽 |
| 参数化/通用性 | 任意类型 `PluginId/Slot/Job/σ` 与纯提交函数；不绑定具体资源/领域 | 有限常量集合 + 通用 slot/job 表；`AllowOverlap` 为配置常量 |
| I1–I9 | 归纳不变量定理 + 单步定理（过期写/注册/注销/Apply 无效果） | `INVARIANT` 列表，在正确配置（两套策略）全部通过 |
| 非空/反例 | 明确构造缺陷版本并证明其违反不变量（至少旧代可写/可清资源之一） | 至少两个缺陷配置（如跳过 Apply 的活动代检查、跳过资源归属检查）找到反例轨迹 |
| 结果边界 | 证明抽象协议；C++ 实现一致性需后续契约测试/差分轨迹 | 有界检查；参数范围写清，不外推为任意无限状态 |

验证与边界：

- Lean 4 工程（`../lean/`）证明 I1–I9 对任意有限执行成立；`HotReload/Axioms.lean`
  全量打印公理依赖，仅使用 Lean 标准公理子集，无 `sorry`、自定义 `axiom` 或
  `native_decide`。在工程目录运行 `lake build` 与
  `lake env lean HotReload/Axioms.lean`（`cslib` path 需按本机调整）。
- PlusCal/TLA+ 工程（`../tla/`）对有限实例做 TLC 穷尽与 Apalache 缩小实例检查；
  正确/缺陷配置与覆盖范围见 `../tla/README.md` 和 `../tla/RESULTS.md`。
- 模型不证明 C++ 实现、线程/内存、引擎、ABI、机器整数或活性；TLA+ 只作有限实例的
  交叉检查，不能替代 Lean 或真实实现验证。
