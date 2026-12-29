# 热重载会话协议（HotReload TLA+）

对应规格：[`../hot-reload/SPEC.md`](../hot-reload/SPEC.md)；结果摘要见 [`RESULTS.md`](RESULTS.md)。本目录只包含有限状态模型、配置与文档，不接入 CMake/CI，也不修改 C++ 代码。

## 文件与模型

- `HotReload.tla`：PlusCal 源码、已生成的 TLA+ 翻译块、Apalache `@type` 注释与不变量/可达性谓词。可直接由 TLC/Apalache 读取。
- `*.cfg`：正确配置（`correct_overlap_false.cfg`、`correct_overlap_true.cfg`）、缩小 Apalache 实例、缺陷注入配置及可达性/诊断配置。所有常量域与缺陷开关都显式写在配置中。
- 本模型是有限实例的交叉检查，参数域有界（具体界见各 `.cfg` 与 `RESULTS.md`）；达到上界时动作以显式 skip 编码截断。

主要性质与边界：

- 单一主线程 PlusCal 进程用 `either` 覆盖所有动作/参数（含无效调用的显式 `else skip`）；无公平性假设。
- 有限域 `Plugins/Slots/Jobs/Ops`、`MaxGen`、两套 `AllowOverlap` 策略；每个缺陷注入只破坏一处守卫，并由配置开关独立启用。
- `Safety` 合取 SPEC 的 I1–I9 可观察安全性；正确配置在完整与缩小有限实例上均通过 TLC，缺陷配置得到原生不变量反例。

缺陷配置：

- `DefectStaleApply`（旧代 Apply 跳过活动会话检查）
- `DefectUnregisterGuard`（Unregister 跳过资源归属检查）
- `DefectStaleDetach`（旧代 Detach 跳过归属检查）

## 本地运行

需要外部工具 `pcal`（仅修改 PlusCal 源码后重译需要）、TLC 2.19 与 Apalache 0.63.0。模型文件已包含翻译块和 `@type` 注释；如果重新运行 `pcal`，它可能重写翻译块并移除 `@type`，应在重译后恢复 `@type` 注释。示例：

```bash
cd formal/tla
tlc -workers auto -config correct_overlap_false.cfg HotReload.tla
apalache-mc check --config=apalache_overlap_false.cfg --length=9 \
  --inv=ApalacheSafety --no-deadlock --discard-disabled=false HotReload.tla
```

完整实例只由 TLC 穷尽；Apalache 只检查 `RESULTS.md` 所述缩小实例，不能把有界结论外推为任意状态或任意输入。有限模型也不包含机器整数回绕、C++ 实现、线程/内存模型、引擎或活性公平性。
