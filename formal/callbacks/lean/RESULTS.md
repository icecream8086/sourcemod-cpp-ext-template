# 回调票号、载荷与执行接口（Callbacks） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：273 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：无公理 0、仅 P 4、P+C 0、P+Q 24、P+C+Q 245。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- K1–K6：资源会计、句柄/计数器边界、任务/票号会计、完成事件唯一且不覆盖已知载荷、提交门禁/载荷来源、失败结果卫生，全部对任意有限执行成立。
- K7：通过真实 import `Composition` 证明投影细化（单步/任意有限轨迹的 stutter 模拟），并把旧安全不变量转移到可达状态；另有非空成功五步路径。
- 三个缺陷变体（忽略票号、完成时覆盖 done 载荷、忽略计数器上界）均有可达反例，正确模型在同一轨迹上保持不变量。

## 缺陷与反例

- `DefectIgnoreTicket`：Complete 忽略票号；
- `DefectCompleteOverwriteDone`：done 任务被同票或错误载荷覆盖；
- `DefectIgnoreCounterBound`：上界检查被去掉。

## 边界

- 只细化到旧 Composition 的提交投影，不包含 HotReload 的无句柄 Apply/TryWrite 与旧 Handles 的直接 TryUse/HandleOf；三向统一细化见 `formal/unified`。
- 不证明机器整数回绕、C++、线程/内存、引擎回调、业务语义或活性；公共命令结果/错误文本和真实调度器不在证明内。

## 本地复核

```bash
cd formal/callbacks/lean
lake build
lake env lean Callbacks/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
