/*
    Copyright (C) 2026 radicalten

    This file is part of NooDS-Wii.

    NooDS-Wii is free software: you can redistribute it and/or modify it
    under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    NooDS-Wii is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
    General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with NooDS-Wii. If not, see <https://www.gnu.org/licenses/>.
*/

#ifndef WII_VIDEO_H
#define WII_VIDEO_H

#include <gctypes.h>
#include <ogc/gx.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string>

#define NDS_SCREEN_WIDTH  256
#define NDS_SCREEN_HEIGHT 192

#define GBA_SCREEN_WIDTH  240
#define GBA_SCREEN_HEIGHT 160

// Everything on the display is laid out in a 640x480 space (the Wii Remote pointer's space too),
// whatever the TV mode: 480i, 576i and 240p all map it onto their own lines.
#define VIRTUAL_WIDTH     640
#define VIRTUAL_HEIGHT    480

struct WiiVideoSystem {
    void *xfbList[2];
    int currentXfb;
    u8 *texDataTop;
    u8 *texDataBottom;
    GXTexObj texObjTop;
    GXTexObj texObjBottom;
    bool lastGbaMode;
};

// Menu text layer: MENU_COLS x MENU_ROWS cells of 8x12, drawn MENU_SCALE times in the
// middle of the 640x480 space so it sits inside a CRT's safe area.
#define MENU_COLS   34
#define MENU_ROWS   16
#define MENU_CELL_W 8
#define MENU_CELL_H 12
#define MENU_SCALE  2

enum WiiMenuStyle {
    MENU_TEXT = 0, // plain light text
    MENU_HEADER,   // yellow group heading
    MENU_NOTICE,   // yellow message
    MENU_HINT,     // pale blue button hints
    MENU_DIM,      // greyed out
    MENU_VALUE,    // light blue
};

void Wii_VideoInit();
void Wii_VideoRender(const uint32_t *srcTop, const uint32_t *srcBottom, bool gbaMode = false,
                     bool uploadTextures = true);
bool Wii_GetTouchScreenRect(float *outLeft, float *outTop, float *outRight, float *outBottom);
void Wii_VideoFlushAsync();
// True while the TV runs at 240 progressive lines (Settings::videoMode).
bool Wii_Is240p();
// Full-screen keyboard (libwiiosk). Edits text and returns true on OK, false on cancel.
// Runs its own loop on the display thread; never call it with GX locked.
bool Wii_TextPrompt(const char *title, std::string &text, unsigned maxChars, bool (*filter)(uint32_t code, void *));
// v1.112: the next Wii_VideoRender source pointers are ready-made RGB565 textures
void Wii_VideoSetPreTiled(bool on);
void Wii_VideoSetDirect3D(const void *tex3d, uint32_t texGen, int screenIdx, uint32_t backdropRgb6, bool opaque3d,
                          const void *behindTex = nullptr, uint32_t behindGen = 0);
struct WiiDirectM5Layer {
    const void *tex;
    uint32_t texGen;
    uint16_t width;
    uint16_t height;
    int32_t startX;
    int32_t startY;
    int16_t pa, pb, pc, pd;
    uint8_t prio;
    bool wrap;
};
struct WiiDirectM5Info {
    WiiDirectM5Layer layers[2];
    int screenIdx;
    uint32_t backdropRgb6;
};
void Wii_VideoSetDirectM5(const WiiDirectM5Info *info);
// v1.108: GX is shared between the display loop and the emulator thread (hardware 3D)
uint32_t Wii_VideoRetraceCount();
void Wii_VideoDumpTiming(FILE *f);
void Wii_GxLock();
void Wii_GxUnlock();
void Wii_GxCopyFilter(bool display);
void Wii_GxRestoreDisplayState();
void Wii_DrawCursor(float x, float y);

// Touch: whether a point over the lower screen is covered by the upper screen drawn on top of
// it (corner layouts), and the lower screen's rotation turned back into DS coordinates.
bool Wii_TouchOccluded(float x, float y);
void Wii_TouchToDS(float u, float v, float *outS, float *outT);
void Wii_MenuInit();
// hud: only the first row, as a strip over the game, instead of the whole panel.
void Wii_MenuSetEnabled(bool enabled, bool hud);
void Wii_MenuText(int row, int style, const char *fmt, ...);
void Wii_MenuTitle(int row, const char *left, const char *right);
void Wii_MenuItem(int row, bool selected, bool dim, const char *label, const char *value);
// Tab names side by side from column 1; active is the open one.
void Wii_MenuTabs(int row, const char *const *names, int count, int active);
void Wii_MenuHud(const char *fmt, ...);

#endif // WII_VIDEO_H
