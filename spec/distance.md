# Distance primitive contract (SoA)

`template_ext::DistanceBatchFn`

```cpp
bool fn(std::span<const float> ax, std::span<const float> ay, std::span<const float> az,
        std::span<const float> bx, std::span<const float> by, std::span<const float> bz,
        std::span<float> out, std::size_t count);
```

- Arrays are structure-of-arrays: `count` elements each, and each span carries the
  real buffer extent.
- **Returns `false` and writes nothing** when `count > MaxDistanceBatch()` or when
  any span is shorter than `count` (`ValidDistanceBatch`).
- For valid inputs, every `i` in `[0, count)`:
  `out[i] = sqrt((ax[i]-bx[i])^2 + (ay[i]-by[i])^2 + (az[i]-bz[i])^2)`
- `count == 0` is a valid no-op (even with empty spans).
- Output must be finite for finite inputs; symmetric in `a`/`b`; non-negative.

SoA is intentionally chosen: the ISA variant becomes plain contiguous loads
(no gathers), and the scalar fallback stays trivial. Spans make the batch bound
part of the type, so a wrong `count` is rejected instead of over-read.

## Implementations

| 实现 | 要求 |
|---|---|
| `DistanceBatchScalar` | 基线，任何 CPU 可执行 |
| `DistanceBatchAVX2` | 仅当 `avx2 && osxsave` 时被 `SelectDistanceBatchFn` 选中；函数带 `target("avx2,fma")` + `noinline`，其余 TU 保持 baseline |

## Dispatch

`DetectCpuFeatures()` 读 CPUID.1、CPUID.7 与 XCR0（`xgetbv`）；`osxsave` 表示
OS 已同时启用 XMM/YMM。`DefaultDistanceBatchFn()` 缓存选择结果，热路径不再
执行 CPUID。

## Formal support

- `verify/verify_dispatch.py`：证明选择规则不会在缺特性时选 AVX2，强制 scalar 一定走 scalar。
- `verify/verify_distance.py`：证明两种写法的多项式等价与非负性（实数模型，不含浮点舍入）。
- `verify/verify_completeness.py`：32/64 位下 `count*3` 不溢出、`ValidDistanceBatch` 与 span 长度条件完全一致、dispatch 全函数。
- 如需 bit-exact 证明，需建立 IEEE-754 模型或使用 translation validation；模板只要求 spec 级证明 + 测试。
