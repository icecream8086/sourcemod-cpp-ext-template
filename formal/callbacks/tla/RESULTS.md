# 回调票号/载荷/执行接口（Callbacks TLA+） — 结果摘要

本页汇总有限 TLA+ 模型（TLC 2.19 / Apalache 0.63.0）的公开结果；不保留运行日志、工具环境或临时目录。

- 完整实例 F：TLC 2.19 穷尽 20 个最终配置；`AllowOverlap=FALSE` 为 6,558 distinct 状态，`TRUE` 为 10,718 distinct，正确配置均 exit 0。
- 缩小正确实例 `C0_task`（91 可达状态）与 `C1_overlap`（50 可达状态）均被 Apalache 0.63.0 在 `--length=10` 下检查为 `NoError`；其直径由 TLC 完整图确认。
- 三个主缺陷配置在 TLC/Apalache 上均为 exit 12 并触发原生不变量违反；另有旧票号、可达性/阻断与生命周期见证配置，按期验证了对应行为。

## 缺陷反例

- `DefectIgnoreTicket`（Complete 忽略票号）
- `DefectCompleteOverwriteDone`（done 载荷被覆盖）
- `DefectIgnoreCounterBound`（去掉计数器上界检查）

以上缺陷配置只开启对应开关，正确配置均不触发不变量违反；反例说明缺陷路径可达，不能替代 Lean 的任意有限执行证明。

## 范围与限制

- TLC 检查所列完整有限实例的全部可达状态；Apalache 为有界符号检查，仅检查缩小实例和给定步数上界，覆盖该缩小实例全部可达状态的前提见上述结果与模型有限域。
- 有限域不含 `g=0`、越界 token/上界回绕；达界动作以显式 skip 截断，不证明任意 `Nat` 或机器整数实现。
- 模型不包含 C++ 代码、线程/内存序、ABI、引擎/驱动行为、业务语义或活性/公平性，不是 C++ refinement。
- 本目录的 `.cfg` 保留了正确、缺陷、缩小与诊断场景；复跑需要自行安装对应 TLA+/Apalache 工具。

## 本地复跑

见 [`README.md`](README.md) 的“本地运行”；结果应与 `RESULTS.md` 的正确/缺陷配置结论一致。
