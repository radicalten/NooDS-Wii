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
