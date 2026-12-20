/*
    Copyright (C) 2019-2025 Hydr8gon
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

#pragma once

#include <cstdint>
#include <cstdio>
#include "defines.h"
#include "gpu.h"

class Core;

class Gpu2D {
  public:
    Gpu2D(Core *core, bool engine);
    void saveState(FILE *file);
    void loadState(FILE *file);

    void reloadRegisters();
    void updateWindows(int line);
    void drawGbaScanline(int line);
    void drawScanline(int line);

    void finishGx2D();

    uint32_t *getFramebuffer()
    {
        return framebuffer;
    }
    uint32_t getFbGen() const
    {
        return fbGen;
    }
    const uint32_t *getFbStripGen() const
    {
        return fbStripGen;
    }
    bool isDirectGx3DFrame() const
    {
        return directGx3DFrame;
    }
    uint32_t getDirectGx3DBackdrop() const
    {
        return directGx3DBackdrop;
    }
    bool hasDirectGx3DBehind() const
    {
        return directGx3DFrame && directGx3DHasBehind;
    }
    const uint32_t *getPre3DCache() const
    {
        return pre3dCache;
    }
    uint32_t getPre3DBehindGen() const
    {
        return pre3dBehindGen;
    }
    bool isDirectGxM5Frame() const
    {
        return directGxM5Frame;
    }
    void prepareDirectGxM5(Gpu::DirectM5Info &out);
    void composeDirectGxM5ForPeek(uint32_t *outRgb8);
    uint32_t *getRawLine()
    {
        return layers[0];
    }

    uint32_t readDispCnt()
    {
        return dispCnt;
    }
    uint16_t readBgCnt(int bg)
    {
        return bgCnt[bg];
    }
    uint16_t readWinIn()
    {
        return winIn;
    }
    uint16_t readWinOut()
    {
        return winOut;
    }
    uint16_t readBldCnt()
    {
        return bldCnt;
    }
    uint16_t readBldAlpha()
    {
        return bldAlpha;
    }
    uint16_t readMasterBright()
    {
        return masterBright;
    }

    void writeDispCnt(uint32_t mask, uint32_t value);
    void writeBgCnt(int bg, uint16_t mask, uint16_t value);
    void writeBgHOfs(int bg, uint16_t mask, uint16_t value);
    void writeBgVOfs(int bg, uint16_t mask, uint16_t value);
    void writeBgPA(int bg, uint16_t mask, uint16_t value);
    void writeBgPB(int bg, uint16_t mask, uint16_t value);
    void writeBgPC(int bg, uint16_t mask, uint16_t value);
    void writeBgPD(int bg, uint16_t mask, uint16_t value);
    void writeBgX(int bg, uint32_t mask, uint32_t value);
    void writeBgY(int bg, uint32_t mask, uint32_t value);
    void writeWinH(int win, uint16_t mask, uint16_t value);
    void writeWinV(int win, uint16_t mask, uint16_t value);
    void writeWinIn(uint16_t mask, uint16_t value);
    void writeWinOut(uint16_t mask, uint16_t value);
    void writeMosaic(uint16_t mask, uint16_t value);
    void writeBldCnt(uint16_t mask, uint16_t value);
    void writeBldAlpha(uint16_t mask, uint16_t value);
    void writeBldY(uint8_t value);
    void writeMasterBright(uint16_t mask, uint16_t value);

  private:
    bool queueGxTextLine(int line);
    bool queueGxBitmapLine(int line);
    Core *core;
    bool engine;

    uint32_t bgVramAddr, objVramAddr;
    uint8_t *palette, *oam;
    uint8_t **extPalettes;

    alignas(32) uint32_t framebuffer[256 * 192] = {}; // rows start on cache lines (claimRow)
    uint32_t layers[2][256] = {};
    int8_t priorities[2][256] = {};
    int8_t blendBits[2][256] = {};

    int internalX[2] = {};
    int internalY[2] = {};
    bool winHFlip[2] = {};
    bool winVFlag[2] = {};

    uint32_t dispCnt = 0;
    uint16_t bgCnt[4] = {};
    uint16_t bgHOfs[4] = {};
    uint16_t bgVOfs[4] = {};
    int16_t bgPA[2] = {};
    int16_t bgPB[2] = {};
    int16_t bgPC[2] = {};
    int16_t bgPD[2] = {};
    int32_t bgX[2] = {};
    int32_t bgY[2] = {};
    uint16_t winX1[2] = {};
    uint16_t winX2[2] = {};
    uint16_t winY1[2] = {};
    uint16_t winY2[2] = {};
    uint16_t winIn = 0;
    uint16_t winOut = 0;
    uint16_t bldCnt = 0;
    uint16_t mosaic = 0;
    uint16_t bldAlpha = 0;
    uint8_t bldY = 0;
    uint16_t masterBright = 0;

    FORCE_INLINE static uint32_t rgb5ToRgb6(uint32_t color)
    {
        return (color & 0xFFFC0000u) | ((color & 0x001Fu) << 1) | ((color & 0x03E0u) << 2) | ((color & 0x7C00u) << 3);
    }

    // v1.72: inline hot pixel helpers and precomputed window/brightness caches
    FORCE_INLINE void drawBgPixel(int bg, int line, int x, uint32_t pixel);
    FORCE_INLINE void drawObjPixel(int line, int x, uint32_t pixel, int8_t priority);
    FORCE_INLINE uint16_t fastRead16(uint32_t addr);
    FORCE_INLINE uint32_t fastRead32(uint32_t addr);
    FORCE_INLINE uint8_t fastRead8(uint32_t addr);
    template <bool GBA> FORCE_INLINE uint16_t fastRead16T(uint32_t addr);
    template <bool GBA> FORCE_INLINE uint32_t fastRead32T(uint32_t addr);
    template <bool GBA> FORCE_INLINE uint8_t fastRead8T(uint32_t addr);
    // precomputed per-scanline window mask (valid after updateWindows)
    uint8_t winMaskCache[256] = {};
    bool winMaskValid = false;
    bool soloTextLine(int bg, int line, uint32_t backdrop, bool raw);
    void vramDisplayLine(int line);
    bool soloBitmapLine(int bg, int line, uint32_t backdrop, bool raw);
    bool soloOpaqueDirectBitmapLine(int bg, int line, bool raw); // v1.118
    bool l1Needed = true;           // v1.114: this line needs the second (underneath) layer
    bool layer0Empty = false;       // true while layers[0] holds only backdrop/prio 4
    bool has3DTranslucent = false;  // true if 3D BG0 wrote any alpha<63 pixel on this line
    int objMinX = 256, objMaxX = 0; // horizontal span of DS OBJ pixels drawn on current line
    bool objDrewSemi = false;       // true if DS drawObjects wrote any semi-transparent pixel
    bool objWinAllOn = false;       // true if active windows enable OBJ across all 256 pixels

    // Per-scanline dirty cache for static Mode 0 non-3D lines (e.g. static bottom screen)
    // and pre-3D 2D layer cache for Mode 0 3D+2D lines (Engine A).
    struct LineCacheKey {
        uint32_t dispCnt;
        uint32_t vramBgGen;
        uint32_t vramObjGen;
        uint32_t palGen;
        uint32_t oamGen;
        uint32_t bgCnt01;
        uint32_t bgCnt23;
        uint32_t bgHOfs01;
        uint32_t bgHOfs23;
        uint32_t bgVOfs01;
        uint32_t bgVOfs23;
        uint32_t bldMisc;    // bldCnt | (bldAlpha << 16)
        uint32_t brightMisc; // masterBright | (mosaic << 16)
        int32_t intX0;
        int32_t intY0;
        int32_t intX1;
        int32_t intY1;
        uint32_t bgPAC0;
        uint32_t bgPAC1;
        uint16_t bldY;
        bool operator==(const LineCacheKey &o) const
        {
            return dispCnt == o.dispCnt && vramBgGen == o.vramBgGen && vramObjGen == o.vramObjGen &&
                   palGen == o.palGen && oamGen == o.oamGen && bgCnt01 == o.bgCnt01 && bgCnt23 == o.bgCnt23 &&
                   bgHOfs01 == o.bgHOfs01 && bgHOfs23 == o.bgHOfs23 && bgVOfs01 == o.bgVOfs01 &&
                   bgVOfs23 == o.bgVOfs23 && bldMisc == o.bldMisc && brightMisc == o.brightMisc && bldY == o.bldY &&
                   intX0 == o.intX0 && intY0 == o.intY0 && intX1 == o.intX1 && intY1 == o.intY1 && bgPAC0 == o.bgPAC0 &&
                   bgPAC1 == o.bgPAC1;
        }
    };
    LineCacheKey lineCacheKey[192] = {};
    bool lineCacheValid[192] = {};
    uint32_t fbGen = 1;
    uint32_t fbStripGen[48] = {};

    struct Pre3DCacheKey {
        uint32_t dispCnt;
        uint32_t vramBgGen;
        uint32_t vramObjGen;
        uint32_t palGen;
        uint32_t oamGen;
        uint32_t bgCnt01;
        uint32_t bgCnt23;
        uint32_t bgHOfs23;
        uint32_t bgVOfs23;
        uint32_t bgOfs1;    // bgHOfs[1] | (bgVOfs[1] << 16)
        uint32_t bldMosaic; // bldCnt | (mosaic << 16)
        bool operator==(const Pre3DCacheKey &o) const
        {
            return dispCnt == o.dispCnt && vramBgGen == o.vramBgGen && vramObjGen == o.vramObjGen &&
                   palGen == o.palGen && oamGen == o.oamGen && bgCnt01 == o.bgCnt01 && bgCnt23 == o.bgCnt23 &&
                   bgHOfs23 == o.bgHOfs23 && bgVOfs23 == o.bgVOfs23 && bgOfs1 == o.bgOfs1 && bldMosaic == o.bldMosaic;
        }
    };
    Pre3DCacheKey pre3dKey[192] = {};
    bool pre3dValid[192] = {};
    bool pre3dHasFront[192] = {};
    bool pre3dHasBehind[192] = {};
    bool pre3dOutPure2D[192] = {};
    bool pre3dOutDirect[192] = {};
    bool directGx3DFrame = false;
    bool directGx3DHasBehind = false;
    uint32_t pre3dBehindGen = 1;
    bool directGx3DLineZero[192] = {};
    uint32_t directGx3DBackdrop = 0;
    struct Direct3DObjKey {
        uint32_t dispCnt;
        uint32_t vramObjGen;
        uint32_t palGen;
        uint32_t misc;
        uint32_t winInOut;
        uint32_t win0Pack;
        uint32_t win1Pack;
        uint64_t objHash0;
        uint64_t objHash1;
        bool operator==(const Direct3DObjKey &o) const
        {
            return dispCnt == o.dispCnt && vramObjGen == o.vramObjGen && palGen == o.palGen && misc == o.misc &&
                   winInOut == o.winInOut && win0Pack == o.win0Pack && win1Pack == o.win1Pack &&
                   objHash0 == o.objHash0 && objHash1 == o.objHash1;
        }
    };
    Direct3DObjKey directGx3DObjKey[192] = {};
    bool directGx3DObjValid[192] = {};
    void backfillDirectGx3D(int upToLine);
    bool directGxM5Frame = false;
    bool directGxM5LineZero[192] = {};
    struct DirectM5ObjKey {
        uint32_t dispCnt;
        uint32_t vramObjGen;
        uint32_t palGen;
        uint32_t misc;
        uint64_t objHash0;
        uint64_t objHash1;
        bool operator==(const DirectM5ObjKey &o) const
        {
            return dispCnt == o.dispCnt && vramObjGen == o.vramObjGen && palGen == o.palGen && misc == o.misc &&
                   objHash0 == o.objHash0 && objHash1 == o.objHash1;
        }
    };
    DirectM5ObjKey directGxM5ObjKey[192] = {};
    bool directGxM5ObjValid[192] = {};
    uint32_t directGxM5DispCnt = 0;
    uint16_t directGxM5BgCnt[2] = {};
    uint32_t directGxM5Backdrop = 0;
    uint32_t directGxM5VramGen = 0;
    uint32_t directGxM5PalGen = 0;
    int8_t directGxM5MinBgPrio = 4;
    int32_t directGxM5StartX[2] = {};
    int32_t directGxM5StartY[2] = {};
    int16_t directGxM5PA[2] = {};
    int16_t directGxM5PB[2] = {};
    int16_t directGxM5PC[2] = {};
    int16_t directGxM5PD[2] = {};
    struct DirectM5TexKey {
        uint32_t dispCntBits = 0;
        uint16_t bgCnt = 0;
        uint32_t vramBgGen = 0;
        uint32_t palGen = 0;
        bool valid = false;
        bool operator==(const DirectM5TexKey &o) const
        {
            return valid && o.valid && dispCntBits == o.dispCntBits && bgCnt == o.bgCnt && vramBgGen == o.vramBgGen &&
                   palGen == o.palGen;
        }
    };
    DirectM5TexKey directGxM5TexKey[2] = {};
    uint32_t directGxM5TexGen[2] = {};
    void backfillDirectGxM5(int upToLine, bool prioReason = false);
    uint16_t pre3dOutBright[192] = {};
    uint64_t pre3dSlot0Mask[192] = {};
    uint32_t lastSeenSlot0Gen = 0;
    bool recordingSlot0Mask = false;
    uint64_t curSlot0Mask = 0;
    uint32_t *pre3dCache = nullptr; // [192 * 256] allocated only for Engine A (192 KB)
    uint8_t *pre3dFlags = nullptr;  // [192 * 256] bit0=front, bit1=canBlend

    // Mode 5 BG-only (pre-OBJ) scanline cache for static/semi-static extended affine BGs
    // (e.g. MKDS bottom screen where moving OBJs invalidate Tier 1 every frame).
    struct Mode5BgKey {
        uint32_t dispCntBg;
        uint32_t vramBgGen;
        uint32_t palGen;
        uint32_t bgCnt01;
        uint32_t bgCnt23;
        uint32_t bgHOfs01;
        uint32_t bgVOfs01;
        int32_t intX0;
        int32_t intY0;
        int32_t intX1;
        int32_t intY1;
        uint32_t bgPAC0;
        uint32_t bgPAC1;
        uint16_t mosaicBg;
        bool operator==(const Mode5BgKey &o) const
        {
            return dispCntBg == o.dispCntBg && vramBgGen == o.vramBgGen && palGen == o.palGen && bgCnt01 == o.bgCnt01 &&
                   bgCnt23 == o.bgCnt23 && bgHOfs01 == o.bgHOfs01 && bgVOfs01 == o.bgVOfs01 && intX0 == o.intX0 &&
                   intY0 == o.intY0 && intX1 == o.intX1 && intY1 == o.intY1 && bgPAC0 == o.bgPAC0 &&
                   bgPAC1 == o.bgPAC1 && mosaicBg == o.mosaicBg;
        }
    };
    Mode5BgKey mode5BgKey[192] = {};
    bool mode5BgValid[192] = {};
    uint32_t *mode5BgPx = nullptr; // [192 * 256] 18-bit RGB6 BG-only line (allocated lazily)
    int8_t *mode5BgPrio = nullptr; // [192 * 256] BG priority (0..3, or 4=backdrop)
    bool blendBitsNeeded = true;   // false when drawObjects can skip blendBits[0] stores
    bool bgOverwriteAll = false;   // true when drawExtended can skip prio <= p0[i] checks
    void buildWindowMask(int line);

    // v1.80: one parsed active-object list per scanline. It replaces the old
    // OAM rescan in each of the two object passes while preserving OAM order.
    struct ObjectLine {
        uint16_t object[3];
        int16_t x;
        int16_t spriteY;
        uint8_t width;
        uint8_t height;
        uint8_t width2;
        uint8_t height2;
        int8_t priority;
        uint8_t type;
    } __attribute__((aligned(4)));
    ObjectLine objectLine[128] = {};
    int objectLineCount = 0;
    bool objectLineHasWin = false;
    int buildObjectLine(int line);
    // v1.123: which OAM entries can touch each line, rebuilt when OAM is written
    struct ParsedObj {
        uint16_t object[3];
        int16_t x;
        int16_t y;
        uint8_t width;
        uint8_t height;
        uint8_t width2;
        uint8_t height2;
        int8_t priority;
        uint8_t type;
    };
    ParsedObj parsedObj[128] = {};
    uint32_t objMask[192][4] = {};
    uint64_t objLineHash0[192] = {};
    uint64_t objLineHash1[192] = {};
    uint32_t objMaskGen = 0;
    void buildObjectMask();
    int buildObjectLineDs(int line);
    static uint8_t s_brightIncTable[64][17];
    static uint8_t s_brightDecTable[64][17];
    static bool s_brightTablesReady;
    static void ensureBrightTables();
    // v1.74: GBA 5-bit brightness LUTs (reuse same ensure)
    static uint8_t s_brightIncTable5[32][17];
    static uint8_t s_brightDecTable5[32][17];
    // v1.73: alpha-blend LUT for common eva+evb==16 case (17*4096)
    static uint8_t s_alphaLUT[17][4096];
    static bool s_alphaLUTReady;
    static void ensureAlphaLUT();
    FORCE_INLINE static uint8_t alphaBlend6(uint8_t src, uint8_t dst, uint8_t eva);

    template <bool gbaMode> void drawText(int bg, int line);
    template <bool gbaMode> void drawAffine(int bg, int line);
    template <bool gbaMode> void drawAffineImpl(int bg, int line);
    void drawExtended(int bg, int line);
    void drawExtendedGba(int bg, int line);
    void drawLarge(int bg, int line);
    bool objReference = false; // diagnostic dual-render only
    template <bool gbaMode> void drawObjects(int line, bool window);
    template <bool gbaMode> void drawObjectsImpl(int line, bool window);
};

#include <stdint.h>
// buildWindowMask chooses a control byte from these four. If each byte has
// the BG bit, the resulting mask necessarily has it for every x.
static inline bool gbaAffineAllWindowsAllow(uint16_t winIn, uint16_t winOut, uint8_t bgBit)
{
    return (winIn & (winIn >> 8) & winOut & (winOut >> 8) & bgBit) != 0;
}

#include <cstdint>
#ifdef NOODS_V180_PROFILE
#include <tuxedo/ppc/clock.h>
#include <tuxedo/ppc/intrinsics.h>
extern uint64_t g_gx2dTicks[8];
struct Gx2DProfileScope {
    unsigned index;
    uint64_t start;
    explicit Gx2DProfileScope(unsigned i) : index(i), start(PPCGetTickCount()) {}
    ~Gx2DProfileScope()
    {
        g_gx2dTicks[index] += PPCGetTickCount() - start;
    }
};
#define GX2D_PROFILE_QUEUE() Gx2DProfileScope gx2dQueueScope(0)
#define GX2D_PROFILE_BEGIN() uint64_t gx2dPhaseStart = PPCGetTickCount()
#define GX2D_PROFILE_MARK(i)                                                                                           \
    do {                                                                                                               \
        uint64_t now = PPCGetTickCount();                                                                              \
        g_gx2dTicks[i] += now - gx2dPhaseStart;                                                                        \
        gx2dPhaseStart = now;                                                                                          \
    } while (0)
#else
#define GX2D_PROFILE_QUEUE()                                                                                           \
    do {                                                                                                               \
    } while (0)
#define GX2D_PROFILE_BEGIN()                                                                                           \
    do {                                                                                                               \
    } while (0)
#define GX2D_PROFILE_MARK(i)                                                                                           \
    do {                                                                                                               \
    } while (0)
#endif

#include <cstdint>
#ifndef NOODS_GX_2D
#define NOODS_GX_2D 0
#endif
#ifndef NOODS_GX_2D_IO
#define NOODS_GX_2D_IO 0
#endif
#ifndef NOODS_GX_2D_BATCH
#define NOODS_GX_2D_BATCH 0
#endif
#ifndef NOODS_GX_2D_PAL_CACHE
#define NOODS_GX_2D_PAL_CACHE 0
#endif
#ifndef NOODS_GX_2D_VERIFY
#define NOODS_GX_2D_VERIFY 0
#endif
#ifndef NOODS_GX_2D_BITMAP
#define NOODS_GX_2D_BITMAP 0
#endif
#if NOODS_GX_2D_BITMAP && (!NOODS_GX_2D || !NOODS_GX_2D_BATCH || NOODS_GX_2D_IO < 7)
#error GX_2D_BITMAP requires GX_2D=1, GX_2D_BATCH=1 and GX_2D_IO>=7
#endif
// Snapshot at the emulated scanline, not at end-of-frame: no guest VRAM or
// palette pointers survive into the queued draw. CI8 images are 256x4; only
// row zero is sampled (at its texel center).
struct alignas(32) Gx2DLine {
    uint8_t indices[4][1024];
    uint8_t palettes[4][512];
#if NOODS_GX_2D_BITMAP
    bool bitmap; // indices[0][0..511] is a linear big-endian RGB5A3 row
#endif
    uint16_t backdrop;
    uint8_t enabled, priority[4];
#if NOODS_GX_2D_IO >= 4
    const uint8_t *paletteRefs[4];
#endif
};
Gx2DLine *gx2dBegin(unsigned engine, unsigned line);
bool gx2dSetPalette(Gx2DLine *row, unsigned engine, unsigned bg, const uint8_t *src, bool eight);
void gx2dDiscard(unsigned engine, unsigned line);
void gx2dFinish(unsigned engine, uint32_t *framebuffer);
// Call only after the old core and its GX submissions have stopped.
void gx2dReleaseCaches();
extern uint32_t g_gx2dStats[8]; // queued lines, BGs, passes, compared px, wrong px, 4bpp, 8bpp, alloc failures

#if NOODS_GX_2D_BITMAP
extern uint32_t g_gxBitmapStats[4]; // lines, compared pixels, wrong pixels, finish passes
#endif

#include <cstdint>
#include <cstring>

namespace NoodsGx2D {
inline uint32_t unpack565(uint16_t p)
{
    // Original RGB5 colors survived GX RGB8 expansion and RGB565 copying.
    // Drop the replicated low green bit, then use DS's even 5->6 expansion.
    return ((p >> 10) & 0x3Eu) | ((p & 0x7C0u) << 1) | ((p & 31u) << 13);
}

// Inspect all palette bytes on each call: no generation-counter assumption.
// A changed guest byte invalidates both converted variants before reuse.
struct PaletteCache {
    uint8_t raw[512] = {}, converted[2][512] = {};
    unsigned valid = 0, conversions = 0;
    const uint8_t *get(const uint8_t *src, bool eight)
    {
        if (!valid || std::memcmp(raw, src, 512)) {
            std::memcpy(raw, src, 512);
            valid = 0;
        }
        const unsigned kind = eight ? 1 : 0;
        if (!(valid & (1u << kind))) {
            NoodsGx::packPalette(raw, converted[kind], 256, true);
            if (!eight)
                for (unsigned bank = 1; bank < 16; ++bank)
                    converted[kind][bank * 32] = converted[kind][bank * 32 + 1] = 0;
            valid |= 1u << kind;
            ++conversions;
        }
        return converted[kind];
    }
};
// Frame-local immutable storage; reset only after the previous GX fence.
struct alignas(32) PalettePool {
    static constexpr unsigned CAPACITY = 768;
    uint8_t raw[512], values[CAPACITY][512];
    const uint8_t *current[2] = {nullptr, nullptr};
    unsigned count = 0;
    bool valid = false;
    void reset()
    {
        count = 0;
        valid = false;
        current[0] = current[1] = nullptr;
    }
    const uint8_t *get(const uint8_t *src, bool eight)
    {
        if (!valid || std::memcmp(raw, src, 512)) {
            std::memcpy(raw, src, 512);
            valid = true;
            current[0] = current[1] = nullptr;
        }
        const unsigned k = eight ? 1 : 0;
        if (current[k]) return current[k];
        if (count == CAPACITY) return nullptr; // caller retains embedded fallback
        uint8_t *dst = values[count++];
        NoodsGx::packPalette(raw, dst, 256, true);
        if (!eight)
            for (unsigned bank = 1; bank < 16; ++bank)
                dst[bank * 32] = dst[bank * 32 + 1] = 0;
        return current[k] = dst;
    }
};
// Transaction-local GX small-TLUT residency. Pointer identity is safe only
// because every palette snapshot stays immutable until the completion fence.
struct TlutSlots {
    static constexpr unsigned CAPACITY = 16;
    const uint8_t *resident[CAPACITY] = {};
    unsigned next = 0;
    unsigned get(const uint8_t *palette, bool &upload, unsigned pinned = 0)
    {
        for (unsigned i = 0; i < CAPACITY; ++i)
            if (resident[i] == palette) {
                upload = false;
                return i;
            }
        // A layered draw pins at most four of the sixteen slots. Do not evict
        // an earlier layer while resolving the remaining layers for one quad.
        while (pinned & (1u << next))
            next = (next + 1) % CAPACITY;
        const unsigned slot = next;
        next = (next + 1) % CAPACITY;
        resident[slot] = palette;
        upload = true;
        return slot;
    }
};
// Stable per-BG TLUT names avoid rebinding atlas textures for changing palette
// snapshots. Equal pointers may share an earlier active BG's slot this draw.
struct LayerTlutSlots {
    const uint8_t *resident[4] = {}, *selected[4] = {};
    unsigned chosen[4] = {};
    void begin()
    {
        for (unsigned i = 0; i < 4; ++i)
            selected[i] = nullptr;
    }
    unsigned get(unsigned bg, const uint8_t *palette, bool &upload)
    {
        unsigned slot = bg;
        for (unsigned i = 0; i < bg; ++i)
            if (selected[i] == palette) {
                slot = chosen[i];
                break;
            }
        selected[bg] = palette;
        chosen[bg] = slot;
        upload = resident[slot] != palette;
        resident[slot] = palette;
        return slot;
    }
};
struct AtlasSlice {
    unsigned base, height;
};
inline AtlasSlice atlasSlice(unsigned y, unsigned end)
{
    const unsigned base = y & ~3u;
    return {base, ((end + 3u) & ~3u) - base};
}
inline unsigned orderedLayers(unsigned enabled, const uint8_t *priority, uint8_t *order)
{
    unsigned count = 0;
    for (int p = 3; p >= 0; --p)
        for (int bg = 3; bg >= 0; --bg)
            if ((enabled & (1u << bg)) && priority[bg] == p) order[count++] = bg;
    return count;
}
inline bool eligibleBitmap(bool engineB, uint32_t dc, uint16_t cnt, uint16_t blend, uint8_t by, uint16_t master)
{
    const unsigned mode = dc & 7;
    const unsigned effect = (blend >> 6) & 3;
    return engineB && ((dc >> 16) & 3) == 1 && mode >= 3 && mode <= 5 && (dc & 0x1F00u) == 0x800u &&
           !(dc & ((1u << 3) | 0xE000u)) && (cnt & 0x84u) == 0x84u && !(cnt & (1u << 6)) && !(master & 0xC000u) &&
           (effect == 0 || (effect >= 2 && by == 0));
}
inline uint32_t bitmapPair(uint32_t little)
{
    const uint32_t a = (little & 0xFFFFu) & (0u - ((little >> 15) & 1u));
    const uint32_t b = (little >> 16) & (0u - (little >> 31));
    return (a << 16) | b;
}
inline uint16_t bitmapPixel(uint16_t pixel)
{
    // RGB5A3 bit15=0 would otherwise expose partial alpha, unlike DS bit15=0.
    // Keep DS BGR5 channel order; the dedicated GX stage swaps texture R/B.
    return (pixel & 0x8000u) ? pixel : 0;
}
inline bool eligible(bool engineB, uint32_t dc, uint16_t blend, uint16_t master)
{
    return engineB && ((dc >> 16) & 3) == 1 && !(dc & 7) && !(dc & ((1u << 3) | (1u << 12) | 0xE000u | (1u << 30))) &&
           (dc & 0xF00u) && !(blend & 0xC0u) && !(master & 0xC000u);
}
inline uint32_t fourPixels(uint32_t v, bool reverse)
{
    if (reverse) return ((v & 0xF000u) << 12) | ((v & 0xF00u) << 8) | ((v & 0xF0u) << 4) | (v & 15u);
    return ((v & 15u) << 24) | ((v & 0xF0u) << 12) | (v & 0xF00u) | ((v >> 12) & 15u);
}
inline void storeBe32(uint8_t *dst, uint32_t value)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    value = __builtin_bswap32(value);
#endif
    std::memcpy(dst, &value, 4);
}
// Output a contiguous eight-pixel row. The caller owns clipping/CI8 tiling.
inline void linearTileRow(uint8_t *out, uint16_t tile, uint32_t lo, uint32_t hi, bool eight)
{
    const bool flip = tile & (1u << 10);
    if (eight) {
        storeBe32(out, flip ? hi : __builtin_bswap32(lo));
        storeBe32(out + 4, flip ? lo : __builtin_bswap32(hi));
    } else {
        const uint32_t bank = ((tile >> 8) & 0xF0u) * 0x01010101u;
        storeBe32(out, bank | fourPixels(flip ? lo >> 16 : lo, flip));
        storeBe32(out + 4, bank | fourPixels(flip ? lo : lo >> 16, flip));
    }
}
inline void tileRow(uint8_t *dst, int left, uint16_t tile, uint32_t lo, uint32_t hi, bool eight)
{
#if NOODS_GX_2D_IO >= 3
    // A full aligned row stays inside one GX CI8 tile: two word stores replace
    // eight indexed byte stores. Edge/clipped/unaligned rows keep scalar code.
    if ((unsigned)left <= 248u && !(left & 7)) {
        uint8_t *out = dst + (left / 8) * 32;
        const bool flip = tile & (1u << 10);
        if (eight) {
            storeBe32(out, flip ? hi : __builtin_bswap32(lo));
            storeBe32(out + 4, flip ? lo : __builtin_bswap32(hi));
        } else {
            const uint32_t bank = ((tile >> 8) & 0xF0u) * 0x01010101u;
            storeBe32(out, bank | fourPixels(flip ? lo >> 16 : lo, flip));
            storeBe32(out + 4, bank | fourPixels(flip ? lo : lo >> 16, flip));
        }
        return;
    }
#endif
    for (int k = 0; k < 8; ++k) {
        const int x = left + k;
        if ((unsigned)x >= 256u) continue;
        const int sx = (tile & (1u << 10)) ? 7 - k : k;
        const unsigned idx = eight ? ((sx < 4 ? lo : hi) >> ((sx & 3) * 8)) & 255u : (lo >> (sx * 4)) & 15u;
        dst[(x / 8) * 32 + (x & 7)] = eight ? idx : ((tile >> 8) & 0xF0u) | idx;
    }
}
} // namespace NoodsGx2D
