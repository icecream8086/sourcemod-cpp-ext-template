# EngineIngress 与 Provider 生命周期模型（Ingress）

游戏无关的入站运行时抽象状态机：hook 点安装/卸载事务、token 世代、订阅、队列与派发、verdict 折叠和 fail-closed 安全。

- 规格：[SPEC.md](SPEC.md)
- Lean 项目：[lean/](lean/)
- 结果与公理审计：[lean/RESULTS.md](lean/RESULTS.md)

## 建模范围

- 安全性质：每个 `(event_kind, mode)` 只允许一个可用 provider；安装事务回滚与代次单调；旧/未知 token 不影响新安装；延迟投递门禁、容量不越过、陈旧事件在安全点丢弃且不调用 handler；verdict 折叠按 `Supercede > Override > Ignore`；任何错误按原行为 fail-closed。
- 任意有限执行的归纳不变量覆盖安装/隔离/重试/订阅状态；正例可达（host 安装→Post→Drain→Uninstall→重装、Intercept 双 handler、回滚成功/失败→Quarantine→重试等）。
- 5 个缺陷变体与真实可达反例：卸载忽略 token、Emit 忽略 token、回滚失败不隔离、verdict 优先级错误、Post 跳过容量检查。

## 缺陷/反例

- `D1` 卸载忽略 token：旧 token 拆除新安装。
- `D2` Emit 忽略 token：旧 token 事件仍分发。
- `D3` 回滚失败不隔离：错误的立即重装。
- `D4` verdict 优先级错误：最后一个 verdict 胜出而不短路。
- `D5` Post 跳过容量检查：队列越界。

## 边界

- 不证明 C++ refinement、ABI、typed thunk、真实 SafetyHook/引擎/hook、线程/内存模型、机器整数位宽、非法枚举值、provider 物理安装状态、事件载荷细节、重入交错或活性/公平性/死锁。
- 模型未记录“入队时 token 活跃”的历史，因此不证明每种可达状态下 Drain 的精确 processed 等式；它证明的是陈旧事件不调用 handler 等安全性后果。

> 本模型是抽象规范与机器证明，不是 C++ refinement；不接入 CMake/CI，也不替代 C++ 测试、ASan 或引擎验证。
