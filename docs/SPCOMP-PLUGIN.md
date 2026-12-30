# 纯 SourcePawn `.smx` 插件：构建、打包与发布

本仓库给出一个最小的纯插件示例：`plugins/hello/hello.sp`。它**不是** C++ 扩展，
不经过 CMake、Clang、HL2SDK 或 `template_ext`；只使用 SourceMod 的 `spcomp64`
和 `scripting/include`。

## 平台无关

`.smx` 是 SourcePawn 虚拟机字节码，不含 x86/x64 机器码，也不绑定 ELF/PE 或
MSVC/libstdc++ ABI。因此同一份 `.smx` 可由 Linux 版 `spcomp64` 构建后，部署到
Linux 或 Windows 的 SourceMod 服务器。`spcomp64` 的 `64` 指编译器宿主程序的
位宽，不是目标服务器的 CPU 架构。

如果插件显式调用平台专属 extension native、假设 Windows 路径分隔符，或依赖只在
某个游戏/系统存在的 native，那么插件**行为**可能不跨平台；这是运行时兼容性，
不是 `.smx` 格式本身的问题。

## 一个插件目录

每个插件用自己的 `plugin.json` 声明构建与发布 layout；workflow 不硬编码游戏目录：

```text
plugins/hello/
├── plugin.json
├── hello.sp
└── readme.txt
```

`plugin.json` 关键字段：

```json
{
  "source": "hello.sp",
  "smx": "hello.smx",
  "artifact": "template-plugin-hello",
  "compiler": {
    "archive_url": "https://sm.alliedmods.net/smdrop/1.12/sourcemod-1.12.0-git7268-linux.tar.gz",
    "archive_sha256": "cddbf9f07df9d25d11359ea81694c3b823e9a83d67bbbb3270fb40bfcf43d9ff"
  },
  "package": {
    "artifact": "template-plugin-package",
    "name": "template-plugin-hello",
    "smx_destination": "install/addons/sourcemod/plugins/hello.smx",
    "files": {
      "readme.txt": "readme.txt",
      "hello.sp": "install/addons/sourcemod/scripting/hello.sp"
    }
  }
}
```

- `artifact`：CI 上传的裸 `.smx` artifact 名；
- `package.artifact`：CI 上传的 zip 包 artifact 名；
- `package.name`：生成的 zip 名（`<name>.zip`）；
- `package.smx_destination`：`.smx` 在 zip 中的安装路径；
- `package.files`：从插件目录取文件/目录并映射到 zip 中的路径；
- 可选 `package.static_root`：一个目录，整个树复制到 zip 根后，再放入 `.smx` 与 files。

### 社区式 `install/<game>/...` layout

workflow 不假定 L4D2。插件可以在自己的 `plugin.json` 里选择任意游戏根目录，例如：

```json
"package": {
  "artifact": "l4d2-deathmatch-package",
  "name": "l4d2_deathmatch",
  "smx_destination": "install/left4dead2/addons/sourcemod/plugins/l4d2_deathmatch.smx",
  "files": {
    "l4d2_deathmatch.sp": "install/left4dead2/addons/sourcemod/scripting/l4d2_deathmatch.sp",
    "configs/l4d2_deathmatch.cfg": "install/left4dead2/cfg/sourcemod/l4d2_deathmatch.cfg",
    "data/": "install/left4dead2/addons/sourcemod/data/",
    "gamedata/": "install/left4dead2/addons/sourcemod/gamedata/",
    "sql/": "sql/",
    "readme.txt": "readme.txt"
  }
}
```

也就是社区常见的“游戏根目录树 + 可选 `sql/`、`readme.txt`”zip（`install/` 下保留
目标游戏目录）。对于不绑定游戏的通用插件，把 `smx_destination` 改成
`install/addons/sourcemod/plugins/hello.smx` 即可；工作流代码不变。

## 本地构建与打包

需要 Python 3 和网络访问（下载固定版本编译器归档）：

```bash
# 构建 plugins/hello/plugin.json 声明的 hello.smx 到 dist/plugins/
python3 scripts/smx_tool.py build plugins/hello

# 兼容旧入口（内部调用 smx_tool.py build）
bash scripts/build-smx.sh plugins/hello

# 生成社区式 zip 包与 SHA256SUMS 到 dist/packages/
python3 scripts/smx_tool.py package plugins/hello dist/plugins/hello.smx \
  --output-dir dist/packages
```

工具会：

1. 读取 `plugin.json`；
2. 按 `compiler.archive_url` 下载并由 `archive_sha256` 校验 SourceMod 1.12 编译器；
3. 缓存到 `.cache/sourcemod-compiler/<sha16>/`；
4. 调用 `spcomp64 -i<include> -o<output> <source>`；
5. 打包时把 `package.files`/`static_root` 与 `.smx` 按 `smx_destination` 组装为 zip，
   并生成 `SHA256SUMS`。

更新编译器/插件布局只改插件自己的 `plugin.json`；不需要改 workflow。

## 纯插件不使用 C++ 扩展构建图

```mermaid
flowchart TD
    spcomp["spcomp64（固定版本的外部工具）"] --> src["plugins/插件名/源文件.sp + SourceMod include"]
    src --> smx["dist/plugins/插件名.smx（构建 artifact，跨平台）"]
    smx --> zip["plugin.json layout + package files<br/>dist/packages/包名.zip"]
```

`.smx` 不进入 `template_contracts → template_base → template_runtime →
template_ext` 的 CMake/链接 DAG。若插件调用扩展 native，只是运行时依赖：

```mermaid
flowchart LR
    plugin["plugin.smx"] -->|运行时 native| ext["template_ext"]
```

编译期只需要 native 声明的 `.inc` 文件，不要把扩展 `.so/.dll` 链接进插件；
也不要把插件源码或 `.smx` 加入 C++ target。

## GitHub Actions

纯插件是独立的 Linux 构建流水线，与 C++ 扩展的 L4D2/CS2 构建解耦，但发布统一
走一个 `release.yml`：

- `.github/workflows/build-smx.yml`：
  - 从 `plugin.json` 读取 `.smx` 名、artifact 名与 package 元数据；
  - 调用 `scripts/smx_tool.py build`；
  - 上传裸 `.smx` artifact（默认 `template-plugin-hello`）。
- `.github/workflows/package-smx.yml`：
  - 下载裸 `.smx`；
  - 按 `plugin.json` 的 `package.files` / `static_root` / `smx_destination`
    生成社区式 zip + `SHA256SUMS`；
  - 上传 package artifact（默认 `template-plugin-package`）。
- `ci.yml`：`plugin` 与 `plugin-package` 是独立 job，不依赖扩展 job；
- **`.github/workflows/release.yml`**：唯一 release 入口，`workflow_dispatch`
  输入 `tag`、`draft`、`prerelease`，同时构建/打包并发布：
  - Linux/Windows 扩展包；
  - 纯 SMX 插件 zip；
  - 每个包都有 `SHA256SUMS`，发布前统一校验；
- 扩展包也是社区式目录（`install/<game-root>/addons/sourcemod/extensions/...`、
  `readme.txt`、LICENSE），其 `game_root` 由
  `packaging/extension-layout.json` 的 `linux`/`windows` 段配置；workflow
  只读取配置，不硬编码 L4D2/CS2；
- 插件包的 `install/...` 路径与 files 来自 `plugins/<name>/plugin.json`；
- 发布前同样要求 GitHub-verified commit，并校验 `SHA256SUMS`。

不需要 Windows SMX 编译 job；同一个 `.smx` 已验证可由 Linux `spcomp64` 生成。

## 社区坏习惯与仓库约束

不要把构建产物 `.smx` 直接提交到 git：

- `.gitignore` 忽略 `*.smx`、`dist/`、`*.dll` 等构建输出；
- `ci.yml` 的 `workflows` job 会检查 `git ls-files '*.smx'`，发现已跟踪的 `.smx`
  直接失败；
- 正确交付方式是 GitHub Actions artifact 或 Release asset；
- 源码提交 `plugins/*/*.sp`、`plugin.json`、脚本/workflow，发布时由 CI 生成并校验
  `SHA256SUMS`。

## 裁剪 CI

仓库采用“一个能力一个可复用 workflow/job”的结构：

- 只要纯插件：保留 `build-smx.yml`、`package-smx.yml`、`plugin`、
  `plugin-package`；删除扩展 job/workflow 即可（release.yml 中删除扩展
  job/下载/文件列表）；
- 只要 C++ 扩展：保留 `build-linux-extension.yml`、
  `build-windows-extension.yml`、`package-extensions.yml`、`release.yml`；删除
  plugin/SMX 相关 job/workflow；
- 两者都要：CI 中两类 job 并列，发布时由 `release.yml` 统一汇总两类 package。

共享逻辑在 `.github/actions/ensure-dev-image` 和
`.github/actions/setup-clang-cl-23`；扩展构建参数位于对应 reusable workflow 的
`workflow_call.inputs`，默认值保持模板可用。
