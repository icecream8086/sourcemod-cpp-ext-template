# 宿主集成轮子：薄壳生命周期、ConVar 与 SourceMod 日志

`TEMPLATE_EXT_ENGINE_BINDING=ON` 时，`template_binding` 除 `EngineBinding`
之外还编译并装配三块宿主集成能力：

- **薄壳生命周期**：`SourceModPluginBridge` 监听 SourceMod 插件生灭，驱动
  SDK-free 的 `ShellSession`/`ShellGate`；
- **SourceMod 日志/控制台 sink**：`SourceModLogSink` + `CompositeSink` 把
  `EventSink` 诊断输出到 `LogMessage`/`LogError` 与服务器控制台；
- **ConVar 端口**（显式 opt-in）：`TEMPLATE_EXT_CONVAR_BINDING=ON` 才把
  `SourceModConVarBinding` 接入组合根。

这些轮子和 `EngineBinding`/`EngineIngress` 一样，是 Source 引擎/HL2SDK 代际
级别的通用宿主集成能力（ConVar 按 ICvar ABI 区分 classic Source 1
`ICvar`/`ConVar` 与 Source 2 `ConVarRef`/`ConVarRefAbstract` 后端），不耦合
某个游戏；文中 L4D2/CS2 只作为引擎代际、ABI 差异与复现场景的示例。SourceMod
forward/timer/game-frame 的行为按所用 SourceMod 版本与游戏可能有差异，未核实
处会明确标注。

## 薄壳生命周期

薄 Pawn 壳的边界见 `docs/ARCHITECTURE.md` 的“薄 Pawn 壳边界”：引擎操作一律
由 C++ 绑定完成，Pawn 只保留无法或不宜由 C++ 完成的插件级集成。

### 状态机与“静默”

```mermaid
stateDiagram-v2
    [*] --> Detached: 默认静默
    Detached --> Attached: 薄壳 OnPluginStart 调 Template_ShellAttach
    Attached --> Paused: SourceMod 暂停（token 立即失效、观察者 disengage）
    Paused --> Attached: SourceMod 恢复（新 generation、重新 engage）
    Attached --> Detached: Template_ShellDetach / WillUnload / Unloaded / Destroyed
    Paused --> Detached: WillUnload / Unloaded / Destroyed / Detach
    Attached --> Shutdown: 扩展卸载
    Detached --> Shutdown: 扩展卸载
    Paused --> Shutdown: 扩展卸载
```

- `ShellGate`：默认 `Detached`；`Attach()` 生成从 1 开始单调递增、永不复用的
  generation；`Pause()` 立即让 token 失效；`Resume()` 总是发新 generation；
  `Shutdown()` 终态幂等。generation 耗尽返回 `Conflict` 并保持状态不变。
- `ShellSession`：在 gate 之上提供 `Subscribe(ShellObserver*)`（move-only
  RAII `ShellSubscription`）和 `Acquire()`（move-only `ShellLease`）。
  订阅者按注册顺序 `OnShellEngage(token)`、逆序 `OnShellDisengage(token)`；
  已 attached 时 subscribe 会立即以当前 token engage。旧代 token / lease
  在 pause、resume、detach、re-attach、shutdown 后永久失效。
- 服务应在 `OnShellEngage` 中按 token 重建**会话级**数据/订阅/监听/资源，在
  `OnShellDisengage` 中释放它们；回调里处理迟到结果前先检查
  `session.IsCurrent(token)` 或 `lease.Valid()`。**不要**依赖 Pawn 的
  `OnPluginEnd` 做唯一清理——`OnPluginDestroyed` 覆盖加载失败路径。
- `OnShellEngage` 只表示**会话已 engaged**，不表示外部 cfg/AutoExecConfig 的
  配置值已就绪；见下一节。
- “静默”指不写引擎、不调用薄壳、不改变行为；已经安装的 hook 可以保留，但
  handler 第一行用 token/gate 判断并直接放行，避免临时装卸 hook 的风险。
- 热路径查询（`Phase`/`Active`/`Silent`/`Token`/`IsCurrent` 等）是
  `noexcept` 且不分配；所有方法只允许在游戏主线程调用（无锁、无原子）。

### engaged 与配置就绪是两件事

`Template_ShellAttach` 由薄壳 `OnPluginStart` 调用，attach/resume 会触发
`OnShellEngage`（晚加载也会立即走到）；而 `OnPluginStart`/attach 早于服务器
cfg 与 `AutoExecConfig` 的执行——下游实测 attach 时 cfg 里的 ConVar 值尚未
生效，按名读到的可能仍是编译默认值。因此把两件事分开：

| 概念 | 何时发生 | 可以做什么 | 不能假定 |
|---|---|---|---|
| 会话 engaged | `Template_ShellAttach` → `OnShellEngage`；pause/resume 生成新 generation 并重新 engage；晚加载也会立即执行 | 建立 token 校验、订阅、`ConVarLease`/watch、会话级资源与监听，安装/重建服务状态；对**当时可见的当前值**做一次幂等 apply/快照 | 不能假定外部 cfg/AutoExecConfig 的值已经应用，不能把此时读到的配置 cvar 当作最终值 |
| 配置就绪 | 外部 cfg/AutoExecConfig 执行之后；可用触发包括 `OnConfigsExecuted`、`OnMapStart`、ConVar 变更回调、显式 native 等（按版本/场景实测） | 调用同一个幂等的 `ApplyConfig()`：按名重新 `Find`/`Read` 当前值，校验并应用/拒绝/更新 watch/缓存 | 不能假定某个触发必然发生或及时（空服、`+map`、休眠、晚加载、配置未执行） |

实现约定：

- `ApplyConfig()` 必须幂等、可重复调用；每次都重新读取当前值，不缓存“最终配置”；
  缺失、类型不符或后端 `verified=false` 都 fail-closed，不猜默认值。
- 用**多个触发**调 `ApplyConfig()`，而不是全押 `OnConfigsExecuted`：后者在空服、
  `+map` 启动、休眠、晚加载或配置尚未执行时可能不触发/不及时（见下文测试坑）；
  `OnMapStart`、ConVar 变更回调也可能错过。显式 native 始终是一个可用入口。
- `OnShellEngage` 不是“配置最终值 apply”的时机：先在 engage 中建立生命周期/
  订阅/资源并挂好后续刷新触发，同时可以对当前快照先做一次幂等 apply（让服务
  在没有后续触发的空服里也能工作）；外部 cfg 的最终值以之后任意触发上的
  `ApplyConfig()` 为准，重复 apply 必须无害。若服务只能在配置就绪后才能安全
  生效，则保持未启用/安全默认并等 `ApplyConfig()` 成功，不要让 attach 直接把
  默认值固化为最终配置。
- `SourceModPluginBridge` 只转发插件生灭事件，**不转发 `OnConfigsExecuted`**；
  需要这个触发时由薄壳在 Pawn 侧显式调用 native，或由 C++ 侧用其它可用触发。

### SourceMod 事件映射

| SourceMod 事件 | Bridge 动作 |
|---|---|
| `OnPluginLoaded`（早于薄壳 `OnPluginStart`） | 按配置 identity 匹配 filename/name/serial；**不自动 attach** |
| 薄壳调用 `Template_ShellAttach` | `SourceModPluginBridge::Attach()` → `ShellSession::Attach()`；重复调用幂等 |
| `OnPluginPauseChange(true/false)` | 已 attach 时 pause（token 失效）/ resume（新 generation、自动重新 engage）；不需要新的 Pawn 握手 |
| `OnPluginWillUnload`（API 8） | 先 `Detach` 再通知，早于薄壳 `OnPluginEnd` |
| `OnPluginUnloaded` / `OnPluginDestroyed` | 未 detach 时补 detach；清理跟踪状态；`Destroyed` 覆盖加载失败 |
| 薄壳调用 `Template_ShellDetach` | 幂等 `Detach()` |

薄壳由 `TEMPLATE_EXT_SHELL_PLUGIN`（默认 `template_shell.smx`）匹配；可通过
`RuntimeOptions::shell_plugin` 覆盖：未设置（`nullopt`）使用编译默认值，显式
空字符串表示禁用生命周期跟踪，此时仍可单独使用 ConVar/日志能力。

示例薄壳在 `plugins/shell/`：

```sourcepawn
native bool Template_ShellAttach();
native void Template_ShellDetach();

bool g_ShellAttached = false;

public APLRes AskPluginLoad2(Handle myself, bool late, char[] error, int err_max)
{
    // native 只在 TEMPLATE_EXT_ENGINE_BINDING=ON 的扩展中存在
    MarkNativeAsOptional("Template_ShellAttach");
    MarkNativeAsOptional("Template_ShellDetach");
    return APLRes_Success;
}

public void OnPluginStart()
{
    if (GetFeatureStatus(FeatureType_Native, "Template_ShellAttach") != FeatureStatus_Available ||
        GetFeatureStatus(FeatureType_Native, "Template_ShellDetach") != FeatureStatus_Available)
    {
        // 打印明确警告并保持 idle；调用缺失的 optional native 仍会运行期报错
        return;
    }
    if (!Template_ShellAttach())
    {
        SetFailState("template shell attach was rejected by the extension");
        return;
    }
    g_ShellAttached = true;
}

public void OnPluginEnd()
{
    // 只对有成功握手且 native 仍可用的实例 detach
    if (g_ShellAttached &&
        GetFeatureStatus(FeatureType_Native, "Template_ShellDetach") == FeatureStatus_Available)
        Template_ShellDetach();
    g_ShellAttached = false;
}
```

完整示例与注释见 `plugins/shell/template_shell.sp` 与 `plugins/shell/readme.txt`；
用 `python3 scripts/smx_tool.py build plugins/shell` 编译。握手 native 仅在
扩展以 `TEMPLATE_EXT_ENGINE_BINDING=ON` 构建时存在。当前握手按“配置的薄壳已
Loaded 且未暂停”判断，**不校验 native 调用方身份**；如需要严格认证，应在
`extension.cpp` 用 `IPluginContext` + `IPluginManager` 确认调用者后再放行。
扩展若晚于薄壳加载会错过其 `OnPluginLoaded`，此时 `Attach` fail-closed，
可重启或重新加载薄壳；扩展卸载/重载后同样需要重载薄壳重新握手。

### 服务接入示例

```cpp
class MyService final : public template_ext::ShellObserver
{
public:
    MyService(template_ext::ShellSession &session) : session_(session) {}

    template_ext::Result<void> Start()
    {
        auto sub = session_.Subscribe(this); // 保存为成员，晚于 session 或先 Unbind
        if (!sub)
            return sub.error();
        subscription_ = std::move(*sub);
        return {};
    }

    void OnShellEngage(template_ext::ShellToken token) override
    {
        // 只建立会话级 state、订阅、watch lease 与资源；token 随调用传入。
        // attach 早于 cfg 执行：这里读到的外部配置 cvar 可能仍是默认值，
        // 不要把它当最终配置；可先 ApplyConfig() 应用当前快照，之后由多触发重读。
    }

    void OnShellDisengage(template_ext::ShellToken) override
    {
        // 释放该会话的 lease、watch、缓存；token 此时已经无效。
    }

    // 幂等配置应用：每次重新 Find/Read 当前值并校验/应用，不缓存“最终值”。
    // 由 OnConfigsExecuted、OnMapStart、ConVar 变更回调、显式 native 等触发调用；
    // 不要只挂其中一个，也不要假定 attach 时 cvar 已最终。
    template_ext::Result<void> ApplyConfig()
    {
        // 读当前快照 -> 校验类型/能力 -> 应用到服务；失败保持 fail-closed。
        return {};
    }

private:
    template_ext::ShellSession &session_;
    template_ext::ShellSubscription subscription_;
};
```

`Subscribe` 要求 `ShellObserver*` 寿命覆盖订阅；当前不接受在回调中重入
`Subscribe`/`Unbind`/`Attach`/`Detach`/`Pause`/`Resume`（返回 `Conflict`）。
典型持有方式是 `Runtime::shell` 与各服务的订阅/数据成员；`Runtime::Shutdown()`
先注销 bridge，再 `ShellSession::Shutdown()`（自动逆序 disengage 全部观察者）。

### SourceMod 生命周期坑（薄壳必读）

- **Pawn 侧没有 RAII，hook handle 不能假定有效。** `HookEvent` 返回的 handle
  只在安装成功后有效；热模式、条件安装、安装失败或已释放的句柄都可能是空/无效。
  `OnPluginEnd`、热切换或错误清理路径不得无条件 `UnhookEvent` 未安装的
  handle——SourceMod 会抛 native error（例如 "Invalid hook callback specified
  for game event"）并中断该函数后续清理。必须用显式安装表/状态标记，只注销实际
  安装成功的句柄；更好的做法是把需要干预的事件下沉到 C++ ingress/租约，由
  session generation 统一失效。注意：模板当前的 `EngineIngress` 并不包装
  SourceMod 的 Pawn 级 `HookEvent`；薄壳直接 `HookEvent` 的事件仍由 Pawn 自己
  管理生命周期。
- **不要把 `OnConfigsExecuted` 当作唯一激活/应用配置入口，也不要把 attach 当配置
  就绪。** `Template_ShellAttach` → `OnShellEngage` 在薄壳 `OnPluginStart` 内调用，
  晚加载也会立即走到，适合建立会话/订阅/资源与幂等初始 apply；但 attach 早于
  cfg/`AutoExecConfig` 执行，engage 时读到的 ConVar 可能仍是默认值（下游实测），
  不能当作最终配置。SourceMod 文档声称 `OnConfigsExecuted` 每张地图总会调用一次
  （晚加载会再次调用），但下游在空服/`+map` 启动/休眠/晚加载场景报告可能不及时
  或根本不触发（并提到某版本上可能需 `sm_internal 1`；本仓库未核实该说法）。
  二者差异与不同 SourceMod 版本/地图阶段的行为按所用版本实测。`OnMapStart`、
  ConVar 变更回调也可能错过。因此：配置相关值由
  幂等的 `ApplyConfig()` 在 `OnConfigsExecuted`、`OnMapStart`、ConVar 变更回调、
  显式 native 等**多个可用触发**上重读当前值并应用，重复执行必须无害；不要只挂
  其中一个。`SourceModPluginBridge` 目前只转发插件生灭事件，**不转发
  `OnConfigsExecuted`**，需要该触发时由薄壳显式调用 native。空服/无帧时至少要
  保证 attach 时的当前快照 apply 与显式 native 路径可用。
- **空服/休眠不保证 game frame 推进，`+map`/空服启动还可能晚加载插件。**
  SourceMod 在 `+map` 或空服启动时可能晚加载插件/薄壳（扩展晚于薄壳加载会错过
  `OnPluginLoaded`，此时 `Attach` fail-closed，可重启或重载薄壳）；服务器休眠或
  空服可能 `frames=0`，`RequestFrame`、timer 与 game-frame hook 都不会执行。所以：
  - 启动配置/状态能立即设置的就在 attach/engage 内完成；`RequestFrame`/timer/
    game-frame 只做兜底，不能作为启动生效的唯一路径；
  - 依赖 forward/timer/game-frame 的轮子（包括 `SourceModLogSink` 的主线程 drain）
    不能作为“启动生效/日志出现”的唯一路径：`SourceModLogSink::Start()` 安装
    game-frame hook 后，队列要等帧恢复才会排空，`LogMessage`/控制台输出随之延后；
    若启动诊断必须立即可见，须在启动路径直接走 `g_pSM->LogMessage`/`ConMsg`
    （参考 `extension.cpp` 在 host log 未激活时的兜底，见下文），不要只入队。
- **测试/部署建议（`+map`、空服、休眠）：** 测试环境开启地图/配置（非空服、非
  休眠），并验证帧确实在推进（例如观察 game-frame tick 计数增加、日志 drain 后
  行数出现）；同时单独覆盖空服 + `+map` 启动、插件晚加载（先薄壳后扩展 / 先扩展
  后薄壳）、`frames=0`/休眠场景，确认服务在 engage 时立即 apply 当前快照、显式
  native 可触发 `ApplyConfig()`、日志不依赖 drain 才可见。`OnConfigsExecuted` 是否
  触发、`sm_internal 1` 是否相关，按所用 SourceMod 版本与游戏实测，不写死结论。

## ConVar 绑定（opt-in）

`ConVarPort` 位于 `include/template_ext/convar_port.h`（SDK-free）：

- `ConVarType`/`ConVarValue`；`Find`、`Read(name,type)`、`Write(name,value)`、
  `Watch(name,type,cb)`；`ConVarLease` 是 move-only RAII 订阅租约（端口先销毁
  也安全，旧租约不能解绑新监听）；`Capabilities()` 与 `Status()` 逐项报告能力，
  不可用一律 `Permission` fail-closed。
- `Write`/`Watch` 仅主线程；变更回调同步在引擎主线程运行，必须快速、不抛异常、
  不重入 `Write/Watch/Unbind/UnwatchAll`/析构端口；回调里可读端口。
- 当前 `create=false`：没有跨 classic Source 1 `ICvar`/`ConVar` 与 Source 2
  `ConVarRefAbstract` ABI 都安全的 ConVar 创建工厂；只对已存在的 ConVar 做查找/
  读写/监听。输入名/字符串/浮点都做校验；字符串视图在 `FCVAR_NEVER_AS_STRING`
  下会被拒绝。
- `SourceModConVarBinding::Create()` 在 `TEMPLATE_EXT_CONVAR_BINDING=ON` 时
  由组合根构造并放到 `Runtime::convars`。**默认关闭**：CS2 64 位后端有若干
  引擎/ConVarRef 未定义符号需要在真实 `srcds` 运行时解析；请先在目标服
  `sm exts load` 冒烟（`Find/Read/Write/Watch`）再决定启用，L4D2 32 位同理。
  在 `g_pCVar` 尚不可用的那次调用里 `Status().verified=false` 且所有能力为
  false；后端 ABI 未知（既非 classic Source 1 ICvar 也非 Source 2 ConVarRef）
  则永久 fail-closed。
- **延迟初始化/重试：** SourceMod 可能晚于 `SDK_OnLoad` 才发布 `g_pCVar`（不同
  Source 引擎代际/游戏时机不同，Source 2/CS2 与 Source 1/L4D2 只是两个例子），
  构造时的一次尝试失败不会缓存为永久失败。之后在主线程调用 `Status()`、`Capabilities()`、
  `Find()`、`Read()`、`Write()`、`Watch()` 都会重新探测 `g_pCVar` 并尝试附着
  （含全局变更监听注册），成功后走幂等快路径；探测失败期间保持 fail-closed，
  非主线程调用不触碰引擎。若启动期需要立即值，不要等待延迟附着，可先走已有的
  引擎 fallback（下游原有的引擎读取路径），或等首次使用/重新探测后再读。成功
  附着后假定 `ICvar` 实例在绑定生命周期内稳定；`ICvar` 实例被替换需重建绑定。
  宿主侧已有基于 fake SDK 的延迟附着/重试测试（`tests/convar/`）；真实 `srcds`
  上的发布时机与回调行为仍需按目标服冒烟验证。

### 与薄壳生命周期配合

不要在 C++ 里缓存 SourceMod 插件持有的 `Handle_t`（它随插件会话失效）。
推荐把 ConVar 读写/监听放进 `ShellObserver`：

- `OnShellEngage`：建立会话级 `ConVarLease`/watch（按名 `Find` 后 `Watch` 可以放
  在这里），`OnShellDisengage` 时重置；但 **watch 建立/首次读到的值不代表外部
  cfg 已生效**——attach 早于 cfg 执行，此时读到的可能仍是默认值。
- 配置值：用幂等的 `ApplyConfig()` 在 `OnConfigsExecuted`、`OnMapStart`、ConVar
  变更回调、显式 native 等多个触发上按名重新 `Find`/`Read` 当前值并校验/应用；
  不要只挂 `OnConfigsExecuted`，也不要假定 attach 时 cvar 已最终；空服/无帧时
  保留 engage 时的当前快照 apply 与显式 native 兜底。
- 监听回调里用 `ShellToken` 检查 `session.IsCurrent(token)`，不满足直接返回；
  cvar 变更回调触发时重新读当前值，不能把回调参数当作配置已完成的标志；
- ConVar 缺失、类型不符、后端 `verified=false` 都 fail-closed，不猜默认值；
- 扩展自己创建的 ConVar 与薄壳配置要区分归属：薄壳卸载只停止干预/监听，不擅自
  改值或恢复；重新加载后按名重新查找并校验，不重放旧状态。

## SourceMod 日志与控制台 sink

`EventSink` 仍是唯一诊断出口（内核/应用只持有 `EventSink&`）。

### 组合 sink

`include/template_ext/composite_sink.h` 的 `CompositeSink` 拥有多个子 sink，
按注册顺序 `Publish`、逆序析构；每个子 sink 调用被隔离，Publish 本身不分配。
典型组合：`AsyncLog`（文件，独立 worker）+ `SourceModLogSink`（主线程输出）。

### SourceModLogSink

`src/binding/sourcemod_log_sink.h`（声明 SDK-free，`.cpp` 才 include SDK）：

- 输出通道：`Warn` 及以下 → `g_pSM->LogMessage(myself, "%s", ...)`；
  `Error`/`Critical` → `LogError(...)`；同一行经 `ConMsg("%s\n", ...)` 写到
  服务器控制台（先折叠 CR/LF 为单行，消息永远只作为 `%s` 参数）。
- 级别过滤：Trace/Debug/Info/Warn/Error/Critical；`ProgressEvent` 按 Info
  渲染为 `[progress] <op> <completed>/<total|?>`，`TraceEvent` 按 Debug
  渲染为 `[trace] <name>=<value>[ [<detail>]]`，与 `AsyncLog` 一致。
- 线程模型：`Publish` 可来自任意 worker，先过过滤/渲染再进入线程安全有界队列
  （`discard-new`，`Dropped()` 计数）；**绝不在 worker 调用 SDK/引擎**。
  `Start()`/`Stop()` 必须主线程：Start 安装进程级 `AddGameFrameHook`，每个
  game frame 在主线程按 `max_drain_per_frame` 排空；最后一个 sink Stop 时
  `RemoveGameFrameHook`，清空积压并丢弃迟到回调，不保留悬垂 `this`。
- 配置：`SourceModLogSinkConfig{min_level, sourcemod_log, console,
  queue_capacity=1024, max_drain_per_frame=128}`。`RuntimeOptions` 暴露
  `sourcemod_log`/`console_log`/`log_level`，默认开启二者（仅当 binding 编译时）。
- `Start` 失败（`g_pSM`/`myself` 不可用、无通道等）不会阻止扩展加载：
  组合根把错误写入 `Runtime::log_error`，退回 `NullEventSink`/`AsyncLog`；
  `Runtime::host_log_active` 为 false 时 `extension.cpp` 保留启动诊断的
  `g_pSM->LogMessage` 兜底，避免重复打印。

`Runtime::Shutdown()` 的关闭顺序为：shell bridge → shell session →
convar port → ingress → engine → event_sink（composite 逆序析构：先
SourceMod sink `Stop()` 移除 game-frame hook，再 AsyncLog `Stop()` join）。
所有这些必须在 `SDK_OnUnload` 主线程上、`g_pSM` 仍然有效时完成。

## sm exts info 元数据与编译警告

`sm exts info` 显示的字段来自 `SMEXT_CONF_*`。现在它们可通过 CMake cache
变量填写（`cmake/TemplateOptions.cmake`）：

| CMake 变量 | 默认值 |
|---|---|
| `TEMPLATE_EXT_NAME` | `Template Extension` |
| `TEMPLATE_EXT_VERSION` | `1.0.0` |
| `TEMPLATE_EXT_AUTHOR` | `template` |
| `TEMPLATE_EXT_URL` | 模板仓库 URL |
| `TEMPLATE_EXT_DESCRIPTION` | `SourceMod C++ extension template` |
| `TEMPLATE_EXT_LOGTAG` | `TEMPLATE` |
| `TEMPLATE_EXT_LICENSE` | `GPL` |

任一字段为空或仍为模板默认值时，`smsdk_ext.cpp`（以 `-Wno-error` 编译）会
产生一条非致命编译警告：

```text
warning: sm exts info still uses template metadata: set TEMPLATE_EXT_NAME, ...
```

填入自己的值后警告消失，`sm exts info` 也会显示真实信息；URL 同时承担 GPL
源码位置提示。可在配置命令中覆盖，例如：

```bash
cmake --preset extension-cs2-64-binding \
  -DTEMPLATE_EXT_NAME="My Extension" \
  -DTEMPLATE_EXT_AUTHOR="My Team" \
  -DTEMPLATE_EXT_URL="https://example.com/my-ext/source" \
  -DTEMPLATE_EXT_DESCRIPTION="Gameplay subsystem" \
  -DTEMPLATE_EXT_VERSION="0.1.0" \
  -DTEMPLATE_EXT_LOGTAG="MYEXT"
```

验证边界：本机 WSL（`smdev` rootless Podman）已验证 28 项主机 CTest、32/64 位
新测试、host/binding 两个 clang-tidy scope，以及 CS2 64 与 L4D2 32 的
binding/extension 编译（CS2 的 `check_glibc`/`check_abi` 通过；L4D2 仅做编译链接，
本地拷贝的 SDK 缺 tier1 静态库，未跑完整 ABI 门禁）。Windows 构建、真实 `srcds`
加载与 ConVar 运行期符号解析/回调行为尚未验证；启用前必须按上文在目标服冒烟。
真实 `srcds` 上 `g_pCVar` 晚于 `SDK_OnLoad` 发布的时序、`+map`/空服/休眠下
`OnConfigsExecuted` 是否触发、`frames=0` 时的日志 drain，以及 `OnShellEngage`
读到默认值而后被 cfg 覆盖的行为，也尚未在本仓库端到端验证：上文相关段落是
下游反馈与源码核对后的约定，不构成已验证结论，按目标服与所用 SourceMod 版本
实测。
