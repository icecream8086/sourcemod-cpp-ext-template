# LLVM 23 潜能启用手册

模板的 `clang++-strict` 不只是一个更严格的 `-Wall`。Clang 23 带了一套
源码级安全分析、注解和运行时检查；本文说明**哪些已经默认打开、怎么按需全开、
哪一层负责什么、以及哪些东西不要盲目套到扩展上**。

先记住一条边界：Clang 23 分析的是**项目源码**。SDK/第三方头保持 `-isystem`，
不要求它们干净；运行时 sanitizer 只跑 host 测试，不塞进 release 扩展。

## 1. 默认 strict 已经启用了什么

`scripts/clang-strict.sh`（`clang++-strict`）默认带：

```text
-std=c++20 -Werror
-Wall -Wextra -Wpedantic -Wconversion -Wshadow
-Wnon-virtual-dtor -Woverloaded-virtual
-Wdangling -Wdangling-gsl -Wreturn-stack-address
-Warray-bounds -Warray-bounds-pointer-arithmetic
-Wconditional-uninitialized
-D_GLIBCXX_ASSERTIONS -fstack-protector-strong
-fstack-clash-protection -fcf-protection=full
-fstrict-flex-arrays=3
-Wfunction-effects
-Wlifetime-safety            # 先探测；Clang 23 不支持就直接失败
```

CMake 再按项目 target/源文件补齐：

| CMake 层 | 作用 |
|---|---|
| `template_warnings(target)` | 所有项目 target：`-Werror`、`-Wfunction-effects`；`TEMPLATE_LIFETIME_FULL=ON` 时追加实验性 lifetime 选项 |
| `template_bounds_enforced(...)` | 项目 C++ 源文件（含 tests、binding、`extension.cpp`）：`-Wunsafe-buffer-usage` |
| `TEMPLATE_SANITIZE=address,undefined` | host 编译/链接 `-fsanitize=... -fno-omit-frame-pointer -fno-sanitize-recover=all`；自动改用 shared libstdc++（静态 libstdc++ 与 sanitizer 不兼容） |
| Release 非 sanitizer | Clang/GNU + ELF：`-D_FORTIFY_SOURCE=3` |
| `-DTEMPLATE_EXT_HOOK_SDK=ON` | 仅 `template_binding` 升 C++23 + 链接 SafetyHook/Zydis 静态轮子 |

**只有 `smsdk_ext.cpp` 和 `tests/test_third_party.cpp` 这类第三方/SDK glue 不在
`-Wunsafe-buffer-usage` 集合里。** 项目源码唯一的原始 `cell_t*` 例外是
`src/extension/extension.cpp` 里 SourcePawn native 参数 `params[1..6]`：它已加
null 检查，并用局部 pragma 标记一行区域，注释指向本文。

## 2. 一键跑完整 strict（推荐顺序）

在标准镜像里：

```bash
# 1) host native + 32 位 strict
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DTEMPLATE_BUILD_EXTENSION=OFF
cmake --build build -j && ctest --test-dir build --output-on-failure

cmake -S . -B build32 -DCMAKE_BUILD_TYPE=Release \
  -DTEMPLATE_BUILD_EXTENSION=OFF -DTEMPLATE_ARCH=32
cmake --build build32 -j && ctest --test-dir build32 --output-on-failure

# 2) host ASan + UBSan（L4D2 32 位也跑一遍）
cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Release \
  -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DTEMPLATE_SANITIZE=address,undefined
cmake --build build-san -j && ctest --test-dir build-san --output-on-failure

cmake -S . -B build-san32 -DCMAKE_BUILD_TYPE=Release \
  -DTEMPLATE_BUILD_EXTENSION=OFF -DTEMPLATE_ARCH=32 \
  -DTEMPLATE_SANITIZE=address,undefined
cmake --build build-san32 -j && ctest --test-dir build-san32 --output-on-failure

# 3) disabled-AVX2 + ISA audit
cmake -S . -B build-noavx -DCMAKE_BUILD_TYPE=Release \
  -DTEMPLATE_BUILD_EXTENSION=OFF -DTEMPLATE_DISABLE_AVX2=ON
cmake --build build-noavx -j && ctest --test-dir build-noavx --output-on-failure
cmake --build build-noavx --target check_isa

# 4) Z3 formal checks
cmake --build build --target verify
```

CI 的 `Strict native tests` / `Strict 32-bit tests` / `Sanitizer native + 32-bit` /
`Disable AVX2 + ISA audit` / `Formal checks` 步骤就是这套命令。

## 3. 五类检查的用法与案例

### 3.1 Lifetime safety：`-Wlifetime-safety`

默认开启；典型会命中的写法：

```cpp
const int &DanglingReturn()
{
    int local = 0;
    return local;              // -Wreturn-stack-address
}                              // -Wlifetime-safety-return-stack-addr

std::string_view MakeView()
{
    std::string s = "hello";
    return s;                  // -Wreturn-stack-address / lifetime
}
```

Clang 23 实际错误（strict profile）：

```text
error: reference to stack memory associated with local variable 'local' returned
       [-Werror,-Wreturn-stack-address]
error: stack memory associated with local variable 'local' is returned
       [-Werror,-Wlifetime-safety-return-stack-addr]
```

注解让分析知道生命周期关系，使用方式：

| 场景 | 写法 |
|---|---|
| 返回引用/指针依赖 `*this` 或入参 | 函数末尾 `STRICT_LIFETIMEBOUND` |
| 构造/方法把引用或回调存进 `*this` | 参数末尾 `STRICT_LIFETIME_CAPTURE_BY_THIS` |
| 原始指针只在本次调用内借用 | 参数末尾 `STRICT_NOESCAPE` |
| 纯只读/无锁且不该阻塞/分配 | `STRICT_NONBLOCKING` / `STRICT_NONALLOCATING` |

模板中的真实案例：

```cpp
// include/template_ext/worker_pool.h
WorkerPool(unsigned threads, std::size_t queue_capacity,
           ExceptionHandler exception_handler
               STRICT_LIFETIME_CAPTURE_BY_THIS = {});

[[nodiscard]] CancellationToken &Token() noexcept STRICT_LIFETIMEBOUND
{
    return token_;
}

// include/template_ext/executor.h
void RequestCancel() noexcept STRICT_NONBLOCKING STRICT_NONALLOCATING
{
    cancelled_.store(true, std::memory_order_relaxed);
}

// include/template_ext/engine_binding.h
virtual EngineEventCapabilities WatchEvents(
    EngineEventCallback callback STRICT_LIFETIME_CAPTURE_BY_THIS) = 0;
```

头文件统一 `#include "template_ext/lifetime.hpp"`（旧 `strict/lifetime.hpp`
只是转发）。`STRICT_NOESCAPE` 的生产案例在 `sourcemod-lobby-guard` 的
`ReadRawRequesterIp` / `RawBytesEqual`；模板目前只在规则里保留它，遇到同样
“只借一次”的 SDK helper 再标上。

任何时候不要把 `STRICT_LIFETIME_PERMISSIVE=1` 的降级结果当作通过；它只用于
评估旧代码里已知的 `-Wlifetime-safety-invalidation` 诊断。要严格关闭分析，
使用明确的 `-DCMAKE_CXX_COMPILER=...` 并接受 strict 不再生效的警告。

#### 再进一步：`TEMPLATE_LIFETIME_FULL=ON`

Clang 23 还带两个实验性后端选项（默认关闭，编译更慢）：

```bash
cmake -S . -B build-lifetime-full -DCMAKE_BUILD_TYPE=Release \
  -DTEMPLATE_BUILD_EXTENSION=OFF -DTEMPLATE_LIFETIME_FULL=ON
```

对应 `-Xclang -flifetime-safety-inference -Xclang
-fexperimental-lifetime-safety-tu-analysis`。当前模板已验证能通过；下游代码
若因此出现新的诊断，应修代码或单独记录，不要删掉默认 profile 来掩盖。

### 3.2 Unsafe buffer usage：`-Wunsafe-buffer-usage`

项目源码通过 `template_bounds_enforced(...)` 已默认打开。推荐写法是
`std::span` / `std::array` + `.at()` / 范围 for，而不是指针 + 长度：

```cpp
for (std::size_t i = 0; i < count; ++i)
{
    const float dx = ax[i] - bx[i];   // span 自带边界
}
```

新加源文件时，在 target 后追加：

```cmake
template_bounds_enforced(src/your_module.cpp)
```

确需原始指针（SourcePawn 的 `params`、ELF/loader 结构）时，只允许窄范围
pragma，并写清原因；目前模板只有两处：

- `src/extension/extension.cpp` 的 native 参数读取（已加 null 检查）；
- `src/binding/build_info.h` 的 ELF note 装载数据解析。

不要把 `-Wunsafe-buffer-usage` 塞进 wrapper 的全局默认：Clang 编译器的
CMake ABI 探测源码本身有旧式 C 数组，`-Werror` 会让 configure 直接失败。
CMake 用户无需设置 wrapper 环境；直接运行 `clang++-strict` 的用户才用：

```bash
STRICT_UNSAFE_BUFFER=1 clang++-strict ...   # 同时开 container / libc-call 子警告
```

### 3.3 Function effects：`-Wfunction-effects`

strict wrapper 和 CMake 项目 target 都默认带 `-Wfunction-effects`。被标成
`STRICT_NONBLOCKING` / `STRICT_NONALLOCATING` 的函数里调用未标注的标准库
函数会直接报错，例如：

```text
error: function with 'nonblocking' attribute must not call non-'nonblocking'
       function 'std::chrono::steady_clock::now'
       [-Werror,-Wfunction-effects]
```

所以不要把 `Clock::Now()` 这类实际可能读时钟的函数随手标成
`STRICT_NONBLOCKING`；注解是对调用图的承诺，不是注释。

### 3.4 Sanitizer：host-only 的运行时检查

```bash
cmake -S . -B build-san -DTEMPLATE_BUILD_EXTENSION=OFF \
  -DTEMPLATE_SANITIZE=address,undefined
```

选项会追加 `-fno-sanitize-recover=all`：UBSan 命中后测试进程立即失败，而不是
继续跑。可用 sanitizer 组合取决于 compiler-rt，常见为
`address,undefined`、`integer,undefined`；`thread` 与 ASan 互斥。sanitizer
构建会关闭静态 libstdc++（CMake 会提示），**不要把 sanitizer 链接进 release
扩展**。

### 3.5 编译器加固（默认已在 strict wrapper 内）

```text
-D_GLIBCXX_ASSERTIONS        libstdc++ 容器越界/迭代器断言
-fstack-protector-strong     栈保护
-fstack-clash-protection     大栈帧/栈冲突
-fcf-protection=full         CET（IBT/SHSTK；老 CPU 上为 NOP，CPU 支持才生效）
-fstrict-flex-arrays=3       flexible array 边界
_FORTIFY_SOURCE=3            Release 非 sanitizer 的 libc 检查
```

与扩展 ABI 关系最大的是静态 libstdc++/GLIBC 门禁：加固 flag 不会改变源码
ABI，但 `check_abi` / `check_glibc` / 真实 `sm exts load` 仍是最终验收。

## 4. 可选扩展：clang-tidy、libFuzzer、SafetyHook

- **clang-tidy 23** 已在标准镜像；CMake 加
  `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON` 后按 compile DB 跑，不按 glob。
- **libFuzzer** 是 Clang runtime，不是模板依赖；可在自己的 target 上用
  `-fsanitize=fuzzer,address,undefined`。模板目前未内置 fuzzer target；Z3
  `verify` 和破坏性 smoke 已是默认门禁。
- **SafetyHook + Zydis**：参考 `sourcemod-lobby-guard` 的真实轮子用法，模板提供
  `containers/hooks/Containerfile` 离线层和 `-DTEMPLATE_EXT_HOOK_SDK=ON`：
  只把 `template_binding` 升 C++23 并链接静态库；扩展主体仍 C++20。
  见 `containers/hooks/README.md`。

## 5. 不要盲目“全开”的东西

- 全局 `-march=native` / `-mavx2` / `-mavx512f`：会让老游戏服 `SIGILL`；
  ISA 变体只在函数级 `target(...)` 属性里，模板 CMake 会拒绝全局 flag。
- 全扩展 sanitizer / UBSan：会引入运行时依赖并与静态 libstdc++ 冲突；
  sanitizer 是 host test profile。
- 全扩展 C++23：只有需要 SafetyHook 的 binding TU 用 C++23；其余保持 C++20。
- CFI / LTO / PGO：模板默认不开，游戏扩展的 ABI/插件加载验证成本高；要开须单列
  构建矩阵并过 `check_package`。
- `-Wno-error` 大范围救火：只允许 SDK glue / vendored / 有记录的窄 pragma；
  每一条都要写清边界与原因。
- sanitizer 之外还有运行时/平台限制：源码分析通过不等于真机 `srcds` 可加载。

## 6. 新代码检查清单

- [ ] 新增 `.cpp` 调用 `template_bounds_enforced(...)`；新 target 调 `template_warnings(...)`
- [ ] 把引用/回调存进长寿命对象的参数标 `STRICT_LIFETIME_CAPTURE_BY_THIS`
- [ ] 返回引用/指针依赖 `*this`/入参时标 `STRICT_LIFETIMEBOUND`
- [ ] 热路径 accessor 确认可承诺后才标 `STRICT_NONBLOCKING` / `STRICT_NONALLOCATING`
- [ ] 原始指针只在当前调用内借用时标 `STRICT_NOESCAPE`
- [ ] 新增 SDK/第三方头走 `SYSTEM include`，不要用全局 `-Wno-error` 掩盖
- [ ] host native/32、ASan/UBSan、disabled-AVX2、formal checks、扩展 ABI 都跑
- [ ] 如启用 `TEMPLATE_LIFETIME_FULL=ON` / SafetyHook，单独记录结果与限制
