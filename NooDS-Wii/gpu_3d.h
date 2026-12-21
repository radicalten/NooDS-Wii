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
#include <queue>
#include <vector>

#include "defines.h"

class Core;

enum GXState { GX_IDLE = 0, GX_RUNNING, GX_HALTED };

struct Entry {
    uint8_t command;
    uint32_t param;

    Entry() : command(0), param(0) {}
    Entry(uint8_t command, uint32_t param) : command(command), param(param) {}
};

struct G3dNoInit {};

struct Matrix {
    int32_t data[4 * 4];

    Matrix()
    {
        data[0] = 1 << 12;
        data[1] = 0;
        data[2] = 0;
        data[3] = 0;
        data[4] = 0;
        data[5] = 1 << 12;
        data[6] = 0;
        data[7] = 0;
        data[8] = 0;
        data[9] = 0;
        data[10] = 1 << 12;
        data[11] = 0;
        data[12] = 0;
        data[13] = 0;
        data[14] = 0;
        data[15] = 1 << 12;
    }
    explicit Matrix(G3dNoInit) {}

    Matrix operator*(Matrix &mtx);
};

struct Vector {
    int32_t x, y, z;

    Vector() : x(0), y(0), z(0) {}
    explicit Vector(G3dNoInit) {}

    int32_t operator*(Vector &vtr);
    Vector operator*(Matrix &mtx);
};

struct Vertex : Vector {
    int32_t w;
    int16_t s, t;
    uint32_t color;

    Vertex() : Vector(), w(0), s(0), t(0), color(0) {}
    explicit Vertex(G3dNoInit) : Vector(G3dNoInit{}) {}

    Vertex operator*(Matrix &mtx);
};

struct _Polygon {
    uint32_t textureAddr = 0, paletteAddr = 0;
    uint16_t sizeS = 0, sizeT = 0;
    uint8_t textureFmt = 0;
    bool repeatS = false, repeatT = false;
    bool flipS = false, flipT = false;
    bool transparent0 = false;

    uint16_t vertices = 0;
    uint8_t size = 0;
    int8_t wShift = 0;
    bool wBuffer = false;
    bool crossed = false;
    bool clockwise = false;

    uint8_t mode = 0;
    uint8_t alpha = 0;
    uint8_t id = 0;
    bool transNewDepth = false;
    bool depthTestEqual = false;
    bool fog = false;
};

#ifndef NOODS_GX_HW_TNL
#define NOODS_GX_HW_TNL 0
#endif

#if NOODS_GX_HW_TNL
static constexpr uint32_t HW_MAX_VERTS = 16384;
static constexpr uint32_t HW_MAX_BATCHES = 2048;
static constexpr uint32_t HW_MAX_POS_MTX = 2048;
static constexpr uint32_t HW_MAX_PROJ_MTX = 64;
static constexpr uint32_t HW_MAX_VIEWPORTS = 32;

static constexpr uint8_t HW_FLAG_SKINNED = 1u << 0;

struct HwVertex {
    int16_t x, y, z;
    uint16_t mtxIdx;
    int16_t s, t;
    uint32_t rgba;
};

struct HwPosMtx {
    float m[3][4];
};

struct HwProjMtx {
    float m[4][4];
    uint8_t type;        // 0 = GX_PERSPECTIVE, 1 = GX_ORTHOGRAPHIC
    uint8_t flipZ;       // 1 if DS p[11] > 0
    uint8_t foldIntoPos; // 1 if general affine projection in m[0..2][0..3]
    uint8_t pad;
};

struct HwViewport {
    uint16_t x, y, w, h;
};

struct HwBatch {
    uint32_t textureAddr, paletteAddr;
    uint16_t sizeS, sizeT;
    uint16_t firstVert, vertCount;
    uint16_t posMtxIdx;
    uint8_t projMtxIdx, vpIdx;
    uint8_t primType; // 0=tris, 1=quads, 2=tristrip, 3=quadstrip
    uint8_t cullMode; // 0=none, 1=front(keep CCW), 2=back(keep CW), 3=all(skip)
    uint8_t textureFmt;
    uint8_t mode;  // 0=modulate, 1=decal, 2=toon, 3=shadow
    uint8_t alpha; // 0..63
    uint8_t id;    // 0..63
    uint8_t flags; // HW_FLAG_SKINNED
    uint8_t bits;  // b0:repS b1:repT b2:flipS b3:flipT b4:trans0 b5:transNewDepth b6:depthTestEqual b7:fog
};
#endif

class Gpu3D {
    friend class ArmPpcJit;

  public:
    // Auto frameskip: the next rendered frame is dropped, so skip building vertices/polygons for it.
    // Declared outside the GX_HW_TNL block: gpu.cpp uses it in every configuration.
    bool skipGeometry = false;
    // Debug: one line of geometry-engine state for the test harness checkpoint log.
    void debugState(uint32_t out[10]) const
    {
        out[0] = state;
        out[1] = rawFifo.entryCount;
        out[2] = rawFifo.wordCount;
        out[3] = rawFifo.decCmds;
        out[4] = pipeSize;
        out[5] = fifo.count;
        out[6] = gxStat;
        out[7] = gxFifo;
        out[8] = gxFifoCount;
        out[9] = rawFifo.head;
    }
    _Polygon *polygonsOut = polygons2;
    Vertex *verticesOut = vertices2;
    uint16_t polygonCountOut = 0;
    uint16_t vertexCountOut = 0;
#if NOODS_GX_HW_TNL
    HwVertex *hwVertsOut = nullptr;
    HwBatch *hwBatchesOut = nullptr;
    HwPosMtx *hwPosMtxOut = nullptr;
    HwProjMtx *hwProjMtxOut = nullptr;
    HwViewport *hwVpOut = nullptr;
    uint16_t hwVertCountOut = 0;
    uint16_t hwBatchCountOut = 0;
    uint16_t hwPosCountOut = 0;
    uint16_t hwProjCountOut = 0;
    uint16_t hwVpCountOut = 0;
    bool hwTnlOut = false;
    bool hwWBufferOut = false;
#endif

    Gpu3D(Core *core) : core(core) {}
    void saveState(FILE *file);
    void loadState(FILE *file);

    void runCommands();
    void swapBuffers();
    bool shouldSwap()
    {
        return state == GX_HALTED;
    }

    uint32_t readGxStat()
    {
        return gxStat;
    }
    uint32_t readPosResult(int index)
    {
        return posResult[index];
    }
    uint32_t readVecResult(int index)
    {
        return vecResult[index];
    }
    uint32_t readRamCount();
    uint32_t readClipMtxResult(int index);
    uint32_t readVecMtxResult(int index);

    void writeGxFifo(uint32_t mask, uint32_t value);
    void writeGxFifoBulk(const uint8_t *src, uint32_t wordCount);
    void checkGxFifoIrq();
    void writeMtxMode(uint32_t mask, uint32_t value);
    void writeMtxPush(uint32_t mask, uint32_t value);
    void writeMtxPop(uint32_t mask, uint32_t value);
    void writeMtxStore(uint32_t mask, uint32_t value);
    void writeMtxRestore(uint32_t mask, uint32_t value);
    void writeMtxIdentity(uint32_t mask, uint32_t value);
    void writeMtxLoad44(uint32_t mask, uint32_t value);
    void writeMtxLoad43(uint32_t mask, uint32_t value);
    void writeMtxMult44(uint32_t mask, uint32_t value);
    void writeMtxMult43(uint32_t mask, uint32_t value);
    void writeMtxMult33(uint32_t mask, uint32_t value);
    void writeMtxScale(uint32_t mask, uint32_t value);
    void writeMtxTrans(uint32_t mask, uint32_t value);
    void writeColor(uint32_t mask, uint32_t value);
    void writeNormal(uint32_t mask, uint32_t value);
    void writeTexCoord(uint32_t mask, uint32_t value);
    void writeVtx16(uint32_t mask, uint32_t value);
    void writeVtx10(uint32_t mask, uint32_t value);
    void writeVtxXY(uint32_t mask, uint32_t value);
    void writeVtxXZ(uint32_t mask, uint32_t value);
    void writeVtxYZ(uint32_t mask, uint32_t value);
    void writeVtxDiff(uint32_t mask, uint32_t value);
    void writePolygonAttr(uint32_t mask, uint32_t value);
    void writeTexImageParam(uint32_t mask, uint32_t value);
    void writePlttBase(uint32_t mask, uint32_t value);
    void writeDifAmb(uint32_t mask, uint32_t value);
    void writeSpeEmi(uint32_t mask, uint32_t value);
    void writeLightVector(uint32_t mask, uint32_t value);
    void writeLightColor(uint32_t mask, uint32_t value);
    void writeShininess(uint32_t mask, uint32_t value);
    void writeBeginVtxs(uint32_t mask, uint32_t value);
    void writeEndVtxs(uint32_t mask, uint32_t value);
    void writeSwapBuffers(uint32_t mask, uint32_t value);
    void writeViewport(uint32_t mask, uint32_t value);
    void writeBoxTest(uint32_t mask, uint32_t value);
    void writePosTest(uint32_t mask, uint32_t value);
    void writeVecTest(uint32_t mask, uint32_t value);
    void writeGxStat(uint32_t mask, uint32_t value);

    // v1.115: whole-word write to a geometry command port
    void writeCommandPort(uint32_t cmd, uint32_t value)
    {
        addEntry(Entry(cmd, value));
    }
    // v1.117: is this (word-aligned) address a geometry command port, and for which command
    static inline bool commandPort(uint32_t address, uint32_t &cmd)
    {
        const uint32_t off = address - 0x4000440;
        if (off >= 0x18C || (off & 3)) return false;
        cmd = (off >> 2) + 0x10;
        static const uint32_t valid[4] = {0x1FFF0000u, 0x001F0FFFu, 0x00010003u, 0x00070001u};
        return (valid[cmd >> 5] & (1u << (cmd & 31))) != 0;
    }

  private:
    Core *core;

    GXState state = GX_IDLE;

    // v1.111: growable ring buffer instead of std::deque (every geometry command parameter
    // goes through here)
    struct EntryFifo {
        Entry *buf = nullptr;
        uint32_t cap = 0, head = 0, count = 0;
        ~EntryFifo()
        {
            delete[] buf;
        }
        size_t size() const
        {
            return count;
        }
        bool empty() const
        {
            return count == 0;
        }
        Entry &front()
        {
            return buf[head];
        }
        Entry &operator[](size_t i)
        {
            return buf[(head + i) & (cap - 1)];
        }
        void clear()
        {
            head = count = 0;
        }
        void pop_front()
        {
            head = (head + 1) & (cap - 1);
            count--;
        }
        void pop_front_n(uint32_t n)
        {
            head = (head + n) & (cap - 1);
            count -= n;
        }
        void ensureExtra(uint32_t extra)
        {
            while (count + extra > cap)
                grow();
        }
        void push_back(const Entry &e)
        {
            if (count == cap) grow();
            buf[(head + count) & (cap - 1)] = e;
            count++;
        }
        void grow()
        {
            const uint32_t ncap = cap ? cap * 2 : 1024;
            Entry *nb = new Entry[ncap];
            for (uint32_t i = 0; i < count; i++)
                nb[i] = buf[(head + i) & (cap - 1)];
            delete[] buf;
            buf = nb;
            cap = ncap;
            head = 0;
        }
    };
    EntryFifo fifo;
    struct RawFifo {
        uint32_t *buf = nullptr;
        uint32_t cap = 0, head = 0, wordCount = 0;
        uint32_t entryCount = 0;
        uint32_t decCmds = 0;
        ~RawFifo()
        {
            delete[] buf;
        }
        void clear()
        {
            head = wordCount = entryCount = decCmds = 0;
        }
        void ensureExtra(uint32_t extra)
        {
            if (wordCount + extra <= cap) return;
            uint32_t ncap = cap ? cap * 2u : 4096u;
            while (wordCount + extra > ncap)
                ncap *= 2u;
            uint32_t *nb = new uint32_t[ncap];
            const uint32_t mask = cap ? (cap - 1u) : 0u;
            for (uint32_t i = 0; i < wordCount; ++i)
                nb[i] = buf[(head + i) & mask];
            delete[] buf;
            buf = nb;
            cap = ncap;
            head = 0;
        }
    };
    RawFifo rawFifo;
    uint32_t pipeSize = 0;
    uint32_t testQueue = 0;
    uint32_t matrixQueue = 0;

    static const uint8_t paramCounts[0x100];

    uint8_t matrixMode = 0;
    bool clipDirty = false;
    uint8_t clipSmall = 2; // v1.117: 1 = upper rows small for 16-bit, 3 = small for < clipMaxCoord, 2 = recheck
    uint32_t clipMaxCoord = 0;
    uint32_t clipColMax[4] = {};

    Matrix projection, projectionStack;
    Matrix coordinate, coordinateStack[32];
    Matrix direction, directionStack[32];
#if NOODS_GX_NORMAL_MATH
    uint8_t directionSmall = 2; // 2 = recheck 3x3 matrix on next NORMAL
    struct NormalCacheEntry {
        uint32_t key;
        uint32_t epoch;
        uint32_t color;
        uint32_t rgb8;
    };
#ifndef NOODS_NORMAL_CACHE_BITS
#define NOODS_NORMAL_CACHE_BITS 8
#endif
    static constexpr uint32_t kNormalCacheSize = 1u << NOODS_NORMAL_CACHE_BITS;
    NormalCacheEntry normalCache[kNormalCacheSize] = {};
    uint32_t normalCacheEpoch = 1;
    inline void invalidateNormalCache()
    {
        if (++normalCacheEpoch == 0u) {
            normalCacheEpoch = 1u;
            memset(normalCache, 0, sizeof(normalCache));
        }
    }
#endif
    Matrix texture, textureStack;
    Matrix clip;

    alignas(32) Vertex vertices1[6144], vertices2[6144]; // HW T&L vertices sit two to a cache line
    Vertex *verticesIn = vertices1;
    uint16_t vertexCountIn = 0;
    uint16_t processCount = 0;

    _Polygon polygons1[2048], polygons2[2048];
    _Polygon *polygonsIn = polygons1;
    uint16_t polygonCountIn = 0;

    Vertex savedVertex;
    _Polygon savedPolygon;
    int16_t s, t;

    int vertexCount = 0;
    bool clockwise = false;
    int polygonType = 0;
    int textureCoordMode = 0;

    uint32_t polygonAttr = 0;
    uint8_t enabledLights = 0;
    bool renderBack = false, renderFront = false;

    uint32_t diffuseColor = 0, ambientColor = 0;
    uint32_t specularColor = 0, emissionColor = 0;
    bool shininessEnabled = false;
    Vector lightVector[4], halfVector[4];
    uint32_t lightColor[4] = {};
    uint8_t shininess[128] = {};
    bool lightCacheDirty = true;
    uint8_t lightFlags = 0;
    int32_t emiR = 0, emiG = 0, emiB = 0;
    int32_t specLR[4] = {}, specLG[4] = {}, specLB[4] = {};
    int32_t diffLR[4] = {}, diffLG[4] = {}, diffLB[4] = {};
    int32_t ambLR[4] = {}, ambLG[4] = {}, ambLB[4] = {};
    int32_t lightBaseR[4] = {}, lightBaseG[4] = {}, lightBaseB[4] = {};
    uint32_t lightBaseColor[4] = {};
    int8_t normalFastIdx = -1;
    int32_t fastLvX = 0, fastLvY = 0, fastLvZ = 0;
    int32_t fastDiffR = 0, fastDiffG = 0, fastDiffB = 0;
    int32_t fastBaseR = 0, fastBaseG = 0, fastBaseB = 0;
    uint32_t fastBaseColor = 0;
    uint32_t fastBaseRgb8 = 0;
    void rebuildLightCache();
    __attribute__((noinline)) void normalCmdSlow(uint32_t param);

    uint16_t viewport[4] = {0, 0, 256, 192};
    uint16_t viewportNext[4] = {0, 0, 256, 192};

    uint32_t gxFifo = 0x00000000;
    uint32_t gxStat = 0x04000000;
    int32_t posResult[4] = {};
    int16_t vecResult[3] = {};

    uint8_t gxFifoCount = 0;
#if NOODS_GX_HW_TNL
    HwVertex *hwVerts1 = nullptr, *hwVerts2 = nullptr, *hwVertsIn = nullptr;
    // The next free vertex of the list being built. Each cache line holds two: the line is
    // claimed when its first one is taken.
    HwVertex *appendHwVert()
    {
        static_assert(sizeof(HwVertex) == 16 && HW_MAX_VERTS % 2 == 0, "two HW T&L vertices per cache line");
        HwVertex *const v = &hwVertsIn[hwVertCountIn++];
        if (((uintptr_t)v & 31u) == 0) claimCacheLine(v);
        return v;
    }
    HwBatch *hwBatches1 = nullptr, *hwBatches2 = nullptr, *hwBatchesIn = nullptr;
    HwPosMtx *hwPosMtx1 = nullptr, *hwPosMtx2 = nullptr, *hwPosMtxIn = nullptr;
    HwProjMtx *hwProjMtx1 = nullptr, *hwProjMtx2 = nullptr, *hwProjMtxIn = nullptr;
    HwViewport *hwVp1 = nullptr, *hwVp2 = nullptr, *hwVpIn = nullptr;
    uint16_t hwVertCountIn = 0;
    uint16_t hwBatchCountIn = 0;
    uint16_t hwPosCountIn = 0;
    uint16_t hwProjCountIn = 0;
    uint16_t hwVpCountIn = 0;
    uint16_t hwPosCur = 0;
    uint8_t hwProjCur = 0;
    uint8_t hwVpCur = 0;
    uint32_t hwCurRgb8 = 0;
    uint32_t hwCurRgba = 0xFFu;
    uint32_t hwCurST = 0;
    HwBatch *hwCurBatch = nullptr;
    uint8_t hwBatchAlpha8 = 0xFF;
    uint8_t hwFallbackNextFrames = 1;
    uint8_t hwFastVtx = 0;
    bool hwTnlActive = false;

    bool hwTnlFailed = false;
    bool hwBatchOpen = false;
    bool hwPosDirty = true;
    bool hwProjDirty = true;
    bool hwVpDirty = true;
    bool hwWBufferIn = false;

    void initHwTnlBuffers();
    void resetHwTnlFrame();
    void startHwBatch();
    void splitHwBatchIfActive();
    bool snapshotHwPos();
    bool snapshotHwProj();
    bool snapshotHwVp();
    __attribute__((noinline)) void addVertexHw();
#endif

    static uint32_t rgb5ToRgb6(uint16_t color);
    static Vertex intersection(Vertex *vtx1, Vertex *vtx2, int32_t val1, int32_t val2);
    static bool clipPolygon(Vertex *unclipped, Vertex *clipped, uint8_t *size);
    static bool clipPolygonWithMask(Vertex *unclipped, Vertex *clipped, uint8_t *size, uint32_t anyOut);

    void processVertices(bool skipZ = false);
    void addVertex();
    __attribute__((noinline)) void updateClipMatrix();
    __attribute__((noinline)) void addVertexSlow(Vertex &v, int32_t x, int32_t y, int32_t z);
    __attribute__((noinline)) void texCoordMode3(Vertex &v, int32_t x, int32_t y, int32_t z);
    void addPolygon();
    __attribute__((noinline)) void clipAndStorePolygon(Vertex *unclipped, uint32_t anyOut, uint8_t size);

    void mtxModeCmd(uint32_t param);
    void mtxPushCmd();
    void mtxPopCmd(uint32_t param);
    void mtxStoreCmd(uint32_t param);
    void mtxRestoreCmd(uint32_t param);
    void mtxIdentityCmd();
    void mtxLoad44Cmd(const uint32_t *params);
    void mtxLoad43Cmd(const uint32_t *params);
    void mtxMult44Cmd(const uint32_t *params);
    void mtxMult43Cmd(const uint32_t *params);
    void mtxMult33Cmd(const uint32_t *params);
    void mtxScaleCmd(const uint32_t *params);
    void mtxTransCmd(const uint32_t *params);
    void colorCmd(uint32_t param);
    void normalCmd(uint32_t param);
    void texCoordCmd(uint32_t param);
    void vtx16Cmd(const uint32_t *params);
    void vtx10Cmd(uint32_t param);
    void vtxXYCmd(uint32_t param);
    void vtxXZCmd(uint32_t param);
    void vtxYZCmd(uint32_t param);
    void vtxDiffCmd(uint32_t param);
    void polygonAttrCmd(uint32_t param);
    void texImageParamCmd(uint32_t param);
    void plttBaseCmd(uint32_t param);
    void difAmbCmd(uint32_t param);
    void speEmiCmd(uint32_t param);
    void lightVectorCmd(uint32_t param);
    void lightColorCmd(uint32_t param);
    void shininessCmd(const uint32_t *params);
    void beginVtxsCmd(uint32_t param);
    void swapBuffersCmd(uint32_t param);
    void viewportCmd(uint32_t param);
    void boxTestCmd(const uint32_t *params);
    void posTestCmd(const uint32_t *params);
    void vecTestCmd(uint32_t param);

    void addEntry(Entry entry);
    void runRawCommands();
    __attribute__((noinline)) bool runRawMultiCmd(uint8_t cmd);
    __attribute__((noinline)) bool runRawTailStep();
    bool hasReadyRawCommand();
    __attribute__((noinline)) void flushRawToEntry();
};

/*
    v1p161 experimental pure-GX scanline overlay.
    The CPU derives a final-image primitive list for NDS-only rasterization
    features. GX remains the only writer of the displayed 3D framebuffer.
*/


#include <cstdint>

#ifndef NOODS_V161_GX_OVERLAY
#define NOODS_V161_GX_OVERLAY 0
#endif
#ifndef NOODS_GX_OVERLAY_MAX_POLYS
#define NOODS_GX_OVERLAY_MAX_POLYS 128
#endif

constexpr uint32_t MAX_GX_OVERLAY_RUNS = 32768;

struct GxOverlayRun {
    uint16_t y;
    uint16_t x0;
    uint16_t x1; // exclusive
    uint16_t reserved;
    uint32_t color; // NooDS 6-bit RGBA word, including BIT(26)
};

extern uint32_t g_gxOverlayActive;
extern uint32_t g_gxOverlayBudgetSkip; // large/complex frame: skip DS span-capture attempts
extern uint32_t g_gxOverlayRunCount;
extern GxOverlayRun g_gxOverlayRuns[MAX_GX_OVERLAY_RUNS];
extern uint32_t g_gxOverlayStats[8];

#include <cstdint>
