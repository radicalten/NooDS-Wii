# Known Notes

## JIT / Interpreter / Deferral / Pool-Wrap Invariance (Resolved)

Previously, JIT pool wraps, codegen deferral (`JIT_CODEGEN_KIB`), and `ARM_JIT=0` vs JIT could drift in cycle count or memory/framebuffer hashes. Five underlying JIT/emulation accuracy bugs were root-caused and fixed (`1fb0f6b`, `8ed4aab`):

1. **Slice/event overshoot in dispatch & linking**: `fastDispatch`, `tryExecuteBlock`, and linked blocks now enforce the exact `linkLimit` (`sliceEnd`) boundary instead of running past the slice end up to `frontCycles`.
2. **Self-loop event/slice clamping & `checkedMem`**: self-loops now clamp iterations to `linkLimit` and check `checkedMem` when stores or slow helpers can reschedule events, raise IRQs, or change CPU state.
3. **ARM7/ARM9 `MSR CPSR_c` and `SWP` slow-helper exit**: `compileBlock` now treats `isNativeMsrCpsrRegArm` and `isNativeSwpArm` as `checkedMem` (including on the final instruction of straight-line blocks), and `s_slowTramp` saves/compares `cpsr & 0x3Fu` so mode/Thumb changes or newly unmasked pending IRQs exit immediately.
4. **No-fit stepping range tracking**: `noFitStart`/`noFitLen` prevent stale no-fit stepping across unrelated PCs after a slice/event boundary.
5. **Past-EOF cartridge reads**: `Cartridge::loadRomSection` clamps reads at `romSize` and pads trailing bytes with `0xFF` instead of leaving uninitialized memory.

With these fixes, all five configurations (`ARM_JIT=0`, `KIB=0`, `KIB=48`, normal pool, and small pool `POOL_LIMIT_WORDS=524288`) produce bit-identical `CYCLES`, all 8 `MEM_HASH` regions, and `FB_HASH` across all 13 checkpoints (MKDS, PB Live-3D, and PB Mode 5).

## Dual-CPU Slice (`NDS_DUAL_SLICE`)

`NDS_DUAL_SLICE` defaults to `512` and is exposed as a `Makefile` knob (`NDS_DUAL_SLICE ?= 512`, tagged in `CONFIG_TAG` when non-default). Hardware events (DMA, IPC, timers, CART9, VBlank/HBlank) remain cycle-exact; only the maximum free-running ARM9/ARM7 interleave slice between events changes.

### Effective MKDS Dual-CPU Interleave (`f1400->f2150`, non-empty CPU bursts)

| Build | Bursts | Mean | p99 | Max | >4096 |
| --- | ---: | ---: | ---: | ---: | ---: |
| `d5ea5da` (`SLICE=128` + old overshoot) | 1,302,623 | 91.19 | 156 | 212 | 0 |
| `512-exact` (`8ed4aab`, `NDS_DUAL_SLICE=512`) | 801,833 | 146.84 | 516 | 544 | 0 |

### Framebuffer Diff (`d5ea5da` vs `512-exact`, 13 Checkpoints)

10 of 13 checkpoints are 100.00% pixel-identical (MKDS `f1400`, PB Live-3D `f1000`/`f1400`/`f1800`/`f2400`, and PB Mode 5 `f1000`–`f1800`). The remaining 3 show minor timing shifts with matching frame brightness and no visual corruption:
- `pb3d f600`: top 66.53% exact, MAE 2.74, max 49 (logo fade step, luma 93.5 → 90.8); bottom 100.00% exact.
- `mkds f1750`: top 100.00% exact; bottom 98.65% exact, MAE 0.84 (minimap/HUD shift, luma 159.4 → 159.4).
- `mkds f2150`: top 98.87% exact, MAE 0.22 (luma 86.9 → 87.0); bottom 91.70% exact, MAE 4.95 (luma 158.1 → 158.1).

### Route Back to `SLICE=128` (In-Block Tail-Exit)

If finer ARM9/ARM7 interleave (`NDS_DUAL_SLICE=128`) is ever preferred without paying the `noFitNext` interpreter-stepping overhead at slice boundaries, the path is an **in-block tail-exit**: keep a running cycle budget in a register across compiled instructions (or check at mid-block branch/load boundaries) so a compiled block can execute up to the exact `sliceEnd` instruction and exit natively instead of rejecting the entire block into single-step interpretation.

## Reference `FB_HASH` Checkpoints (`NDS_DUAL_SLICE=512`)

- **MKDS** (`autoboot_mkds_race.txt`):
  - `f1400`: `top=EB78CBC3BF6C2325 bottom=EB78CBC3BF6C2325 combined=930E401AFAB62325`
  - `f1750`: `top=268EBC6DD512A61B bottom=2A8D01B9724CBF46 combined=8C834FCDC9690710`
  - `f2150`: `top=7ECDA152879F381B bottom=218ABC714FC0A45A combined=55617B0D33DD2294`
- **PB Live-3D** (`autoboot_3d_gameplay.txt`):
  - `f600`: `top=29E8B17811DCBFAF bottom=EB78CBC3BF6C2325 combined=37861CFD5366BFAF`
  - `f1000`: `top=EB78CBC3BF6C2325 bottom=0B4F85C8091A376D combined=B2E4FA1F4464376D`
  - `f1400`: `top=3F78B16EE6EF0325 bottom=101E403423F02325 combined=9C4A8AF906BD0325`
  - `f1800`: `top=FC801161C04AB834 bottom=101E403423F02325 combined=116E79DAA42CB834`
  - `f2400`: `top=515C667CEE79BC52 bottom=101E403423F02325 combined=EA8D3E2DA8A7BC52`
- **PB Mode 5** (`autoboot_noinput2.txt`):
  - `f1000`: `top=3F76DA2D128748D0 bottom=EB78CBC3BF6C2325 combined=1CD554AF13B148D0`
  - `f1200`: `top=EB78CBC3BF6C2325 bottom=EB78CBC3BF6C2325 combined=930E401AFAB62325`
  - `f1400`: `top=ACCD2EA757916F94 bottom=EB78CBC3BF6C2325 combined=E29967178E3B6F94`
  - `f1600`: `top=65027E89A0160EA1 bottom=EB78CBC3BF6C2325 combined=9C1869F0ECE00EA1`
  - `f1800`: `top=A95666B487FDF9DB bottom=EB78CBC3BF6C2325 combined=7D951D0EF947F9DB`
## Part 3: Block-Table Collisions, `RAM_FAST`, and Hot/Budget Tuning

1. **Block-table collision study (kept existing 2-way `(pc >> shift) ^ (pc >> 17)`)**:
   - In MKDS `f1400->f2150`, the 2,087 `table_evict` recompiles (~2.8/frame) cost only ~0.04–0.06 ms/f.
   - Zero-MEM2 **4-way set-associative** (16K sets × 4 ways in the same 65,536-entry table) cut MKDS evictions from 2,087 → 5 (99.8% reduction, 3/3 bit-exact), but halving the set count and probing 4 ways added +0.045 ms/f on MKDS `f1400->2150`, +0.066 ms/f on PB3D, and +0.039 ms/f on PBM5.
   - Zero-MEM2 **2-way Fibonacci hash** (`((pc >> shift) * 2654435761u) >> 16`) cut MKDS evictions from 2,087 → 1,169 and saved −0.062 ms/f on MKDS, but broke contiguous 128 KiB collision-freedom and increased PB3D evictions from 10 → 233 (+0.117 ms/f).
2. **`RAM_FAST ?= 1` (`00a45b5`)**:
   - Re-landed the guarded inline ARM9 Main-RAM load fast path (`0x02000000..0x023FFFFF`) with the 80-byte bridge frame (`r19` = `ramBase`), now behind `RAM_FAST` (`CONFIG_TAG` `_noramfast` when `0`).
   - Passes 13/13 `FB_HASH`, MKDS small-pool (`POOL_LIMIT_WORDS=524288`) 3/3, and `JIT_CODEGEN_KIB=0` 3/3 bit-exact, saving −0.066 ms/f on MKDS, −0.067 ms/f on PB3D, and −0.111 ms/f on PBM5 with zero MEM2 increase.
3. **`JIT_HOT_VISITS ?= 8`, `JIT_CODEGEN_KIB ?= 96` (`f4321b0`)**:
   - 6-point MKDS sweep (`V ∈ {4, 8, 16}` × `K ∈ {48, 96}`, `NO_CKPT_HASH=1`): `V=8, K=96` won every window (`f1400->1750` −0.226 ms/f, `f1750->2150` −0.031 ms/f, `f1400->2150` −0.123 ms/f) and also trimmed PB3D (−0.022 ms/f) and PBM5 (−0.009 ms/f) with `poolWrap=0` and unchanged `minA2Free`.

### Final Deterministic A/B (`NO_CKPT_HASH=1`, `CPUThread=False`, `PROFILE=0`)

| Suite / Window | `d5ea5da` wall / core (ms/f) | `512-exact` (`59d9fb6`) wall / core | Final `combined` wall / core | Final FPS (wall / core) | Delta vs `d5ea5da` (wall) | `minA2Free` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| MKDS `f1400->1750` | 17.429 / 17.215 | 17.613 / 17.400 | **17.325 / 17.111** | 57.72 / 58.44 | **−0.104 ms/f** | 5.02 MiB |
| MKDS `f1750->2150` | 16.507 / 16.365 | 17.125 / 16.943 | **17.024 / 16.842** | 58.74 / 59.38 | +0.517 ms/f | 4.99 MiB |
| MKDS `f1400->2150` | 16.937 / 16.762 | 17.353 / 17.156 | **17.164 / 16.968** | 58.26 / 58.94 | +0.227 ms/f | 4.99 MiB |
| PB Live-3D `f1400->2400` | 12.328 / 12.068 | 13.148 / 12.887 | **13.059 / 12.800** | 76.58 / 78.12 | +0.731 ms/f | 4.14 MiB |
| PB Mode 5 `f1000->1800` | 13.613 / 13.297 | 14.324 / 14.015 | **14.204 / 13.894** | 70.40 / 71.98 | +0.591 ms/f | 6.39 MiB |
