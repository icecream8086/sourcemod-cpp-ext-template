# 组合提交门禁（Composition TLA+） — 结果摘要

本页汇总有限 TLA+ 模型（TLC 2.19 / Apalache 0.63.0）的公开结果；不保留运行日志、工具环境或临时目录。

- 完整正确实例：TLC 2.19 穷尽 49,526 distinct 状态，exit 0；缩小正确实例 TLC 535 个可达状态（直径 14），Apalache 0.63.0 在 `--length=14` 下 `NoError`。
- 三个主缺陷在 TLC 完整实例与 Apalache 缩小实例上均 exit 12 并触发原生不变量违反；诊断配置另覆盖旧代、旧 epoch、失效句柄与被替代会话。
- 成功提交可达性配置给出 `Attach → Bind → Submit → Complete → TryCommit` 的具体见证，证明模型并非恒拒绝；可达性见证不是活性证明。

## 缺陷反例

- `DefectSkipSessionGate`（TryCommit 跳过会话门禁）
- `DefectSkipHandleGate`（TryCommit 跳过整个句柄门禁）
- `DefectSkipEpochGate`（TryCommit 只跳过 epoch 相等门禁）

以上缺陷配置只开启对应开关，正确配置均不触发不变量违反；反例说明缺陷路径可达，不能替代 Lean 的任意有限执行证明。

## 范围与限制

- TLC 检查所列完整有限实例的全部可达状态；Apalache 为有界符号检查，仅检查缩小实例和给定步数上界，覆盖该缩小实例全部可达状态的前提见上述结果与模型有限域。
- 有限域不含 `g=0`、越界 token/上界回绕；达界动作以显式 skip 截断，不证明任意 `Nat` 或机器整数实现。
- 模型不包含 C++ 代码、线程/内存序、ABI、引擎/驱动行为、业务语义或活性/公平性，不是 C++ refinement。
- 本目录的 `.cfg` 保留了正确、缺陷、缩小与诊断场景；复跑需要自行安装对应 TLA+/Apalache 工具。

## 本地复跑

见 [`README.md`](README.md) 的“本地运行”；结果应与 `RESULTS.md` 的正确/缺陷配置结论一致。
