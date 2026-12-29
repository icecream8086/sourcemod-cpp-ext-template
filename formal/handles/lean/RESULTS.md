# 世代句柄与回合 epoch（Handles） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：163 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：无公理 38、仅 P 58、P+C 21、P+Q 0、P+C+Q 46。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- H1–H9：`HandleOf` 成功签发有效句柄；无效 `TryUse` 保持整个状态；`Bind` 严格递增且不覆盖 live 槽；`Detach`/`NewEpoch` 精确失效；`gen`/`epoch` 对任意有限执行单调；H8 曾有效句柄失效后永久无效；H9 最后写者始终是当前有效句柄。
- 三个缺陷变体（漏 gen 检查、漏 epoch 检查、Detach 漏代次检查）均可达且非空；`never_valid_future_gen_becomes_valid` 说明 H8 的“曾有效”前提不可省。

## 缺陷与反例

- `DefectNoGenCheck` / `DefectNoEpochCheck`：`TryUse` 接受旧代或旧 epoch 的句柄写入。
- `DefectStaleDetach`：旧代 Detach 误清新绑定。

## 边界

- 不证明 C++ 实现、整数位宽/回绕、槽位耗尽、线程/内存模型或活性；`HandleOf` 成功即有效依赖可达状态与不变量。
- `Bind` 只对空槽成功；更细的引擎 serial/绑定语义不在模型中。

## 本地复核

```bash
cd formal/handles/lean
lake build
lake env lean Handles/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
