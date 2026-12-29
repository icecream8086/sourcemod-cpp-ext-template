# 租约 / 条目级细化（Leases） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：172 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：仅 P+Q 19、仅 P 50、P+C+Q 103。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- 条目精确性：`Subscribe` 的租约析构/`Unbind` 仅删除自己的 `(token, entry_id)`，同 handler sibling 与其他订阅保留；旧聚合 `Unsubscribe(token, handler)` 语义保持并可与其他条目区分。
- Install/Watch 新鲜性与旧 lease 隔离：旧 owner 代或旧 token 的 lease 不影响新安装；重复 `WatchEvents` 返回冲突且当前 watch 不变；`Unbind` 对旧槽 no-op。
- Release/析构/move：`Release` 放弃自动撤销但保留注册；move 转移所有权且源析构不影响目标；析构不重复拆注册；teardown 后新 runtime/binding 代号递增，旧 lease 晚到只 no-op。
- 不变量对 23 个动作的单步保持、任意有限执行成立；正例与 3 个缺陷反例（条目/owner 代/watch_id 隔离被破坏）均可达。

## 缺陷与反例

- 3 个缺陷变体分别忽略条目/owner 代/watch_id 隔离，导致旧 lease 拆除新注册；每个都有可达反例。

## 边界

- 不是 C++ refinement；不建模 `weak_ptr`/引用计数/真实析构顺序、线程/锁、回调重入、ABI、机器整数/回绕、内存分配、队列/派发、批量 Observe 或性能。
- 不声称无 UAF、零悬垂、无泄漏或无数据竞争；模型只覆盖可观察注册状态与 owner 代号隔离。

## 本地复核

```bash
cd formal/leases/lean
lake build
lake env lean Leases/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
