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

#define NDS_SCREEN_WIDTH  256
#define NDS_SCREEN_HEIGHT 192

#define GBA_SCREEN_WIDTH  240
#define GBA_SCREEN_HEIGHT 160

struct WiiVideoSystem {
    void*    xfbList[2];
    int      currentXfb;
    u8*      texDataTop;
    u8*      texDataBottom;
    GXTexObj texObjTop;
    GXTexObj texObjBottom;
    bool     lastGbaMode;
};

#define DEBUG_OVERLAY_WIDTH  256
#define DEBUG_OVERLAY_HEIGHT  64

struct WiiDebugOverlay {
    u8*      texData;
    GXTexObj texObj;
    bool     enabled;
};

void Wii_VideoInit();
void Wii_VideoRender(const uint32_t* srcTop, const uint32_t* srcBottom,
                     bool gbaMode = false, bool uploadTextures = true);
bool Wii_GetTouchScreenRect(float* outLeft, float* outTop,
                            float* outRight, float* outBottom);
void Wii_VideoFlushAsync();
// v1.112: the next Wii_VideoRender source pointers are ready-made RGB565 textures
void Wii_VideoSetPreTiled(bool on);
void Wii_VideoSetDirect3D(const void* tex3d, uint32_t texGen, int screenIdx, uint32_t backdropRgb6, bool opaque3d, const void* behindTex = nullptr, uint32_t behindGen = 0);
struct WiiDirectM5Layer {
    const void* tex;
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
void Wii_VideoSetDirectM5(const WiiDirectM5Info* info);
// v1.108: GX is shared between the display loop and the emulator thread (hardware 3D)
uint32_t Wii_VideoRetraceCount();
void Wii_VideoDumpTiming(FILE *f);
void Wii_GxLock();
void Wii_GxUnlock();
void Wii_GxCopyFilter(bool display);
void Wii_GxRestoreDisplayState();
void Wii_DrawCursor(float x, float y);
void Wii_DebugOverlayInit();
void Wii_DebugOverlayPrint(int line, const char* fmt, ...);
void Wii_DebugOverlaySetEnabled(bool enabled);
bool Wii_DebugOverlayHasDirty();

#endif // WII_VIDEO_H
