# EngineIngress：入站事件绑定层

`EngineIngress` 是引擎/宿主回调进入 C++ 扩展的稳定端口。它把“安装/卸载一个
hook 点、订阅 handler、在安全点派发事件”从 SourceMod SDK 与 inline hook 细节中
隔离出来，并保持 SDK-free 的内核边界。

- 公共端口：`include/template_ext/engine_ingress.h`
- 实现：`src/runtime/ingress/`（`IngressRuntime`、私有 provider seam、热派发表）
- 适配器：`src/binding/ingress/`（Host callback 与 SafetyHook provider）
- 参考绑定：`src/binding/l4d2/`（可选 L4D2 `TakeDamage` hook 点）
- 测试：`tests/ingress/`、`tests/ingress_host/`、`tests/ingress_hook/`、
  `tests/ingress_vertical/`、`tests/l4d2_reference/`

本层不提供通用插件系统、反射注册表或 Pawn 热路径。`IngressEvent` 是同步控制流
事件，刻意不属于 `EventSink` 的异步诊断 `Event`。

## 1. 分层与边界

| 层 | 位置 | 职责 |
|---|---|---|
| 公共端口 | `include/template_ext/engine_ingress.h` | `EngineIngress`、`IngressEvent`、能力/状态值、RAII 租约 |
| 控制面 runtime | `src/runtime/ingress/` | provider 注册与能力校验、事务式安装/卸载、订阅条目、队列与安全点派发、热查找表 |
| provider seam | `src/runtime/ingress/provider.h` | 仅供绑定/实现使用的 `IIngressProvider`、`IIngressEventSink` 与 runtime 工厂 |
| provider 适配器 | `src/binding/ingress/` | `HostCallbackProvider`（零 hook）与 `SafetyHookProvider`（typed inline Intercept） |
| 引擎接线 | `src/extension/composition_root.cpp` | 在启用 `TEMPLATE_EXT_ENGINE_BINDING` 时装配 host provider 与安全点驱动 |

依赖方向（箭头由依赖方指向被依赖方）：

```mermaid
flowchart TD
    runtime["src/runtime/ingress/"] --> contract["include/template_ext/engine_ingress.h"]
    binding["src/binding/ingress/"] --> runtime
    binding --> sdk["SourceMod / SafetyHook / Zydis"]
    composition["src/extension/composition_root.cpp（只做装配）"] --> runtime
```

- 公共头与 `template_ingress` 不 include SourceMod、HL2SDK、SafetyHook、Zydis
  头，也不引用引擎全局。
- 只有 `src/binding/` 可以接触 SDK/engine/hook 头或符号；`tests/binding_fixture/`
  是显式的测试例外。
- `EngineIngress` 不拥有 handler 的生命周期；调用方保证 handler 比订阅租约活得久。

## 2. 公共 API 与值类型

`EngineIngress` 是稳定端口，提供：

- 能力与状态：`Status()`、`Capabilities()`、`Supports(capability)`；
- 安装/订阅：`Install(request)`、`Uninstall(token)`、`Subscribe(token, capability, handler)`、
  `Subscribe(token, capability, IngressHandlerRef)`、`Unsubscribe(token, handler)`；
- 只读查询：`ActiveToken(point)`、`IsActive(token)`、`HookStateOf(point)`、
  `FaultedToken(point)`、`SubscriberCount(point)`、`QueueCapacity()`、`QueueDepth()`；
- 派发：`EmitEvent(event)`、`PostEvent(event)`、`DrainSafePoint(max_events)`。

关键值类型：

| 类型 | 含义 |
|---|---|
| `EventKind` | 非零强类型事件 ID；`event_kinds` 保留 `ClientConnected=1`、`ClientPutInServer=2`、`ClientDisconnected=3`、`ServerActivated=4`、`GameFrame=5`、`SoundEmit=6`、`Damage=7`，provider 可用其他非零 ID |
| `IngressMode` | `Observe` 或 `Intercept` |
| `IngressCapability` | 恰为 `(event_kind, mode, synchronous)`；`Intercept` 必须 `synchronous=true` |
| `HookToken` | `{point, session, install}`，三段均为非零强类型；安装代次全局单调、不回绕 |
| `IngressEvent` | 可平凡拷贝、自包含的信封：`token`、`kind`、`mode`、`source`、`arg_count`、`args[4]`、`sequence`、`data_size`、`data[64]`；不保存指针 |
| `IngressHandler` | 调用方拥有的 `IngressVerdict OnEvent(const IngressEvent&)`；同步回调，不得向引擎传播异常 |
| `IngressHandlerRef` | 非虚热路径形式：`{void* context, callback(context, event)}`；两者均由调用方拥有 |
| `IngressVerdict` / `IngressDecision` | `{decision, result}`；决策为 `Ignore`、`Override` 或 `Supercede` |
| `IngressStatus` | fail-closed 默认 `verified=false`、`available=false`；`detail` 说明原因 |
| `IngressRuntimeConfig` | `queue_capacity`（默认 64，0 表示关闭延迟投递）、`max_install_generation`（0 使安装失败；耗尽不回绕） |
| `IngressInstallRequest` | `{hook_point, session, capabilities span, handler?}`；`capabilities` 仅在 `Install` 期间借用 |
| `IngressDispatchReport` | 一次 `DrainSafePoint` 的 `processed`/`dispatched`/`dropped_stale`/`dropped_invalid`/`handler_failures` |

`IngressRuntime` 是 SDK-free 具体实现，不能直接构造；由私有工厂
`ingress_detail::MakeIngressRuntime` 绑定 provider 后创建。消费者只依赖
`EngineIngress&` 或 `std::unique_ptr<EngineIngress>`。

## 3. 安装、订阅与派发语义

### 3.1 RAII 租约

`Install` 返回 `Result<IngressInstallLease>`；`Subscribe` 返回
`Result<IngressSubscription>`；`EngineBinding::WatchEvents` 返回
`Result<EngineEventLease>`。三者都是 move-only、默认可空的生命周期句柄：

- `Active()`/`operator bool` 只读本地 armed 状态；`Token()` 返回
  `std::optional<HookToken>`（空/已释放/已解绑后为 `nullopt`）。
- `IngressInstallLease` armed 时析构或 `Unbind()` 会同步 `Uninstall(token)`；
  `Release()` 放弃自动卸载并返回可选 token。
- `IngressSubscription` 按内部 `entry_id` 精确解绑，不影响同一 handler 的兄弟
  订阅；`Unsubscribe(token, handler)` 保留聚合语义，移除该 handler 的全部条目；
  `Release()` 仅放弃 RAII 所有权，条目保留。
- 租约可以在 runtime 销毁后析构：此时只本地 disarm，不访问已销毁对象。
  handler dispatch 期间不得析构租约；显式 `Unbind()` 在此场景返回 `Conflict`
  并保持 armed。
- `Install`/`Subscribe`/`WatchEvents` 均标 `[[nodiscard]]`；丢弃返回值会立即
  撤销注册（并触发编译警告）。

raw `Uninstall`/`Unsubscribe`/`UnwatchEvents` 仍保留给显式清理与 `Quarantined`
重试；业务代码不应绕过租约。`EngineEventLease` 的回调重入约束见
`include/template_ext/engine_binding.h`：回调执行期间不得解绑/析构 watch。

### 3.2 安装与卸载的事务性

- 每个 `(event_kind, mode)` 只能由一个可用 provider 服务；重复声明按
  `Conflict` 拒绝，不会重复投递。
- `Install` 在任何 provider 调用前校验请求；一次失败的 provider 安装消费一个
  安装代次，但不发布 token、不留下订阅，并反向卸载已经尝试的 provider。
- 旧/未知/重复 token 的 `Uninstall` 返回 `NotFound` 或幂等结果，绝不影响更新
  的安装；延迟队列中属于旧 token 的事件在派发时丢弃并计入 `dropped_stale`。
- provider 卸载失败会让 hook 点进入 `Quarantined`：旧 token 不再活跃、不接收
  新安装，可用 `FaultedToken(point)` 取得可重试的 token 并再次 `Uninstall`；
  重试成功前 fail-closed。
- runtime 析构不抛异常，先尽力卸载活动安装、撤销订阅，再销毁 provider。

### 3.3 投递与折叠规则

- **`EmitEvent`（同步 inline）**：只允许 `synchronous=true` 的已安装能力。
  `Observe` 返回 `Ignore`；`Intercept` 按订阅顺序折叠：首个 `Supercede` 立即
  生效并停止调用后续 handler；否则最后一个 `Override` 生效；没有覆盖时为
  `Ignore/0`。参数/opcode 非法或 handler 抛出时返回错误，且不产生部分状态变更；
  对 `Intercept` 的调用方而言错误应按 `Ignore` 失败关闭。
- **`PostEvent`（延迟 Observe）**：只接受 `Observe` 事件，写入有界 FIFO；
  队满返回 `Conflict` 且不驱逐既有事件；`Intercept` 被拒绝。
- **`DrainSafePoint`（主线程安全点）**：按 FIFO 最多处理 `max_events` 条，
  逐条重新校验 token 与能力；陈旧/非法事件被丢弃并计数，不调用 handler。
  handler 异常只有 `Conflict` 会作为整体错误返回，其余异常计入
  `handler_failures` 并继续排空。
- **重入**：handler 可做只读查询，但同一 runtime 上的 `Install`/`Uninstall`/
  `Subscribe`/`Unsubscribe`/`EmitEvent`/`PostEvent`/`DrainSafePoint` 重入调用
  返回 `Conflict` 且不改状态。所有入口都在拥有主线程串行调用；provider 不使用
  锁或原子量。

## 4. Providers

Provider 是 Source 引擎/HL2SDK 级别的通用入站能力（按 Source 引擎代际、函数
ABI 与 gamedata/BuildID 区分），不绑定某个游戏；L4D2 只出现在 §4.3 的可选参考
适配里，作为当前已核对的一种复现路径。

### 4.1 `HostCallbackProvider`（零 hook，默认）

`src/binding/ingress/host_callback_provider.h` 提供 SDK-free 的 provider 核心，
`sourcemod_host_callback.cpp` 是唯一的 SourceMod 适配翻译单元。它只声明以下
能力：

| 事件 | 模式 | 同步 | 交付 |
|---|---|---|---|
| `ClientConnected` | `Observe` | 否 | `IClientListener` → `PostEvent` |
| `ClientPutInServer` | `Observe` | 否 | `IClientListener` → `PostEvent` |
| `ClientDisconnected` | `Observe` | 否 | `IClientListener` → `PostEvent` |
| `ServerActivated` | `Observe` | 否 | `IClientListener` → `PostEvent` |
| `GameFrame` | `Observe` | 是 | `AddGameFrameHook` → `EmitEvent` |

- 每次成功安装都会注册 game-frame hook，用作延迟事件的安全点；客户端事件还要求
  client listener。安装只接受上表内且模式/同步标志完全匹配的能力；`Intercept`、
  `SoundEmit`、`Damage` 均被拒绝（`Permission`）。
- 事件不携带引擎指针：客户端事件 `args[0]` 为客户端索引（或
  `ServerActivated` 的 `max_clients`），`GameFrame` 为 `simulating ? 1 : 0`；
  其余字节为零，`sequence` 为 provider 内单调计数。
- `IHostCallbackPort` 是可注入 seam；真实适配器要求相关 SourceMod 接口可用，
  否则 `Status()`/`Capabilities()` 保持 fail-closed。provider 在安装成功后才
  发布活动记录；注册失败会回滚，部分注册异常由 defensive `Uninstall(token)`
  重试清理。
- 使用 `MakeSourceModHostCallbackPort()` 需要以 `TEMPLATE_EXT_ENGINE_BINDING`
  编译 `template_binding`（或自定义 binding 编译 `sourcemod_host_callback.cpp`）；
  SDK-free 测试使用 fake port。

### 4.2 `SafetyHookProvider`（按需，typed inline Intercept）

`src/binding/ingress/safetyhook_provider.h` 只支持三个显式声明的普通函数指针
签名：

- `std::uint64_t(std::uint64_t, std::uint64_t)`（`TypedInlineU64U64Signature`）
- `std::uint32_t(std::uint32_t, std::uint32_t)`（`TypedInlineU32U32Signature`）
- `void(const void*, const void*)`（`TypedInlineVoidPtrPtrSignature`）

不支持任意签名的运行期 JIT、varargs 或 mid-function hook。一个 provider 只为
`Create()` 时绑定的 `(event_kind, Intercept, synchronous=true)` 声明能力；目标
函数指针类型在编译期检查。

- 进程内固定 `kSafetyHookProviderMaxSlots = 8` 个 detour 槽；每个 provider 在
  `Create()` 时占用一个槽并绑定目标地址与 hook 点，析构时释放。相同目标或 hook
  点不能同时被两个 live provider 占用（`Conflict`），避免叠加 hook。
- `Ignore`/`Override`/`Supercede` 的返回语义对 U64/U32 分别为完整 64 位与低
  32 位；`Override` 会先调用原函数再替换其返回值，`Supercede` 跳过原函数。
  `void` 指针签名没有返回值：`Override` 仍调用原函数并忽略结果，`Supercede`
  跳过原函数；原指针参数只转发给原函数，绝不写入 `IngressEvent`。
- `Install`/`Uninstall` 及析构恢复原函数；卸载后的目标调用直达原实现。目标
  函数在 patch/restore 期间不得被其他线程执行；provider 自身无锁/无原子量。
- 支持平台仅为 Linux x86_64 与 Linux i386（带对应静态 SafetyHook/Zydis 归档）；
  其他平台 `IsSafetyHookPlatformSupported()` 为 false，`Create()` 返回
  `Permission`。`Install` 时再次校验目标地址位于可读可执行映射。
- sink 返回错误、异常或未知 decision 时按 `Ignore` 失败关闭：调用原函数并返回
  其结果，异常不得穿入引擎代码。

### 4.3 L4D2 参考绑定（`template_l4d2_reference`，可选）

`src/binding/l4d2/l4d2_reference.h` 提供参考路径：
`CBaseEntity::TakeDamage(const CTakeDamageInfo&)`（`server_srv.so` 中的非虚函数；
hook point `7001`、`Damage` 的同步 `Intercept`）。它只用于 Linux i386，其他平台
在准备阶段返回 `Permission`。

准备流程（`PrepareL4D2TakeDamageHook` / `PrepareL4D2TakeDamageHookFromFile`）按
以下顺序失败关闭：

1. 平台门禁（仅 Linux i386）；
2. 对调用方传入的 `BuildId` 做精确 40 位十六进制规范化并拒绝占位/非法值；
3. 校验 gamedata：游戏 `left4dead2`、精确签名名 `CBaseEntity::TakeDamage`、
   library `server`、`linux` 符号 `@_ZN11CBaseEntity10TakeDamageERK15CTakeDamageInfo`；
4. 定位当前加载的 `server_srv.so` 与 GNU BuildID；
5. BuildID 与调用方提供的期望值逐字节一致；
6. 从磁盘 ELF `.symtab` 解析符号并做 load bias 计算；符号缺失或 stripped
   二进制不会回退到字节签名或 `dlsym`；
7. 校验目标地址位于可读可执行映射；
8. 创建 typed provider，占用一个 detour 槽；此时尚未 patch 函数字节，
   真正安装由 `IngressRuntime::Install` 完成。

该绑定**不嵌入任何 BuildID、目标地址或服务器信息**；期望 BuildID 必须由调用方
提供。`OnTakeDamage` vtable hook 与 `CTakeDamageInfo` 字段投影未实现；返回
void 的 `TakeDamage` 参考路径只转发原始指针参数，事件本身不携带指针。
`template_l4d2_reference` 是独立静态库，不链接进 `template_ext`/`template_runtime`，
也不默认接入任何生产路径。

### 4.4 SDKHooks / SourceHook vtable hook（不在覆盖范围）

`SafetyHookProvider` 与 `template_l4d2_reference` 都不是通用 vtable hook 框架，
也不替代 SDKHooks：

- `SafetyHookProvider` 只支持 §4.2 列出的三种普通函数签名（U64/U32/void 指针对），
  在目标函数入口安装 typed inline Intercept。它不识别 vtable、不按虚表索引 patch
  实体实例、不接入 SourceHook 链，也不解引用 `this` 或参数指向的引擎对象。
- `template_l4d2_reference` 当前只 hook L4D2 的**非虚**
  `CBaseEntity::TakeDamage(const CTakeDamageInfo&)`；不 hook 虚函数
  `OnTakeDamage`/`OnTakeDamage_Alive`，不做 `CTakeDamageInfo` 字段投影或 payload
  回写，`IngressEvent` 不携带引擎指针。能力本身按 Source 引擎/HL2SDK 代际设计，
  L4D2 仅是现有可选参考适配/复现场景，不是产品边界。
- 现有 provider 都没有“在 pre-hook 链中读取/改写伤害参数，再让后续 hook 与引擎
  原函数继续执行”的 payload 语义；需要这类语义时必须走引擎/SDKHooks 自己的
  SourceHook 链（见下文），不能假装 `SafetyHookProvider` 已覆盖。

**易错点：`SDKHooks_TakeDamage` 默认不经过 hook 链。** 按 SourceMod master 的
`extensions/sdkhooks/natives.cpp` 与 master/1.12-dev 的
`plugins/include/sdkhooks.inc`（2026-12 核对）：

```cpp
// plugins/include/sdkhooks.inc
native void SDKHooks_TakeDamage(int entity, int inflictor, int attacker,
        float damage, int damageType=DMG_GENERIC, int weapon=-1,
        const float damageForce[3]=NULL_VECTOR,
        const float damagePosition[3]=NULL_VECTOR,
        bool bypassHooks = true);
```

实现里 `if (params[0] < 9 || params[9] != 0)` 走
`SH_MCALL(pVictim, OnTakeDamage)(info)`，否则才用 `ICallWrapper::CreateVCall`
做 vtable 调用。`SH_MCALL` 按 SourceHook 文档是**绕过该函数上所有 SourceHook
hook、只调用原函数**；因此默认 `bypassHooks=true`（或不传）时，既不会触发
SDKHooks 的 `OnTakeDamage` 回调，也不会触发下游挂在同一 SourceHook 链上的
vtable pre-hook。要让这次伤害经过链，调用方必须显式传 `bypassHooks=false`
（在链内用 `SH_MCALL` 调原函数时，也要明确它会跳过整条链）。不同 SourceMod
版本/游戏实现的参数个数与 `bypassHooks` 分支可能不同（旧版本可能没有该参数），
以所用版本源码/头文件为准。

**下游报告的可行路线（模板不提供封装，需下游自行审慎实现并按所用版本核实）：**
若 C++ 扩展需要加入与 SDKHooks 相同的 pre-hook 链，可在 `src/binding/` 内用
SourceHook 声明与 SDKHooks 相同虚表索引的 manual hook（`SH_DECL_MANUALHOOK*`），
在目标实体上 `SH_ADD_MANUALVPHOOK`。SDKHooks 自身正是按实体对 `OnTakeDamage`
添加 manual vtable hook（`extensions/sdkhooks/extension.cpp` 中
`SH_ADD_MANUALVPHOOK(OnTakeDamage, pEnt, ..., false)`），同一虚表项上的 hook
共享 SourceHook 的链，而不是 `EngineIngress` 的 handler 列表。主要风险：

- **与 SDKHooks 聚合语义一致**：按 SourceMod 1.12-dev
  `extensions/sdkhooks/extension.cpp` 的 `HandleOnTakeDamageHook`，SDKHooks 对同一
  实体/类型的 Pawn 回调列表**逐个全部执行**，用 `res >= ret` 记录最大结果
  （`Pl_Handled` > `Pl_Changed` > `Pl_Continue`），最后映射为
  `MRES_SUPERCEDE`（Handled）/`MRES_HANDLED`（Changed）/`MRES_IGNORED`；当结果
  为 `Pl_Changed` 时把修改后的 attacker/inflictor/damage/... 写回
  `CTakeDamageInfoHack`。下游 vhook 是链上的独立节点：返回 `MRES_SUPERCEDE`
  会截断链上后续节点（包括 SDKHooks 的回调列表）与引擎原函数，破坏“所有回调
  仍执行”；要保持 SDKHooks 语义应返回 `MRES_IGNORED` 让后续节点/原函数继续，
  或按需 `MRES_HANDLED`/`MRES_OVERRIDE`，并遵守 SourceHook 的顺序与 MRES 规则。
- **顺序与结果**：链序决定谁先 `SUPERCEDE`、`META_RESULT_*` 看到什么。下游 hook
  若在 SDKHooks 之后，SDKHooks 已 `SUPERCEDE` 时下游不会被调用；若在之前，能先
  看到原始 payload，但不得截断链。下游不能把自己当作 SDKHooks 回调列表的一员
  参与其“全部执行/取最大”的聚合；需要观察 SDKHooks 最终结果时要单独核对链序。
- **ABI/版本门禁**：vtable 索引、`CTakeDamageInfo` 布局以及
  `OnTakeDamage`/`OnTakeDamage_Alive` 的虚表位置属于具体 Source 引擎代际/游戏，
  来自 gamedata（如 `sdkhooks.games`）并随 build-id/二进制变化；必须按
  gamedata/BuildID 校验，不能硬编码或跨版本外推。
- **生命周期**：`SH_ADD_MANUALVPHOOK` 返回的 hook id 必须像 SDKHooks 一样在实体
  销毁/扩展卸载时用 `SH_REMOVE_HOOK_ID` 移除；回调中不得卸载 hook、分配/阻塞或
  让异常穿入引擎，也不要在回调里重入 SDKHooks 的 hook 注册/卸载。
- **SourceHook 环境**：需要 SourceMod 扩展 SDK 的 SourceHook 头与接口
  （`sourcehook.h`/`ISourceHook` 路由）及对应的 `SH_DECL_MANUALHOOK*` 声明；
  这是 SDKHooks 同级的能力，不是本模板 `SafetyHookProvider` 的扩展点。

以上路线来自下游报告与 SourceMod 源码核对（master `natives.cpp` 与
1.12-dev `extension.cpp`/`sdkhooks.inc`）；模板没有实现或验证过该路线，也不
提供 `SH_ADD_MANUALVPHOOK`/`SH_MCALL` 或 `CTakeDamageInfo` 投影的封装。下游
如确需实现，应放在自己的 `src/binding/`，自行完成 gamedata/BuildID 门禁、
回滚、生命周期与主机侧测试，并保持默认 fail-closed；不要修改
`SafetyHookProvider` 的签名假设来模拟 vtable hook。

核对来源（2026-12）：[SourceMod master `extensions/sdkhooks/natives.cpp`](https://github.com/alliedmodders/sourcemod/blob/master/extensions/sdkhooks/natives.cpp)、
[1.12-dev `extensions/sdkhooks/extension.cpp`](https://github.com/alliedmodders/sourcemod/blob/1.12-dev/extensions/sdkhooks/extension.cpp)、
[`plugins/include/sdkhooks.inc`](https://github.com/alliedmodders/sourcemod/blob/master/plugins/include/sdkhooks.inc)、
[SourceHook Development（`SH_CALL`/`SH_MCALL` 绕过 hooks）](https://wiki.alliedmods.net/SourceHook_Development)。

## 5. 接线示例

### 5.1 零 hook Host 接线（主线程）

```cpp
#include "template_ext/engine_ingress.h"
#include "binding/ingress/host_callback_provider.h"

auto provider = std::make_unique<template_ext::binding::HostCallbackProvider>(
    template_ext::binding::MakeSourceModHostCallbackPort());
auto* provider_ref = provider.get();

template_ext::ingress_detail::IngressRuntimeDependencies deps;
deps.config.queue_capacity = 64;
deps.providers.push_back(std::move(provider));
std::unique_ptr<template_ext::IngressRuntime> runtime =
    template_ext::ingress_detail::MakeIngressRuntime(std::move(deps));

provider_ref->BindSafePoint(*runtime);  // 必须在 Status()/Install() 前完成
auto status = runtime->Status();
// 之后可用 runtime->Install(request)、运行时持有返回的安装/订阅租约。
```

先构造 provider，再创建 owning runtime，最后 `BindSafePoint(*runtime)`；绑定完成
前 `Status()`/`Capabilities()` 失败关闭，`Install` 返回 `Permission`。绑定的
runtime 必须比 provider 活得久，绑定/解绑只能在主线程且不能在回调或 frame tick
中调用。每个 frame tick 先排空延迟队列，再按安装情况发出 inline `GameFrame`。

### 5.2 SafetyHook typed inline 接线

```cpp
#include "binding/ingress/safetyhook_provider.h"

using namespace template_ext;
using namespace template_ext::binding::ingress;
using Provider = SafetyHookProvider<TypedInlineU64U64Signature>;

SafetyHookProviderConfig<TypedInlineU64U64Signature> config;
config.hook_point = HookPointId::Valid(9001);
config.event_kind = EventKind::Valid(300);  // provider 专用非零 ID
config.target = &SomeEngineFunction;
config.source = 42;

auto created = Provider::Create(config);    // Result<unique_ptr<Provider>>
if (!created) { /* ErrorKind + 固定错误消息 */ }

ingress_detail::IngressRuntimeDependencies deps;
deps.providers.push_back(std::move(*created));
auto runtime = ingress_detail::MakeIngressRuntime(std::move(deps));

auto lease = runtime->Install(request);     // 请求能力必须恰为
                                            // {event_kind, Intercept, true}
// 持有 lease 期间目标调用会同步派发；销毁/Unbind() 时恢复原函数。
```

### 5.3 L4D2 参考绑定（仅 Linux i386）

```cpp
auto gamedata_path = GamedataPath::From(".../template.ext.l4d2.txt");
auto gamedata = LoadL4D2GamedataFile(*gamedata_path);
auto expected = NormalizeL4D2ExpectedBuildId("<exact 40-hex BuildID>");
L4D2TakeDamageConfig hook_config{*expected};
auto plan = PrepareL4D2TakeDamageHook(*gamedata, hook_config,
                                      SystemL4D2Environment{});
auto runtime = plan ? MakeL4D2TakeDamageRuntime(std::move(*plan)) : nullptr;
auto lease = runtime->Install(MakeL4D2TakeDamageInstallRequest(session, &handler));
// 持有并检查 lease；handler 必须比租约活得久。
```

## 6. CMake 选项与目标

| 选项/目标 | 行为 |
|---|---|
| `TEMPLATE_EXT_HOOK_SDK=ON`（默认 OFF，仅 Linux） | 校验 `TEMPLATE_HOOK_SDK_DIR` 下的 `include/safetyhook.hpp`、`include/Zydis.h` 与当前架构 `lib/linux32` 或 `lib/linux64` 的 `libsafetyhook.a`、`libZydis.a`；创建 `template_hook_sdk` INTERFACE 资产 |
| `template_ingress_safetyhook` | 仅 hook SDK ON；C++23 STATIC，提供三个 typed inline 签名与 8 个 detour 槽；PUBLIC 链接 `template_ingress` |
| `template_l4d2_reference` | 仅 hook SDK ON；独立 C++23 STATIC L4D2 参考库；绝不链接进 `template_ext`/`template_runtime` |
| `TEMPLATE_EXT_ENGINE_BINDING=ON`（默认 OFF） | 创建 `template_binding`，编译 `sourcemod_engine_binding.cpp` 与 `sourcemod_host_callback.cpp`，私有链接 `template_ingress_host`；只有该 target 使用 SDK include |
| `template_protocol` / `template_ingress` / `template_ingress_host` | SDK-free C++20 STATIC 核心；不属于 `template_runtime`；只有开启 `TEMPLATE_EXT_ENGINE_BINDING` 时由 `template_binding` 间接消费 |
| 下游自定义 binding | 可直接链接 `template_ingress`/`template_ingress_host`/`template_hook_sdk`/`template_ingress_safetyhook`，无需开启 `TEMPLATE_EXT_ENGINE_BINDING`；`tests/binding_fixture` 演示只依赖 hook SDK 资产的消费者 |
| `TEMPLATE_HOOK_SDK_DIR` | 预构建 SafetyHook/Zydis SDK 目录；缺头文件或当前架构归档时 configure 直接失败 |

边界由 `scripts/check_module_boundaries.py` 与 `--self-test` 强制：只有
`src/binding/**` 可以接触 SDK/engine/hook 头；`tests/binding_fixture/**` 是唯一
测试例外；`include/template_ext/**`、`template_protocol`、`template_ingress`、
`src/runtime/**` 保持 SDK/engine/hook-free。32 位扩展使用 `-shared-libgcc`、
`-Wl,--gc-sections -Wl,--exclude-libs,ALL` 与隐藏的
`__libc_single_threaded = 0` 兼容定义（`cmake/compat/glibc_single_threaded_32.cpp`），
最终产物仍须通过 `check_glibc`/`check_abi`/`check_package`；新增的
`libgcc_s.so.1`/`GCC_4.2.0` 依赖需要目标服务器自身具备。

## 7. 能力规则（fail-closed）

- provider 必须报告 `Status` 与 `Capabilities`；runtime 只信任
  `verified && available` 且能力格式正确的 provider，否则整体 `verified=false`，
  不会改用未经验证的 provider 顶替。
- 没有可用 provider、缺少请求的能力三元组、或两个可用 provider 声明同一
  `(event_kind, mode)` 时，`Install` 在调用 provider 前拒绝
  （`Permission`/`Conflict`/`InvalidArgument`）且状态不变。
- `Intercept` 必须是同步能力；不支持时直接拒绝，不降级为 `Observe` 或静默忽略。
- 安装/卸载失败遵循事务与 `Quarantined` 规则，不留下半套 hook 或半套订阅。

## 8. 已知限制

- **平台**：`SafetyHookProvider` 仅 Linux x86_64 与 Linux i386；L4D2 参考绑定仅
  Linux i386。其他平台对应能力报告为 false/空或准备阶段返回 `Permission`；Windows
  保持既有 build-only 矩阵。
- **线程与重入**：所有 provider 与控制面方法都按单主线程串行契约设计，无锁/无
  原子量；被 hook 的函数在安装/卸载/销毁期间不得在其他线程执行。不提供物理
  时间活性或并发压力保证；handler 必须遵守重入与异常隔离规则。
- **32 位 inline hook**：预构建 SafetyHook 不重写落在 prologue 内的 Clang PIC
  `call 0; pop reg; add got` thunk；其它 i386 PIC-prologue 函数的 hook 不受支持
  或未验证。接受的是非 sanitizer 的 strict 构建；ASan 与 inline detour 不兼容，
  此时 hook 测试不注册。
- **L4D2 参考路径**：无 `OnTakeDamage` vtable hook、无 `CTakeDamageInfo` payload
  投影、无字节签名回退；stripped 或无匹配 BuildID 的服务器按 fail-closed 拒绝。
  非参考函数、真实客户端高频伤害和其它服务器构建未经证实，不应外推。
- **SDKHooks / SourceHook vtable hook**：不在 `SafetyHookProvider` 或
  `template_l4d2_reference` 覆盖范围（无 vtable hook、无 payload 回写）；与
  SDKHooks 同链的 `SH_ADD_MANUALVPHOOK`/`SH_MCALL` 路线及
  `SDKHooks_TakeDamage` 默认 `bypassHooks=true` 会绕过整条 hook 链的语义需按
  SourceMod/引擎版本核实，详见 §4.4。模板不提供该封装。
- **Host 回调**：GameFrame 与 ServerActivated 依赖真实引擎仍调用对应接口；
  客户端事件需要实际连接产生；休眠/晚加载/其他游戏版本未单独验证。`GameFrame`
  安全点依赖引擎持续驱动。
- **未接入 Pawn 热路径**：当前没有 Pawn native 使用该协议/ingress 管道；延迟
  队列和 inline 派发均无性能阈值或“零开销”承诺。
- **形式模型**：`formal/ingress` 等模型证明的是抽象状态机不变量，不是 C++
  refinement，不证明机器整数、线程、内存序、ABI、hook 或引擎行为。
