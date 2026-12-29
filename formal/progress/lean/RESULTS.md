# 公平性与条件活性（Progress） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：177 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：177 theorem/lemma + 35 defs/instances = 212 条打印；分布 17 无公理、0 P、0 P+C、7 P+Q、188 P+C+Q。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- `WorkerCompletionLiveness`：在 `WorkerFair`（pending 任务最终收到携带当前票号的 Complete）下，任意 pending 任务最终变为 done；记录并证明 pending 只能由接受匹配 Complete 离开。
- `CommitLiveness`：持续 Enabled + 弱公平给出提交；但成功后立即自禁用，因此字面“从某时刻起持续 Enabled”的形式为空真（`commitLiveness_continuousEnabled_vacuous`），可满足的非空版本是 `commitLiveness_until_taken` 与组合版 `worker_then_commit`。
- `DrainAttachLiveness` 与 `ReclaimLiveness` 分别在弱公平/排空完成与回收启用前提下证明最终 active 或回收完成；非空实例由具体 `Bool`/`Nat` 运行给出，形式反例说明公平与稳定前提不可省。

## 缺陷与反例

- 不证明无条件活性：环境可永久 Detach、NewEpoch、Bind 或不公平选择其他动作。
- `commitLiveness` 的持续 Enabled 字面形式为空真，这是模型揭示的假设不可满足，而不是可用的活性结论。

## 边界

- 不建模真实时间、tick、延迟上界、吞吐、调度器实现、线程/内存序、C++ 或机器整数；“公平”是环境假设，不证明具体 worker/调度器满足。
- 不接入 C++ 上下文或 CMake/CI；活性结论只针对抽象模型，不等于运行时延迟或最终交付保证。

## 本地复核

```bash
cd formal/progress/lean
lake build
lake env lean Progress/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
