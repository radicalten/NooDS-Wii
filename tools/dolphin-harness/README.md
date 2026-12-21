# Dolphin harness for NooDS-Wii

Runs a NooDS-Wii `.dol` headless in a Dolphin build with Python scripting and records emulated
time per DS frame (`bench.py`), ending early when the game exits, stalls, or hits a wall limit (`run.sh`).

Requirements
- dolphin-felk-riftwii built with `-DENABLE_QT=OFF -DENABLE_NOGUI=ON -DENABLE_VULKAN=OFF`, with `--script`
  wired into the NoGUI frontend and `registers.read_pc/read_lr` (see `dolphin-nogui-script.patch` if present).
- A FAT32 SD image of 128 MiB (other sizes failed to mount in Dolphin) referenced by `General.WiiSDCardPath`
  (NOT `Core`) in the harness user dir, containing `noods/bios/{bios9,bios7,firmware}.bin`, the ROM, and `autoboot.txt`.
- `mtools` for editing the image without mounting it.

Usage
    HARNESS_DIR=<dir with udir/ and sd image> DOLPHIN_NOGUI=<path to dolphin-emu-nogui> ./run.sh path/to/NooDS-Wii.dol 900 8

autoboot.txt knobs added for the harness: `THREADED_3D=<n>`. Exported globals `g_oom*`/`g_heap*` expose
out-of-memory and heap state to the script.

Known: Mario Kart DS exits at DS frame ~1545 in this harness (Noods_FatalOom allocating the software 3D
renderer's stencil buffer, ~69 KB MEM2 and ~0.7 MB MEM1 arena left).

Reaching the race window: `INPUT_A_REPEAT_FROM=300` / `INPUT_A_REPEAT_TO=<n>` in autoboot.txt (needs a
`G2_SCRIPTED_INPUT=1` build) mashes A through the menus. `analyze.py bench_out.txt 1400 2000` prints core
ms/frame per window from NooDS's own accumFrameUs. Baseline (speed branch @ a863a43): f1400-2000 = 17.85 ms/f.

`sweep.sh <name> [make vars]` builds a variant (distinct build dir per name), runs it twice and prints core
ms/frame for f1400-2000. NOTE: only some Makefile knobs are part of the build-dir tag, so the script adds a
unique EXTRA_DEFS tag; without it, knob changes silently reuse stale objects.
Results so far (f1400-2000, core ms/frame): base 17.85; GPU3D_BATCH=512 17.07 (output identical to base);
NDS_DUAL_SLICE=2048 saves ~0.45 more but changes ARM9/ARM7 interleave (output differs); JIT_PIN_GPRS, JIT_LINE_ALIGN,
SOLO_TEXT, JIT_HOT_VISITS: no gain.

## Results (Dolphin harness, MKDS race start f1400-2000, core ms/frame from accumFrameUs)
| change | ms/frame | output vs previous |
|---|---|---|
| speed branch baseline | 17.85 | - |
| GPU3D_BATCH 128 -> 512 | 17.07 | bit-identical (FB hashes) |
| normal-lighting cache 64 -> 256 entries, multiplicative hash | 16.95 | bit-identical |
| NDS_DUAL_SLICE 512 -> 2048 | 16.54 | differs from f1750 (ARM9/ARM7 interleave is coarser) |

Profile notes (PROFILE=1 / CMD_PROFILE=1): GPU3D command processing is ~2.7 ms/frame (about 20k commands, ~1100
scheduler calls), ARM9-only JIT time ~5.6 ms/frame, SPU mixing ~0.6 ms/frame. GPU3D_IDLE_DELAY changes did not help.

## Race-window summary (f1400-2150, the window NOTES.md uses; harness reproduces the HW baseline: 17.15 vs 17.16 ms)
| build | core ms/f | wall(VI) ms/f | speed with FPS limiter on |
|---|---|---|---|
| baseline | 17.15 | 17.31 | 93.9% |
| this branch | 15.88 | 16.04 | 96.9% (99.5% from f1500) |

Remaining slow stretch: f1150-1500 (race load) runs ~19.7 ms/frame. The ARM9 is ~100% busy in the game's LZ77
decompressor (RAM->RAM, SWPB writes; native SWP path already used), i.e. JIT code quality, not a scheduler or
GPU issue. JIT_CODEGEN_KIB (256/1024) and JIT_PIN_GPRS=6 do not change it. From f1500 on the race runs at 12-15 ms/frame.

CMD_PROFILE=1 also times the 2D renderer components (P2D lines in the checkpoint dump). In the f1150-1500 load stretch
drawScanline costs ~3.4 ms/frame: text layers 0.8, objects 0.65, extended 0.08, the rest (~1.8 ms) is compositing.
Further ideas not done: dead-flag elimination across JIT block exits (needs the CR6 compare/branch fusion decoupled
from the r24 flag write; successor look-ahead is covered by the 4 KB page epoch), cheaper 2D compositing.

## Where the slow load stretch (f1150-1500, ~19.7 ms/frame) goes

`CMD_PROFILE=1` also prints, at each checkpoint, `HT <pc> <entries> <ticks>` (host timebase ticks spent inside
JIT chains entered at each guest PC, bit 0 = ARM7) and `PCS <pc> <n>` (ARM9 PC at each scanline event).
Findings (diff of the 1150 and 1500 dumps):

* About a third of ARM9 host time is two tiny blocks, `0x02146424` (and/add/ldm) and `0x02146430` (`bx lr`),
  each entered ~1500 times per frame from the dispatcher, ~55 ticks (~0.9 us) per entry: a call-based polling
  loop (a wrapper that BLXes a Thumb status routine). Another ~25% is a decompression loop around `0x0214D48C-0x0214D520`.
* Tried and measured as no change on this stretch (all with identical framebuffer hashes where they were lossless):
  raising `NOODS_LINK_BUDGET` to 12; dead-flag elimination across block exits (-0.09 ms/frame); a native version of the
  Nitro SDK byte-store LZ77 routine (it only ran once in this run: the loop at `0x0214D4xx` is a different routine).
* Next lead: why those return paths (`bx lr` after a BLX into Thumb, and the block after the call) are entered through
  the dispatcher every time instead of the dynamic link stub; fixing that is worth up to ~2-3 ms/frame here.

Also tried on the load stretch, no gain: inlining ARM `BLX label` (treated as BLX Rm with a constant target; framebuffer
hashes identical, 19.73 vs 19.67 ms/frame). `JIT_POLL_SKIP=1` cannot be used for this game: the build rejects it together
with `MPU_PURE_JIT`, which restricted-MPU titles need. The ~5900 dispatcher entries per frame in this stretch (about 0.9 us
each) remain the main cost; RAM at 0x0214xxxx is overlay-dependent, so disassemble from a dump taken at the same frame
as the profile.

## Frame pacing: auto frameskip and lag banking (limiter on)

With `FPS_LIMITER=1` the numbers above (core ms/frame with the limiter off) are not what the player sees: a frame that
runs long cannot borrow time from the light frames after it, and the old limiter dropped any lag beyond one frame.
`Core::endFrame` now (a) keeps up to 60 frames of lag so light frames repay it, and (b) when the host is more than
1 ms behind its schedule, leaves the next frame unrendered (`Gpu::skipNextRender`, at most seven in a row, setting
`autoFrameskip`, default on). Emulated timing and game logic are unchanged; only the presented frames are dropped,
and only while the host is behind. With the limiter off nothing changes (framebuffer hashes are still those of `final1`).

Limiter on, wall(VI) ms/frame from the Dolphin harness (`analyze.py`, lower is better, 16.67 = 100%):

| build | f1150-1500 (race load) | f1400-2150 | f1500-2100 |
|---|---|---|---|
| final1 (no pacing change) | 20.86 (79.9%) | 17.20 (96.9%) | - |
| + 60-frame bank, skip up to 7 | 17.91 (93.1%) | 16.88 (98.7%) | 16.67 (100.0%) |

Skipping saves about 2 ms/frame in the load stretch (core 19.9 -> 17.7); the remaining ~1 ms there is ARM9 work in the
card-read / decompression loops and non-rendering scheduler work, which skipping cannot remove.

## Cartridge word-ready without scheduler events

The load stretch spends its time in a loop that polls ROMCTRL and reads ROMDATAIN word by word (about 1500 words per
frame). Each word used to schedule a `CART9_WORD_READY` event; a new queue front makes the JIT end the block after the
MMIO access and go through the dispatcher (about 3000 dispatcher entries per frame). Now, when no enabled DMA channel is
waiting for the cartridge, the ready bit is derived from the time ROMCTRL/ROMDATAIN are read at (`armWordReady`,
`syncWordReady`); enabling a cartridge-triggered DMA channel (or saving a state) turns a pending word back into a real
event (`materializeWordReady`). Build with `-DNOODS_LAZY_CART=0` for the old behaviour. Harness (`FRAMESKIP=n` in
`autoboot.txt` pins a fixed frameskip):

| limiter | metric | before | after (with auto frameskip) |
|---|---|---|---|
| off | f1150-1500 core ms/frame | 19.70 | 18.51 |
| off | f1400-2150 core ms/frame | 15.88 | 15.97 |
| on | f1150-1500 wall(VI) ms/frame | 20.86 | 17.19 (97.0%) |
| on | f1400-2150 wall(VI) ms/frame | 17.20 (96.9%) | 16.76 (99.5%) |
| on | f1500-2150 wall(VI) ms/frame | 16.67 | 16.64 (100%) |

Framebuffer hashes are identical to `final1` through f1600; from f2000 they differ because ARM9 slices are no longer cut
at every card word (same effect as the larger `NDS_DUAL_SLICE`).

The poll itself is also answered in the JIT's ARM9 word-read leaf now (ROMCTRL at 0x040001A4: sync the lazy ready bit
against `globalCycles + prefix` and return it, no helper call; `-DNOODS_LAZY_CART_LEAF=0` disables). Same hashes as the
previous step. Limiter off, f1150-1500: 18.51 -> 17.51 ms/frame. Limiter on (wall(VI) ms/frame, auto frameskip active):

| window | wall(VI) | speed |
|---|---|---|
| f1150-1450 (race load) | 16.89 | 98.7% |
| f1400-2100 | 16.74 | 99.6% |
| f1450-2100 | 16.69 | 99.9% |

## What limited the limiter-on speed: audio back-pressure and frame spikes

With the limiter on, the emulation thread also waits whenever the SPU ring holds more than `SPU_TARGET_LATENCY` samples
(audio pacing). Counting inside the app showed the load stretch was not compute-bound any more: with 7 of 8 frames
skipped the emulator used ~13 ms of CPU per frame and waited ~4 ms on audio, yet frames took ~17.0 ms. The cause was
sporadic 25-57 ms frames (mostly the one rendered frame after a run of skipped ones, plus ROM block loads): a spike larger
than the 62 ms ring cushion empties the ring, the audio thread plays a 21 ms hold slice, and the whole game loses that time.
Raising the cushion to 3072 samples (~94 ms) removes those underruns. ROM block loads (about 17 small `fseek`/`fread`
pairs per frame in the load stretch, cheap under Dolphin but not on a real SD card) now go through a 64 KiB read-ahead
window (`Cartridge::loadRomSection`); output is bit-identical.

Final harness numbers, limiter on (wall(VI) ms/frame, 16.67 = 100% of 60 fps):

| window | before this work | now |
|---|---|---|
| f1100-1500 (race load) | ~20.9 (80%) | 16.83 (99.0%) |
| f1400-2100 | 17.20 (96.9%) | 16.64 (100.2%) |
| f1100-2100 (load + race start) | - | 16.65 (100.1%) |

Limiter off (pure emulation cost, core ms/frame): f1150-1500 19.70 -> 17.52, f1400-2150 15.88 -> ~15.97 (race content differs
slightly after f2000 because ARM9 slices are no longer cut at every card word).

Full-length check of the final build (limiter on, f1100-3200, two runs, identical because the harness is deterministic):

| window | wall(VI) ms/frame | speed |
|---|---|---|
| f1100-1500 (race load) | 16.83 | 99.0% |
| f1500-2100 | 16.53 | 100.8% |
| f2100-2700 | 16.64 | 100.2% |
| f2700-3200 | 16.67 | 100.0% |
| f1100-3200 | 16.65 | 100.1% |

## Thumb BL/BLX calls inline, larger audio ring

* The second halfword of a Thumb `BL`/`BLX label` used to end the block through the C++ branch helper and a dispatcher
  entry per call. It is now emitted like `BLX Rs` with the target taken from LR (`emitInlineBxThumb`; `-DNOODS_INLINE_THUMB_BL=0`
  disables). Hashes identical; limiter off f1400-2150 15.97 -> 15.82 ms/frame, f1150-1500 17.52 -> 17.50.
* `SPU_RING_SIZE` 8192 and `SPU_TARGET_LATENCY` 4096 samples (~125 ms of audio buffered when the emulator runs ahead;
  it was 62 ms). The remaining load-stretch shortfall was one or two audio hold slices after 40-57 ms frames.
  `NOODS_AUTOSKIP_MAX` (default 7) sets the longest run of auto-skipped frames; 3 and 15 were tried and were not better.

Limiter on, wall(VI) ms/frame (16.67 = 100%), f1100-3200 in one deterministic run:

| window | wall(VI) |
|---|---|
| f1100-1200, 1200-1300, 1300-1400 | 16.67 each (100.0%) |
| f1400-1450 | 17.33 (one hold slice) |
| f1450-2100 | 16.59 (100.5%) |
| f2100-2700 | 16.64 (100.2%) |
| f2700-3200 | 16.67 (100.0%) |
| f1100-3200 | 16.65 (100.1%) |

The trade-off is audio latency: up to ~125 ms of buffered audio when the emulator is ahead (set `SPU_TARGET_LATENCY` back
to 2048 for ~62 ms at the cost of the occasional hold slice in the race load).

## Audio cushion refill and where the last dip comes from

* While the SPU ring is more than 1024 samples below `SPU_TARGET_LATENCY` the frame schedule runs 16200 us/frame instead
  of 16667 (`NOODS_REFILL_PERIOD_US`), so the cushion that absorbs heavy bursts is rebuilt whenever the host has
  headroom. `SPU_TARGET_LATENCY` is now 5120 samples (ring 8192, about 156 ms of audio when the emulator is ahead).
  Instrumented runs (ring fill and hold slices logged per frame) show that at 4096 the race load still dropped to
  one grain of cushion and produced two hold slices; at 6144 the minimum fill was 2800 and there were none.
* The remaining dip is real compute, not audio: f1400-1500 stays at 17.33 ms/frame (96%) because the game runs
  bursts there that cost 25-37 ms per frame even with rendering skipped (f1401-1413 and f1443-1463). f1436-1448 profiled at
  10-14 ms/frame of ARM9 time against ~6 ms elsewhere: tile-copy loops around `0x02149658` (calls into `0x02033E74` /
  `0x0203B468`), a firmware-SPI busy-wait at `0x02016304` (ARM `LDRH; ANDS #0x80; BNE`, not covered by the Thumb
  VCOUNT poll-loop recogniser), and the LZ loop at `0x0214D4FC`. The schedule repays the debt afterwards.

Limiter on, wall(VI) ms/frame (one deterministic run): f1100-1200 16.50, f1200-1350 16.56, f1350-1400 16.67,
f1400-1500 17.33, f1500-2100 16.44, f2100-2700 16.56, f2700-3200 16.57; f1100-3200 16.56 (100.6%).

## Longer auto-skip runs while behind (default now 63)

With the audio cushion fixed, the f1400-1500 shortfall was the rendered frames inside the bursts: a rendered frame costs
about 11 ms more than a skipped one (2D + 3D present, plus ~1.1 ms of texture hand-off after `runCore`), and with at most
7 skipped frames in a row one frame in eight was rendered even though the schedule was already behind. `NOODS_AUTOSKIP_MAX`
is now 63: while the emulator is more than 1 ms behind its schedule it renders at most one frame in 64 (the run resets as
soon as it catches up), so the cost only appears during bursts. Limiter on, wall(VI) ms/frame, limiter-on single run:

| NOODS_AUTOSKIP_MAX | f1400-1500 | f1100-3200 |
|---|---|---|
| 7 | 17.33 (96.2%) | 16.56 |
| 31 | 16.83 (99.0%) | 16.56 |
| 63 | 16.67 over 100 frames (17.33 for f1400-1450, 16.00 for f1450-1500) | 16.56 |
| 127 | 16.67 (100.0%) | 16.56 |

Windows f1100-1200 16.50, f1200-1400 16.58, f1500-2100 16.56, f2100-2700 16.56, f2700-3200 16.57. Every 100-frame window is
at or above 100%; the 50-frame split of the burst still shows the 17.33 / 16.00 pair (one VI of quantisation in each).

## Nintendogs (nintendogs.nds): scripted taps, and an open JIT-only hang

`autoboot.txt` gained `TAPS=frame:x:y,frame:x:y,...` (each tap held 6 frames, any number of taps). A run that reaches the
breed list is `TAPS=1400:128:96,1440:128:96,1480:128:96,2000:208:166,2200:208:166,2400:208:166,2750:34:80` (Buy at 2750);
tapping the first breed at f3000 (`3000:100:60`) is where it breaks.

With the limiter on, Nintendogs runs at about 100% from boot to the breed list (f100-3600: 16.63 ms/frame); the one dip is the
load burst at f350-400 (22 ms/frame, then the lag bank repays it).

After a breed is picked the top screen used to go white and the bottom list stay blank, **only with the JIT on**. Cause (fixed):
a hoisted store pair (`str r2,[r1]` / `str r0,[r1]` to GXFIFO) keeps its host page pointer in R10 (hoist slot 0), and the
native MMIO write leaves use R10 as scratch. A leaf *hit* jumped past `emitInvalidateAllHoist`, so the second store went through
a stale pointer and the write was silently dropped (the packed command's parameter never reached the GX FIFO). MMIO leaf hits
of the ARM9/ARM7 word and halfword stores now land on the invalidate. With it, JIT and interpreter show the same
"Which dog would you like?" screen at f3300. Method that found it: log every `Gpu3D::writeGxFifo` and executed GX command with the
cycle count in both modes and diff them, then log what reaches the leaf entry.
`-DNOODS_JIT_GXFIFO_LEAF=0` / `-DNOODS_JIT_GXFIFO_LOOP=0` switch the native GXFIFO write leaf / copy-loop fusion off for bisecting.
The leaf also misses when the raw bulk FIFO is non-empty, as `Gpu3D::writeGxFifo` flushes it first.
The JIT leaves junk in CPSR bit 26 (0x04000000); an `mrs` copies it into registers (harmless so far).

### Nintendogs: hardware T&L for a combined view-projection matrix

Nintendogs loads a combined view*projection matrix as its projection (all of the W column non-zero), which the hardware
T&L path rejected (fbMask bit 1), so every frame fell back to the software transform: puppy-select scene 27.8 ms/frame
(f3000-3300, limiter off). `snapshotHwProj` now folds such a matrix when its Z row is a W-row multiple plus a constant
(`Z = a*W + b`, which is what a perspective times an affine view gives, checked to a 3-unit fixed-point tolerance): the
GX position matrix becomes `(X, Y, -W)` rows of `M * pos`, and GX gets a unit perspective whose m22/m23 carry the depth
mapping (`foldIntoPos == 2`, `-DNOODS_GX_HWTNL_GENERAL_PROJ=0` turns it off). Checked numerically against the DS clip
math on the captured matrix: X/Y exact, depth within 1.5e-5. The DS framebuffer capture does not contain the GX 3D layer,
so this is not pixel-verified. Result: HW T&L frames 7 -> 2868 of 3300, scene 27.8 -> 23.5 ms/frame; MKDS hashes and
timing unchanged. Remaining cost there (per frame): ARM execution ~17 ms (a long tail, no single hot spot; ARM9 fallbacks
are only ~800/frame), GPU3D command processing ~3.3 ms (NORMAL 1.8 of it: the multi-light path is `normalCmdSlow`).

### Calibration caveat: the default harness is optimistic about a real Wii

All "ms/frame" and "% speed" figures above were measured with Dolphin at its default emulated-CPU speed. A real Wii runs this
code slower (cache and memory latency are not modelled). Setting `OverclockEnable = True` and `Overclock = 0.61` under `[Core]`
in the harness `Dolphin.ini` (the value from cmyksoda's calibration against real-Wii timing) re-measured the same builds:

| scene (limiter off) | default | Overclock 0.61 |
|---|---|---|
| MKDS race f1400-2150 | 15.8 ms | 26.0 ms |
| Nintendogs puppy select f3000-3300 | 23.5 ms | 38.6 ms |

So on calibrated timing MKDS is about 64% and the Nintendogs puppy-select scene about 43% of full speed. Earlier statements
of ~100% referred to the uncalibrated harness. Use the 0.61 setting for any claim about real hardware.

### Nintendogs puppy-select scene: where the time goes (default harness timing, f3000-3300)

Measured with temporary instrumentation (not in the tree): an interpreter PC histogram, `NOODS_NDS_TASK_PROFILE`, `NOODS_CMD_PROFILE`
and a dump of emitted JIT blocks.

- Guest work is small: about 245k ARM9 + 67k ARM7 instructions per frame, with no hot spot (the biggest 64-byte region is ~4% of ARM9).
- Event tasks total 2.3 ms/frame (GPU3D commands 1.4, scanline 0.5, DMA 0.25); software 2D+3D draw about 2.5 ms; geometry
  command processing about 3.7 ms (NORMAL 1.8 of it, through `normalCmdSlow`).
- ARM execution is about 17 ms/frame, i.e. roughly 55 host cycles per guest instruction. Emitted code: a `cmp` is ~12 PPC
  instructions of eager NZCV packing into r24 plus `mtcrf`; each memory op has a region check and a page-table lookup; each block exit
  has ~12 instructions of cycle accounting. The JIT is a conventional eager-flag design, so there is no single bug to remove.
- Things that did not change the timing: NOODS_NDS_DUAL_SLICE 512/2048, NOODS_LINK_BUDGET 12/64, NOODS_JIT_PIN_GPRS=6,
  NOODS_NORMAL_CACHE_BITS=11. Palette stores are not a cost (a few thousand per run). The `0x206CFE4` copy wrapper only looks hot
  in the inclusive chain profile.
- The IRQ dispatcher in ITCM (`0x01FFDCC0`, indirect `bx` + `msr CPSR_c`) costs ~1.2 us per entry, about 5x the average block.
- Remaining ideas, none individually sufficient: lazy flags, cheaper block exits, a multi-light fast path for `normalCmdSlow`,
  cheaper IRQ entry/exit.

### Feasibility bound for 100% in the puppy-select scene (default harness timing)

- Interpreter only (`ARM_JIT=0`): 76.5 ms/frame. JIT: 23.5 ms/frame. The non-ARM part of the frame (software 2D/3D draw ~2.5,
  event tasks ~2.3, geometry ~1.5) is about 6.4 ms, so JIT ARM execution is ~17 ms, 4x faster than the interpreter.
- 100% on calibrated timing (Overclock 0.61) needs about 10.2 ms/frame. After the ~6.4 ms non-ARM floor that leaves ~3.8 ms for
  ~312k guest instructions across both CPUs (~12 ns, ~9 host cycles each, including memory, IRQ and event overhead) while the JIT
  currently spends ~54 ns per guest instruction. Pinning 6 GPRs instead of 4 changed nothing, so instruction bodies are not the
  limiter; halving the ARM time alone would still give ~15 ms.
- Conclusion: 100% in this scene needs a ~4x further ARM-side speedup together with cuts to the render and event costs. It is not
  reachable by tuning this JIT.

### Frozen-CPU floor (puppy-select scene, default harness timing)

With both CPUs frozen from frame 3000 (temporary switch, not in the tree) the same frames cost 4.1 ms each: scheduler events,
software 2D/3D draw of the static content, and video. The other ~19.4 ms is ARM execution plus what it triggers.
Slow-path memory accesses are only ~7.4k per frame (GXFIFO writes 2.7k, ARM7 SPI ~1.5k, the rest I/O), roughly 1-2 ms in total,
and the `NORMAL` lighting path is mostly served by its result cache (~390 slow calls per frame); the 0.6 us/call seen with
`NOODS_CMD_PROFILE` is mostly profiler timer overhead.

### PC sampler (Dolphin patch, not in this tree) and the first trustworthy profile

The harness Dolphin has a small patch in `CoreTiming.cpp`: when `DOLPHIN_PCS_FRAME_ADDR` (guest address of
`NoodsTestHarness::currentFrame`, from the `.elf`), `DOLPHIN_PCS_FROM`, `DOLPHIN_PCS_TO` and `DOLPHIN_PCS_OUT` are set it schedules an
event every ~2000 emulated cycles, histograms the PPC `pc` while the frame counter is in `[FROM, TO)` and writes `addr count` lines
at `TO`. `run2.sh` exports these when `PCS_FROM`/`PCS_TO` are set. Map addresses with `powerpc-eabi-nm -C -n -S`.
Caveat: Dolphin only runs events at block boundaries, so the recorded PC is the *successor* of the block that was executing.
Time in JIT chains is therefore shifted onto the C++ code they return into (run loop, interpreter handlers); long self-contained
loops (GPU3D, 2D, memcpy) are attributed correctly. Dolphin's own `JitEnableProfiling` traps at startup on this macOS build.

Nintendogs puppy-select, f3000-3300, share of emulated cycles: JIT pool 33.8%, run loop/dispatch/JIT helpers 19.8% (inflated by
the successor shift), GPU3D 18.4%, interpreter instruction handlers (fallbacks) 8.4%, memory slow paths + memcpy 6.1%, GPU2D 5.5%,
events/IO 2.8%, SPU 1.1%. Within GPU3D: `shim_gpu3dCommands` 5.0%, `normalCmdSlow` 4.8%, `writeGxFifoBulk` 1.4%, `addVertexHw`
1.3%, `writeGxFifo` 1.3%, `addEntry` 1.0%, HW T&L draw 1.7%. `normalCmdSlow` runs for nearly every NORMAL (the result cache rarely
hits because the key includes a per-object epoch), at roughly 0.4 us each.

### Upper bound with all ARM-side cost removed (puppy-select scene, default harness timing)

The sampler can also write MEM1 at `DOLPHIN_PCS_TO` (`DOLPHIN_PCS_MEM1=1`, file `$DOLPHIN_PCS_OUT.mem1`), so the
JIT code pool (`ArmPpcJit::codePool`, at 0x80859000 in that build, 5.5 MB used) can be disassembled next to its sample counts.

- The hottest pool windows are the shared stubs written first, not guest blocks. The inline dispatcher for indirect
  branches (returns, `ldr pc`, `pop {pc}`) is about 40 PPC instructions per lookup and holds about 1.8% of all samples.
  Compiled guest blocks hold about 25%, roughly 14 PPC instructions per ARM instruction executed.
- Interpreter handlers called from inside compiled blocks (shared slow-call trampoline) run about 5.5k times per
  frame. About half are ARM7 interrupt glue and SPI accesses: ARM7 takes roughly 130 interrupts per frame in this scene,
  consistent with timer-driven microphone sampling. Dispatcher-level fallbacks to the interpreter are only about 1k
  instructions per frame.
- Raising `GPU3D_IDLE_DELAY` (64, 512) does not help (23.97 / 23.89 ms against 23.5).

JIT pool, run loop and interpreter handlers together are about 62% of the frame (14.6 ms of 23.5). With all of it
removed, the remaining 38% (GPU3D, 2D, events, SPU, memory slow paths) is still about 8.9 ms against a 10.2 ms budget.
So 100% in this scene on calibrated timing needs ARM execution about 11 times cheaper than now, or a smaller ARM cut
combined with large cuts to GPU3D and the render floor. No single item measured here is worth more than about 1.5 ms.

### Nintendogs scene by scene on calibrated timing (Overclock 0.61, frameskip up to 63)

Limiter off, `FRAMESKIP=63`, scripted taps; wall (VI) ms per emulated frame. 16.67 ms is
full speed. This is about what the limiter-on build does with its own auto frameskip.

| frames | scene | before | after |
|---|---|---|---|
| 100-300 | boot / logos | 16.92 | 17.00 |
| 300-800 | title, menus | 18.93 | **16.20** |
| 800-1400 | menus | 14.25 | 14.10 |
| 1400-2000 | kennel | 19.58 | 17.97 |
| 2000-2400 | kennel | 19.29 | 19.13 |
| 2400-2750 | kennel | 19.29 | 19.10 |
| 2750-3000 | puppy select | 20.20 | 19.93 |

Two changes made the difference:

- **Display capture fast path** (`gpu.cpp`, `NOODS_CAPTURE_LINE_FAST`). Capture source A to
  VRAM wrote each pixel through `memory.write<uint16_t>`, about 25 PPC instructions per pixel,
  even on skipped frames. A captured line is aligned to its own length and never crosses a
  4 KB page, so when the page is directly mapped, has no JIT code and no MPU check is active,
  the line is now stored straight into the page. The Nintendogs f3300 framebuffer and the
  Mario Kart DS checkpoint hashes are unchanged.
- **Strict-mode blocks are not re-adopted** (`arm_jit.cpp`, `NOODS_STRICT_NO_READOPT`). A
  block compiled while the MPU forces strict mode stops before every memory access, so the
  SDK `CpuFill32` loop became a 1-instruction block. MPU writes bump page epochs, but the
  re-adopt path accepted the same block again because its tail hash still matched (blocks of
  2 or fewer instructions are always re-adopted). Such blocks now carry a sentinel tail hash,
  so they are compiled afresh in the current mode. In 300-800 this removed most of the
  ~7.8k chain breaks per frame.

Tried and dropped: letting a conditional `BX` close a fused same-condition tail
(`popne {..., lr}; bxne lr`, common in the IRQ path). It hung at boot until the register
cache was flushed before the condition test, and with that fix every kennel window got
slower (19.9-22.7 ms), so it was reverted.

Where the rest goes, from a fastDispatch histogram in 1400-3000: ARM9 still returns to C++
about 5k times a frame and ARM7 about 3.5-3.9k. The ARM9 hot spots are the BIOS IRQ vector
and the SDK interrupt dispatcher (about 220-280 IRQs a frame), where `msr`/`mrs` mode
switches and conditional returns end blocks.

### Exact interpreter-mode PC sampler (Dolphin patch, not in this tree)

The JIT sampler only sees block entries. With `DOLPHIN_PCS_INTERP=1` and
`-C Dolphin.Core.CPUCore=0` (passed through `DOLPHIN_EXTRA` in `run2.sh`), the Dolphin
interpreter's inner loop samples the PC every 200 cycles. It is exact but slow, about 90 s per
310 emulated frames. `DOLPHIN_PCS_MEM1=1` also dumps MEM1 next to the sample file, so JIT
pool addresses can be disassembled afterwards.

## Wild World (USA) bring-up notes

* libogc2 builds need four emulation fixes that `dolphin-nogui-script.patch` includes: the mirrored EXI registers, `tw` conditions
  in the ARM64 JIT, EXI transfers with no device selected, and the word order of the SD card's CSD register (without the last one
  the card mounts read-only). It also flushes every SD card write, so saves survive `run.sh` killing Dolphin.
* `dolphin-nogui-script.patch` makes the fork's NoGUI frontend honour `--script` (it parses the flag but only the Qt
  frontend ran the script). Configure with `-DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DENABLE_QT=OFF -DENABLE_NOGUI=ON
  -DENABLE_VULKAN=OFF`; on recent Apple clang also pass `-DCMAKE_CXX_FLAGS=-DFMT_CONSTEVAL=` (bundled fmt 10.2.1 fails to
  compile its consteval path). Initialise the `Externals` submodules except Qt/FFmpeg-bin/SDL/mGBA.
* Put `[Interface] UsePanicHandlers = False` in the harness `Dolphin.ini`; otherwise a JitArm64 "discarded value"
  assertion aborts the run with a modal prompt.
* `autoboot.txt`: first line is the ROM path (`sd:/noods/roms/<name>.nds`), then `MAX_FRAMES=3000`. `EMULATE_AUDIO=0`
  turns SPU mixing off to measure its cost (about 1.1 ms/frame on the Wild World title screen at Overclock 0.61).
* Wild World boots through the logos (f<350), loads (f350-600) and then idles on "TOUCH TO START". Calibrated
  (Overclock 0.61) it needs about 21 ms/frame there (about 78%), default timing about 16.5 ms (100%). The ARM9 is halted
  about two thirds of the time; of the busy time roughly a third is the Nitro SDK cartridge read loop at `0x0211DDF0`
  (polling ROMCTRL/ROMDATAIN, about 7.8 512-byte blocks per frame) and the per-scanline HBlank IRQ (about 308 ARM9 IRQs
  per frame). `NOODS_CART_SPEED_PCT=250` (faster-than-hardware cart) only gained about 3%, so it stays at 100.
* Audio: when the SPU ring holds less than one 699-sample grain the audio thread used to play a flat hold slice, which at
  ~78% speed was a dropout every grain (heard as buzzing). It now spreads what is available over the slice (pitch follows
  speed) after waiting up to 12 ms while a slice is still queued. Hold slices over a 3000-frame run at Overclock 0.61:
  1092 before, 191 after (`AUDIO stretch_slices=.. hold_slices=..` in the checkpoint log).

### Scripted play-through notes (Wild World)
- `emulation.screenshot("name")` is added by the patch; use it for real frame captures. The G2 `fb_dump.bin` decode is only reliable for 2D-only frames, so compare against Dolphin screenshots before treating a picture as corrupt.
- `INPUT_A_REPEAT2_FROM/TO` is a second A-repeat window (same period/length). Pressing A on a keyboard screen switches the game to button-cursor mode where touch taps stop working, so type with `TAPS` and confirm with a tap, and keep A presses off keyboard screens.
- The Wii U VC dump (Rev 1) runs at the same speed as the USA Rev 0 ROM in this harness.

### Sampling profiler
The patch adds `emulation.pcprof_start(interval[, ptr, lo, hi])` and `emulation.pcprof_dump(path)`. Every `interval`
emulated Broadway cycles it records:
- the PC, written to `path` as `pc count` lines;
- with `ptr` (the address of `g_harnessArm9Pc` or `g_harnessArm7Pc`, exported by scripted-input builds), the emulated ARM
  PC when the host PC is in `[lo, hi)`, written to `path.guest` as `hostpc guestpc count`;
- the call stack (PC, LR and four return addresses from the r1 back chain), written to `path.stack`.

`stacks.py <nm -C -S output> <path.stack> <total samples> <function> [N]` groups the samples taken inside a function by
caller chain. Idle time shows up as `KThreadIdleMain`, so a high share there means the emulator thread is blocked; on the
Wild World loading screens that was the SD card driver waiting for IOS.
