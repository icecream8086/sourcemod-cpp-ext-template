# 世代句柄与回合 epoch（Handles TLA+） — 结果摘要

本页汇总有限 TLA+ 模型（TLC 2.19 / Apalache 0.63.0）的公开结果；不保留运行日志、工具环境或临时目录。

- 完整实例 `Slots={s1,s2}, Ops={1,2}, MaxGen=2, MaxEpoch=2`：TLC 2.19 穷尽 34,772 distinct 状态，exit 0，无错误。
- 缩小实例 `Slots={s1}, Ops={1}, MaxGen=2, MaxEpoch=1`：TLC 44 个可达状态（直径 6）；Apalache 0.63.0 在 `--length=6` 下 `NoError`。完整实例只有 TLC 穷尽结论。
- 三个缺陷配置在 TLC 完整实例与 Apalache 缩小实例上均 exit 12 并触发原生不变量违反；定向诊断配置另展示旧代/旧 epoch 写入。

## 缺陷反例

- `DefectNoGenCheck`（TryUse 跳过 gen 检查）
- `DefectNoEpochCheck`（TryUse 跳过 epoch 检查）
- `DefectStaleDetach`（Detach 跳过代次归属检查）

以上缺陷配置只开启对应开关，正确配置均不触发不变量违反；反例说明缺陷路径可达，不能替代 Lean 的任意有限执行证明。

## 范围与限制

- TLC 检查所列完整有限实例的全部可达状态；Apalache 为有界符号检查，仅检查缩小实例和给定步数上界，覆盖该缩小实例全部可达状态的前提见上述结果与模型有限域。
- 有限域不含 `g=0`、越界 token/上界回绕；达界动作以显式 skip 截断，不证明任意 `Nat` 或机器整数实现。
- 模型不包含 C++ 代码、线程/内存序、ABI、引擎/驱动行为、业务语义或活性/公平性，不是 C++ refinement。
- 本目录的 `.cfg` 保留了正确、缺陷、缩小与诊断场景；复跑需要自行安装对应 TLA+/Apalache 工具。

## 本地复跑

见 [`README.md`](README.md) 的“本地运行”；结果应与 `RESULTS.md` 的正确/缺陷配置结论一致。
