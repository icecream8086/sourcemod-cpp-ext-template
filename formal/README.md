# 形式模型索引

`formal/` 保存十组抽象形式模型，用于描述协议内核与入站运行时的状态机、安全性、细化关系与租约生命周期。

- Lean 4.37.0-rc1 + CSLib 模型位于各组的 `lean/` 子目录，使用真实的 `LTS`/`MTr`/`TrInv`/`MTrInv` 承载任意有限执行。
- `hot-reload`、`handles`、`composition`、`callbacks` 另有 PlusCal/TLA+ 有限实例，用 TLC/Apalache 做交叉检查。
- 这些模型是**抽象规范与机器证明**，不是 C++ refinement；不接入 CMake/CI、扩展构建或运行时代码，也不替代 C++ 测试、ASan、ABI 门禁或引擎验证。

## 模型地图

| # | 模型 | 规格 | Lean 项目 | TLA+ | theorem/lemma |
|---|---|---|---|---:|---:|
| 1 | 插件热重载会话核心 | [hot-reload/SPEC.md](hot-reload/SPEC.md) | [`HotReload`](lean/README.md) | `formal/tla/`（TLC + Apalache 有限交叉检查） | 184 |
| 2 | 世代句柄与回合 epoch | [handles/SPEC.md](handles/SPEC.md) | [`Handles`](handles/lean/README.md) | `formal/handles/tla/`（TLC + Apalache） | 163 |
| 3 | 组合提交门禁 | [composition/SPEC.md](composition/SPEC.md) | [`Composition`](composition/lean/README.md) | `formal/composition/tla/`（TLC + Apalache） | 322 |
| 4 | 回调票号、载荷与执行接口 | [callbacks/SPEC.md](callbacks/SPEC.md) | [`Callbacks`](callbacks/lean/README.md) | `formal/callbacks/tla/`（TLC + Apalache） | 273 |
| 5 | 统一抽象模型与三向细化 | [unified/SPEC.md](unified/SPEC.md) | [`Unified`](unified/lean/README.md) | 仅 Lean | 270 |
| 6 | 公平性与条件活性 | [progress/SPEC.md](progress/SPEC.md) | [`Progress`](progress/lean/README.md) | 仅 Lean | 177 |
| 7 | EngineIngress 与 Provider 生命周期模型 | [ingress/SPEC.md](ingress/SPEC.md) | [`Ingress`](ingress/lean/README.md) | 仅 Lean | 355 |
| 8 | TaskExecutor / 取消 / TaskScope | [tasks/SPEC.md](tasks/SPEC.md) | [`Tasks`](tasks/lean/README.md) | 仅 Lean | 146 |
| 9 | Validate → Apply 等价桥 | [apply-bridge/SPEC.md](apply-bridge/SPEC.md) | [`ApplyBridge`](apply-bridge/lean/README.md) | 仅 Lean | 99 |
| 10 | 租约 / 条目级细化 | [leases/SPEC.md](leases/SPEC.md) | [`Leases`](leases/lean/README.md) | 仅 Lean | 172 |

`Progress` 另有 35 个定义/实例声明（def/abbrev/instance）一并进入公理审计，因此其 `#print axioms` 行数为 212；表中 177 是 theorem/lemma 数。其余各组的计数均为 theorem/lemma 数。

## 公理与证明卫生

各 Lean 项目的 `Axioms.lean` 对全部 theorem/lemma 打印 `#print axioms`。记录中的分布只包含 `propext`（P）、`Classical.choice`（C）与 `Quot.sound`（Q）的子集；没有 `sorryAx`、`Lean.ofReduceBool`、自定义公理或 `sorry`/`admit`/`native_decide` 等禁用构造。详细结果与边界见各组的 `lean/RESULTS.md`，模型说明见各组 README/SPEC。

## Lean 构建与复核

需要 Lean 4.37.0-rc1、Lake、CSLib 与 Mathlib。每个 Lake 工程的 `lakefile.toml` 含有指向 `cslib`（以及 `callbacks`/`progress`/`unified` 等依赖组）的 path 依赖；请按本机 checkout 布局调整这些路径后在该工程目录执行：

```bash
lake build
lake env lean <Model>/Axioms.lean
```

调整 path 后可运行 `lake update` 重新生成 manifest。`Axioms.lean` 只打印依赖，不声明定理/公理。

## TLA+ 有限检查

四个 `tla/` 目录保存 `*.tla` 与 `*.cfg`，可用 TLC 2.19 / Apalache 0.63.0 复核。模型文件已包含 PlusCal 翻译块与 Apalache `@type` 注释；如修改 PlusCal 源码，需要用 `pcal` 重译并恢复 `@type` 注释。完整实例只由 TLC 穷尽；Apalache 只检查 `tla/RESULTS.md` 说明的缩小实例与步数上界，其结论不能外推为任意状态。

## 共同边界

- 模型不证明 C++ 实现满足抽象模型，不证明机器整数位宽/回绕、内存安全、线程/内存序、ABI、真实引擎/回调/hook 或业务语义。
- 不证明物理时间活性或公平性；`progress` 的条件活性依赖显式的公平假设，不证明调度器/worker 实际满足这些假设。
- 不建模分配失败、异常内容、队列/派发/引擎细节（除各 SPEC 明确列出的抽象动作），也不替代 C++ 工程测试与审查。
- 模型彼此独立；`callbacks`、`unified` 与 `progress` 通过真实 Lake path import 依赖旧模型，其余只做手工抽象对应。各组 SPEC 与 `lean/RESULTS.md` 列明精确边界。
