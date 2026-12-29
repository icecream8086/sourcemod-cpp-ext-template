# TaskExecutor / 取消 / TaskScope（Tasks） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：146 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：无公理 4、仅 P 11、P+C 19、P+Q 5、P+C+Q 107。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- T1–T7：队列有界且无重复、任务状态单向迁移、终态不被改写、取消令牌影响 worker 观察、取消/join/停止的幂等与帧性质、scope 成员与 nextId 正确性。
- 非空正例覆盖正常入队/执行/完成、取消、TaskScope 清理；4 个缺陷变体分别违反 T4/T7/T2–T3/T6 并给出可达反例。

## 缺陷与反例

- 队列/任务状态、取消、作用域与 nextId 相关的 4 个缺陷变体均有可达反例（详见 `Tasks/Defects.lean`）。

## 边界

- 不是 C++ refinement；不建模线程/原子内存序、真实 Join 阻塞、callable 捕获/异常内容、shared_ptr 引用计数、空句柄/moved-from、C++ 析构/UB、TaskScope 的 RAII 生命周期、调度器或物理时间。
- 无活性/公平性结论，无 TLA+/TLC 模型；不能替代 C++ 测试与审查。

## 本地复核

```bash
cd formal/tasks/lean
lake build
lake env lean Tasks/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
