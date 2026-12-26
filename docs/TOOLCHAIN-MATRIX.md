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
docker pull ghcr.io/icecream8086/sourcemod-cpp-ext-template:alpha-0.0.1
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
| 扩展 ABI / GLIBC / SDK 符号 | ✅ |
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
bash scripts/check-lifetime.sh                          # 容器内 Clang 23 strict
cmake --build build32 --target check_package            # 32 位扩展 + ABI/GLIBC
# 测试服：sm exts list / sm plugins info
```
