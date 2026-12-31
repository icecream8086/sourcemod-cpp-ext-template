# interaction/：可选 MVC 上层 ADR

`interaction/` 是可选的交互层示例，默认 OFF，不构建、不链接任何生产 target。
守卫与边界细节见 [`docs/architecture/INTERACTION-LAYER.md`](../docs/architecture/INTERACTION-LAYER.md)。

## 决策（ADR）

**背景**：模板没有预置的业务 UI；`src/extension/extension.cpp` 是 SourceMod 适配器，
负责 SDK 回调、native 参数翻译和生命周期胶水。把 Controller/Application/ViewModel
提前放进内核、`template_contracts` 或 `src/extension/` 会制造无人消费的 API 面，
把可选模式强加给所有下游，或让 SDK 胶水与交互编排耦合。

**决策**：保留独立的可选顶层 `interaction/`，只提供边界说明与最小示例骨架：

- `TEMPLATE_BUILD_INTERACTION` 默认 `OFF`，默认不配置、编译或注册任何
  interaction 测试/target；
- 不新增生产库 target，不进入 `template_runtime`、`template_ext`、
  `template_binding` 的链接线，也不进入发布包；
- 骨架仅由 `tests/interaction/**` 在 `TEMPLATE_BUILD_INTERACTION=ON` 时直接编译，
  用于证明依赖方向与端口边界；
- R5 静态守卫默认生效，并由 `scripts/check_module_boundaries.py --self-test`
  覆盖正反例。

**后果**：没有真实消费方时零生产影响；未来下游确有交互需求时，按采用门槛在
`interaction/` 中实现真实用例并自行登记 target；模板不为下游预造业务。

## 何时才需要 MVC（采用门槛）

只有同时满足以下条件，才应把交互逻辑落到 `interaction/`：

1. 存在用户可见的状态/命令面/观察输出（不是单个 native 的简单翻译），且有至少
   两个外部交互入口（例如 Pawn native + 控制台命令/管理回调）或至少两个视图
   （聊天/控制台/菜单）；
2. Application/ViewModel 有可独立测试的编排或展示逻辑，不依赖 SourceMod 运行时
   即可验证；
3. 已确认这些逻辑不属于内核、协议或绑定职责；继续放进
   `src/extension/extension.cpp` 会让该文件同时承担 SDK 翻译、业务编排与展示。

不满足时不要实现 MVC：单个 native 的翻译仍直接留在 `extension.cpp`。

## 依赖方向与分层职责

```mermaid
flowchart TD
    view["View（src/extension/... 或下游自己的 src/extension）"] -->|调用 / 读取| controller["Controller（外部输入 → Application 调用）<br/>无 SDK、无业务规则、无渲染"]
    controller --> app["Application（用例编排）<br/>只依赖 include/template_ext/ 公开端口与领域"]
    app --> ports["公开端口 / 领域<br/>Clock、EventSink、TaskExecutor、EngineBinding、EngineIngress…"]
    app -.->|输出纯值| vm["ViewModel（Controller/View 只读）"]
```

ViewModel 是 Application 的输出值（纯值），Controller/View 只读。

- **View** 仍由 `src/extension/extension.cpp` 或下游自己的 `src/extension/` 承担；
  `interaction/` 不 include SDK、不直接产出 Pawn 输出。
- **Controller**（`interaction/controller/`）：外部输入 → 调用 Application；不放
  业务规则，不访问引擎/SDK/全局状态，不做渲染。
- **Application**（`interaction/application/`）：用例编排；只依赖
  `include/template_ext/` 公开端口与自身领域接口；不 include `src/**`、
  `include/extension/**`、适配器实现头、SDK/hook/spdlog/engine 头。
- **ViewModel**（`interaction/viewmodel/`）：纯值展示状态，只有字符串/数值/布尔/
  枚举；不含指针、回调、引擎句柄或内核类型；由 Application 生成，Controller/View
  只读。
- **与 `extension.cpp` 的分工**：`extension.cpp` 仍只做 SDK 回调/native 翻译、
  生命周期与组合根装配；用例编排归 Application，输入翻译归 Controller，展示输出
  归 View。

**禁止反向依赖**：`include/template_ext/`、`src/base/`、`src/isa/`、
`src/platform/`、`src/runtime/`、`src/binding/`、`src/extension/` 不得 include
或链接 `interaction/`；内核、协议、平台、绑定与扩展不提供 MVC 基类。该边界由
R5 与 `--self-test` 强制。

## 目录与最小示例边界

```text
interaction/
  README.md                              # 本 ADR
  application/status_application.h       # StatusApplication(Clock&, EventSink&)
  viewmodel/status_view_model.h          # StatusViewModel{bool ready; std::string summary;}
  controller/status_controller.h         # StatusController(const StatusApplication&)
  example/                               # 仅 tests/interaction 直接编译的最小接线示例
    status_example.h / status_example.cpp
tests/interaction/test_interaction_example.cpp   # fake Clock/RecordingSink + 行为/类型断言
```

示例 API（示例性质，非产品功能）：

- `StatusViewModel{ready, summary}`：纯值，仅 `bool` + `std::string`；
- `StatusApplication(Clock&, EventSink&)::Refresh() -> Result<StatusViewModel>`：读取
  注入的 `Clock::Now()`（转成毫秒计数作为示例 `TraceEvent::value`），通过
  `EventSink` 发布一条 `TraceEvent{"interaction.status.refresh", ticks, summary}`，
  返回 `{ready=true, summary="status ready"}`；不触碰 SDK/线程/引擎；
- `StatusController(const StatusApplication&)::Handle() -> Result<StatusViewModel>`：
  转发一次 `Application::Refresh()`，不添加规则；
- `interaction::example::RunStatusExample(Clock&, EventSink&)` 只展示接线方式；
- 注入引用由调用方持有且必须长于被注入对象；构造函数参数带
  `STRICT_LIFETIME_CAPTURE_BY_THIS`。

下游真正采用时，把示例替换成真实用例并自行登记 target/owner/coverage；模板不
默认链接、不打包、不修改扩展行为。

## 构建与测试（默认 OFF，显式开启）

默认构建与 CTest 不包含本目录。单独验证骨架时，显式开启可选目标：

```bash
cmake -S . -B build-interaction -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DCMAKE_BUILD_TYPE=Release -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DBUILD_TESTING=ON -DTEMPLATE_BUILD_BENCH=OFF \
  -DTEMPLATE_BUILD_INTERACTION=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build-interaction --target template_interaction_tests -j
ctest --test-dir build-interaction -R interaction_example --output-on-failure
```

- 该 target 仅直接编译 `tests/interaction/test_interaction_example.cpp` 与
  `interaction/example/status_example.cpp`，只链接 `template_contracts`；仓库根
  作为示例 `#include "interaction/..."` 的私有 include 路径；
- 不创建 interaction 库 target，不进入 `template_runtime`/`template_ext` 或发布包；
- 守卫自测：

```bash
python3 scripts/check_module_boundaries.py
python3 scripts/check_module_boundaries.py --self-test
python3 scripts/check_module_boundaries.py --owners
python3 scripts/check_third_party.py
```

- 覆盖说明：`tests/interaction/**` 是默认 OFF 的示例测试；在
  `docs/architecture/TIDY-COVERAGE.json` 中通过 `host.optional_targets`/
  `optional_files` 覆盖，默认 OFF 时允许缺席，显式开启后纳入同一
  `check_tidy_host` 校验。

## 非目标

- 不在 `template_contracts`/`template_base`/`template_platform`/
  `template_runtime`/`template_ext` 中放 MVC 基类、Controller/ViewModel 框架或
  空壳 target；
- 不新增 Storage/HTTP/FS/Ownership 端口，不预造领域/业务；
- 不默认构建/链接/打包 `interaction/`，不改变默认构建产物或扩展行为；
- 不把 View 移出 `src/extension`，不在 `interaction/` 里 include SDK 或直接输出
  Pawn cell。
