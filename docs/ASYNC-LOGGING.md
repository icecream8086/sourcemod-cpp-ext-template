# Async logging (template_ext::AsyncLog)

日志不是热路径，但**同步日志会把磁盘 I/O 带进游戏线程**。一次慢盘写入、一次日志轮转，
就可能表现为所有人同 tick 卡一下。

模板提供 `template_ext::AsyncLog`（`EventSink` 端口的一个具体适配器）：

- 调用线程只做级别判断 + 把消息放进有界队列；
- 文件打开、格式化、写入、flush 由**单独的 worker 线程**完成；
- 队列满使用 `discard_new`，**游戏线程永不阻塞**；
- `Dropped()` 暴露丢弃数量，不静默丢；
- worker 不调用 SourceMod / 引擎 / `g_pSM`；
- 生命周期必须由扩展在 `SDK_OnLoad` / `SDK_OnUnload` 管理。

源码：

```text
include/template_ext/async_log.h
src/platform/async_log.cpp
tests/test_async_log.cpp
```

## 什么时候用

适合：

- 扩展自身的诊断日志；
- 低频状态摘要、探测结果、错误；
- 需要文件日志，但不想在游戏线程做 `fopen/fprintf/fflush`。

不适合：

- 每个实体、每 tick、每次 hook 都写；
- 需要日志立即落盘才能继续的逻辑；
- 需要从 worker 回调 SourceMod/引擎的日志。

## 接入扩展

```cpp
#include "template_ext/async_log.h"

template_ext::AsyncLog g_Log;

bool SDK_OnLoad(char *error, size_t maxlen, bool late) override
{
    template_ext::AsyncLogConfig cfg;
    cfg.path = "/path/to/addons/sourcemod/logs/myext.log";
    cfg.queue_size = 8192;
    cfg.level = template_ext::LogLevel::Info;
    cfg.truncate = false;
    const template_ext::Result<void> started = g_Log.Start(cfg);
    if (!started)
    {
        // started.error().kind 是 InvalidArgument（空路径/已启动）或 Io（打不开）。
        // 日志失败不应阻止扩展加载；退化为 SourceMod 日志或禁用。
        return true;
    }
    return true;
}

void SDK_OnUnload() override
{
    g_Log.Stop();  // join worker，停止后再卸载扩展
}
```

调用：

```cpp
g_Log.Info("probe: avx2=1 selected=avx2");
g_Log.Warn("queue drop count increased");
```

`Log()` 接收 `std::string_view`，格式化在调用线程完成；不要在这里做昂贵的
`fmt::format` 大对象。worker 只负责 sink。

内核/应用代码只持有 `template_ext::EventSink&`，调用
`Publish(LogEvent{level, message})`；`AsyncLog` 实现该端口，不把 spdlog 暴露给
业务模块。未启用日志时组合根使用 `template_ext::NullEventSink`。

`TEMPLATE_EXT_ENGINE_BINDING=ON` 时，组合根还会装配 `SourceModLogSink`
（`LogMessage`/`LogError` + 服务器控制台 `ConMsg`；worker 只入有界队列，主线程
game frame hook 排空，见 `docs/HOST-WHEELS.md`），并可用 `CompositeSink` 与
`AsyncLog` 组合；`AsyncLog` 的 worker 仍然绝不调用 SourceMod/引擎 API。

### 统一事件端口（`EventSink`）

`include/template_ext/event_sink.h` 定义单一诊断事件族：

```cpp
using Event = std::variant<LogEvent, ProgressEvent, TraceEvent>;

class EventSink
{
public:
    virtual void Publish(const Event &event) noexcept = 0;
    void Publish(LogEvent &&event) noexcept;   // 兼容重载
    void Publish(const LogEvent &event);
};
```

- 事件载荷按值拥有，sink 可以安全地转发到其他线程；`IngressEvent` 属于同步
  控制流，刻意不属于 `Event`。
- `AsyncLog::Publish(const Event&) noexcept` 把 `LogEvent` 原样记录，把
  `ProgressEvent` 格式化为 `[progress] <operation> <completed>/<total>`，把
  `TraceEvent` 记录为 Debug 级 `[trace] <name>=<value>`（`detail` 非空时追加）。
  三类事件共用同一有界队列与级别过滤。
- `Publish` 在格式化/入队处捕获异常并调用 `IgnoreCaughtException()`，分配失败
  或队列满时丢弃该事件，不向调用线程传播异常；未启动或已停止时为安全 no-op。
- 继续通过 `Dropped()` 观察丢弃计数，不要为诊断通道引入阻塞策略。

## CMake

默认不把日志代码塞进扩展，避免不用日志的扩展也被 `pthread_create`/spdlog 拖累。
需要时：

```bash
cmake -S . -B build32 \
  -DTEMPLATE_BUILD_EXTENSION=ON \
  -DTEMPLATE_EXT_ASYNC_LOG=ON \
  ...
```

或在自定义 target 中显式链接：

```cmake
target_link_libraries(your_ext PRIVATE template_async_log)
```

host 侧测试默认构建：

```bash
cmake -S . -B build -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build build -j
ctest --test-dir build -R async_log --output-on-failure
```

## 线程与卸载规则

1. **只在加载阶段 Start**，不要在 entity callback / timer 热路径打开文件；
2. **只在卸载阶段 Stop**，Stop 会 join worker；
3. worker 线程**禁止**调用 SourceMod、SDKHooks、TimerSys、实体 API；
4. 不要在 worker 里持有 `CBaseEntity*` / edict 指针；
5. 日志消息必须是值语义（`string_view` 在调用返回前被复制进队列）；
6. 队列满时接受丢弃，监控 `Dropped()`，不要改成阻塞策略。

## 平台/ABI 限制

`TEMPLATE_EXT_ASYNC_LOG` 默认 OFF。在 32 位 L4D2 上显式启用会让链接器从
`template_async_log` 拉入线程与文件 sink 符号（如 `pthread_create`/
`pthread_join` 及 `stat@GLIBC_2.33`），与 `TEMPLATE_GLIBC_MAX=2.31` 策略冲突，
因此不是受支持配置。默认 OFF 时 `template_ext` 不链接该适配器，GLIBC 上限
不受影响。若下游需要在旧 glibc 目标上启用文件日志，必须先解决这些符号版本
并通过同一组 `check_glibc`/`check_abi`/`check_package` 检查，不能靠调高
`TEMPLATE_GLIBC_MAX` 绕过门禁；64 位目标可按目标环境显式启用。

## ABI 提醒

`std::thread`/`pthread_create` 会引入线程符号。用现代 glibc 构建时通常是：

```text
pthread_create@GLIBC_2.34
```

如果目标服基线更老：

- 在目标 glibc 基线容器里构建；或
- 调整 `TEMPLATE_GLIBC_MAX` 并在 `check_glibc` 中明确记录；
- **不要**为了过门禁把 `TEMPLATE_GLIBC_MAX` 随意调高而不验证目标服。

L4D2 生产环境当前是 glibc 2.36，`GLIBC_2.34` 可用；仍要跑 `check_glibc` / `check_abi`。
