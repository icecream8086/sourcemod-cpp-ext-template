# 组合提交门禁（Composition） — 结果摘要

本页汇总当前 Lean 模型（Lean 4.37.0-rc1 + CSLib）的公开结果，不包含临时运行日志或本机环境记录。

- **规模**：322 条 theorem/lemma（`Axioms.lean` 全量打印）。
- **公理审计**：无公理 77、仅 P 148、P+C 30、P+Q 1、P+C+Q 66。仅使用 `propext`、`Classical.choice`、`Quot.sound` 的子集；无 `sorryAx`、无 `Lean.ofReduceBool`、无自定义 `axiom`。
- **源码扫描**：无 `sorry`/`admit`/`native_decide`/`unsafe`/`opaque`/`partial` 等禁用构造（按工程说明的扫描口径）。

## 主要结论

- C1–C8 对任意有限执行成立：只有当前活动会话代且有效句柄（live、gen 相等、epoch 相等且 gen>0）的提交才能写入领域状态；旧会话、旧世代、旧 epoch 或失效句柄的提交保持整个状态不变。
- `Complete`、`ReclaimDone` 等旁路动作不能写领域状态；资源/排空投影外的状态字段保持框架性质；成功 `Attach → Bind → Submit → Complete → TryCommit` 路径可达且非空。
- 三个缺陷只削弱 `TryCommit` 的一处门禁，均给出可达反例；完整 TLA+ 配置与 Lean 结论相互对照。

## 缺陷与反例

- `DefectSkipSessionGate`：忽略活动会话代门禁。
- `DefectSkipHandleGate`：忽略整个有效句柄门禁。
- `DefectSkipEpochGate`：只忽略 epoch 相等门禁。

## 边界

- 模型是会话、句柄与提交协议的提交相关投影，不重证热重载资源/排空/overlap 的全部细节，也不重证句柄模型的所有历史/幽灵细节。
- 不证明机器整数/回绕、C++、线程/内存、引擎或活性；同步直接写入不在本模型，真实实现若提供该路径应复用同一双门禁。

## 本地复核

```bash
cd formal/composition/lean
lake build
lake env lean Composition/Axioms.lean
```

依赖路径以本机 CSLib/Mathlib 布局为准；调整 `lakefile.toml` 后可运行 `lake update`。模型证明是抽象安全性/细化论证，不是对 C++ 实现或运行时的端到端验证。
