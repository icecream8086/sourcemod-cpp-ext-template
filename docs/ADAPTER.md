# SourceMod adapter 坑位清单

模板的 extension target 已经能编译；本文记录**真正接引擎时**最容易踩的坑。
目标：少 include、少依赖、少用全局，先能加载再谈功能。

## 1. 基类必须是 `SDKExtension`

```cpp
class MyExtension final : public SDKExtension { ... };
SMEXT_LINK(&g_MyExtension);
```

不要继承 `ISourceMod`。`ISourceMod` 是接口，不是扩展基类；在 SM1.12 下会因为
纯虚函数/ABI 不匹配编不过或加载崩。

## 2. 必须有 `src/smsdk_config.h`

至少：

```cpp
#define SMEXT_CONF_NAME        "My Extension"
#define SMEXT_CONF_DESCRIPTION "..."
#define SMEXT_CONF_VERSION     "1.0.0"
#define SMEXT_CONF_AUTHOR      "..."
#define SMEXT_CONF_URL         "..."
#define SMEXT_CONF_LOGTAG      "MYEXT"
#define SMEXT_CONF_LICENSE     "GPL"
#define SMEXT_CONF_DATESTRING  __DATE__
#define SMEXT_LINK(name)       SDKExtension *g_pExtensionIface = name;
```

模板的 `template_ext` target 已把 `src/` 加进 include path。

## 3. 注册 native 用 `sharesys->AddNatives`

```cpp
sp_nativeinfo_t g_Natives[] = {
    {"My_Native", Native_My},
    {nullptr, nullptr},
};
...
sharesys->AddNatives(myself, g_Natives);
```

没有 `CreateNative` 这个自由函数。

## 4. `SMEXT_CONF_METAMOD` 的副作用

- 定义它：`SDKExtension` 同时继承 `ISmmPlugin`，`SDK_OnMetamodLoad(ISmmAPI*)`
  才会被调用；可以拿 `GetCGlobals()`。
- 不定义：没有 `g_SMAPI`/`g_PLAPI`，`SDK_OnMetamodLoad` 不是虚函数。
- **普通 SourceMod 扩展不需要为了 `CGlobalVars` 去开它**：优先用
  `ISourceMod::AddGameFrameHook` / `ITimerSystem`，不要依赖 `gpGlobals`。
- 如果确实要 `CGlobalVars`：定义 `SMEXT_CONF_METAMOD`，实现
  `SDK_OnMetamodLoad`，并检查 `ismm->GetCGlobals()` 非空。

## 5. Timer 与 GameFrame 都受休眠/空服影响

无玩家/休眠（例如 L4D2 的 hibernation 场景）时 `AddGameFrameHook` 不一定跑；
下游反馈在 `frames=0` 的空服/休眠场景下 `RequestFrame` 与 timer 同样不推进。
`ITimerSystem` 的 0.1 s timer 在部分空服场景可以继续 pump，但这取决于 Source
引擎代际与游戏版本，不能把它当作唯一的启动/生效路径。启动期能立即做的 apply
应在 attach/engage 或显式 native 路径完成；timer/game-frame 只做兜底，并保留
不依赖帧推进的触发。

```cpp
sharesys->RequestInterface(SMINTERFACE_TIMERSYS_NAME,
                           SMINTERFACE_TIMERSYS_VERSION, myself,
                           (SMInterface **)&timersys);
timer = timersys->CreateTimer(this, 0.1f, nullptr, TIMER_FLAG_REPEAT);
```

`ITimedEvent::OnTimer` 返回 `Pl_Continue`；`SDK_OnUnload` 里 `KillTimer`。

## 6. 不要为了取 serial 去 include `baseentity.h`

`baseentity.h` 会拖进 `entitylist/entityoutput/collisionproperty/...`，在
SM1.12 头文件顺序下很容易炸。用 SourceMod 自己的路径：

```cpp
cell_t ref = gamehelpers->EntityToBCompatRef(entity);
int index = gamehelpers->ReferenceToIndex(ref);
CBaseHandle h(ref & ~(1 << 31));
int serial = h.GetSerialNumber();
```

需要 `#define SMEXT_ENABLE_GAMEHELPERS`，include `basehandle.h`/`ihandleentity.h`，
**不要**存 `CBaseEntity*` 跨帧。

## 7. `CGlobalVars::mapname` 是 `string_t`

不是 `const char*`。用：

```cpp
const char *map = STRING(gpGlobals->mapname);
```

`STRING` 来自 `string_t.h`（通常由 SDK 头间接包含）。

## 8. SDKHooks listener 的边界

```cpp
sharesys->RequestInterface(SMINTERFACE_SDKHOOKS_NAME,
                           SMINTERFACE_SDKHOOKS_VERSION, myself,
                           (SMInterface **)&sdkhooks);
sdkhooks->AddEntityListener(this);
```

`ISMEntityListener` 只有 `OnEntityCreated` / `OnEntityDestroyed`，**没有 OnSpawned**；
需要“已 spawn”语义时，在 Created 回调里直接标 Live，或另行 hook 引擎。

### 8.1 参考绑定与入站层

模板另提供可选的 `EngineIngress` 入站运行时（`include/template_ext/engine_ingress.h`）
与两个 provider：

- 零 hook 的 `HostCallbackProvider`：从宿主回调/事件源接收通知，适合 SDK-free
  测试或不需要 inline hook 的适配；
- `SafetyHookProvider`（`TEMPLATE_EXT_HOOK_SDK=ON`）：按显式声明的函数签名安装
  typed inline Intercept，支持 `uint64_t(uint64_t,uint64_t)`、
  `uint32_t(uint32_t,uint32_t)` 与 `void(const void*,const void*)`，共享固定
  detour 槽；provider 负责部分安装回滚与 fail-closed 能力报告。

`Install`/`Subscribe` 返回 move-only RAII 租约（`IngressInstallLease`、
`IngressSubscription`），析构或显式 `Release` 时精确解绑对应 hook point 或
handler 引用；`WatchEvents` 返回 `EngineEventLease`。热路径既可以按逐事件
订阅，也可以用 `IngressHandlerRef` 走派发环。

可选的 `template_l4d2_reference`（Linux 32 位参考路径）把 gamedata、
调用方传入的 40 位十六进制 `BuildId` 与 ELF `.symtab` 解析合成一个明确的
验证门禁，为 `CBaseEntity::TakeDamage`（hook point `7001`、
`event_kinds::Damage`）提供准备/运行接线；它不嵌入 BuildID 或服务器地址，
不会自动接入 `template_ext`，payload 投影与 `OnTakeDamage` vtable hook 也尚未
实现。API、接线示例与限制见 `docs/ENGINE-INGRESS.md`。

**这些 provider 是 Source 引擎/HL2SDK 级别的通用能力，不绑定游戏；L4D2
reference 只是当前可选的参考适配/复现场景。** 但它们只覆盖普通函数签名：
`SafetyHookProvider` 不识别 vtable、不接入 SourceHook 链，`template_l4d2_reference`
不做 payload 回写。**SDKHooks / SourceHook 的 vtable hook 不在覆盖范围**——例如
`CBaseEntity::OnTakeDamage` 由 SDKHooks 按实体用 `SH_ADD_MANUALVPHOOK` 挂到
SourceHook 链上。下游若要与 SDKHooks 同链，需在自己的 `src/binding/` 中声明
相同虚表索引的 `SH_DECL_MANUALHOOK*` 并 `SH_ADD_MANUALVPHOOK`；同时必须理解：

- `SH_MCALL` 会绕过该函数上的整条 SourceHook 链、只调原函数；
- SDKHooks 对同一实体/类型的 Pawn 回调是逐个全部执行再聚合结果，而链上另一个
  vhook 是独立节点，返回 `MRES_SUPERCEDE` 会截断后续节点与引擎原函数；
- **`SDKHooks_TakeDamage` 默认 `bypassHooks=true`（SourceMod master 的参数是第 9 个；
  旧版本按所用版本核实）时走 `SH_MCALL`，不会经过任何 SDKHooks/SourceHook 链**，
  也不是“经过 hook 链”；要让这次伤害经过链需显式传 `bypassHooks=false`；
- 虚表索引与 `CTakeDamageInfo` 布局必须走 gamedata/BuildID 门禁，hook 要在实体
  销毁/卸载时移除；模板不提供该封装，需下游自行审慎实现并在目标版本上验证。

细节、来源与风险清单见 `docs/ENGINE-INGRESS.md` §4.4。

## 9. `ConCommand` 注册不要照抄 `g_SMAPI`

没有 `SMEXT_CONF_METAMOD` 时没有 `g_SMAPI`/`g_PLAPI`。模板不默认注册
`ConCommand`；需要时按 `sdkhooks` 的 `CONVAR_REGISTER(this)` 模式，或直接用
native + 插件命令，避免在扩展加载阶段注册失败。

## 10. 版本/ABI 门禁

- L4D2 用 SM1.12 头文件，`-DTEMPLATE_SM_API_MAX=8`；
- `check_abi` + `check_glibc` + 真实 `sm exts list`；
- 静态 libstdc++，不要动态把构建机 `CXXABI` 带进游戏服。

## 11. 日志不要在游戏线程同步写

`g_pSM->LogMessage` 用于少量启动/错误信息可以；文件日志不要直接在 entity callback
或每 tick 里 `fopen/fprintf`。

模板提供 `template_ext::AsyncLog`：

- 主线程只入队，文件 I/O 在 worker；
- 队列满 `discard_new`，不阻塞游戏线程；
- `Start` 只在加载阶段，`Stop` 在 `SDK_OnUnload`；
- worker 不调用 SourceMod/引擎 API。

详见 `docs/ASYNC-LOGGING.md`。不要直接调用全局 `spdlog::info()`：那是同步 sink。

## 运行期 API 安全规则（2026-11-30，下游实战）

### 不要引用全局 `engine`

`smsdk_ext.h` 里的 `extern IVEngineServer *engine;` 只在定义 `SMEXT_CONF_METAMOD`
的 target 中存在。普通 SourceMod 扩展引用它会在 `sm exts load` 时报：

```text
undefined symbol: engine
```

正确做法是从引擎模块取接口：

```cpp
CreateInterface(INTERFACEVERSION_VENGINESERVER, nullptr);  // "VEngineServer022"
```

注意版本宏是 **022**，手写 `"VEngineServer021"` 会拿到 null（且不会报错）。

### `GetEntityCount()` 不是活实体数

`IVEngineServer::GetEntityCount()` 返回 **edict 高水位 `num_edicts`**（`ED_Alloc` 维护），
只增不减，不能当"当前实体数/空闲槽"用。需要真实占用时用
`CGlobalEntityList::NumberOfEntities()`（`this+0x10018`，build-pinned，必须走 gamedata/版本校验）。

### 静态库 + 扩展

共享库允许未定义符号通过链接。若扩展依赖项目内的静态库（如 core/decide 层）：

- 静态库必须 `POSITION_INDEPENDENT_CODE ON`；
- 扩展必须显式 `target_link_libraries(ext PRIVATE core)`；
- 用 `TEMPLATE_ABI_UND_SYMBOL_PATTERN` 让 `check_abi` 在构建期拦住漏链。


## `BuildPath(Path_Game)` 的尾部分隔符

`ISourceMod::BuildPath` 可能返回带尾部 `/` 的目录。直接 `parent_path()` 会得到
**同一个游戏目录**，而不是 srcds 根目录：

```text
Path_Game = "/home/container/left4dead2/"
parent_path() -> "/home/container/left4dead2"   // 错
```

模板提供 `include/template_ext/sourcemod_paths.h`：

```cpp
auto game = template_ext::StripTrailingSeparators(BuildPathString(Path_Game));
auto root = game.parent_path();   // /home/container
```

凡是需要从 `Path_Game` 推导根目录/兄弟目录的代码，都先 strip 再取 parent。

## Native `char[]` 参数

SourcePawn 传的是本地地址，不是物理指针：

```cpp
#include "template_ext/extension/native_args.h"  // 仅扩展层：include/extension

char *buffer = template_ext::NativeString(context, params[1]);
if (!buffer) return 0;
```

`native_args.h` 依赖 `sp_vm_api.h`，所以放在 `include/extension/template_ext/extension/`
下；只有 `template_ext` 的私有 include 路径包含 `include/extension`，host 内核
与平台 target 看不到它。

直接 `reinterpret_cast<char *>(params[1])` 会在 `snprintf`/`strlen` 里 SIGSEGV。
`scripts/check_native_abi.sh` 是打包前门禁。
