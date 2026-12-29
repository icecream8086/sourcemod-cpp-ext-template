# 插件热重载会话核心（HotReload） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：184 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：无公理 0、仅 P 1、P+C 0、P+Q 87、P+C+Q 96。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- I1–I9 对任意有限执行成立：旧代/陈旧 token 的 Apply/TryWrite 无效果；资源 owner 只属于当前代；关闭 overlap 时 Attach 需无 draining；完成/回收与实际写者帧保持正确；阶段与代次单调；detached 会话不再变为活动。
- `AllowOverlap` 两种策略均建模；成功与失败动作的规范、幂等性和 `FinishDrain` 外部前提分别说明。
- 两个缺陷变体（Apply 跳过活动检查、Unregister 跳过归属检查）均有非空反例，证明错误分支确实可达。

## 缺陷与反例

- `DefectStaleApply`：旧代/旧 token 的 Apply 可写入领域状态。
- `DefectUnregisterGuard`：旧代或错误 token 的 Unregister 可清掉新代资源。

## 边界

- 模型只覆盖插件会话/资源/任务提交协议，不包含引擎、线程/内存模型、ABI、机器整数回绕或物理活性。
- `FinishDrain` 的外部完成前提、部分错误分支与活性不在模型证明内；TLA+ 只为有限实例交叉检查，不能替代 Lean 模型。

## 本地复核

```bash
cd formal/lean
lake build
lake env lean HotReload/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
