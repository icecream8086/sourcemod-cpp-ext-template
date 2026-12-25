# 架构：把扩展当内核子系统治理

这份约定吸收自 `sourcemod-bucket-sync` 的 round 2 / round 3 架构重构，
但只保留模板真正有的内核：ISA 原语、分发、异步日志和 SourceMod 胶水。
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
```

| target | 类型 | 职责 | 允许依赖 |
|---|---|---|---|
| `template_contracts` | `INTERFACE` | `Result`/`Error`、`Clock`、`TaskExecutor`、`EventSink` 与内核公共头 | 无（只暴露 include root 与 `tl::expected` 头文件） |
| `template_base` | `STATIC` | ISA 标量/AVX2 实现、CPUID 探测、分发策略 | 仅 `template_contracts` |
| `template_platform` | `STATIC` | 系统时钟（头文件）与 `WorkerPool` | `template_contracts`、`Threads::Threads` |
| `template_async_log` | `STATIC` | `AsyncLog`：spdlog 的文件日志适配器 | `template_contracts`、`Threads::Threads`、私有 spdlog |
| `template_runtime` | `INTERFACE` | 测试/扩展聚合：`template_base` + `template_platform` | 仅聚合上述内核与平台 target |
| `template_ext` | `SHARED` | SourceMod 生命周期、native 参数翻译、组合根 | `template_runtime`，可选 `template_async_log` |

依赖只能从外向内：**内核/平台永远不链接适配器，也不链接 `template_runtime`**。
`template_runtime` 只是给测试和组合根用的聚合，不是业务模块可以依赖的东西。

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
src/extension/                       extension.cpp + composition_root.*
```

### 2. 每模块独立 target 与 public/private include 边界

CMake 的 `target_link_libraries` / `target_include_directories` 是边界，
Python 只补 CMake 表达不了的规则。`include/extension` 只加到
`template_ext` 的私有 include 路径；`template_base`、`template_platform`
的消费者看不到 `sp_vm_api.h` / `smsdk_ext.h`。spdlog 只出现在
`template_async_log` 的 `PRIVATE SYSTEM` include 路径里。

对应到内核的 Kconfig/Makefile：每个子系统有自己的 target 和维护者，
公共头放 `include/`，实现细节放 `src/` 的私有目录；模板当前唯一私有实现
头是 `src/extension/composition_root.h`。

### 3. 只暴露稳定端口

模板当前的稳定端口都在 `template_contracts`：

| 端口 | 头文件 | 对应内核类比 | 模板实现 |
|---|---|---|---|
| `Result<T>` / `Error` | `result.h` | 负 errno / `ERR_PTR` | `tl::expected`，错误种类用 `ErrorKind` |
| `Clock` | `clock.h` | `clk` | `SystemClock`（`system_clock.h`） |
| `TaskExecutor` / `CancellationToken` | `executor.h` | workqueue | `WorkerPool`（`worker_pool.h`） |
| `EventSink` / `LogEvent` | `event_sink.h` | printk/ftrace | `AsyncLog`、`NullEventSink` |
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

`--self-test` 用合成的正反例验证每条规则。CTest 把它注册为
`template_module_boundaries` 与 `template_architecture_self_test`；CI 的每次
`ctest` 都会运行，所以反向 include 或越界依赖会直接阻断。

### 10. 最后再拆 Controller / Application / ViewModel

当前 `src/extension/extension.cpp` 就是最外层交互适配器；内核与平台
（`template_base`、`template_platform`）没有 MVC，也不需要 MVC。
下游扩展如果有用户可见的状态、命令面板或 watch 输出，可以在
`src/extension/` 里再加一个可选的 `*_view_model` / `*_view`；
那是交互层的事，不要反向污染 `template_contracts` 和内核。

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

## 与 bucket-sync 的差异

- bucket-sync 的 `StorageBackend`、`HttpTransport`、OpenDAL、libcurl、
  所有权仓库和强类型 `TargetPath/StateKey/...` 是它的领域内容；模板没有
  对应业务，因此不复制这些接口或依赖。
- 模板沿用 `template_base`、`template_async_log` 这些下游已经认识的
  target 名；新增的是 `template_contracts`、`template_platform`、
  `template_runtime` 以及统一的契约头。
- `AsyncLog` 仍是可选适配器；不启用 `TEMPLATE_EXT_ASYNC_LOG` 时扩展不
  链接 spdlog/线程池，只保留可注入的端口类型。
