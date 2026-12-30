# 工程决策记录：EngineIngress 与 C++ 热路径运行时

本文记录模板在原有 ISA/扩展胶水之上引入协议内核、入站运行时与热数据面的主要
工程决策、边界和已知限制。它是架构决策记录，不是过程日志。

## 1. 目标与非目标

目标：

- 降低 Pawn → C++ native 调用以及每帧/每事件引擎通知的运行时成本；
- 把入站事件入口抽象为一等绑定职责：协议内核、`EngineIngress`、provider 与
  SourceMod 胶水各自有清晰边界；
- 保持 `template_protocol`/`template_ingress`/`template_hot` 的 SDK-free 与
  host 可测试性；
- 让 hook SDK、SafetyHook/Zydis、L4D2 参考绑定都是显式 opt-in，不污染默认扩展
  的链接线或运行时依赖。

非目标：

- 不重建 Pawn hook API 兼容面，不兼容 SourceHook/CDetour/DHooks/SDKHooks 的
  组合语义；
- 不默认引入 KHook/IKHook；
- 不实现任意签名的运行期 JIT、mid-function hook、vtable capsule 或通用插件/
  反射框架；
- 不新增运行时 `.so` 依赖；不以形式模型代替 C++ 实现、线程/内存模型或 ABI
  证明。

## 2. 运行单元与热重载粒度

- 首期“插件”是扩展内的 C++ 域模块，由协议内核分配 `PluginId` 管理会话代次、
  资源槽、句柄消费与任务提交。
- 模块在编译期静态装配；热重载首先表现为逻辑会话生命周期：旧代
  `SessionGeneration` Detach/Drain/Dead，新代 Attach 并重绑资源，旧代 token、
  句柄与迟到事件被拒绝。
- 动态 C++ 共享库的 dlopen/dlclose 不是本层职责。若未来需要二进制级替换，应在
  同一 session/handle/epoch/ticket 协议上增加 loader 适配。
- **薄 Pawn 壳**按严格标准定义：凡能由 C++ 直接完成的引擎 native 与操作，都放进
  C++ 绑定（`EngineBinding` / `src/binding/`）；Pawn 只保留无法由 C++ 完成或不宜
  由 C++ 完成的 SourceMod 插件级集成（插件级易失交互壳、SourcePawn 生态对接等），
  不在每帧/每条事件上经 Pawn 回调再进 C++。现有 `Template_Distance` 继续作为
  控制面/兼容示例；`formal/` 的形式模型以这条边界为研究前提。

## 3. 线程模型与安全点

- 核心协议表、Ingress 控制面与热世界都由**拥有线程（游戏主线程）**串行访问；
  worker 或引擎回调线程只产生事件值或投递，不直接写核心状态。
- 延迟的 Observe 事件进入有界 FIFO，由主线程安全点在
  `DrainSafePoint`/frame tick 中派发。安全点依赖公开的 game-frame 回调或宿主
  等价机制；休眠或其它不驱动 tick 的状态下不保证物理时间活性。
- `WorkerPool`/`TaskExecutor` 负责异步任务；完成事件经有界队列回到主线程，
  `Complete`/`TryCommit` 只在主线程执行。任务与队列的取消/拒绝必须返回
  `Result`，不能阻塞游戏线程。
- handler、provider、observer 与 timer 回调不得向引擎/线程边界传播异常；
  应在边界捕获、计数或转成错误后失败关闭。

## 4. 支持范围与平台策略

| 能力 | 支持范围 | 明确不承诺 |
|---|---|---|
| `template_protocol` / `template_ingress` / `template_ingress_host` | SDK-free、C++20、无引擎依赖；host 原生与 32 位构建 | Windows/非 x86 的运行时保证；C++ refinement |
| `HostCallbackProvider` | 零 hook；经公开 SourceMod 回调提供生命周期事件与 GameFrame 安全点 | 公开接口拿不到的事件不伪造能力；休眠时的活性 |
| `SafetyHookProvider` | Linux x86_64 与 Linux i386；三个显式 typed 签名；固定 8 槽 | 任意签名、mid-function、vtable hook；Windows/非 x86 |
| L4D2 参考绑定 | Linux i386；`CBaseEntity::TakeDamage`（hook point `7001`） | Windows/其他平台；payload 投影；`OnTakeDamage` vtable hook |
| `template_hot` | SDK-free 固定容量热世界，测试/基准 target 消费 | 默认生产链接、性能阈值、固定延迟或缓存命中承诺 |
| 既有 Windows/L4D2 构建矩阵 | 保留原状 | 不因新层自动获得 ingress/hook/热路径运行能力 |

技术边界：

- 只有 `src/binding/`（及其 ingress provider、L4D2 参考实现）可以 include
  SourceMod/HL2SDK/引擎/hook SDK 头并接触引擎/hook 全局；
  `tests/binding_fixture/` 是显式测试例外。
- `include/template_ext/` 公共契约、`template_protocol`、`template_ingress` 核心、
  `template_contracts`、`template_base`、`template_platform`、
  `template_runtime` 与 Pawn 侧不得出现 SDK/引擎/hook 头或符号。
- 不新增运行时 `.so` 依赖；SafetyHook/Zydis 或未来可选后端只作为静态资产链接到
  显式 opt-in 的 binding/provider。`template_hot` 只依赖
  `template_contracts`/`template_protocol`，不进入生产扩展或发布包。

## 5. 类型与实现落点

### 5.1 `template_protocol`

- 公共头：`include/template_ext/protocol.h` 及 `protocol_types.h`、`build_id.h`、
  `path_types.h` 等 SDK-free 头；实现：`src/runtime/protocol/`。
- 强类型标识：`PluginId`、`SessionGeneration`、`ResourceSlotId`、`EntitySlotId`、
  `EntityGeneration`、`JobId`、`JobTicket`、`HookPointId`、`InstallGeneration`
  为非零 `StrongId`，无默认构造；`Epoch` 是独立的强类型（允许 0），
  `EntityHandle` 组合槽/世代/epoch。
- `BuildId` 是 40 位十六进制小写值类型；`PathType<Tag>` 派生
  `LogPath`/`GamedataPath`/`ModulePath`，拒绝空/NUL/超长，不做 OS 规范化。
- 协议对齐 `formal/callbacks/SPEC.md`、`formal/unified/SPEC.md` 与
  `formal/leases/SPEC.md` 的抽象动作：Attach/DetachSession/FinishDrain、
  Register/Unregister、Bind/DetachHandle/NewEpoch、Submit/Complete(ticket,payload)/
  ReclaimDone/TryCommit 以及双门禁 `TryWrite`。失败、无效、旧代、旧 epoch、错票
  与重复完成必须保持对外可观察状态不变。
- `BasicProtocolKernel` 保留 copy-commit 语义；`InPlaceProtocolKernel` 提供
  `Validate → Apply` 的原地热路径，成功与拒绝路径不得堆分配。
- 复用 `Result<T>`/`ErrorKind`，不引入第二套结果类型；不含 SDK、线程、hook、
  日志库依赖。

### 5.2 `template_ingress`

- 公共头：`include/template_ext/engine_ingress.h`；核心：`src/runtime/ingress/`。
- 提供 `EngineIngress`、`IngressCapability`（`event_kind`、`Observe/Intercept`、
  `synchronous`）、`IngressEvent`（自包含、可平凡拷贝、不保存指针）、
  `IngressHandler`/`IngressHandlerRef`、`IngressVerdict`、
  fail-closed `IngressStatus`/`Capabilities`、事务安装/回滚与有界安全点队列。
- 每个 `(event_kind, mode)` 只允许一个主 provider；不重复投递。`Intercept` 必须
  同步，不能降级成 `Observe`。provider seam 属于私有实现细节。
- `Install`/`Subscribe`/`WatchEvents` 返回 move-only RAII 租约；raw
  `Uninstall`/`Unsubscribe`/`UnwatchEvents` 保留给显式清理与隔离重试。

### 5.3 Provider 与 binding

- 默认零 hook：`HostCallbackProvider` 使用公开 SourceMod C++ 回调；未公开入口
  不能伪造 `Intercept` 能力。
- `SafetyHookProvider` 只支持显式声明的三个函数签名与固定 detour 槽；同一目标/
  hook 点不允许叠加 provider。
- `template_hook_sdk` 是独立静态资产目标，不再以启用参考
  `template_binding` 为前置条件；自定义 binding 可以直接消费
  `template_ingress`/`template_hook_sdk`。
- L4D2 特定规则只存在于 `src/binding/l4d2/`、`gamedata/template.ext.l4d2.txt`、
  测试与独立 `template_l4d2_reference` 库中；不进入核心或默认扩展。
- KHook/IKHook 仅为未来可选后端调研项；如引入必须锁定 commit 或维护 fork，只在
  `src/binding/` 内出现，不作为公共接口或默认依赖。

## 6. 执行、事件与组合根

- `TaskExecutor::Submit` 返回 `Result<TaskHandle>`；空任务、满队列、停止、分配
  失败都返回明确错误且不改队列、不阻塞游戏线程。`TaskHandle` 为 move-only 共享
  状态句柄，析构只 detach，状态/取消令牌可晚于 pool 存活。
- 统一诊断端口 `EventSink` 承载按值拥有的 `LogEvent`、`ProgressEvent`、
  `TraceEvent`。`AsyncLog` 是有界非阻塞适配器；未启用时组合根使用
  `NullEventSink`。`IngressEvent` 独立于该异步事件族。
- 组合根（`src/extension/composition_root.cpp`）唯一负责装配具体实现；按逆序
  关闭/销毁 ingress、binding、worker pool 与事件 sink。`Runtime::Shutdown()`
  幂等，任何析构路径不得抛异常。
- 多步安装/订阅用 `ScopeExit` 回滚，成功后才 `Release`；异常边界调用
  `IgnoreCaughtException()`，不用空 catch。

## 7. 热数据面与可选 MVC

- `template_hot` 提供固定容量行存储、`HotView`、`HotCommandSink`、
  `HotTickArena`、tick 阶段与固定计时器/观察者表。冷创建阶段可以一次性分配；
  热 tick/事件路径不得堆分配、加锁、用原子、虚调用、格式化字符串或让异常
  逃逸。具体契约见 `docs/architecture/PHASE4-HOT-API.md`。
- 热世界只读协议内核的 `SlotMeta`/`Epoch`，不建立第二套身份；借用视图/span 只在
  当前 tick/调用有效，不承诺调用方违约时的零悬垂。
- 没有批量 Observe API 或 batch span；如未来需要，必须是独立设计变更，不预先
  在接口中占位。
- `interaction/` 是默认 OFF 的可选 MVC 示例层，只由显式开启的 host 测试编译；
  内核/适配器/绑定不得 include 或链接它。采用真实 MVC 前需满足
  `docs/architecture/INTERACTION-LAYER.md` 的门槛，避免为示例业务预造抽象。
- MVC 保持纯值边界：Controller/Application/ViewModel 只依赖公开端口（`Clock&`、
  `EventSink&` 等）与标准库，不接触 SDK、线程或引擎状态。

## 8. 构建与质量门禁

- C++ 使用 Clang 23 strict profile：`-Werror`、`-Wunsafe-buffer-usage`、
  `-Wlifetime-safety` 由 `cmake/toolchains/clang-strict.cmake` 与项目 CMake
  targets 强制；发布/验收入口是 CMake presets。
- host 测试覆盖协议内核、ingress/租约、强类型、worker pool、async log、热世界
  与模块边界；hook/L4D2 测试只在 `TEMPLATE_EXT_HOOK_SDK=ON` 且所需 SDK 资产
  存在时注册。`tests/test_hook_sdk_decouple.py` 用临时合成 SDK 验证 hook SDK 资产
  与参考 `template_binding` 的解耦。
- `scripts/check_module_boundaries.py` 强制 R1–R9 边界、所有权元数据、门禁
  基线与 tidy 覆盖，并提供 `--self-test` 与 `--owners`；
  `scripts/check_third_party.py` 校验第三方清单。
- 形式模型位于 `formal/`：hot-reload、handles、composition、callbacks、unified、
  progress、ingress、tasks、apply-bridge、leases。模型只做抽象状态机证明，
  不接入 CMake/CI 的 C++ 构建，不是 C++ refinement，不证明机器整数、线程、
  内存序、ABI 或引擎 hook 行为。

## 9. 32 位链接、L4D2 参考路径与限制

- 32 位且 `TEMPLATE_STATIC_LIBSTDCXX=ON` 的扩展链接使用 `-shared-libgcc`、
  `-Wl,--gc-sections -Wl,--exclude-libs,ALL`，并编入隐藏的
  `__libc_single_threaded = 0` 兼容定义（`cmake/compat/glibc_single_threaded_32.cpp`）。
  它不改变生产扩展的 GLIBC 上限策略，但引入 `libgcc_s.so.1` 与
  `GCC_4.2.0`/`GCC_3.3`/`GCC_3.0` 符号依赖；目标服务器需自行确认对应 32 位
  `libgcc_s` 与构建 RUNPATH 可用。
- L4D2 参考绑定要求精确 40 位十六进制 BuildID、匹配的 gamedata 与磁盘 ELF
  `.symtab`；无符号或 stripped 二进制失败关闭。它不嵌入 BuildID/地址，不实现
  `OnTakeDamage` vtable hook 或 `CTakeDamageInfo` payload 投影。
- `SafetyHookProvider`/L4D2 参考路径只支持 Linux x86_64/i386（参考绑定仅 i386），
  不提供跨线程并发 patch 或调用保证；ASan 与 inline detour 不兼容，相关 hook
  测试在 sanitizer 构建中不注册。
- i386 PIC-prologue 函数、任意真实引擎 hook 点、高频/真实客户端负载、A2S、长期
  soak 与跨平台运行时均未作全面保证；不把抽象模型或空载测试写成零开销/零悬垂/
  全场景正确性证明。
- 32 位 L4D2 上 `TEMPLATE_EXT_ASYNC_LOG=ON` 会引入高于 `GLIBC_2.31` 的线程/
  文件符号，不是受支持配置；默认 OFF 时不链接 `template_async_log`。不得通过
  放宽 `TEMPLATE_GLIBC_MAX` 绕过门禁。
- 正式支持范围、已知例外与后续工作以本文、`docs/ENGINE-INGRESS.md`、
  `docs/architecture/PHASE4-HOT-API.md`、`docs/architecture/INTERACTION-LAYER.md`
  及各模块 README 为准。

## 10. 宿主集成轮子（薄壳生命周期、ConVar、日志）

- **薄壳生命周期**：`SourceModPluginBridge`（`src/binding/sourcemod_plugin_bridge.*`）
  通过 `IPluginManager` API 8 监听 `IPluginsListener`，按配置 filename/name/serial
  匹配薄壳；不长期保存 `IPlugin*`，不依赖 `SMEXT_ENABLE_PLUGINSYS` 全局。
  `ShellSession`/`ShellGate`（`include/template_ext/shell_session.h`）是 SDK-free
  单主线程状态机：默认静默；attach 产生单调不复用 generation；pause 立即失效
  token；resume 发新 generation 并重新 engage 观察者；unload/destroy 先失效再
  清理。`Template_ShellAttach`/`Template_ShellDetach` 是唯一 Pawn 握手入口；
  `OnPluginLoaded` 早于 `OnPluginStart`，不自动激活；握手不校验 native 调用方
  身份（需强认证时在 extension.cpp 用 `IPluginContext` + `IPluginManager` 校验）。
- **ConVar**：`ConVarPort` 是 SDK-free 端口（Find/Read/Write/Watch、逐项能力、
  RAII 租约、主线程限制、回调重入约束）；`SourceModConVarBinding` 在
  `src/binding/` 内按 `TEMPLATE_EXT_GAME_CS2`/`L4D2` 条件编译，默认只提供
  `create=false` 的安全路径。因 CS2 后端存在需真实运行时解析的引擎符号，
  `TEMPLATE_EXT_CONVAR_BINDING` 默认 OFF；在目标 srcds 冒烟前不得默认启用。
- **日志**：`EventSink` 仍是唯一诊断出口。`CompositeSink` 负责多 sink fan-out；
  `SourceModLogSink` 在 worker 上只做过滤/渲染入有界队列，`Start()` 安装
  `AddGameFrameHook` 于主线程 drain 到 `LogMessage`/`LogError` 与 `ConMsg`；
  `Stop()`/析构移除 hook、清空积压并拒绝迟到 Publish。`RuntimeOptions` 默认
  在 binding 编译时启用主机日志，失败写入 `Runtime::log_error` 并降级。
- **sm exts info**：`SMEXT_CONF_*` 元数据由 `TEMPLATE_EXT_NAME/VERSION/AUTHOR/
  URL/DESCRIPTION/LOGTAG/LICENSE` CMake cache 变量提供；任一为空或仍为模板默认
  时，在 `smsdk_ext.cpp`（`-Wno-error`）产生非致命编译警告，提醒填写并通过
  URL 暴露 GPL 源码位置。
