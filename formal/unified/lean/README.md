# 统一抽象模型与三向细化（Unified） — Lean 项目

本目录是 [`../SPEC.md`](../SPEC.md) 对应的 Lean 4 + CSLib 工程（入口 `Unified.lean`）。
主要模块：`Unified/Core.lean`、`Invariant.lean`、`ActionLemmas.lean`、`Preservation.lean`、`Safety.lean`、`Refinement.lean`、`Invalidation.lean`、`Defects.lean`、`Nonvacuity.lean`、`Axioms.lean`。

- 定理/引理：**270** 条；结果摘要与边界见 [RESULTS.md](RESULTS.md)。
- 定理依赖只使用 Lean 标准公理（`propext`/`Classical.choice`/`Quot.sound`）的子集，无 `sorry`、无自定义 `axiom`、无 `nativeDecide`。公理清单在各 `*/Axioms.lean` 中。
- 这是抽象状态机模型，不保证 C++ 实现、机器整数、线程、内存、ABI、调度器或引擎行为；不接入 CMake/CI。

## 构建

需要 Lean 4.37.0-rc1、Lake、CSLib 与 Mathlib。`lakefile.toml` 中的 `cslib` path 依赖（以及本工程依赖的其他模型）需指向本机 checkout；可在调整后运行 `lake update` 重新生成 `lake-manifest.json`。在**本目录**执行：

```bash
lake build
lake env lean Unified/Axioms.lean
```

`Axioms.lean` 只打印公理依赖，不声明新定理或公理；完整输出应只包含标准公理子集。
