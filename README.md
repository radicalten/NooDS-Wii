## About 
NooDS-Wii is a port of Hydr8gon's NooDS emulator to the wii by radicalten. <br />
Additional commits by cmyksoda and quatric.

## Instructions:
NooDS-Wii requires original DS (Not DSi or 3ds) bios files: <br />
Settings::bios9Path    = "sd:/noods/bios/bios9.bin"; <br />
Settings::bios7Path    = "sd:/noods/bios/bios7.bin"; <br />
Settings::firmwarePath = "sd:/noods/bios/firmware.bin"; <br />
Settings::gbaBiosPath  = "sd:/noods/bios/gba_bios.bin"; <br />

The program starts in the sd:/noods/ folder and will search for these files in sd:/noods/bios/ <br />
You may store your roms in a preferred place such as sd:/noods/roms, sd:/noods/nds, or sd:/noods/gba  <br />

## Current Progress:
3D games run at 20-60 fps, 2D at 40-60 fps  <br />
Wii remote, Gamecube controller, Wii Classic controller, USB game controllers and USB keyboards are supported.

## Building
Needs devkitPPC, [libogc2](https://github.com/extremscorner/libogc2) (with its libfat) and the `ppc-libpng` and `ppc-zlib`
portlibs. The input, update and keyboard libraries are git submodules:
```
git clone --recurse-submodules https://github.com/radicalten/NooDS-Wii.git
cd NooDS-Wii
make
```
In a tree that is already cloned, run `git submodule update --init`. Parts can be left out with these switches:

| Switch | Leaves out |
| --- | --- |
| `WII_INPUT=0` | libwiiinput; uses the in-tree Wii Remote / GameCube polling (also turns the microphone off) |
| `WII_UPDATE=0` | the update check |
| `WII_OSK=0` | the on-screen keyboard |
| `WII_MIC=0` | the microphone |

The update check looks at the releases of `radicalten/NooDS-Wii`; `make UPDATE_OWNER=name` points it at a fork. The version it
compares with comes from the git tag, or from the `VERSION` file.

Dolphin 2609 and older do not start libogc2 builds. `tools/dolphin-harness` has a patch that does.

## Microphone
A Wii Speak or a USB microphone is used as the DS microphone. It is looked for when a DS game starts, and can be turned off in the
audio settings. The Wii Speak needs its firmware in `sd:/noods/pmic_firm.bin`, which is not included.

## Overlay
Put a PNG in `sd:/noods/overlay.png` and turn on Overlay in the screen settings to draw it around the two DS screens. The Wii U
Virtual Console layouts with one large and one small screen area are recognised by size (854x480 and 1280x720). For any other
picture, give the screen openings in the picture's own pixels in `sd:/noods/overlay.txt`:
```
top X Y W H
bottom X Y W H
```

## Libraries
- [libwiiinput](https://github.com/quatric/libwiiinput) reads every controller: Wii Remote (with Nunchuk or Classic Controller),
  GameCube pads, the GameCube adapter for Wii U, USB game controllers and a USB keyboard as a controller. It also has the
  microphone drivers.
- [libwiiupdate](https://github.com/quatric/libwiiupdate) checks GitHub for a newer release when the app starts and offers to install it
  from the file browser or settings menu (never while a game is running).
- [libwiiosk](https://github.com/quatric/libwiiosk) is the on-screen keyboard, used to enter the DS nickname.

## Channel Icon
<img width="128" height="48" alt="icon" src="https://github.com/user-attachments/assets/abfebd7a-7400-481c-ad71-ae433ccf3670" />
<br />
Channel icon designed by Niuus based on Hydr8gon's NooDS logo.
