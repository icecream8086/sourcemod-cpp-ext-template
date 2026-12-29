# Validate → Apply 等价桥（ApplyBridge）

把校验后原地 Apply（新热路径）与旧 copy-commit 路径放进同一迁移系统，在领域义务下证明拒绝零变化、成功状态相等与错误映射一致。

- 规格：[SPEC.md](SPEC.md)
- Lean 项目：[lean/](lean/)
- 结果与公理审计：[lean/RESULTS.md](lean/RESULTS.md)

## 建模范围

- 在显式 `DomainSpec` 假设下，证明拒绝（门禁或领域验证失败）保持领域内存/任务表/幽灵量零变化；Apply 只在 Validate 通过后执行；成功的新旧状态相等（`bridge_old_new_agree`/`bridge_success_states_eq`）。
- `gate_error_mapping_matches_old` 保证协议门禁与错误分类和旧路径一致；`stepNew_apply_only_after_validate` 给出执行顺序。
- 正例覆盖成功 write/commit 与拒绝身份；两个缺陷（先 Apply 后验证、先写 ghost 后验证）有可达反例且违反零变化。

## 缺陷/反例

- `defect_apply_before_validate`：拒绝前已修改领域内存。
- `defect_ghost_before_validate`：拒绝前已改写 `lastCommit`/writer 幽灵量。

## 边界

- 不是 C++ refinement，`DomainSpec` 是领域假设；不证明 C++ `commit`/`apply` 实现满足它。正例的 `demoInit` 是配置好的热前态，冷 setup 不在模型内。
- 不建模冷控制命令、机器位宽、分配/异常、线程/内存、性能、业务语义或批量 Observe；不重新证明旧 Unified/Tasks 等模型。

> 本模型是抽象规范与机器证明，不是 C++ refinement；不接入 CMake/CI，也不替代 C++ 测试、ASan 或引擎验证。
