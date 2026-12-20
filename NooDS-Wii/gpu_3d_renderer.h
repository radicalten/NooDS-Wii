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
#include <vector>

#ifndef NOODS_V160_GX_DELTA
#define NOODS_V160_GX_DELTA 1
#endif
#ifndef NOODS_V161_GX_OVERLAY
#define NOODS_V161_GX_OVERLAY 0
#endif
#ifndef NOODS_GX_DIRECT_3D
#define NOODS_GX_DIRECT_3D 1
#endif

extern "C" {
#include <tuxedo/thread.h>
}

class Core;
struct Vertex;
struct _Polygon;

class Gpu3DRenderer {
  public:
    Gpu3DRenderer(Core *core);
    ~Gpu3DRenderer();

    void saveState(FILE *file);
    void loadState(FILE *file);

    void drawScanline(int line);
    uint32_t *getLine(int line);
    void ensureCpuUnpacked();
    uint8_t getLineAlphaClass(int line)
    {
        if (!hwFrame) return 2;
        ensureCpuUnpacked();
        return hwLineAlphaClass[line];
    }
    bool isHwFrame() const
    {
        return hwFrame;
    }
    const void *getDirectTex() const
    {
        return (hwFrame && hwDirectTex) ? hwDirectTex : nullptr;
    }
    uint32_t getDirectTexGen() const
    {
        return hwDirectTexGen;
    }
    bool isClearOpaque() const
    {
        return hwClearOpaque;
    }
#if NOODS_V161_GX_OVERLAY
    void prepareGxOverlay();
#endif

    uint16_t readDisp3DCnt()
    {
        return disp3DCnt;
    }

    void writeDisp3DCnt(uint16_t mask, uint16_t value);
    void writeEdgeColor(int index, uint16_t mask, uint16_t value);
    void writeClearColor(uint32_t mask, uint32_t value);
    void writeClearDepth(uint16_t mask, uint16_t value);
    void writeFogColor(uint32_t mask, uint32_t value);
    void writeFogOffset(uint16_t mask, uint16_t value);
    void writeFogTable(int index, uint8_t value);
    void writeToonTable(int index, uint16_t mask, uint16_t value);

  private:
    Core *core;

    bool resShift = false;
    // Lazily allocated software 3D buffers (allocated on first actual use
    // via ensureFb0() / ensureSwBuffers()). Keeps the 512-pixel row stride so
    // row indexing (y * 512) stays unchanged; allocates 192 rows when
    // highRes3D == 0 (~2.53 MiB total, saving ~2.53 MiB) and grows to 384 rows
    // (~5.06 MiB total) on demand if highRes3D is enabled.
    static constexpr size_t SW_LINE_COUNT_LO = 192u;
    static constexpr size_t SW_LINE_COUNT_HI = 384u;
    static constexpr size_t SW_PIXEL_COUNT_LO = 512u * SW_LINE_COUNT_LO;
    static constexpr size_t SW_PIXEL_COUNT_HI = 512u * SW_LINE_COUNT_HI;
    size_t swFb0Cap = 0;    // pixels currently allocated in framebuffer[0]
    size_t swRestCap = 0;   // pixels currently allocated in fb1/depth/attrib/stencil
    size_t swRestLines = 0; // rows currently allocated in linePolyIndices
    uint32_t *framebuffer[2] = {};
    int32_t *depthBuffer[2] = {};
    uint32_t *attribBuffer[2] = {};
    uint8_t *stencilBuffer = nullptr;
    void ensureFb0(bool hiRes = false);
    void ensureSwBuffers(bool hiRes = false);
    bool stencilClear[256 * 2] = {};

    int polygonTop[2048] = {};
    int polygonBot[2048] = {};
    bool polygonSharesSameIdOpaqueEdge[2048] = {};
    // v1.72: per-polygon cached texture/palette bases for fast pixel fetch
    uint8_t *cachedTexSlot0[2048] = {};
    uint8_t *cachedTexSlot1[2048] = {};
    uint8_t *cachedPalSlot[2048] = {};
    uint8_t *cachedTexPalBase[2048] = {}; // for fmt5
    bool cachedUseFastTex[2048] = {};
    // v1.85: line-independent part of drawPolygon, computed once per polygon at line 0.
    struct PolyInvariant {
        bool skip; // zero-area triangle: nothing to draw
        bool shallowXMajorEdge, duplicateAdjacent, thinTriangle, horizontalLine;
        int start;
    };
    PolyInvariant polyInv[2048] = {};
    PolyInvariant computePolyInvariant(_Polygon *polygon);
    // v1.73: per-scanline active polygon lists (built once per frame, safe for dynamic)
    int linePolyCount[384] = {};
    int (*linePolyIndices)[256] = nullptr; // [192 or 384][256], lazily allocated with SW buffers
    bool linePolyOverflow[384] = {};

    // Tuxedo Thread Structures
    uint8_t activeThreads = 0;
    KThread threads[4]; // Supporting up to 4 parallel threads on the platform
    uint8_t *threadStacks[4] = {};
    volatile int ready[192 * 2]; // Thread safe synchronization indicators

    uint16_t disp3DCnt = 0;
    uint16_t edgeColor[8] = {};
    uint32_t clearColor = 0;
    uint16_t clearDepth = 0;
    uint32_t fogColor = 0;
    uint16_t fogOffset = 0;
    uint8_t fogTable[32] = {};
    uint16_t toonTable[32] = {};

    static uint32_t rgba5ToRgba6(uint32_t color);

    uint32_t *getLine1(int line);

    static sptr drawThreadedEntryPoint(void *arg);
    void drawThreaded(int thread);
    void drawScanline1(int line);
    void finishScanline(int line);

    uint8_t *getTexture(uint32_t address);
    uint8_t *getPalette(uint32_t address);

    static uint32_t interpolateLinear(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2);
    static uint32_t interpolateLinRev(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2);
    static uint32_t interpolateFactor(uint32_t factor, uint32_t shift, uint32_t v1, uint32_t v2);
    static uint32_t interpolateColor(uint32_t c1, uint32_t c2, uint32_t x1, uint32_t x, uint32_t x2);

    uint32_t readTexture(_Polygon *polygon, int s, int t);
    uint32_t readTextureCached(int polyIdx, _Polygon *polygon, int s, int t);
    void drawPolygon(int line, int polygonIndex);

    // v1.108: hardware (GX) rendering, gx3d.cpp
    bool hwFrame = false;
    uint8_t hwLineAlphaClass[192] = {};
    uint8_t *hwDirectTex = nullptr;
    uint32_t hwDirectTexGen = 0;
    bool hwClearOpaque = false;
    bool hwCpuUnpacked = true;
    // Temporary output of reference coverage calculation for GX flat spans.
    bool gxSpanCapture = false;
    uint32_t gxSpanBegin = 0, gxSpanEnd = 0;
    void drawFrameGx();
#if NOODS_GX_HW_TNL
    void drawFrameGxHwTnl();
#endif
#if NOODS_V160_GX_DELTA
    void applyGxDelta();
#endif
    void gxDrawShadows();
    float gxWMin = 1.0f;
    int gxGetTexture(_Polygon *polygon);
    uint32_t gxTextureHash(_Polygon *polygon);
    // v1.101: out-of-line perspective span loop (see gpu_3d_renderer.cpp)
    struct SpanCtx {
        _Polygon *polygon;
        int polygonIndex;
        int line;
        uint32_t x1, x2, x3, x4, x1e, x4e;
        uint32_t x1a, x2a, x3a, x4a;
        uint32_t w0, w1, z0, z1, r0, r1, g0, g1, b0, b1, sB0, sB1, tB0, tB1;
        int aaRightX0, aaRightY0, aaRightX1, aaRightY1;
        bool horizontal, aaRightXMajor, swappedEdges;
    };
    void drawSpanPersp(const SpanCtx &c);
    void drawSpanFlat4(const SpanCtx &c);
    uint32_t spanEdgeAlpha(const SpanCtx &c, uint32_t x);
};
