# AGENTS.md

本仓是 **SourceMod C++ 扩展模板**，供后续扩展复用（32/64 位、L4D2 与其他 SM 游戏）。修改前先读 `docs/ISA.md`、`docs/ABI.md` 与 `README.md`；接引擎/SDKHooks 前读 `docs/ADAPTER.md`。

## 快速命令

标准开发镜像（推荐；与 CI 相同）：

```bash
docker pull ghcr.io/icecream8086/sourcemod-cpp-ext-template:main
bash scripts/dev-shell.sh           # 仓库挂载在 /work
# 容器内：
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
```

只有修改工具链时才本地重建镜像：

```bash
bash scripts/build-dev-image.sh     # localhost/sm-cpp-dev:23
IMAGE=localhost/sm-cpp-dev:23 bash scripts/dev-shell.sh
```

宿主机直连（严格模式是标准构建；必须装 `clang++-strict`，否则 configure 直接失败）：

```bash
# 标准 preset 矩阵（CMake >= 3.25；默认 CMAKE_BUILD_TYPE=RelWithDebInfo）
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
cmake --build build/linux-release --target check_all -j

# 纯 SourcePawn .smx 插件（独立于 C++ 扩展 DAG；不要提交 .smx）
python3 scripts/smx_tool.py build plugins/hello
for p in linux-32 linux-sanitize linux-sanitize-32 linux-lifetime-full linux-noavx; do
  cmake --preset "$p" && cmake --build --preset "$p" -j && ctest --preset "$p"
done

# Windows host 构建并运行 CTest（原生 Windows runner）
cmake --preset windows-host-release
cmake --build --preset windows-host-release
ctest --preset windows-host-release --output-on-failure

# Windows L4D2 32 位功能构建（需 SourceMod 1.12 + HL2SDK L4D2，导出 DLL + autoload）
cmake --preset windows-l4d2-32
cmake --build --preset windows-l4d2-32 --target template_ext check_package

python3 -m pip install z3-solver
cmake --build build/linux-release --target verify

# L4D2 强制 strict profile（默认即 clang++-strict + C++20；显式指定可覆盖）
cmake -S . -B build-strict \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/clang-strict.cmake \
  -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build build-strict -j && ctest --test-dir build-strict --output-on-failure
```

Lifetime safety（固定 Clang 23 + `-Wlifetime-safety`；wrapper 不支持就直接失败，
不再静默跳过；完整启用 LLVM 23 能力见 `docs/LLVM23-PLAYBOOK.md`，约定与边界见
`docs/TOOLCHAIN-MATRIX.md`）：

```bash
bash scripts/check-lifetime.sh
```

扩展目标（需要 SM/HL2 SDK；只有定义 SMEXT_CONF_METAMOD 的扩展才需要 MM SDK）：

```bash
# 32 位 L4D2（SDK 自行挂载）
export SM_SDK_DIR=... HL2SDK_DIR=...
cmake --preset extension-l4d2-32
# 若扩展定义 SMEXT_CONF_METAMOD，再加 -DMMSOURCE_DIR=... -DTEMPLATE_EXT_NEEDS_METAMOD=ON
cmake --build --preset extension-l4d2-32 --target template_ext check_glibc check_abi check_package

# 64 位（base 不含 SDK；先构建 SDK 层，再在 SDK 镜像内构建）
bash scripts/build-sdk-image.sh
podman run --rm -it -v "$PWD:/work" -w /work localhost/sm-cpp-sdk:cs2-64 bash
export SM_SDK_DIR=/opt/sdk64/sourcemod HL2SDK_DIR=/opt/sdk64/hl2sdk
cmake --preset extension-cs2-64
cmake --build --preset extension-cs2-64 --target template_ext check_glibc check_abi check_package
# EngineBinding 变体：cmake --preset extension-cs2-64-binding
```

L4D2 服务器是 SM 1.12：用 1.12 头文件并设 `-DTEMPLATE_SM_API_MAX=8`；
C++ 标准固定为 20（`TEMPLATE_CXX_STANDARD` 只接受 20；17 在配置阶段拒绝；
GCC12 + HL2SDK 有已知 ill-formed 构造，用 clang）；
master 头文件会生成 extension API 11，服务器直接拒载。

## 架构约束（内核式边界）

完整说明见 `docs/ARCHITECTURE.md`。目标图：
`template_contracts`（零依赖端口）→ `template_base`（ISA 内核）；
`template_platform` / `template_async_log` / `template_binding` 是适配器；
`template_runtime` 只做测试/扩展聚合；`template_ext` 通过 `template_runtime` 组合。

1. 内核/应用代码只依赖端口头（`result.h`、`clock.h`、`executor.h`、
   `event_sink.h`、`distance.h`），不 include `system_clock.h`、
   `worker_pool.h`、`async_log.h`，更不 include spdlog / SourceMod SDK；
2. `template_base` 不得链接 `template_async_log`、`template_platform`、
   `template_ext` 或 `template_runtime`；`template_contracts` 保持零 link 依赖；
3. 具体工厂（`DetectCpuFeatures`、`DefaultDistanceBatchFn`）只在
   `src/dispatch.cpp` 与 `src/extension/composition_root.cpp` 调用；
   `src/extension/extension.cpp` 只做 SDK 回调/native 翻译；
4. `include/template_ext/` 是内核公共头；只依赖 SDK 的头
   （`native_args.h`）放 `include/extension/template_ext/extension/`，
   仅 `template_ext` 的私有 include 路径包含 `include/extension`；
5. 新代码可失败 API 返回 `Result<T>`，错误用 `ErrorKind`；执行走
   `TaskExecutor`，诊断走 `EventSink`；不要新增 `bool + out string`、
   裸线程或私有日志通道；
6. 改 include/link 边界时同步更新 `scripts/check_module_boundaries.py`
   及其 `--self-test`，不要只加 allowlist 绕过。
7. **RAII/生命周期**：引用、回调要存入 `*this` 的构造/方法标
   `STRICT_LIFETIME_CAPTURE_BY_THIS`；返回引用/指针且寿命依赖入参/`*this`
   标 `STRICT_LIFETIMEBOUND`；仅调用期间借用的指针标 `STRICT_NOESCAPE`。
   宏统一来自 `template_ext/lifetime.hpp`（旧 `strict/lifetime.hpp` 只转发）。
   多步获取资源用 `template_ext::MakeScopeExit` 做回滚，成功后再 `Release()`；
   析构/回调清理回调必须 `noexcept`。`WorkerPool`、`AsyncLog`、`EngineBinding`
   的析构必须自行关闭/注销，卸载路径可重入。
8. **引擎交互**：唯一端口是 `EngineBinding`（`include/template_ext/engine_binding.h`）。
   只有 `src/binding/` 可以 include SDK/engine 头或引用 `playerhelpers` /
   `g_pCVar` / `ICvar` / `ConVar` / `gameconfs` / `FindVar` / timer 等引擎符号；
   `src/extension` 只保留 `SDK_OnLoad`/native 胶水和组合根构造，不得直接碰引擎全局。
   `Status().verified == false` 或 capability 为 false 时必须 fail-closed。
   `src/binding/build_info.h` 是私有低层辅助，业务不得直接 include。
   需要 SafetyHook/Zydis 时用 `scripts/build-hook-sdk-image.sh` 构建可选的
   `localhost/sm-cpp-hook-sdk:23` wheel 层，并传 `-DTEMPLATE_EXT_HOOK_SDK=ON`；
   不要手搓指令重定位器，也不要把脚本/二进制从镜像漏进业务 include 路径。
9. SDK/engine 回调边界捕获异常并调用 `IgnoreCaughtException()`（不是空 catch）；
   回调不得让异常穿进 SourceMod/引擎/worker 线程。

架构门禁已注册进 CTest：`template_module_boundaries` 与
`template_architecture_self_test`；`ctest` 必须全过。

### 可选运行时层

- `template_protocol` 只依赖标准库与 `template_contracts`；`template_hot`
  只依赖 `template_contracts`/`template_protocol`，只允许由测试和基准 target
  消费，不得链接进 `template_runtime`/`template_ext`/`template_binding`。
- `template_ingress` 的 Sink/Provider 只在边界接触引擎或 SDK；业务只使用
  `EngineIngress` 公共端口与 `IngressEvent`/租约。热 handler、observer 和
  timer 回调不得分配、格式化字符串、抛异常或保存引擎指针。细节见
  `docs/ENGINE-INGRESS.md` 与 `docs/architecture/PHASE4-HOT-API.md`。
- SafetyHook/Zydis 与 L4D2 reference binding 都是显式 opt-in：配置
  `-DTEMPLATE_EXT_HOOK_SDK=ON` 并设置 `TEMPLATE_HOOK_SDK_DIR` 指向包含
  `include/safetyhook.hpp`、`include/Zydis.h` 及当前架构静态库的目录。
  `template_l4d2_reference` 仅用于 Linux 32 位参考路径，不进入默认扩展。
- `interaction/` 是可选的 MVC 示例层，默认 OFF，只由
  `TEMPLATE_BUILD_INTERACTION=ON` 的测试 target 编译；内核、适配器和绑定
  不得 include 或链接它。规则见 `docs/architecture/INTERACTION-LAYER.md`。
- 改动协议/ingress/热路径的公共头、CMake target、tidy 覆盖或所有权元数据时，
  同步运行 `python3 scripts/check_module_boundaries.py`、`--self-test` 与
  `--owners`；门禁数据位于 `docs/architecture/`。

GitHub Actions：`ci.yml` 用 actionlint 后并行运行 Linux host 测试、Linux
扩展、Windows host 测试、Windows L4D2 扩展与 SMX 作业，再由
`package-extensions.yml` 打包并生成 SHA256SUMS；`architecture.yml` 独立负责
边界/Z3/clang-tidy（`ci.yml` 不再重复 tidy/Z3，只保留 `check_isa` 与
presets/QEMU 矩阵）；`release.yml` 通过手动 workflow_dispatch 统一发布扩展包与
SMX 包（要求 verified commit、校验 checksum）。扩展包目录 root 在
`packaging/extension-layout.json` 配置，插件包目录在
`plugins/<name>/plugin.json` 配置；workflow 不硬编码游戏目录。

## 不允许做的事

1. **不要**加全局 `-mavx2` / `-march=native`（CMake 拦截显式 flag；发行版默认可能仍是 x86-64-v3，发布构建请用目标基线工具链）；
2. **不要**在业务代码直接调用 `DistanceBatchAVX2` 等 ISA 函数——只能通过 `SelectDistanceBatchFn`；
3. **不要**删除标量实现或让它与 ISA 版本不一致；
4. **不要**写"假定输入一定合法"的 API：新原语用 `std::span` 接收缓冲区，必须返回 `bool` 并用 `Valid*` 守卫 span 长度/乘法溢出；
5. **不要**跳过 smoke / sanitizer / verify 就提交；
6. **不要**在热路径里反复 `cpuid`/`xgetbv`——用 `Default<Primitive>Fn()` 缓存；
7. **不要**假定 32 位或 64 位——用 `TEMPLATE_ARCH` + `size_t`/`uintptr_t`，native、32 位与 64 位构建都跑；
8. **L4D2 扩展必须过 `docs/COVENANT-L4D2.md`**：`clang++-strict`、`STRICT_LIFETIMEBOUND`、EntRef、BuildID 校验、交付带数字；
9. **不要**在游戏线程直接使用同步日志（`spdlog::info`、直接文件 `fopen/fprintf`）；需要文件日志用 `template_ext::AsyncLog`，worker 不调 SM/引擎 API，见 `docs/ASYNC-LOGGING.md`；
10. **不要**硬编码引擎偏移/指针解引用；业务只依赖 `EngineBinding` 端口，具体 SDK/engine/签名/回调/校验全部放 `src/binding/`；`src/binding/build_info.h` 的 build-id 校验只在绑定内部使用，未知 build/接口缺失必须保持 fail-closed；见 `docs/ENGINE-SAFETY.md`；
11. **不要**用 GCC 做门禁或发布构建——模板只支持 Clang 23 strict；GCC 配置时会告警，且没有 lifetime/bounds 检查；
12. **不要**把引用/回调存进长寿命对象却不加 `STRICT_LIFETIME_CAPTURE_BY_THIS`；不要在析构/`SDK_OnUnload` 里让异常或裸 `join()` 逃逸；不要用空 catch 吞异常（用 `IgnoreCaughtException()`）；

## 新增原语 / ISA 变体

1. 在 `include/<ext>/` 写契约（SoA 优先）+ 编译期 `static_assert`（float 宽度、指针宽度）；
2. 定义 `Valid<Primitive>`（span 长度、`count * stride` 溢出）并让实现返回 `bool`；
3. `src/base/isa/` 写标量参考实现；
4. `src/isa/<isa>/` 写变体，函数加 `__attribute__((target("<isa>"), noinline))`；
5. `src/dispatch.cpp` 增加检测（CPUID/XCR0）与选择（force scalar 最高优先级），并提供缓存的 `Default*Fn()`；
6. `verify/verify_dispatch.py`（L3）与 `verify_completeness.py`（L4）同步；
7. `verify/verify_<primitive>.py` 增加 L2 证明；
8. `tests/smoke_*.cpp` 增加边界/不支持路径/null/溢出用例；
9. 更新 `docs/ISA.md` 特性表与 `third_party/README.md`。

## 完成定义（DoD）

- [ ] 标量 + ISA 两个实现，结果一致（count=0/奇数/批量边界/非对齐/NaN/Inf）
- [ ] 非法输入返回 `false`，不崩（空 span、超大 count）
- [ ] `ctest -L smoke` 通过（含 `gtest_smoke`；gtest/gmock 仅测试，不进扩展）
- [ ] `ctest` 通过（含 `template_module_boundaries`、`template_architecture_self_test`、
      `third_party_manifest`、`scope_exit` 与 `worker_pool`；共 14 项）
- [ ] `cmake --build build/linux-release --target check_all -j` 通过
- [ ] Windows host 在原生 Windows runner 构建并通过 `ctest`；Windows 改动时 `windows-l4d2-32` 构建并通过 `check_package`（PE/CRT/导出/autoload），主要功能测试在 Linux
- [ ] `ctest`（sanitizer 构建）通过
- [ ] `async_log` test 通过，且 worker 只做 sink、不调 SM/引擎 API
- [ ] `cmake --build build/linux-release --target verify` 通过（L1–L4）
- [ ] `TEMPLATE_ARCH=32` 与 native 构建都通过
- [ ] L4D2 扩展通过 `docs/COVENANT-L4D2.md` 的 strict profile（`clang++-strict` + `ctest`）
- [ ] `bash scripts/check-lifetime.sh` 通过（Clang 23 strict 镜像）
- [ ] 项目源码与 tests 在 `-Wunsafe-buffer-usage` 下编译通过（vendored/SDK 头保持 `-isystem`）
- [ ] `TEMPLATE_DISABLE_AVX2=ON` 构建通过
- [ ] 扩展目标 `check_glibc`、`check_abi`、`check_package` 通过（如构建；32 位 L4D2 与 64 位 CS2 都跑）
- [ ] 如启用 `TEMPLATE_EXT_ENGINE_BINDING=ON`：`template_binding` 编译/链接通过，`check_abi`/`check_package` 通过，`Status().verified` 与 capability 如实、接口缺失 fail-closed
- [ ] 字符串 native 使用 `NativeString`，`check_native_abi.sh` 通过
- [ ] 引擎数据经 gamedata + build id 门禁，`scripts/check_engine_access.sh` 通过
- [ ] 新增引用/回调/句柄按 RAII 与 `lifetime.hpp` 标注；析构和卸载顺序可重入且不泄漏
- [ ] `TEMPLATE_ABI_UND_SYMBOL_PATTERN` 已填本项目命名空间，且无项目内部 UND 符号
- [ ] 扩展不引用全局 `engine`；需要时用 `CreateInterface(INTERFACEVERSION_VENGINESERVER)`
- [ ] 发布包包含 `<name>.autoload`（否则插件先加载会报 Native not found）
- [ ] 可选 SDK 接口宏（`SMEXT_ENABLE_*`）写在 `src/smsdk_config.h`，不写在 `extension.cpp`
- [ ] 发布前做过一次真实 srcds 加载（`sm exts list` 无 `<FAILED>`）
- [ ] 日志能看出探测结果与实际选择
- [ ] 文档/AGENTS 同步

## 常见坑

- 用 `-march=native` 编整个扩展 → 老 CPU `SIGILL`；
- 只测自己的 AVX2 机器 → unsupported 分支没走到；
- 把 AVX2 函数放进公共头文件 → 用户会直接调用；
- 改了选择规则但没改 Z3 模型 → 证明与代码脱节；
- 32 位下用 `size_t` 以外的宽度算 `count * 3` → 溢出；
- 引入非 header-only 轮子 → 新增 `.so`/GLIBC 符号。
- 内核 target 直接 include spdlog / SDK 头 → 边界脚本与 CI 直接拒绝。
- 在 worker/engine 回调里让异常逃逸 → 触发 `std::terminate` 或穿进引擎；边界 catch 后调用 `IgnoreCaughtException()`。
- 多步注册中途失败留下半套 listener/hook → 用 `ScopeExit` 回滚，成功后才 `Release()`。
- 回调里捕获局部变量引用、对象已析构仍被调用 → 构造/订阅处标 `STRICT_LIFETIME_CAPTURE_BY_THIS`，并让订阅对象在析构时注销。

## Native 字符串参数（2026-12-01）

`char[]` native 参数是 SourcePawn 本地地址，**禁止** `reinterpret_cast<char *>(params[N])`；
统一用 `template_ext::NativeString(context, params[N])`（内部 `LocalToPhysAddr`）。
`scripts/check_native_abi.sh` 会扫描并拒绝直接强转，`check_package` 已包含该检查。
