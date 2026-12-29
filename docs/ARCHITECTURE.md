# 架构：把扩展当内核子系统治理

这份约定吸收自 `sourcemod-bucket-sync` 的 round 2 / round 3 架构重构，
以及 `sourcemod-lobby-guard` 的 RAII/生命周期模型和引擎交互绑定，
但只保留模板真正有的内核：ISA 原语、分发、异步日志、引擎绑定和 SourceMod 胶水。
模板不预造没有业务的 Storage / HTTP / FS / Ownership 端口；等下游项目
出现对应领域时，再按同一套方向在 `include/template_ext/` 和
`src/platform/` 增加端口与适配器。

## 模块与依赖方向

```text
                         ┌────────────────────────┐
                         │  template_contracts    │  INTERFACE，零 link 依赖
                         │  Result/Error、Clock、  │  稳定端口 + 强类型
                         │  TaskExecutor、EventSink│
                         └───────┬────────┬───────┘
                                 │        │
              ┌──────────────────▼──┐  ┌──▼────────────────────┐
              │ template_base       │  │ template_platform     │
              │ ISA 原语/选择策略   │  │ WorkerPool、SystemClock│
              │ (受保护内核)        │  │ (适配器)               │
              └──────────┬──────────┘  └──────────┬────────────┘
                         │                        │
                         └──────────┬─────────────┘
                                    ▼
                         template_runtime (INTERFACE)
                         base + platform，测试/扩展的聚合
                                    ▲
                    ┌───────────────┴────────────────┐
                    │                                │
             template_ext                 template_async_log
             extension.cpp                  AsyncLog（spdlog 适配器）
             composition_root.cpp          可选的额外适配器，按需链接
                    │
             template_binding（可选，TEMPLATE_EXT_ENGINE_BINDING=ON）
             src/binding/，唯一允许 SDK/engine 头的模块
```

| target | 类型 | 职责 | 允许依赖 |
|---|---|---|---|
| `template_contracts` | `INTERFACE` | `Result`/`Error`、`Clock`、`TaskExecutor`、`EventSink` 与内核公共头 | 无（只暴露 include root 与 `tl::expected` 头文件） |
| `template_base` | `STATIC` | ISA 标量/AVX2 实现、CPUID 探测、分发策略 | 仅 `template_contracts` |
| `template_platform` | `STATIC` | 系统时钟（头文件）与 `WorkerPool` | `template_contracts`、`Threads::Threads` |
| `template_async_log` | `STATIC` | `AsyncLog`：spdlog 的文件日志适配器 | `template_contracts`、`Threads::Threads`、私有 spdlog |
| `template_runtime` | `INTERFACE` | 测试/扩展聚合：`template_base` + `template_platform` | 仅聚合上述内核与平台 target |
| `template_binding` | `STATIC`（可选） | 唯一的引擎交互实现：`SourceModEngineBinding` | `template_contracts` + 私有 SDK include |
| `template_ext` | `SHARED` | SourceMod 生命周期、native 参数翻译、组合根 | `template_runtime`，可选 `template_async_log` / `template_binding` |

依赖只能从外向内：**内核/平台永远不链接适配器，也不链接 `template_runtime`**。
`template_runtime` 只是给测试和组合根用的聚合，不是业务模块可以依赖的东西。

## 热路径运行时层（`protocol` / `ingress` / `hot`）

在原有 ISA、平台适配器与扩展胶水之外，模板提供三个 SDK-free 运行时层：

| target | 类型 | 职责 | 允许依赖 |
|---|---|---|---|
| `template_protocol` | `STATIC` | 强类型会话/句柄/epoch、任务票号与提交门禁；`BasicProtocolKernel` 与原地 `InPlaceProtocolKernel` | `template_contracts` |
| `template_ingress` | `STATIC` | `EngineIngress`：安装/订阅租约、provider seam、队列与安全点派发 | `template_contracts` |
| `template_ingress_host` | `STATIC` | 零 hook 的 Host callback provider 核心 | `template_ingress` |
| `template_hot` | `STATIC` | 固定容量 `HotWorld`、`HotView`、命令缓冲、定时器与 tick 流水 | `template_contracts`、`template_protocol` |

边界规则：

- `template_protocol` 不依赖 SDK、线程池、日志或热世界；身份/世代/epoch 的
  唯一权威在协议内核。
- `EngineIngress` 的控制面在 `src/runtime/ingress/`；`src/binding/ingress/`
  只实现 provider/适配器，`src/binding/` 是唯一接触 SourceMod/HL2SDK 与
  SafetyHook/Zydis 的目录。`IngressEvent` 是同步控制流，不属于 `EventSink` 的
  异步诊断 `Event`。
- `template_hot` 只读协议内核的 `SlotMeta`/`Epoch`，不签发第二套身份；它不被
  `template_runtime`/`template_ext`/`template_binding`/发布包链接。热入口的
  固定布局、借用规则和禁止项见 `docs/architecture/PHASE4-HOT-API.md`。
- 可选的 L4D2 reference binding（`template_l4d2_reference`）和 typed
  SafetyHook provider（`template_ingress_safetyhook`）只在显式开启
  `TEMPLATE_EXT_HOOK_SDK=ON` 时构建，不进入默认 `template_ext`。
- `interaction/` 是可选的 MVC 示例层，只允许依赖公开端口与标准库，不进入
  内核、绑定或扩展胶水；规则见 `docs/architecture/INTERACTION-LAYER.md`。

`scripts/check_module_boundaries.py` 的 R1–R9 与 `--self-test` 校验这些依赖方向、
CMake target/源归属、tidy 覆盖与所有权元数据；详细的 ingress/provider API 与
安全限制见 `docs/ENGINE-INGRESS.md`。

## 十条约束在模板里的落点

### 1. 先定模块与依赖方向

把项目当内核子系统：`template_base` 是核心（像 VFS），
`template_platform` / `template_async_log` 是边缘实现（像 ext4、网卡驱动），
`template_ext` 是最外层 SourceMod 适配器。源码位置也按方向摆放：

```text
include/template_ext/                 内核公共契约（不含 spdlog/SDK）
include/extension/template_ext/      仅扩展层可见的 SourceMod 头
src/base/isa/                        标量参考实现（内核）
src/isa/avx2/                        ISA 变体（内核原语）
src/dispatch.cpp                     CPUID/XCR0 + 选择规则（内核）
src/platform/                        WorkerPool、AsyncLog（适配器）
src/binding/                         唯一允许 SDK/engine 头的引擎绑定模块
src/extension/                       extension.cpp + composition_root.*
```

### 2. 每模块独立 target 与 public/private include 边界

CMake 的 `target_link_libraries` / `target_include_directories` 是边界，
Python 只补 CMake 表达不了的规则。`include/extension` 只加到
`template_ext` 的私有 include 路径；`template_base`、`template_platform`
的消费者看不到 `sp_vm_api.h` / `smsdk_ext.h`。spdlog 只出现在
`template_async_log` 的 `PRIVATE SYSTEM` include 路径里。

对应到内核的 Kconfig/Makefile：每个子系统有自己的 target 和维护者，
公共头放 `include/`，实现细节放 `src/` 的私有目录：`src/extension/composition_root.h`、
`src/extension/composition_root.cpp`、`src/binding/sourcemod_engine_binding.h` 与
`src/binding/build_info.h` 都不在公共 include root 中。SDK/engine 头只在
`template_binding` 的 PRIVATE SYSTEM include 路径中；`src/extension` 只保留
SDK 生命周期胶水和 native 翻译所需的 `smsdk_ext.h`。

### 3. 只暴露稳定端口

模板当前的稳定端口都在 `template_contracts`：

| 端口 | 头文件 | 对应内核类比 | 模板实现 |
|---|---|---|---|
| `Result<T>` / `Error` | `result.h` | 负 errno / `ERR_PTR` | `tl::expected`，错误种类用 `ErrorKind` |
| `Clock` | `clock.h` | `clk` | `SystemClock`（`system_clock.h`） |
| `TaskExecutor` / `CancellationToken` | `executor.h` | workqueue | `WorkerPool`（`worker_pool.h`） |
| `EventSink` / `LogEvent` | `event_sink.h` | printk/ftrace | `AsyncLog`、`NullEventSink` |
| `EngineBinding` | `engine_binding.h` | 单一子系统总线/驱动接口 | `SourceModEngineBinding`（可选） |
| `DistanceBatchFn` | `distance.h` | 稳定内核 API | 标量/AVX2 实现由选择策略注入 |

**没有出现 Storage / HTTP / FS / Ownership 业务，就不放空端口。**
下游项目出现对象存储、HTTP、文件系统或状态所有权时，再把对应的稳定
接口加到 `template_contracts`，把 OpenDAL/curl/文件系统具体实现放到
`template_platform` 或独立适配器 target；业务只 include 端口头。

### 4. 业务只依赖端口，不依赖具体技术细节

内核/应用源文件只 include `clock.h`、`executor.h`、`event_sink.h`、
`result.h` 这类契约头，使用 `Clock&`、`TaskExecutor&`、`EventSink&`、
`DistanceBatchFn`，不 include `system_clock.h`、`worker_pool.h`、
`async_log.h`，更不直接 include spdlog / curl / OpenDAL / SDK。边界脚本
对此有显式规则。

### 5. Composition Root 唯一负责装配

`src/extension/composition_root.cpp` 是唯一调用
`DetectCpuFeatures()` 等具体工厂并组装 `Runtime` 的地方（`src/dispatch.cpp`
是这些工厂的定义处）。`src/extension/extension.cpp` 只做：

1. 把 `SDK_OnLoad` / `SDK_OnUnload` 翻译成 runtime 操作；
2. 把 SourcePawn 参数翻译成 span，调用 runtime 提供的 `DistanceBatchFn` 端口；
3. 注册 native 名字。

业务模块不得自行 `new` 具体实现、不得自己读 runtime path、不得调用具体
工厂。下游扩展有了更多服务后，照 `ExtensionRuntime` 的方式让组合根持有
`Clock`、`WorkerPool`、`AsyncLog` 等对象，并在 `SDK_OnUnload` 里按依赖
逆序关闭 worker 和日志。

### 6. 强类型 key/path/generation，非法状态不可构造

模板已有的 `template_ext::EntityRef` 把 `(index, serial)` 作为跨帧实体身份，
不再用裸 `int` 或 `CBaseEntity*`；`ErrorKind` 是有作用域的强枚举。
新增的 key/path/generation 一律用 newtype（显式访问器/构造器、集中校验），
不要让裸 `std::string` / `int` 在模块边界之间换角色。

### 7. 统一 Result/Error 与 TaskExecutor

- 新的可失败 API 返回 `Result<T>`；`AsyncLog::Start` 已改为
  `Result<void>`（空路径 = `InvalidArgument`，打开失败 = `Io`）。
- `bool` 只保留给谓词判断和 ISA 原语的“输入是否合法”契约，不再新增
  `bool + std::string& out` 这种错误通道。
- 执行统一走 `TaskExecutor::Submit(Task)`；`WorkerPool` 是有界队列的
  平台实现，`Submit` 在游戏线程不阻塞，队列满返回 `false`，任务异常不会
  杀死 worker，而是交给异常处理钩子。`RequestStop()` + `Join()` 两阶段
  关闭，worker 只做后台工作，禁止调用 SourceMod / 引擎 API。

### 8. 统一事件/进度/日志出口

`EventSink::Publish(const LogEvent&)` 是统一诊断出口，payload 按值拥有，
允许异步 sink 转交线程。内核/应用只持有 `EventSink&`，不直接调
`g_pSM->LogMessage`，也不 include spdlog。`AsyncLog` 是它的文件+sink
适配器；没有启用日志时组合根使用 `NullEventSink`。进度/维护事件未来出现时
扩展同一个 `Event`/`EventSink` 端口，不另造通道。

### 9. 用架构测试和 include 规则强制依赖方向

`scripts/check_module_boundaries.py` 检查：

- `template_contracts` 是零 link 依赖的 INTERFACE target；
- `template_base` 不得链接 `template_async_log` / `template_platform` /
  `template_ext` / `template_runtime`；
- `template_runtime` 必须聚合 `template_base` + `template_platform`，
  `template_ext` 必须通过 `template_runtime` 组合；
- spdlog 只允许在 `src/platform/async_log.cpp`；intrinsics 只允许在
  `src/isa/avx2/`；CPUID 只允许在 `src/dispatch.cpp`；SDK 头只允许在扩展层；
- 内核代码不得 include 扩展私有头或适配器头，公共内核头不得泄漏具体技术；
- 只有 `src/dispatch.cpp` 与 `src/extension/composition_root.cpp` 可以调用
  具体工厂（`DetectCpuFeatures` / `DefaultDistanceBatchFn`）。
- 只有 `src/binding/` 可以 include engine/SDK 头（`icvar.h`、`IGameConfigs.h`、
  `IPlayerHelpers.h`、`tier0/tier1` 等）或引用引擎全局/回调符号
  （`g_pCVar`、`ICvar`、`playerhelpers`、`gameconfs`、`FindVar`、`CreateTimer` 等）；
  `src/extension` 只能在 `extension.cpp` 使用 `smsdk_ext.h` 的 SDKExtension/native
  胶水，`composition_root.cpp` 只能通过 `EngineBinding` 端口构造绑定。

`--self-test` 用合成的正反例验证每条规则。CTest 把它注册为
`template_module_boundaries` 与 `template_architecture_self_test`；CI 的每次
`ctest` 都会运行，所以反向 include 或越界依赖会直接阻断。

### 10. 最后再拆 Controller / Application / ViewModel

当前 `src/extension/extension.cpp` 就是最外层交互适配器；内核与平台
（`template_base`、`template_platform`）没有 MVC，也不需要 MVC。
下游扩展如果有用户可见的状态、命令面板或 watch 输出，可以在
`src/extension/` 里再加一个可选的 `*_view_model` / `*_view`；
那是交互层的事，不要反向污染 `template_contracts` 和内核。

## RAII 与生命周期模型（来自 lobby-guard）

lobby-guard 的做法是把“谁拥有资源、何时释放、失败时回滚”写进类型和析构函数，
而不是散落的 `close()` / `remove()` 调用。模板吸收为五条：

1. **生命周期标注在契约上**：`include/template_ext/lifetime.hpp` 提供
   `STRICT_LIFETIMEBOUND`、`STRICT_LIFETIME_CAPTURE_BY_THIS`、`STRICT_NOESCAPE`、
   `STRICT_NONBLOCKING`、`STRICT_NONALLOCATING`；`include/strict/lifetime.hpp`
   只是兼容转发的旧路径。构造函数/方法把引用或回调存入 `*this` 时必须标
   `STRICT_LIFETIME_CAPTURE_BY_THIS`；返回引用/指针且寿命依赖入参或 `*this`
   时必须标 `STRICT_LIFETIMEBOUND`；只在调用期间借用的原始指针标 `STRICT_NOESCAPE`。
2. **回滚用 `ScopeExit`**：`include/template_ext/scope_exit.h` 的
   `ScopeExit` / `MakeScopeExit` 在离开作用域时执行 cleanup，`Release()` 提交。
   回调必须是 `noexcept`（析构中抛出会 `std::terminate`），对象不可拷贝/移动。
   多步安装（注册 listener、装入 hook、创建 timer）先装回滚 guard，全部成功后再
   `Release()`；任何一步失败自动走逆操作，绝不留下半套注册。
3. **每个句柄都有唯一所有者**：`WorkerPool` 用 `std::unique_ptr`/值语义拥有
   线程、队列和回调，析构调用 `Shutdown()`（`RequestStop()` + `Join()`，
   幂等且 `noexcept`）；线程创建中途抛异常由构造里的 `ScopeExit` 回滚，
   `RequestStop()` 清空排队任务释放 captures，`Join()` 不再把异常带出析构。
   `AsyncLog` 析构调用 `Stop()` 并 join worker；`EngineBinding` 析构调用
   `UnwatchEvents()` 释放 listener 和回调用 `unique_ptr` 的 `ClientHooks`。
4. **回调/线程边界不抛异常**：SDK/engine 回调、worker 任务和 timer 回调处
   捕获后调用 `IgnoreCaughtException()` 显式标记（而不是空 catch）；回调
   返回 false/降级，不把异常送进引擎或 `std::terminate`。
5. **卸载按依赖反序且可重入**：`SDK_OnUnload` 先清掉 `Runtime`（引擎绑定先
   `UnwatchEvents`），再释放 `AsyncLog`/`WorkerPool`；`Shutdown`/`Unload` 可重复调用。
   组合根持有有资源的 `unique_ptr`，业务模块不持有全局裸生命周期。

`EngineBinding` 的接口约定同样采用 RAII：`WatchEvents` 存入的回调带
`STRICT_LIFETIME_CAPTURE_BY_THIS`，由绑定拥有并在 `UnwatchEvents()` 或析构中清除；
`Status().verified == false` 或 capability 为 false 时，上层必须保持 fail-closed，
不得绕过绑定直接碰 SDK/engine 全局。

## 新增模块的检查清单

1. 契约放 `include/template_ext/`，只依赖标准库/其他契约；更新
   `template_contracts` 的 PUBLIC include 规则。
2. 领域实现建独立 `STATIC` target，只链接 `template_contracts`；不得
   链接适配器或 `template_runtime`。
3. 具体技术写进独立适配器 target 的 `.cpp`，include 放在该 target 的
   `PRIVATE SYSTEM` 路径；公共适配器头不得把具体库带进 include 路径。
4. 装配只在 `src/extension/composition_root.cpp`（或下游的 composition root）。
5. 新的 include/链接例外先改脚本规则并补 `--self-test`，再改代码。
6. 跑 `ctest`（含两项架构测试）、32 位、sanitizer 和 `check_isa`。

## 与 lobby-guard 的关系

- 吸收了 `lifetime.hpp` 的全部标注宏、`ScopeExit` 回滚、`IgnoreCaughtException()`、
  `WorkerPool` 的 RAII 关闭/构造回滚、`EngineBinding` 端口与 binding-only 的
  SDK/engine include 边界，以及 `SmTaskExecutor` 的“回调用句柄校验、析构取消”
  思路（在模板的 worker 池里体现为 `RequestStop()` 清队列 + `Join()` 幂等）。
- 没有照搬 lobby-guard 的 MatchFlow G4 策略、SafetyHook/Zydis、`SmTaskExecutor`
  一次性 timer 或 `SourceModLogSink`；那些是它的领域/运行时专属实现。
- 模板的参考 `SourceModEngineBinding` 只演示通过公开 `playerhelpers` 接口订阅
  客户端生命周期事件；没有 hook、没有手写偏移、没有绕过 gamedata 验证。

## 与 bucket-sync 的差异

- bucket-sync 的 `StorageBackend`、`HttpTransport`、OpenDAL、libcurl、
  所有权仓库和强类型 `TargetPath/StateKey/...` 是它的领域内容；模板没有
  对应业务，因此不复制这些接口或依赖。
- 模板沿用 `template_base`、`template_async_log` 这些下游已经认识的
  target 名；新增的是 `template_contracts`、`template_platform`、
  `template_runtime` 以及统一的契约头。
- `AsyncLog` 仍是可选适配器；不启用 `TEMPLATE_EXT_ASYNC_LOG` 时扩展不
  链接 spdlog/线程池，只保留可注入的端口类型。
