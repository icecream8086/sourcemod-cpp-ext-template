# TaskExecutor / 取消 / TaskScope（Tasks）

独立于协议内核的抽象任务池状态机：有界队列、任务五态、取消、根取消、TaskScope 成员与 nextId。

- 规格：[SPEC.md](SPEC.md)
- Lean 项目：[lean/](lean/)
- 结果与公理审计：[lean/RESULTS.md](lean/RESULTS.md)

## 建模范围

- T1–T7：队列有界且无重复、任务状态单向迁移、终态不被改写、取消令牌影响 worker 观察、取消/join/停止的幂等与帧性质、scope 成员与 nextId 正确性。
- 非空正例覆盖正常入队/执行/完成、取消、TaskScope 清理；4 个缺陷变体分别违反 T4/T7/T2–T3/T6 并给出可达反例。

## 缺陷/反例

- 队列/任务状态、取消、作用域与 nextId 相关的 4 个缺陷变体均有可达反例（详见 `Tasks/Defects.lean`）。

## 边界

- 不是 C++ refinement；不建模线程/原子内存序、真实 Join 阻塞、callable 捕获/异常内容、shared_ptr 引用计数、空句柄/moved-from、C++ 析构/UB、TaskScope 的 RAII 生命周期、调度器或物理时间。
- 无活性/公平性结论，无 TLA+/TLC 模型；不能替代 C++ 测试与审查。

> 本模型是抽象规范与机器证明，不是 C++ refinement；不接入 CMake/CI，也不替代 C++ 测试、ASan 或引擎验证。
