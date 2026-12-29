# 热重载会话协议（HotReload TLA+） — 结果摘要

本页汇总有限 TLA+ 模型（TLC 2.19 / Apalache 0.63.0）的公开结果；不保留运行日志、工具环境或临时目录。

- 完整 2×2×2 实例：TLC 2.19 穷尽 `AllowOverlap=TRUE`（126,025 distinct / 8,569,701 generated）与 `FALSE`（42,025 / 2,857,701）均 exit 0，无错误。
- 缩小 1×1×1 实例：TLC 145（overlap true）/85（overlap false）个可达状态；Apalache 0.63.0 在 `--length=9` 下 `NoError`（覆盖该缩小实例的全部可达状态）。
- 三个主缺陷配置在 TLC（完整实例）与 Apalache（缩小实例）均触发原生不变量违反（exit 12）；另有旧代 Apply 的诊断不变量反例。

## 缺陷反例

- `DefectStaleApply`（旧代 Apply 跳过活动会话检查）
- `DefectUnregisterGuard`（Unregister 跳过资源归属检查）
- `DefectStaleDetach`（旧代 Detach 跳过归属检查）

以上缺陷配置只开启对应开关，正确配置均不触发不变量违反；反例说明缺陷路径可达，不能替代 Lean 的任意有限执行证明。

## 范围与限制

- TLC 检查所列完整有限实例的全部可达状态；Apalache 为有界符号检查，仅检查缩小实例和给定步数上界，覆盖该缩小实例全部可达状态的前提见上述结果与模型有限域。
- 有限域不含 `g=0`、越界 token/上界回绕；达界动作以显式 skip 截断，不证明任意 `Nat` 或机器整数实现。
- 模型不包含 C++ 代码、线程/内存序、ABI、引擎/驱动行为、业务语义或活性/公平性，不是 C++ refinement。
- 本目录的 `.cfg` 保留了正确、缺陷、缩小与诊断场景；复跑需要自行安装对应 TLA+/Apalache 工具。

## 本地复跑

见 [`README.md`](README.md) 的“本地运行”；结果应与 `RESULTS.md` 的正确/缺陷配置结论一致。
