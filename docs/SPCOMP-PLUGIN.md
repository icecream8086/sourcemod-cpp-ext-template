# 构建纯 SourcePawn `.smx` 插件

本仓库同时给出一个最小的纯插件示例：`plugins/hello.sp`。它**不是** C++ 扩展，
不经过 CMake、Clang、HL2SDK 或 `template_ext`；只使用 SourceMod 的 `spcomp64`
和 `scripting/include`。

## 为什么只构建一次

`.smx` 是 SourcePawn 虚拟机字节码，不含 x86/x64 机器码，也不绑定 ELF/PE 或
MSVC/libstdc++ ABI。因此同一份 `.smx` 可由 Linux 版 `spcomp64` 构建后，部署到
Linux 或 Windows 的 SourceMod 服务器。`spcomp64` 的 `64` 指编译器宿主程序的
位宽，不是目标服务器的 CPU 架构。

注意：如果插件显式调用某个平台专属 extension native、假设 Windows 路径分隔符，
或依赖只在某个游戏/系统存在的 native，那么插件**行为**可能不跨平台；这不是
`.smx` 格式本身的问题，应在运行时检测或按项目拆分配置。

## 本地构建

需要 Linux/WSL 环境中的 `bash`、`curl`、`sha256sum` 和 `tar`：

```bash
bash scripts/build-smx.sh plugins/hello.sp dist/plugins/hello.smx
```

脚本会：

1. 下载固定的 SourceMod 1.12 编译器归档（当前 pinned 为
   `sourcemod-1.12.0-git7268-linux.tar.gz`）；
2. 校验归档 SHA-256；
3. 缓存到 `.cache/sourcemod-1.12.0-git7268/`；
4. 调用 `addons/sourcemod/scripting/spcomp64` 编译并输出 `.smx`。

可通过环境变量覆盖：

```bash
SM_ARCHIVE_URL=https://... SM_ARCHIVE_SHA256=<sha256> \
  bash scripts/build-smx.sh plugins/hello.sp dist/plugins/hello.smx
```

更新编译器时同时更新脚本中的默认 URL 和 SHA-256；不要把编译器归档或 `.smx`
提交到 git。

## 纯插件不使用 C++ 扩展构建图

```text
spcomp64（固定版本的外部工具）
        │
        ▼
plugins/hello.sp + SourceMod include
        │
        ▼
dist/plugins/hello.smx   （构建 artifact，跨平台）
```

`.smx` 不进入 `template_contracts → template_base → template_runtime →
template_ext` 的 CMake/链接 DAG。若插件调用扩展 native，只是运行时依赖：

```text
hello.smx ──运行时 native──> template_ext
```

编译期只需要 native 声明的 `.inc` 文件，不要把扩展 `.so/.dll` 链接进插件；
也不要把插件源码或 `.smx` 加入 C++ target。

## GitHub Actions

纯插件在 CI 中是独立的 Linux workflow：

- `.github/workflows/build-smx.yml`：调用 `scripts/build-smx.sh`，上传
  `template-plugin-hello` artifact；
- `.github/workflows/package-smx.yml`：打包为
  `template-plugin-hello.zip`（含 `addons/sourcemod/plugins/hello.smx`、
  README/LICENSE 和 `SHA256SUMS`），上传 `template-plugin-package`；
- `ci.yml` 中的 `plugin` 与 `plugin-package` job 不依赖 C++ 扩展 job，可单独保留；
- `release.yml` 在发布时同时发布插件包与扩展包。

不需要 Windows SMX 编译 job；同一个 `.smx` 已验证可由 Linux `spcomp64` 生成。

## 社区坏习惯与仓库约束

不要把构建产物 `.smx` 直接提交到 git：

- `.gitignore` 忽略 `*.smx`、`dist/`、`*.dll` 等构建输出；
- `ci.yml` 的 `workflows` job 会检查 `git ls-files '*.smx'`，发现已跟踪的 `.smx`
  直接失败；
- 正确交付方式是 GitHub Actions artifact 或 Release asset；
- 源码提交 `plugins/*.sp`、脚本/workflow，发布时由 CI 生成并校验
  `SHA256SUMS`。

## 裁剪 CI

仓库采用“一个能力一个可复用 workflow/job”的结构：

- 只要纯插件：保留 `build-smx.yml`、`package-smx.yml`、`plugin`、
  `plugin-package`；删除扩展 job/workflow 即可；
- 只要 C++ 扩展：保留 `build-linux-extension.yml`、
  `build-windows-extension.yml`、`package-extensions.yml`；删除 plugin 相关
  job/workflow；
- 两者都要：`ci.yml` 的 `plugin`/`plugin-package` 与扩展 job 并列；
  `release.yml` 汇总两类 package。

共享逻辑在 `.github/actions/ensure-dev-image` 和
`.github/actions/setup-clang-cl-23`；扩展构建参数位于对应 reusable workflow 的
`workflow_call.inputs`，默认值保持模板可用。
