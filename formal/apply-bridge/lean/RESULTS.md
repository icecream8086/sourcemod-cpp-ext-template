# Validate → Apply 等价桥（ApplyBridge） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：99 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：无公理 12、仅 P 26、P+C 9、P+Q 1、P+C+Q 51。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- 在显式 `DomainSpec` 假设下，证明拒绝（门禁或领域验证失败）保持领域内存/任务表/幽灵量零变化；Apply 只在 Validate 通过后执行；成功的新旧状态相等（`bridge_old_new_agree`/`bridge_success_states_eq`）。
- `gate_error_mapping_matches_old` 保证协议门禁与错误分类和旧路径一致；`stepNew_apply_only_after_validate` 给出执行顺序。
- 正例覆盖成功 write/commit 与拒绝身份；两个缺陷（先 Apply 后验证、先写 ghost 后验证）有可达反例且违反零变化。

## 缺陷与反例

- `defect_apply_before_validate`：拒绝前已修改领域内存。
- `defect_ghost_before_validate`：拒绝前已改写 `lastCommit`/writer 幽灵量。

## 边界

- 不是 C++ refinement，`DomainSpec` 是领域假设；不证明 C++ `commit`/`apply` 实现满足它。正例的 `demoInit` 是配置好的热前态，冷 setup 不在模型内。
- 不建模冷控制命令、机器位宽、分配/异常、线程/内存、性能、业务语义或批量 Observe；不重新证明旧 Unified/Tasks 等模型。

## 本地复核

```bash
cd formal/apply-bridge/lean
lake build
lake env lean ApplyBridge/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
