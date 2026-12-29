# 回调票号/载荷/执行接口（Callbacks TLA+）

对应规格：[`../SPEC.md`](../SPEC.md)；结果摘要见 [`RESULTS.md`](RESULTS.md)。本目录只包含有限状态模型、配置与文档，不接入 CMake/CI，也不修改 C++ 代码。

## 文件与模型

- `Callbacks.tla`：PlusCal 源码、已生成的 TLA+ 翻译块、Apalache `@type` 注释与不变量/可达性谓词。可直接由 TLC/Apalache 读取。
- `*.cfg`：正确配置（`correct_full.cfg`、`correct_overlap_full.cfg`、`apalache_correct.cfg`、`apalache_correct_overlap.cfg`）、缩小 Apalache 实例、缺陷注入配置及可达性/诊断配置。所有常量域与缺陷开关都显式写在配置中。
- 本模型是有限实例的交叉检查，参数域有界（具体界见各 `.cfg` 与 `RESULTS.md`）；达到上界时动作以显式 skip 编码截断。

主要性质与边界：

- PlusCal 主线程循环覆盖会话/资源/排空、句柄/epoch、票号/载荷与 12 个命令的显式结果/失败 skip；支持 `AllowOverlap` 与有限上界。
- `Safety` 检查资源/排空、句柄、票号/载荷、CompletionSound、CommitSound、上界与状态范围；另含可达性、生命周期、旧票号与 overlap 阻塞的见证配置。
- 三个主缺陷只削弱单条命令：忽略票号、覆盖 done 载荷、忽略计数器上界。

缺陷配置：

- `DefectIgnoreTicket`（Complete 忽略票号）
- `DefectCompleteOverwriteDone`（done 载荷被覆盖）
- `DefectIgnoreCounterBound`（去掉计数器上界检查）

## 本地运行

需要外部工具 `pcal`（仅修改 PlusCal 源码后重译需要）、TLC 2.19 与 Apalache 0.63.0。模型文件已包含翻译块和 `@type` 注释；如果重新运行 `pcal`，它可能重写翻译块并移除 `@type`，应在重译后恢复 `@type` 注释。示例：

```bash
cd formal/callbacks/tla
tlc -workers auto -config correct_full.cfg Callbacks.tla
apalache-mc check --config=apalache_correct.cfg --length=10 \
  --inv=ApalacheSafety --no-deadlock --discard-disabled=false Callbacks.tla
```

完整实例只由 TLC 穷尽；Apalache 只检查 `RESULTS.md` 所述缩小实例，不能把有界结论外推为任意状态或任意输入。有限模型也不包含机器整数回绕、C++ 实现、线程/内存模型、引擎或活性公平性。
