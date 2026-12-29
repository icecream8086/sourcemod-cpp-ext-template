# 统一抽象模型与三向细化（Unified） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：270 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：无公理 7、仅 P 8、P+C 0、P+Q 19、P+C+Q 236。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- U1–U6：会话/句柄/任务/幽灵量不变量、失败整状态恒等、上界 fail-closed、票号/载荷约定、只有成功 `TryCommit`/`TryWrite` 可改领域状态，直接写入必须同时通过会话与句柄门禁。
- U7：真实 import 旧 `HotReload`、`Handles`、`Callbacks` 三个项目，给出状态投影、单步模拟、任意有限 MTr 模拟和旧不安全前提下的安全转移；Callbacks 投影只覆盖 `enableDirectWrite=false`。
- U2 任意未来失效：曾有效句柄失效后经任意有限未来仍无效（无需 `Inv`）；配套有非空正例与“曾有效”前提不可省的边界示例。
- 三个缺陷（忽略票号、直接写跳过句柄门禁、直接写跳过会话门禁）有具体可达反例；正例覆盖合法异步提交、直接写、资源生命周期、排空与 overlap。

## 缺陷与反例

- `DefectIgnoreTicket`：接受旧票号完成。
- `DefectDirectWriteSkipHandle`：直接写跳过有效句柄检查。
- `DefectDirectWriteSkipSession`：直接写跳过会话检查。

## 边界

- 不建模机器整数/回绕、C++、线程/内存/ABI/引擎或活性；U9 不声称旧模型反向细化或直接写入在旧 Callbacks 中启用。
- `HandleOf` 仍为纯读，不作为新的状态迁移；模型只证明抽象层安全性，不能替代 C++ 测试或审查。

## 本地复核

```bash
cd formal/unified/lean
lake build
lake env lean Unified/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
