# 世代句柄与回合 epoch（Handles TLA+）

对应规格：[`../SPEC.md`](../SPEC.md)；结果摘要见 [`RESULTS.md`](RESULTS.md)。本目录只包含有限状态模型、配置与文档，不接入 CMake/CI，也不修改 C++ 代码。

## 文件与模型

- `Handles.tla`：PlusCal 源码、已生成的 TLA+ 翻译块、Apalache `@type` 注释与不变量/可达性谓词。可直接由 TLC/Apalache 读取。
- `*.cfg`：正确配置（`correct_full.cfg`、`apalache_correct.cfg`）、缩小 Apalache 实例、缺陷注入配置及可达性/诊断配置。所有常量域与缺陷开关都显式写在配置中。
- 本模型是有限实例的交叉检查，参数域有界（具体界见各 `.cfg` 与 `RESULTS.md`）；达到上界时动作以显式 skip 编码截断。

主要性质与边界：

- PlusCal 单主线程循环，动作 `Bind/Detach/NewEpoch/TryUse` 均覆盖任意有限参数；无效调用是显式 skip。
- `Safety` 包含 H1–H9 的可观察状态后果、参考表/曾有效/已失效幽灵检查；有限域 `Slots/Ops/MaxGen/MaxEpoch`，`Gens=1..MaxGen`。
- 缺陷开关 `DefectNoGenCheck`/`DefectNoEpochCheck`/`DefectStaleDetach` 各自只削弱一个守卫。

缺陷配置：

- `DefectNoGenCheck`（TryUse 跳过 gen 检查）
- `DefectNoEpochCheck`（TryUse 跳过 epoch 检查）
- `DefectStaleDetach`（Detach 跳过代次归属检查）

## 本地运行

需要外部工具 `pcal`（仅修改 PlusCal 源码后重译需要）、TLC 2.19 与 Apalache 0.63.0。模型文件已包含翻译块和 `@type` 注释；如果重新运行 `pcal`，它可能重写翻译块并移除 `@type`，应在重译后恢复 `@type` 注释。示例：

```bash
cd formal/handles/tla
tlc -workers auto -config correct_full.cfg Handles.tla
apalache-mc check --config=apalache_correct.cfg --length=6 \
  --inv=ApalacheSafety --no-deadlock --discard-disabled=false Handles.tla
```

完整实例只由 TLC 穷尽；Apalache 只检查 `RESULTS.md` 所述缩小实例，不能把有界结论外推为任意状态或任意输入。有限模型也不包含机器整数回绕、C++ 实现、线程/内存模型、引擎或活性公平性。
