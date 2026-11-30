# 工具链矩阵与“隐性约定”

这份文档把之前的隐性约定写清楚：**lifetime safety 在 Fedora/clang 21 上跑，发布二进制在
Debian 12/clang 14 上构建；两者是同一份源码。**

## 版本

| 用途 | 镜像 | 编译器 | GLIBC 上限 |
|---|---|---|---|
| 发布包 | `sm-cc-strict-debian12:3` | clang 14.0.6 / GCC 12.2 | 2.36 |
| Lifetime safety 门禁 | `sm-cc-strict:3` | clang 21.1.8 / GCC 15.3 | 2.38（不用于发布） |

## 各门禁在哪里跑

| 门禁 | Debian 发布 | Fedora |
|---|---|---|
| `-Wall -Wextra -Wpedantic -Werror` | ✅ | ✅ |
| `-Wconversion -Wshadow -Wnon-virtual-dtor`（strict wrapper） | ✅ | ✅ |
| `-Xclang -fexperimental-lifetime-safety` | ❌ clang 14 不认识 | ✅ clang 21 |
| host `ctest` / sanitizer | ✅（手动/CI） | ✅ |
| 扩展 ABI / GLIBC / SDK 符号 | ✅ | ✅ |
| 真实 srcds 加载 | 发布前手动 | — |

## 约定与边界

1. Fedora 的 lifetime 检查是**源码级**分析；同一份源码通过，说明该检查器能发现的生命周期
   问题不存在于代码里，Debian 构建大概率同样安全。
2. 但 clang 14 与 clang 21 **不是同一个分析器**，诊断覆盖和代码生成都可能不同；这是
   “大概率”，不是形式化保证。
3. Debian 发布构建仍必须过 `check_abi` / `check_package`，并保留 host `ctest`；lifetime
   门禁不能替代 ABI、GLIBC 和运行时加载验证。
4. 真实 `sm exts load` / 插件 native 绑定仍然是唯一能证明“能加载”的检查。

## 发布检查清单

```bash
bash scripts/check-lifetime.sh                          # Fedora clang 21
cmake --build build32 --target check_package            # Debian clang 14
# 测试服：sm exts list / sm plugins info
```
