# 工具链矩阵与“隐性约定”

这份文档把之前的隐性约定写清楚：**Clang 23 是唯一 strict 门禁**（lifetime
safety + `-Wunsafe-buffer-usage`）；发布二进制仍用 Debian 12 的静态 libstdc++
构建，两者是同一份源码。

完整的 LLVM 23 能力清单、注解案例、负例诊断、`TEMPLATE_LIFETIME_FULL`、
sanitizer/加固 flag 与“不要盲开”的边界见
[`LLVM23-PLAYBOOK.md`](LLVM23-PLAYBOOK.md)。

## 版本

| 用途 | 编译器 | GLIBC 上限 |
|---|---|---|
| 主门禁 / 开发 | **Clang 23**（`clang++-strict`，C++20） | 跟随构建镜像 |
| 发布包 | Debian 12 构建镜像（编译器随镜像；静态 libstdc++） | 2.36 |

- 严格模式是**标准构建方式**：没有 `clang++-strict` 时 configure 直接失败，
  不再静默回退到弱编译器；
- lifetime 检查固定为 `-Wlifetime-safety`；
- strict wrapper 会先探测 `-Wlifetime-safety`，不支持就**直接失败**，
  不再静默跳过；
- strict wrapper 默认带 `-Wfunction-effects`、`-fstack-clash-protection`、
  `-fcf-protection=full`、`-fstack-protector-strong`、`-fstrict-flex-arrays=3`；
- 项目源码与 tests 逐源文件开 `-Wunsafe-buffer-usage`（`template_bounds_enforced`），
  `-Werror` 全开；唯一 SourcePawn `params` 原始读取在 `extension.cpp` 用窄 pragma
  记录；
- `TEMPLATE_SANITIZE=address,undefined` 现在自动加 `-fno-sanitize-recover=all`；
  Release 非 sanitizer 加 `_FORTIFY_SOURCE=3`；
- `TEMPLATE_LIFETIME_FULL=ON` 可选启用 Clang 23 的实验性 lifetime inference +
  TU-end analysis（默认关，已在本模板 host/64 位扩展验证通过）；
- **GCC 不受支持**：配置阶段只告警，且没有 lifetime/bounds 检查；
  门禁与发布一律用 `clang++-strict`；
- 发布镜像的编译器可以更老，但 lifetime/bounds 门禁必须在 Clang 23 上通过。

## 标准镜像

本地与 CI 使用同一个已发布镜像：

```bash
docker pull ghcr.io/icecream8086/sourcemod-cpp-ext-template:main
bash scripts/dev-shell.sh           # 进入 /work，仓库已挂载
```

需要改工具链时才本地重建：

```bash
bash scripts/build-dev-image.sh     # 构建 localhost/sm-cpp-dev:23
IMAGE=localhost/sm-cpp-dev:23 bash scripts/dev-shell.sh
```

镜像固定为 Debian 12 + Clang 23 + 32 位 multilib + compiler-rt（ASan/UBSan
native/`-m32`）+ CMake/Ninja/ccache + z3 + qemu-user；**不内置游戏 SDK**。
需要扩展目标时用 `containers/sdk/Containerfile` 构建单游戏 SDK 层，或挂载
`SM_SDK_DIR` / `HL2SDK_DIR`。细节见 `containers/dev/README.md` 与
`containers/sdk/README.md`。

## 标准构建入口：CMakePresets

构建系统要求 **CMake >= 3.25**，所有本地/CI 标准组合通过
[`CMakePresets.json`](../CMakePresets.json) 进入，不再手写多组 `-D`：

| preset | 用途 |
|---|---|
| `linux-release` | Release host tests（native） |
| `linux-debug` | Debug host tests |
| `linux-32` | 32 位 Release host tests |
| `linux-sanitize` / `linux-sanitize-32` | ASan + UBSan host tests |
| `linux-lifetime-full` | 实验性 lifetime inference + TU analysis |
| `linux-noavx` | 关闭 AVX2 变体，验证 scalar fallback |
| `extension-l4d2-32` / `extension-cs2-64` | 扩展链路（SDK 路径来自环境变量 `SM_SDK_DIR`/`HL2SDK_DIR`/`MMSOURCE_DIR`） |
| `extension-cs2-64-binding` | 64 位扩展 + EngineBinding |
| `windows-host-release` | Windows host-only（clang-cl 23 + Ninja） |
| `windows-l4d2-32` | Windows L4D2 32 位功能构建（clang-cl i686 + `/MT` + HL2SDK Windows libs） |

```bash
cmake --preset linux-release
cmake --build --preset linux-release -j
ctest --preset linux-release
cmake --build build/linux-release --target check_all -j
```

`check_all` 统一运行 host tests、`check_isa`、可用的 Z3 `verify`，以及存在
扩展目标时的 `check_glibc`/`check_abi`/`check_package`。

## 构建选项与默认行为

- 单配置生成器未指定 `CMAKE_BUILD_TYPE` 时默认 `RelWithDebInfo`；presets 显式指定；
- 标准测试开关是 `BUILD_TESTING`（`include(CTest)`）；旧的
  `TEMPLATE_BUILD_TESTS` 只作为带弃用警告的兼容别名；
- `TEMPLATE_CXX_STANDARD` 只支持 `20`；代码依赖 `std::jthread`/`std::span`/
  `std::expected`，传入 17 会在配置阶段直接失败；
- `TEMPLATE_WERROR=OFF` 会在所有项目目标上追加 `-Wno-error`（位于 strict
  wrapper 的 `-Werror` 之后），确实是有效开关；第三方 gtest/bench 仍保持
  `-Wno-error`；
- `TEMPLATE_SANITIZE` 只接受模块中登记的支持项；与静态 libstdc++ 冲突时仍
  自动关闭静态运行时并提示；
- Fortify 使用按配置的 generator expression，支持多配置生成器；
- 全局 ISA 污染检查覆盖 `-march=*`/`-mtune=*`/`-mavx*`/`-msse4*`、`/arch:avx*`
  及 `-Xclang -target-cpu` 等显式形式；逃生门仍是
  `TEMPLATE_ALLOW_UNSAFE_ISA_FLAGS=ON`；
- 架构/ISA/警告选项按项目 target 应用，gtest 只同步架构位宽，不接受项目
  warning/ISA 选项；
- `third_party/manifest.json` 与 `scripts/check_third_party.py` 是依赖清单校验，
  已注册为 CTest `third_party_manifest`；
- `verify` 只在 Python3 可导入 `z3` 时注册；缺 Z3 时配置阶段给出提示。

## Windows 当前边界（原生 host 测试与 32 位 L4D2 功能构建）

CI 并行运行 Linux host 测试、Linux 扩展、Windows host 测试与 Windows
扩展；打包阶段等待两个扩展构建完成。Windows runner 在原生 Windows 上构建
并运行 host CTest，同时构建 L4D2 扩展并执行 `check_package` 产物门禁：

```powershell
# 在 VS 开发者环境（vcvarsall / msvc-dev-cmd）中，PATH 提供 LLVM 23 clang-cl
cmake --preset windows-host-release
cmake --build --preset windows-host-release
ctest --preset windows-host-release --output-on-failure

# Windows L4D2 32 位扩展（需要 SM_SDK_DIR / HL2SDK_DIR 指向 SourceMod 1.12 + L4D2 SDK）
cmake --preset windows-l4d2-32
cmake --build --preset windows-l4d2-32 --target template_ext check_package
```

- 工具链文件：`cmake/toolchains/clang-cl-strict.cmake`；
- GitHub Actions 原生 `windows-2022` runner：`windows-host`（构建并运行
  CTest）与 `windows-extension-l4d2`（构建 `.dll` + `.autoload` 并执行
  `check_package`）；
  `windows-l4d2-32` 使用 clang-cl i686、`/MT` 静态 CRT、pinned SourceMod 1.12
  (`f1a653c`) + HL2SDK L4D2 (`ee978cd`) 的 `lib/public/*.lib`；
- Windows 扩展的 `check_package` 由 `scripts/check_windows_extension.py`
  检查 PE32/i386 DLL、`/MT` 静态 CRT（拒绝 VCRUNTIME/MSVCP/UCRT 动态导入）、
  `KERNEL32.dll` 导入、`GetSMExtAPI` 导出以及相邻的空 `.autoload`；
- Windows 扩展目前只支持 32 位 L4D2（`TEMPLATE_ARCH=32`）；64 位 CS2 Windows、
  `EngineBinding`、hook SDK 尚未支持；host-only 仍要求 `TEMPLATE_ARCH=native`；
- Windows 上 `TEMPLATE_SANITIZE` 尚未支持，传入会明确失败；
- ELF-only 的 `build_info_tests` 与 `check_isa`/扩展 ABI 检查在 Windows 不构建；
- 不依赖 Windows 容器；GitHub Windows runner 是原生 Windows VM。
- `check_package` 验证 PE/CRT/导出/autoload 等静态产物属性；没有真实 Windows
  `srcds` 加载验收。不要把构建或静态门禁通过当成已在游戏运行。

## 各门禁在哪里跑

| 门禁 | Clang 23 |
|---|---|
| `-Wall -Wextra -Wpedantic -Werror` | ✅ |
| `-Wconversion -Wshadow -Wnon-virtual-dtor`（strict wrapper） | ✅ |
| `-Wdangling -Warray-bounds -Wconditional-uninitialized` | ✅ |
| lifetime safety（`-Wlifetime-safety`） | ✅ |
| `-Wunsafe-buffer-usage`（项目源码/tests） | ✅ |
| `-Wfunction-effects`（strict wrapper + CMake 项目 target） | ✅ |
| `-fstack-clash-protection` / `-fcf-protection=full` / Fortify3 | ✅ |
| lifetime inference + TU analysis（`TEMPLATE_LIFETIME_FULL=ON`） | ✅ 可选 |
| host `ctest` / sanitizer | ✅ |
| third_party manifest gate | ✅ |
| 扩展 ABI / GLIBC / SDK 符号 | ✅ |
| Windows 编译（host + L4D2 32 位 `.dll`） | ✅ 原生 `windows-2022` runner |
| Windows 原生 host CTest | ✅ 与 Linux 测试矩阵同源 |
| Windows 扩展 PE/CRT/导出/autoload 门禁（`check_package`） | ✅ |
| Windows 真实 srcds 加载 / EngineBinding / hook / 64 位 CS2 | ❌ 尚未支持或未验证 |
| 真实 srcds 加载 | 发布前手动 |

## 约定与边界

1. lifetime/边界检查是**源码级**分析；同一份源码通过，说明该检查器能发现的
   生命周期与越界问题不存在于项目代码里。
2. 发布构建再跑 ABI/GLIBC 门禁；lifetime 门禁不能替代运行时加载验证。
3. `-Wunsafe-buffer-usage` 只覆盖项目源码；vendored 头（spdlog/fmt、
   nanobench 等）与 SDK 头保持 `-isystem`，不要求也不假装它们干净。
   个别 loader/ABI 边界（`src/binding/build_info.h` 的 ELF note 解析）用局部 pragma
   显式豁免，并在注释里写明原因。
4. 真实 `sm exts load` / 插件 native 绑定仍然是唯一能证明“能加载”的检查。

## 发布检查清单

```bash
cmake --build build/linux-release --target check_all -j     # 统一门禁
bash scripts/check-lifetime.sh                              # 容器内 Clang 23 strict
cmake --preset extension-l4d2-32                           # 32 位扩展（需 SDK）
cmake --build --preset extension-l4d2-32 --target check_package
# 测试服：sm exts list / sm plugins info
```
