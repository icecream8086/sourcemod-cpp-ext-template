# Engine data safety

Do not turn a compiler-time offset into a dereference. Game server binaries
change layout even when the reported game version does not.

## Required pattern

1. Put the offset/signature in gamedata (`configs/gamedata/<name>.games.txt`).
2. Put the exact 40-hex `server_srv.so` GNU build id in `"Keys" "build_id"`.
3. Resolve the module with `template_ext::build_info::FindModule`.
4. Require `BuildIdMatches`; mismatch means the feature is disabled.
5. Return `-1` / `nullopt` on any failure. Never guess a fallback offset.

```cpp
#include "template_ext/build_info.h"

const auto module = template_ext::build_info::FindModule("server_srv.so");
if (!module ||
    !template_ext::build_info::BuildIdMatches(*module, expectedBuildId))
{
    return -1;
}

void *entityList = nullptr;
std::memcpy(&entityList,
            reinterpret_cast<const char *>(module->base) + gamedataOffset,
            sizeof(entityList));
if (entityList == nullptr)
    return -1;
```

## Gamedata shape

```text
"Games"
{
    "left4dead2"
    {
        "Keys"
        {
            "build_id" "63d548cd906cf59fea09cf23d729b56d92467d0e"
        }
        "Offsets"
        {
            "g_pEntityList"      { "linux" "15860156" }
            "NumberOfEntities"   { "linux" "65560" }
        }
    }
}
```

## Strict-mode rules

- `[[nodiscard]]` on every resolver;
- `std::optional` / `std::span` rather than out-parameters and raw lengths;
- no raw `dl_iterate_phdr` outside `build_info.h`;
- no `reinterpret_cast<char *>(base + 0x...)`;
- run with `clang++-strict` (`-Werror`, `-Wconversion`, `-Wshadow`);
- `scripts/check_engine_access.sh` runs in `check_package`.

## Why build id, not game version

Many servers run the same `2.2.4.3` but with different `server_srv.so` files
(reinstalled host, different distro build, patched binaries). A build-id gate
fails closed; a version-string gate does not.
