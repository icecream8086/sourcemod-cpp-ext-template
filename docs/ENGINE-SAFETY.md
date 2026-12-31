# Engine interaction safety (`EngineBinding`)

> 吸收自 `sourcemod-lobby-guard` 的 F13 与 `EngineBinding` / `src/binding/` 设计：
> 引擎交互必须有**唯一稳定端口**，只有绑定模块可以知道 SDK/engine ABI。

不要把编译器常量、手写偏移或引擎全局散落在业务代码里。服务器二进制会变，
SDK/engine 的布局和回调生命周期也会变；唯一安全的形状是把它们关进一个
可审计、可卸载、失败时保持 fail-closed 的绑定模块。

## 唯一的引擎端口

`include/template_ext/engine_binding.h` 是模板的稳定 `EngineBinding` 端口：

```cpp
struct EngineBindingStatus
{
    bool verified = false;
    std::string detail;
};

struct EngineEventCapabilities
{
    bool client_events = false;
};

using EngineEventCallback = std::function<void(EngineEvent)>;

class EngineBinding
{
public:
    virtual ~EngineBinding() = default;
    [[nodiscard]] virtual EngineBindingStatus Status() const = 0;
    virtual EngineEventCapabilities WatchEvents(
        EngineEventCallback callback STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;
    virtual void UnwatchEvents() noexcept = 0;
};
```

规则：

1. **只有 `src/binding/` 可以 include SDK/engine 头**（`icvar.h`、
   `IGameConfigs.h`、`IPlayerHelpers.h`、`tier1/*` 等），或引用引擎全局/回调
   符号（`g_pCVar`、`ICvar`、`ConVar`、`playerhelpers`、`gameconfs`、`FindVar`、
   `InstallGlobalChangeCallback`、`CreateTimer` 等）。
2. 内核（`template_base`）、平台适配器、`template_contracts`、`template_runtime`
   以及业务模块只看 `EngineBinding` 端口；它们没有 SDK include 目录，也不能
   引用源文件里的具体引擎全局。
3. `src/extension/extension.cpp` 只做 SDK 生命周期和 native 参数翻译；
   `src/extension/composition_root.cpp` 可以构造具体绑定并持有
   `std::unique_ptr<EngineBinding>`，但不能越过端口直接访问 ICvar /
   playerhelpers / gameconfs。
4. `scripts/check_module_boundaries.py` 强制上述 include 和引擎符号规则，
   并带 `--self-test`；`scripts/check_engine_access.sh` 拒绝硬编码偏移/指针
   算术和 `src/binding/build_info.h` 之外的 `dl_iterate_phdr`。

## 参考绑定（可选）

`TEMPLATE_EXT_ENGINE_BINDING=ON` 会启用 `template_binding` 包含
`src/binding/sourcemod_engine_binding.cpp`：

- 头文件 `src/binding/sourcemod_engine_binding.h` 不 include SDK；
- 只有 `.cpp` include `<smsdk_ext.h>`，通过 SourceMod 公开的 `playerhelpers`
  (`IPlayerManager`) 注册 `IClientListener`；
- `Status()` 在接口不可用时返回 `verified=false` 和原因；
- `WatchEvents` 存储回调（`STRICT_LIFETIME_CAPTURE_BY_THIS`）并拥有 listener hook；
- `UnwatchEvents()` 在析构中兜底调用，幂等、`noexcept`；
- 回调在 SourceMod 线程上执行，捕获所有异常并调用 `IgnoreCaughtException()`。

这个参考绑定**没有** inline/MidHook、没有手写偏移、没有绕过 gamedata 的签名
验证。它演示的是“SDK/engine 只出现在 binding”的边界和 RAII 生命周期，不是
一个通用的引擎 hook 框架。下游需要 hook 时，参考 lobby-guard 的
`docs/HOOK-SDK.md`：把签名/offset/字节校验、安装和回滚都封在
`src/binding/` 内；失败时保持 capability 为 false，绝不留下半套 hook。

## 可选 hook SDK（第三方轮子）

lobby-guard 的 inline/MidHook 不是自研重定位器，而是使用 SourceMod SDK 内的
**SafetyHook + Zydis**，由它的开发镜像 `containers/dev/Containerfile` 从 SDK
源码离线预编译成 32 位 PIC 静态库（`/opt/lobby-guard-sdk`）。模板用同样的
镜像分层方式提供可选的轮子层：

```bash
bash scripts/build-sdk-image.sh             # 需要先有 sm-cpp-sdk:cs2-64
sudo -n -u smdev bash scripts/build-hook-sdk-image.sh
# -> localhost/sm-cpp-hook-sdk:23（/opt/sm-cpp-hook-sdk）
```

`containers/hooks/Containerfile` 的 source 阶段从参考镜像
`localhost/bucket-build:dev-http-c23-uv` 的
`/opt/sdk/sourcemod/public/safetyhook` 读取源码，编译 32/64 位
`libsafetyhook.a` + `libZydis.a`，并生成 `BUILD-INFO.txt`（SDK commit、源文件
与归档 SHA256、编译器）。final 阶段只是把它复制进模板 SDK 镜像，不拉网络，
不把 SafetyHook 变成运行时 `.so`。

CMake 选项：

- `-DTEMPLATE_EXT_ENGINE_BINDING=ON` 启用 `template_binding`；
- `-DTEMPLATE_EXT_HOOK_SDK=ON` 创建 `template_hook_sdk` INTERFACE 资产，以及
  C++23 的 `template_ingress_safetyhook` 与可选 `template_l4d2_reference`
  target。`TEMPLATE_EXT_HOOK_SDK=ON` 不再要求同时启用
  `TEMPLATE_EXT_ENGINE_BINDING` 或扩展构建；
- `TEMPLATE_HOOK_SDK_DIR` 指向包含 `include/safetyhook.hpp`、
  `include/Zydis.h` 及当前架构 `lib/linux32|64/lib{safetyhook,Zydis}.a` 的
  SDK 目录；缺少文件时 configure 直接失败。

模板本身不携带 hook 逻辑；下游把需要验证的 gate/hook 代码放进
`src/binding/`，用 `ScopeExit` 处理部分安装失败后的回滚，并用
`EngineBindingStatus`/capability 保持 fail-closed。

## 入站 Provider（`EngineIngress`）

`include/template_ext/engine_ingress.h` 提供引擎事件的入站控制面：

- `EngineIngress::Install` 返回 `Result<IngressInstallLease>`，由
  `IngressInstallRequest` 声明 hook point、模式（Observe/Intercept）与能力；
  `Subscribe` 接收 handler 并返回 move-only `IngressSubscription`，可按
  `entry_id` 精确释放；`Detach`/`Unsubscribe` 在控制面完成权威变更。
- `EmitEvent`、`PostEvent`、`DrainSafePoint` 负责派发；热侧使用
  `IngressEvent`（内联参数缓冲、固定最大参数数，不分配字符串）和
  `IngressHandlerRef`，`IngressHandler` 为同步回调。`IngressEvent` 不是日志
  事件，不进入 `EventSink` 的异步队列。
- `HostCallbackProvider` 是零 hook 的 SDK-free provider；`SafetyHookProvider`
  在 `TEMPLATE_EXT_HOOK_SDK=ON` 时提供三种显式函数签名的 typed inline
  Intercept 与共享固定 detour 槽。两者都通过私有 provider seam 接入
  `EngineIngress`，业务/内核只依赖 `engine_ingress.h`。
- 覆盖边界：`SafetyHookProvider` 只覆盖三种普通函数签名，
  `template_l4d2_reference` 只是 L4D2 的可选参考适配；SDKHooks/SourceHook 的
  vtable hook、`CTakeDamageInfo` 等 payload 投影/回写都不在范围内。与 SDKHooks
  同链的 `SH_ADD_MANUALVPHOOK`/`SH_MCALL` 路线，以及
  `SDKHooks_TakeDamage` 默认 `bypassHooks=true` 走 `SH_MCALL` 绕过整条 hook 链
  的语义，见 `docs/ENGINE-INGRESS.md` §4.4；模板不提供该封装。
- 引擎能力始终 fail-closed：缺失接口、BuildID 不匹配、符号解析失败或安装
  部分失败时，不会留下半套 hook；调用方须检查 `IngressStatus` 与返回的
  `Result`/错误。

完整 API、provider 能力矩阵、`template_l4d2_reference` 的 gamedata/BuildID/ELF
门禁、接线示例和已知限制见 `docs/ENGINE-INGRESS.md`。

## 可观测性与 fail-closed

- `EngineBindingStatus::verified` 只有在绑定确实完成它声明的校验/挂接后才为
  true；缺失接口时如实返回 false 和 `detail`。
- `EngineEventCapabilities` 只报告实际装上的通道；上层在看到 false 时必须
  不动作或降级，不能猜一个替代来源。
- 任何引擎回调边界不得抛出异常；绑定捕获后记 `IgnoreCaughtException()`，
  状态保持保守。
- 真实动作（写引擎状态、放行引擎路径）必须另有能力门/显式策略；模板参考绑定
  只订阅生命周期事件，不修改引擎状态。

## 低层 build-id 辅助（私有）

原先公开的 `include/template_ext/build_info.h` 已移到私有
`src/binding/build_info.h`，只允许 `src/binding/` 与测试直接使用；
业务模块不要直接 include 它。它只做 ELF note/build-id 读取，不解析 gamedata、
不计算偏移、不写内存。若绑定需要按服务器 build 验证某个签名/偏移，应在
`src/binding/` 内把 gamedata 解析、40 位 build-id 校验和失败降级合成一个
明确的状态，再把语义结果通过 `EngineBinding` 交给上层。

## 严格模式检查

- `EngineBinding` 的引用/回调参数带 `STRICT_LIFETIME_CAPTURE_BY_THIS`；返回的
  引用/指针若依赖入参或 `*this` 带 `STRICT_LIFETIMEBOUND`；只在调用期间借用的
  指针带 `STRICT_NOESCAPE`。
- `clang++-strict`（`-Werror`、`-Wlifetime-safety`、`-Wunsafe-buffer-usage`）+
  架构 CTest + sanitizer。
- `scripts/check_engine_access.sh` 在 `check_package` 中运行；真实 `sm exts load`
  与 `sm exts list` 仍需发布前在目标 srcds 验证。
