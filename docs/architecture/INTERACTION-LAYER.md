# 可选上层 `interaction/`：边界、门槛与守卫

`interaction/` 是模板提供的**可选 MVC 示例层**，默认不构建、不链接任何生产
target。它用于演示如何把用户可见的交互编排与 SourceMod 胶水解耦，而不是提供
通用 UI 框架或预造业务功能。

相关入口：目录说明与 ADR 见 [`interaction/README.md`](../../interaction/README.md)；
最小示例测试在 `tests/interaction/`。

## 1. 采用门槛

只有同时满足以下条件，才应在下游的 `interaction/` 中实现真实 MVC：

1. 存在用户可见的状态/命令面/观察输出，且有至少两个外部交互入口（例如 Pawn
   native + 控制台命令/管理回调）或至少两个视图（聊天/控制台/菜单）；
2. Application/ViewModel 有可独立测试的编排或展示逻辑，不依赖 SourceMod 运行时
   即可验证；
3. 已确认这些逻辑不属于内核、协议或绑定职责；继续写进
   `src/extension/extension.cpp` 会让该文件同时承担 SDK 翻译、业务编排与展示。

单个 native 的简单翻译继续留在扩展胶水中，不需要为了架构形式新增空
Application/ViewModel 或空端口。

## 2. 目录与依赖方向

```text
interaction/
  README.md                              # ADR 与使用说明
  application/status_application.h       # 示例 Application（Clock&/EventSink&/Result）
  viewmodel/status_view_model.h          # 纯值 ViewModel（bool + std::string）
  controller/status_controller.h         # 示例 Controller
  example/status_example.{h,cpp}         # 仅 tests/interaction 直接编译的接线示例
tests/interaction/
  test_interaction_example.cpp           # fake Clock/RecordingSink + 行为/类型断言
```

依赖方向固定为：

```mermaid
flowchart LR
    view["View（src/extension 或下游适配器）"] --> controller["Controller"]
    controller --> app["Application"]
    app --> ports["公开端口 / 领域"]
    app -.->|输出纯值| vm["ViewModel（Controller/View 只读）"]
```

- **View** 留在 `src/extension/extension.cpp` 或下游自己的 `src/extension/`：
  负责 SDK 回调/native 参数翻译、把 ViewModel 渲染为 Pawn cell/控制台输出，并把
  外部输入交给 Controller。`interaction/` 不 include SDK，也不直接产出 Pawn 输出。
- **Controller** 只做输入 → Application 调用；无业务规则、无引擎访问、无渲染。
- **Application** 只依赖 `include/template_ext/` 公开端口（如 `Clock&`、
  `TaskExecutor&`、`EventSink&`、`EngineBinding&`、`EngineIngress&`）与自身接口；
  不 include `src/**` 私有头、`include/extension/**`、适配器实现头、SDK/hook/
  spdlog/engine 头，不直接创建线程或触碰引擎。
- **ViewModel** 是 Application 输出的纯值：只含字符串/数值/布尔/枚举，无指针、
  回调、引擎句柄或内核类型；Controller/View 只读。
- 内核零 MVC：`include/template_ext/`、`src/base/`、`src/isa/`、`src/platform/`、
  `src/runtime/`、`src/binding/`、`src/extension/` 不 include、不链接、不提供 MVC
  基类。

## 3. 最小示例契约（示例性质，非产品功能）

| 类型/函数 | 签名/字段 | 说明 |
|---|---|---|
| `StatusViewModel` | `struct { bool ready = false; std::string summary; }` | 纯值；测试用 `static_assert` 锁定成员类型为 `bool`/`std::string` |
| `StatusApplication` | `StatusApplication(Clock&, EventSink&) noexcept`；`Result<StatusViewModel> Refresh() const` | 读取注入的 `Clock::Now()`（毫秒计数作为 `TraceEvent::value`），经 `EventSink::Publish` 发布 `TraceEvent{"interaction.status.refresh", ticks, summary}`，返回 `{ready=true, summary="status ready"}`；不触碰 SDK/线程/引擎 |
| `StatusController` | `explicit StatusController(const StatusApplication&) noexcept`；`Result<StatusViewModel> Handle() const` | 只转发一次 `Application::Refresh()`，不加规则 |
| `interaction::example::RunStatusExample` | `Result<StatusViewModel> RunStatusExample(Clock&, EventSink&)` | 仅演示接线，编译进 opt-in 测试 target |

注入的 `Clock&`、`EventSink&` 与 `const StatusApplication&` 都是借用引用，调用方
必须保证其寿命长于持有对象；构造函数参数带 `STRICT_LIFETIME_CAPTURE_BY_THIS`。

## 4. 启用方式与默认行为

- CMake 选项 `TEMPLATE_BUILD_INTERACTION` 默认 `OFF`。仅当 `BUILD_TESTING=ON` 且
  `TEMPLATE_BUILD_INTERACTION=ON` 时定义测试目标 `template_interaction_tests` 与
  CTest `interaction_example`。
- `template_interaction_tests` 只编译
  `tests/interaction/test_interaction_example.cpp` 与
  `interaction/example/status_example.cpp`，链接 `template_contracts`，并应用
  strict warning/bounds 设置。
- 不创建 `template_interaction` 等生产库 target；不进入 `template_runtime`/
  `template_ext`/`template_binding`，不进入发布包，默认构建与 CTest 行为不变。
- `cmake/TemplateChecks.cmake` 通过 `if(TARGET ...)` 守卫登记可选测试目标，默认
  OFF 时不参与 `check_all`。

启用可选测试：

```bash
cmake -S . -B build-interaction -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DCMAKE_BUILD_TYPE=Release -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DBUILD_TESTING=ON -DTEMPLATE_BUILD_BENCH=OFF \
  -DTEMPLATE_BUILD_INTERACTION=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build-interaction --target template_interaction_tests -j
ctest --test-dir build-interaction -R interaction_example --output-on-failure
```

## 5. R5 守卫（`scripts/check_module_boundaries.py`）

R5 与其他边界规则一样默认运行并进入 `--self-test`：

1. **禁止上层进入内核/适配器/普通测试**：`include/**`、`src/**`、`tests/**`
   （除 `tests/interaction/**` 外）不得 include `interaction/` 头（含
   `../interaction/...`、`/interaction/` 片段）；`interaction/**` 与
   `tests/interaction/**` 例外。
2. **上层只允许公开端口与标准库**：`interaction/**` 与 `tests/interaction/**`
   的每个 include 必须是自身 `interaction/...` 头、公开的
   `template_ext/<port>.h|.hpp`（禁止 `async_log.h`、`worker_pool.h`、
   `system_clock.h`、`sourcemod_paths.h`、`template_ext/extension/**` 等具体实现/
   适配器入口），或允许的标准库头；禁止线程/文件系统头、`src/**`、
   `include/extension/**`、SDK/engine/hook/spdlog 头。
3. **符号扫描**：对 `interaction/**` 与 `tests/interaction/**` 剥离注释后检查
   engine/hook/SDK/spdlog 符号与裸线程类型。
4. **CMake target/链接/源/包含路径**：任何 `add_library` 不得产出 interaction
   库 target；只有 `template_interaction_tests` 可编译 `interaction/**` 源；任何
   其他 target 不得链接或暴露 `interaction` include 路径。
5. **元数据/覆盖率**：`interaction` 在 `MODULE-OWNERS.json` 中独立归属，由
   `tests/**` 覆盖 `tests/interaction/**`；`CODEOWNERS` 与
   `docs/architecture/TIDY-COVERAGE.json` 保持同步。host tidy 通过
   `optional_targets`/`optional_files` 覆盖可选的
   `template_interaction_tests` 与相应两个 TU：默认 OFF 时允许缺席，显式 ON 时
   纳入同一 `check_tidy_host` 校验；默认清单不把它列为必需项。

## 6. 非目标与已知边界

- 不新增 Storage/HTTP/FS/Ownership 端口或空壳 target；不伪造业务/真实 UI 命令；
  不改变核心语义或引入游戏规则。
- 不宣称 C++ 零悬垂或形式化 refinement：借用寿命由 `STRICT_*` 标注与调用方
  负责，单测只覆盖示例端口注入与值语义。
- 未验证 Windows；示例层是 header-only C++20 + 标准库，但未在 Windows 构建。
- 未在真实 SourceMod 服务器加载：本层没有生产 target，也不改变 `template_ext`
  的产物或行为。
