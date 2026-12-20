#ifdef __wii__
#include <ogc/cache.h>
#endif
#include <malloc.h>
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

#include <cstring>
#if NOODS_TEST_MOVE_GHOST
#include <cstdlib>
#include <gccore.h>
#endif
#include "core.h"

void Gpu::skipNextRender()
{
    core->gpu3D.skipGeometry = true;
}

Gpu::Gpu(Core *core) : core(core)
{
    ready = false;
    running = false;
    drawing = 0;
    for (int i = 0; i < 4; i++)
        framePool[i] = new uint32_t[256 * 192 * 2];
}

Gpu::~Gpu()
{
    if (gpuThreadStack) {
        running = false;
        KThreadJoin(&gpuThread);
        delete[] gpuThreadStack;
    }

    while (!framebuffers.empty()) {
        Buffers &buffers = framebuffers.front();
        delete[] buffers.hiRes3D;
        framebuffers.pop();
    }

    for (int i = 0; i < 4; i++)
        delete[] framePool[i];
    free(directBehindTex);
    directBehindTex = nullptr;
}

sptr Gpu::GpuThreadEntry(void *arg)
{
    Gpu *gpuObj = (Gpu *)arg;
    if (gpuObj->core->gbaMode) {
        gpuObj->drawGbaThreaded();
    } else {
        gpuObj->drawThreaded();
    }
    return 0;
}

void Gpu::saveState(FILE *file)
{
    fwrite(dispStat, 2, sizeof(dispStat) / 2, file);
    fwrite(&vCount, sizeof(vCount), 1, file);
    fwrite(&dispCapCnt, sizeof(dispCapCnt), 1, file);
    fwrite(&powCnt1, sizeof(powCnt1), 1, file);
}

void Gpu::loadState(FILE *file)
{
    fread(dispStat, 2, sizeof(dispStat) / 2, file);
    fread(&vCount, sizeof(vCount), 1, file);
    fread(&dispCapCnt, sizeof(dispCapCnt), 1, file);
    fread(&powCnt1, sizeof(powCnt1), 1, file);
}

namespace {
struct ColorLutInit {
    uint32_t rgb5To8[32768];
    uint32_t rgb6LoTo8[4096];
    uint32_t rgb6HiTo8[64];
    uint16_t rgb6LoTo5[4096];

    ColorLutInit()
    {
        for (uint32_t c = 0; c < 32768; c++) {
            uint8_t r = (((c >> 0) & 0x1F) << 1) * 255 / 63;
            uint8_t g = (((c >> 5) & 0x1F) << 1) * 255 / 63;
            uint8_t b = (((c >> 10) & 0x1F) << 1) * 255 / 63;
            rgb5To8[c] = (0xFFu << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
        }
        for (uint32_t lo = 0; lo < 4096; lo++) {
            uint8_t r6 = lo & 0x3F;
            uint8_t g6 = (lo >> 6) & 0x3F;
            uint8_t r8 = r6 * 255 / 63;
            uint8_t g8 = g6 * 255 / 63;
            rgb6LoTo8[lo] = (0xFFu << 24) | ((uint32_t)g8 << 8) | r8;
            rgb6LoTo5[lo] = BIT(15) | ((g6 >> 1) << 5) | (r6 >> 1);
        }
        for (uint32_t hi = 0; hi < 64; hi++) {
            rgb6HiTo8[hi] = ((uint32_t)(hi * 255 / 63)) << 16;
        }
    }
};
static const ColorLutInit s_colorLuts;
} // namespace

uint32_t Gpu::rgb5ToRgb8(uint32_t color)
{
    return s_colorLuts.rgb5To8[color & 0x7FFFu];
}

uint32_t Gpu::rgb6ToRgb8(uint32_t color)
{
    return s_colorLuts.rgb6LoTo8[color & 0xFFFu] | s_colorLuts.rgb6HiTo8[(color >> 12) & 0x3Fu];
}

uint16_t Gpu::rgb6ToRgb5(uint32_t color)
{
    return s_colorLuts.rgb6LoTo5[color & 0xFFFu] | (((color >> 13) & 0x1Fu) << 10);
}

// v1.112: one pass from the 18-bit DS image to a GX RGB565 texture. This replaces the
// conversion to 32-bit colour through lookup tables on the emulator thread plus the
// re-tiling of that image into an RGBA8 texture on the display thread.
// v1.118: two 18-bit pixels to one word of two RGB565 pixels with six rotate-and-insert
// instructions (the compiler's version of the same shifts and masks took about twice that).
static inline __attribute__((always_inline)) uint32_t pack565(uint32_t a, uint32_t b)
{
#if defined(__PPC__) || defined(__powerpc__)
    uint32_t t;
    __asm__("rlwinm %0,%1,26,0,4\n\t"
            "rlwimi %0,%1,15,5,10\n\t"
            "rlwimi %0,%1,3,11,15\n\t"
            "rlwimi %0,%2,10,16,20\n\t"
            "rlwimi %0,%2,31,21,26\n\t"
            "rlwimi %0,%2,19,27,31"
            : "=&r"(t)
            : "r"(a), "r"(b));
    return t;
#else
#define C565(v) ((((v) & 0x3Eu) << 10) | (((v) & 0xFC0u) >> 1) | (((v) >> 13) & 0x1Fu))
    return (C565(a) << 16) | C565(b);
#undef C565
#endif
}

static inline void tile565Strip(const uint32_t *__restrict__ r0, uint8_t *__restrict__ dst8)
{
    uint32_t *dst = (uint32_t *)dst8;
    const uint32_t *r1 = r0 + 256, *r2 = r1 + 256, *r3 = r2 + 256;
    for (int tx = 0; tx < 256; tx += 4, dst += 8) {
#ifdef GEKKO
        __asm__ __volatile__("dcbz 0, %0" : : "r"(dst) : "memory");
#endif
        dst[0] = pack565(r0[tx], r0[tx + 1]);
        dst[1] = pack565(r0[tx + 2], r0[tx + 3]);
        dst[2] = pack565(r1[tx], r1[tx + 1]);
        dst[3] = pack565(r1[tx + 2], r1[tx + 3]);
        dst[4] = pack565(r2[tx], r2[tx + 1]);
        dst[5] = pack565(r2[tx + 2], r2[tx + 3]);
        dst[6] = pack565(r3[tx], r3[tx + 1]);
        dst[7] = pack565(r3[tx + 2], r3[tx + 3]);
    }
}

static void tile565(const uint32_t *__restrict__ src, uint8_t *__restrict__ dst8)
{
    for (int s = 0; s < 48; s++)
        tile565Strip(src + s * 4 * 256, dst8 + s * 2048);
}

static inline __attribute__((always_inline)) uint16_t pack1Rgb5A3(uint32_t v)
{
    if (!(v & BIT(31))) return 0u;
    return (uint16_t)(0x8000u | (((v >> 1) & 0x1Fu) << 10) | (((v >> 7) & 0x1Fu) << 5) | ((v >> 13) & 0x1Fu));
}

static inline void tileRgb5A3Strip(const uint32_t *__restrict__ r0, uint8_t *__restrict__ dst8)
{
    uint32_t *dst = (uint32_t *)dst8;
    const uint32_t *r1 = r0 + 256, *r2 = r1 + 256, *r3 = r2 + 256;
    for (int tx = 0; tx < 256; tx += 4, dst += 8) {
#ifdef GEKKO
        __asm__ __volatile__("dcbz 0, %0" : : "r"(dst) : "memory");
#endif
        dst[0] = ((uint32_t)pack1Rgb5A3(r0[tx]) << 16) | pack1Rgb5A3(r0[tx + 1]);
        dst[1] = ((uint32_t)pack1Rgb5A3(r0[tx + 2]) << 16) | pack1Rgb5A3(r0[tx + 3]);
        dst[2] = ((uint32_t)pack1Rgb5A3(r1[tx]) << 16) | pack1Rgb5A3(r1[tx + 1]);
        dst[3] = ((uint32_t)pack1Rgb5A3(r1[tx + 2]) << 16) | pack1Rgb5A3(r1[tx + 3]);
        dst[4] = ((uint32_t)pack1Rgb5A3(r2[tx]) << 16) | pack1Rgb5A3(r2[tx + 1]);
        dst[5] = ((uint32_t)pack1Rgb5A3(r2[tx + 2]) << 16) | pack1Rgb5A3(r2[tx + 3]);
        dst[6] = ((uint32_t)pack1Rgb5A3(r3[tx]) << 16) | pack1Rgb5A3(r3[tx + 1]);
        dst[7] = ((uint32_t)pack1Rgb5A3(r3[tx + 2]) << 16) | pack1Rgb5A3(r3[tx + 3]);
    }
}

static void tileRgb5A3(const uint32_t *__restrict__ src, uint8_t *__restrict__ dst8)
{
    for (int s = 0; s < 48; s++)
        tileRgb5A3Strip(src + s * 4 * 256, dst8 + s * 2048);
}

static bool tileRgb5A3Dirty(const uint32_t *__restrict__ src, uint8_t *__restrict__ dst8, const uint32_t *curStrips,
                            uint32_t *slotStrips, bool forceAll, uint32_t *dirtyRange)
{
    int first = 48, last = -1;
    for (int s = 0; s < 48; s++) {
        const uint32_t g = curStrips[s];
        if (forceAll || slotStrips[s] != g) {
            tileRgb5A3Strip(src + s * 4 * 256, dst8 + s * 2048);
            slotStrips[s] = g;
            if (s < first) first = s;
            last = s;
        }
    }
    if (dirtyRange) *dirtyRange = (last >= first) ? (((uint32_t)first << 16) | (uint32_t)(last + 1)) : 0u;
    return last >= first;
}

static bool tile565Dirty(const uint32_t *__restrict__ src, uint8_t *__restrict__ dst8, const uint32_t *curStrips,
                         uint32_t *slotStrips, bool forceAll, uint32_t *dirtyRange)
{
    int first = 48, last = -1;
    for (int s = 0; s < 48; s++) {
        const uint32_t g = curStrips[s];
        if (forceAll || slotStrips[s] != g) {
            tile565Strip(src + s * 4 * 256, dst8 + s * 2048);
            slotStrips[s] = g;
            if (s < first) first = s;
            last = s;
        }
    }
    if (dirtyRange) *dirtyRange = (last >= first) ? (((uint32_t)first << 16) | (uint32_t)(last + 1)) : 0u;
    return last >= first;
}

bool Gpu::getFrameTex565(uint8_t *top, uint8_t *bottom, uint32_t *slotTopGen, uint32_t *slotBotGen, bool *topDirty,
                         bool *botDirty, uint32_t *slotTopStrips, uint32_t *slotBotStrips, uint32_t *topDirtyRange,
                         uint32_t *botDirtyRange, Direct3DInfo *direct3DOut, DirectM5Info *directM5Out)
{
    if (!ready) return false;
    if (direct3DOut) *direct3DOut = Direct3DInfo{};
    if (directM5Out) *directM5Out = DirectM5Info{};
    Buffers &buffers = framebuffers.front();
    bool td = true, bd = true;
    if (topDirtyRange) *topDirtyRange = 48u;
    if (botDirtyRange) *botDirtyRange = 48u;
    if (buffers.direct) {
        const int topIdx = buffers.topIsA ? 0 : 1;
        const int botIdx = buffers.topIsA ? 1 : 0;
        const bool directA = core->gpu2D[0].isDirectGx3DFrame() && (core->gpu3DRenderer.getDirectTex() != nullptr);
        const bool directB = core->gpu2D[1].isDirectGxM5Frame();
        const bool topDirect = (directA && (topIdx == 0)) || (directB && (topIdx == 1));
        const bool botDirect = (directA && (botIdx == 0)) || (directB && (botIdx == 1));
        if (directB && directM5Out) {
            core->gpu2D[1].prepareDirectGxM5(*directM5Out);
            directM5Out->screenIdx = buffers.topIsA ? 1 : 0;
        }
        if (directA && direct3DOut) {
            direct3DOut->tex3d = core->gpu3DRenderer.getDirectTex();
            direct3DOut->texGen = core->gpu3DRenderer.getDirectTexGen();
            direct3DOut->screenIdx = buffers.topIsA ? 0 : 1;
            direct3DOut->backdropRgb6 = core->gpu2D[0].getDirectGx3DBackdrop();
            direct3DOut->opaque3d = core->gpu3DRenderer.isClearOpaque();
            if (!direct3DOut->opaque3d && core->gpu2D[0].hasDirectGx3DBehind() && core->gpu2D[0].getPre3DCache()) {
                if (!directBehindTex) directBehindTex = (uint8_t *)memalign(32, 256 * 192 * 2);
                if (directBehindTex) {
                    const uint32_t bgGen = core->gpu2D[0].getPre3DBehindGen();
                    if (directBehindTexGen != bgGen) {
                        tile565(core->gpu2D[0].getPre3DCache(), directBehindTex);
#ifdef __wii__
                        DCFlushRange(directBehindTex, 256 * 192 * 2);
#endif
                        directBehindTexGen = bgGen;
                    }
                    direct3DOut->behindTex = directBehindTex;
                    direct3DOut->behindGen = directBehindTexGen;
                }
            }
        }
        const uint32_t curTopGen =
            (core->gpu2D[topIdx].getFbGen() << 2) | (buffers.topIsA ? 2u : 0u) | (topDirect ? 1u : 0u);
        const uint32_t curBotGen =
            (core->gpu2D[botIdx].getFbGen() << 2) | (buffers.topIsA ? 0u : 2u) | (botDirect ? 1u : 0u);
        if (!slotTopGen || *slotTopGen != curTopGen) {
            if (slotTopStrips && slotTopGen) {
                const bool forceAll = (*slotTopGen == 0) || ((*slotTopGen & 3u) != (curTopGen & 3u));
                if (topDirect)
                    td = tileRgb5A3Dirty(core->gpu2D[topIdx].getFramebuffer(), top, core->gpu2D[topIdx].getFbStripGen(),
                                         slotTopStrips, forceAll, topDirtyRange);
                else
                    td = tile565Dirty(core->gpu2D[topIdx].getFramebuffer(), top, core->gpu2D[topIdx].getFbStripGen(),
                                      slotTopStrips, forceAll, topDirtyRange);
            } else {
                if (topDirect)
                    tileRgb5A3(core->gpu2D[topIdx].getFramebuffer(), top);
                else
                    tile565(core->gpu2D[topIdx].getFramebuffer(), top);
            }
            if (slotTopGen) *slotTopGen = curTopGen;
        } else {
            td = false;
            if (topDirtyRange) *topDirtyRange = 0u;
        }
        if (!slotBotGen || *slotBotGen != curBotGen) {
            if (slotBotStrips && slotBotGen) {
                const bool forceAll = (*slotBotGen == 0) || ((*slotBotGen & 3u) != (curBotGen & 3u));
                if (botDirect)
                    bd = tileRgb5A3Dirty(core->gpu2D[botIdx].getFramebuffer(), bottom,
                                         core->gpu2D[botIdx].getFbStripGen(), slotBotStrips, forceAll, botDirtyRange);
                else
                    bd = tile565Dirty(core->gpu2D[botIdx].getFramebuffer(), bottom, core->gpu2D[botIdx].getFbStripGen(),
                                      slotBotStrips, forceAll, botDirtyRange);
            } else {
                if (botDirect)
                    tileRgb5A3(core->gpu2D[botIdx].getFramebuffer(), bottom);
                else
                    tile565(core->gpu2D[botIdx].getFramebuffer(), bottom);
            }
            if (slotBotGen) *slotBotGen = curBotGen;
        } else {
            bd = false;
            if (botDirtyRange) *botDirtyRange = 0u;
        }
    } else {
        tile565(&buffers.framebuffer[0], top);
        tile565(&buffers.framebuffer[256 * 192], bottom);
        if (slotTopGen) *slotTopGen = 0;
        if (slotBotGen) *slotBotGen = 0;
    }
    if (topDirty) *topDirty = td;
    if (botDirty) *botDirty = bd;
    delete[] buffers.hiRes3D;
    PPCIrqState st = PPCIrqLockByMsr();
    framebuffers.pop();
    ready = !framebuffers.empty();
    PPCIrqUnlockByMsr(st);
    return true;
}

void Gpu::peekFrame(uint32_t *out)
{
    if (!(powCnt1 & BIT(0))) {
        for (int i = 0; i < 256 * 192 * 2; i++)
            out[i] = rgb6ToRgb8(0);
        return;
    }
    const bool topIsA = (powCnt1 & BIT(15)) != 0;
    const bool directA = core->gpu2D[0].isDirectGx3DFrame() && (core->gpu3DRenderer.getDirectTex() != nullptr);
    const bool directB = core->gpu2D[1].isDirectGxM5Frame();
    const uint32_t *top = core->gpu2D[topIsA ? 0 : 1].getFramebuffer();
    const uint32_t *bot = core->gpu2D[topIsA ? 1 : 0].getFramebuffer();
    auto emitScreen = [&](uint32_t *dst, const uint32_t *src, bool isDirectA, bool isDirectB) {
        if (isDirectB) {
            core->gpu2D[1].composeDirectGxM5ForPeek(dst);
            return;
        }
        if (!isDirectA) {
            for (int i = 0; i < 256 * 192; i++)
                dst[i] = rgb6ToRgb8(src[i]);
            return;
        }
        const uint32_t backdrop6 = core->gpu2D[0].getDirectGx3DBackdrop();
        const uint32_t *const behind = core->gpu2D[0].hasDirectGx3DBehind() ? core->gpu2D[0].getPre3DCache() : nullptr;
        for (int y = 0; y < 192; y++) {
            const uint32_t *l3 = core->gpu3DRenderer.getLine(y);
            const uint32_t *srow = src + y * 256;
            const uint32_t *brow = behind ? (behind + y * 256) : nullptr;
            uint32_t *drow = dst + y * 256;
            for (int x = 0; x < 256; x++) {
                const uint32_t ov = srow[x];
                if (ov & BIT(31)) {
                    drow[x] = rgb6ToRgb8(ov & ~BIT(31));
                } else {
                    const uint32_t p3 = l3[x];
                    const uint32_t bg = brow ? brow[x] : backdrop6;
                    drow[x] = rgb6ToRgb8((p3 & 0xFC0000u) ? p3 : bg);
                }
            }
        }
    };
    emitScreen(out, top, directA && topIsA, directB && !topIsA);
    emitScreen(out + 256 * 192, bot, directA && !topIsA, directB && topIsA);
}

bool Gpu::getFrame(uint32_t *out, bool gbaCrop)
{
    if (!ready) return false;

    Buffers &buffers = framebuffers.front();

    if (gbaCrop) {
        if (Settings::highRes3D || Settings::screenFilter == 1) {
            for (int y = 0; y < 160; y++) {
                uint32_t *line = &out[y * 240 * 4];
                for (int x = 0; x < 240; x++)
                    line[x * 2] = line[x * 2 + 1] = rgb5ToRgb8(buffers.framebuffer[y * 256 + x]);
                memcpy(&line[240 * 2], line, 240 * 8);
            }
        } else {
            for (int y = 0; y < 160; y++)
                for (int x = 0; x < 240; x++)
                    out[y * 240 + x] = rgb5ToRgb8(buffers.framebuffer[y * 256 + x]);
        }
    } else if (core->gbaMode) {
        int offset = (powCnt1 & BIT(15)) ? 0 : (256 * 192);
        uint32_t base = 0x6800000 + gbaBlock * 0x20000;
        gbaBlock = !gbaBlock;

        if (Settings::highRes3D || Settings::screenFilter == 1) {
            for (int y = 0; y < 192; y++) {
                uint32_t *line = &out[offset * 4 + y * 256 * 4];
                for (int x = 0; x < 256; x++)
                    line[x * 2] = line[x * 2 + 1] =
                        rgb5ToRgb8((x >= 8 && x < 248 && y >= 16 && y < 176)
                                       ? buffers.framebuffer[(y - 16) * 256 + x - 8]
                                       : core->memory.read<uint16_t>(0, base + (y * 256 + x) * 2));
                memcpy(&line[256 * 2], line, 256 * 8);
            }

            memset(&out[(256 * 192 - offset) * 4], 0, 256 * 192 * 4 * sizeof(uint32_t));
        } else {
            for (int y = 0; y < 192; y++)
                for (int x = 0; x < 256; x++)
                    out[offset + y * 256 + x] =
                        rgb5ToRgb8((x >= 8 && x < 248 && y >= 16 && y < 176)
                                       ? buffers.framebuffer[(y - 16) * 256 + x - 8]
                                       : core->memory.read<uint16_t>(0, base + (y * 256 + x) * 2));

            memset(&out[256 * 192 - offset], 0, 256 * 192 * sizeof(uint32_t));
        }
    } else {
        if (Settings::highRes3D || Settings::screenFilter == 1) {
            if (buffers.hiRes3D) {
                for (int y = 0; y < 192 * 2; y++) {
                    for (int x = 0; x < 256; x++) {
                        uint32_t value = buffers.framebuffer[y * 256 + x];
                        int i = (y * 2) * (256 * 2) + (x * 2);
                        if (value & BIT(26)) {
                            uint32_t value2 = buffers.hiRes3D[(i + 0) % (256 * 192 * 4)];
                            out[i + 0] = rgb6ToRgb8((value2 & 0xFC0000) ? value2 : value);
                            value2 = buffers.hiRes3D[(i + 1) % (256 * 192 * 4)];
                            out[i + 1] = rgb6ToRgb8((value2 & 0xFC0000) ? value2 : value);
                            value2 = buffers.hiRes3D[(i + 512) % (256 * 192 * 4)];
                            out[i + 512] = rgb6ToRgb8((value2 & 0xFC0000) ? value2 : value);
                            value2 = buffers.hiRes3D[(i + 513) % (256 * 192 * 4)];
                            out[i + 513] = rgb6ToRgb8((value2 & 0xFC0000) ? value2 : value);
                        } else {
                            uint32_t color = rgb6ToRgb8(value);
                            out[i + 0] = out[i + 1] = color;
                            out[i + 512] = out[i + 513] = color;
                        }
                    }
                }
            } else {
                for (int y = 0; y < 192 * 2; y++) {
                    uint32_t *line = &out[y * 256 * 4];
                    for (int x = 0; x < 256; x++)
                        line[x * 2] = line[x * 2 + 1] = rgb6ToRgb8(buffers.framebuffer[y * 256 + x]);
                    memcpy(&line[256 * 2], line, 256 * 8);
                }
            }
        } else if (buffers.direct) {
            const uint32_t *top = core->gpu2D[buffers.topIsA ? 0 : 1].getFramebuffer();
            const uint32_t *bot = core->gpu2D[buffers.topIsA ? 1 : 0].getFramebuffer();
            for (int i = 0; i < 256 * 192; i++)
                out[i] = rgb6ToRgb8(top[i]);
            for (int i = 0; i < 256 * 192; i++)
                out[256 * 192 + i] = rgb6ToRgb8(bot[i]);
        } else {
            for (int i = 0; i < 256 * 192 * 2; i++)
                out[i] = rgb6ToRgb8(buffers.framebuffer[i]);
        }
    }

    delete[] buffers.hiRes3D;

    if (Settings::screenGhost) {
        // Lazy-allocate ghosting history in MEM2 so 1.5 MiB of MEM1 stays free for the JIT pool.
        extern void *Noods_MEM2_Alloc(size_t size);
        static uint32_t *prev = nullptr;
        static bool attempted = false;
        if (!attempted) {
            attempted = true;
            const size_t prevBytes = 256u * 192u * 8u * sizeof(uint32_t);
            prev = static_cast<uint32_t *>(Noods_MEM2_Alloc(prevBytes));
            if (prev) {
                memset(prev, 0, prevBytes);
            } else {
                prev = static_cast<uint32_t *>(calloc(256u * 192u * 8u, sizeof(uint32_t)));
            }
        }
        if (prev) {
            uint32_t width = (gbaCrop ? 240 : 256) << (Settings::highRes3D || Settings::screenFilter == 1);
            uint32_t height = (gbaCrop ? 160 : (192 * 2)) << (Settings::highRes3D || Settings::screenFilter == 1);
            uint32_t size = width * height;

            for (uint32_t i = 0; i < size; i++) {
                uint8_t r = (((prev[i] >> 0) & 0xFF) + ((out[i] >> 0) & 0xFF)) >> 1;
                uint8_t g = (((prev[i] >> 8) & 0xFF) + ((out[i] >> 8) & 0xFF)) >> 1;
                uint8_t b = (((prev[i] >> 16) & 0xFF) + ((out[i] >> 16) & 0xFF)) >> 1;
                prev[i] = out[i];
                out[i] = 0xFF000000 | (b << 16) | (g << 8) | r;
            }
        }
    }

    PPCIrqState st = PPCIrqLockByMsr();
    framebuffers.pop();
    ready = !framebuffers.empty();
    PPCIrqUnlockByMsr(st);
    return true;
}

void Gpu::gbaHblankDma()
{
    if (vCount < 160) {
        if (gpuThreadStack) {
            while (drawing != 0)
                KThreadYield();
        } else if (frames == 0) {
            core->gpu2D[0].drawGbaScanline(vCount);
        }

        core->dma[1].trigger(2);
    }

    core->schedule(GBA_HBLANK_DMA, 308 * 4);
}

void Gpu::gbaScanline240()
{
    dispStat[1] |= BIT(1);

    if (dispStat[1] & BIT(4)) core->interpreter[1].sendInterrupt(1);

    core->schedule(GBA_SCANLINE240, 308 * 4);
}

void Gpu::gbaScanline308()
{
    dispStat[1] &= ~BIT(1);

    switch (++vCount) {
    case 160:
        if (gpuThreadStack) {
            running = false;
            KThreadJoin(&gpuThread);
            delete[] gpuThreadStack;
            gpuThreadStack = nullptr;
        }

        dispStat[1] |= BIT(0);

        if (dispStat[1] & BIT(3)) core->interpreter[1].sendInterrupt(0);

        core->dma[1].trigger(1);

        if (frames == 0 && framebuffers.size() < 2) {
            Buffers buffers;
            buffers.framebuffer = framePool[framePoolIdx];
            framePoolIdx = (framePoolIdx + 1) & 3;
            memcpy(buffers.framebuffer, core->gpu2D[0].getFramebuffer(), 256 * 160 * sizeof(uint32_t));

            PPCIrqState st = PPCIrqLockByMsr();
            framebuffers.push(buffers);
            ready = true;
            PPCIrqUnlockByMsr(st);
        }

        if (frames++ >= Settings::frameskip) frames = 0;
        if (core->gpu3D.skipGeometry) frames = 1; // the frame this geometry feeds is not rendered
        core->gpu3D.skipGeometry = false;         // endFrame() re-arms it if still behind

        core->endFrame();
        break;

    case 227:
        dispStat[1] &= ~BIT(0);
        break;

    case 228:
        vCount = 0;
        core->gpu2D[0].reloadRegisters();

        if (Settings::threaded2D && frames == 0 && !gpuThreadStack) {
            running = true;
            gpuThreadStack = new u8[65536];
            KThreadPrepare(&gpuThread, GpuThreadEntry, this, gpuThreadStack + 65536, 0x50);
            KThreadResume(&gpuThread);
        }
        break;
    }

    core->gpu2D[0].updateWindows(vCount);

    if (vCount < 160 && gpuThreadStack) drawing = 1;

    if (vCount == (dispStat[1] >> 8)) {
        dispStat[1] |= BIT(2);

        if (dispStat[1] & BIT(5)) core->interpreter[1].sendInterrupt(2);
    } else if (dispStat[1] & BIT(2)) {
        dispStat[1] &= ~BIT(2);
    }

    core->schedule(GBA_SCANLINE308, 308 * 4);
}

#if NOODS_CMD_PROFILE
struct HostTimeEnt {
    uint32_t pc, n;
    uint64_t t;
};
HostTimeEnt g_hostTime[8192];
void hostTimeRecord(uint32_t pc, uint32_t dt)
{
    uint32_t h = (pc >> 2) * 0x9E3779B1u >> 19;
    for (int i = 0; i < 8192; i++, h = (h + 1) & 8191) {
        if (g_hostTime[h].pc == pc) {
            g_hostTime[h].n++;
            g_hostTime[h].t += dt;
            return;
        }
        if (g_hostTime[h].pc == 0) {
            g_hostTime[h].pc = pc;
            g_hostTime[h].n = 1;
            g_hostTime[h].t = dt;
            return;
        }
    }
}
struct PcSample {
    uint32_t pc, n;
};
PcSample g_pcSamples[4096];
static void pcSampleRecord(uint32_t pc)
{
    uint32_t h = (pc >> 2) * 0x9E3779B1u >> 20;
    for (int i = 0; i < 4096; i++, h = (h + 1) & 4095) {
        if (g_pcSamples[h].pc == pc) {
            g_pcSamples[h].n++;
            return;
        }
        if (g_pcSamples[h].pc == 0) {
            g_pcSamples[h].pc = pc;
            g_pcSamples[h].n = 1;
            return;
        }
    }
}
#endif
#ifndef NOODS_CAPTURE_LINE_FAST
#define NOODS_CAPTURE_LINE_FAST 1
#endif
void Gpu::scanline256()
{
#if NOODS_CMD_PROFILE
    pcSampleRecord(core->interpreter[0].getPC() - 8);
#endif
    if (vCount < 192) {
        if (gpuThreadStack) {
            while (drawing == 1)
                KThreadYield();

            PPCIrqState st = PPCIrqLockByMsr();
            int current_drawing = drawing;
            drawing = 3;
            PPCIrqUnlockByMsr(st);

            switch (current_drawing) {
            case 2:
                core->gpu2D[1].drawScanline(vCount);

            case 3:
                while (drawing != 0)
                    KThreadYield();
                break;
            }
        } else if (frames == 0) {
            core->gpu2D[0].drawScanline(vCount);
            core->gpu2D[1].drawScanline(vCount);
        }

        core->dma[0].trigger(2);

        if (vCount == 0 && (dispCapCnt & BIT(31))) displayCapture = true;

        if (displayCapture) {
            static const uint16_t sizes[] = {128, 128, 256, 64, 256, 128, 256, 192};
            const uint16_t *size = &sizes[(dispCapCnt >> 19) & 0x6];
            const uint16_t width = size[0];
            const uint16_t height = size[1];

            uint32_t base = 0x6800000 + ((dispCapCnt & 0x00030000) >> 16) * 0x20000;
            uint32_t writeOffset = ((dispCapCnt & 0x000C0000) >> 3) + vCount * width * 2;

            switch ((dispCapCnt & 0x60000000) >> 29) {
            case 0: {
                uint32_t *source =
                    (dispCapCnt & BIT(24)) ? core->gpu3DRenderer.getLine(vCount) : core->gpu2D[0].getRawLine();
                bool resShift = (Settings::highRes3D && (dispCapCnt & BIT(24)));

#if NOODS_CAPTURE_LINE_FAST
                // The line (width * 2 bytes) starts on a multiple of its own length, so it never
                // crosses a 4 KB page: look the page up once and store the converted pixels
                // directly, as memory.write would one by one. Anything memory.write treats
                // specially (MPU data checks, unmapped pages, pages holding JIT code) keeps the
                // per-pixel path below.
                const uint32_t dst = base + (writeOffset & 0x1FFFF);
                uint8_t *page = (uint8_t *)((uintptr_t)core->memory.writeMap9A[dst >> 12] & ~(uintptr_t)1u);
                if (page && !core->memory.mpuDataCheckActive && (dst & 0xFFFu) + width * 2u <= 0x1000u
#if NOODS_JIT
                    && !ArmPpcJit::pageHasCode(dst >> 12)
#endif
                ) {
                    uint16_t *out = (uint16_t *)(page + (dst & 0xFFFu));
                    for (int i = 0; i < width; i++) {
#ifdef ENDIAN_BIG
                        out[i] = __builtin_bswap16(rgb6ToRgb5(source[i << resShift]));
#else
                        out[i] = rgb6ToRgb5(source[i << resShift]);
#endif
                    }
                    break;
                }
#endif
                for (int i = 0; i < width; i++)
                    core->memory.write<uint16_t>(0, base + ((writeOffset + i * 2) & 0x1FFFF),
                                                 rgb6ToRgb5(source[i << resShift]));
                break;
            }

            case 1: {
                if (dispCapCnt & BIT(25)) {
                    LOG_CRIT("Unimplemented display capture source: display FIFO\n");
                    break;
                }

                uint32_t readOffset = ((dispCapCnt & 0x0C000000) >> 11) + vCount * width * 2;

                for (int i = 0; i < width; i++) {
                    uint16_t color = core->memory.read<uint16_t>(0, base + ((readOffset + i * 2) & 0x1FFFF));
                    core->memory.write<uint16_t>(0, base + ((writeOffset + i * 2) & 0x1FFFF), color);
                }
                break;
            }

            default: {
                if (dispCapCnt & BIT(25)) {
                    LOG_CRIT("Unimplemented display capture source: display FIFO\n");
                    break;
                }

                uint32_t *source =
                    (dispCapCnt & BIT(24)) ? core->gpu3DRenderer.getLine(vCount) : core->gpu2D[0].getRawLine();
                bool resShift = (Settings::highRes3D && (dispCapCnt & BIT(24)));

                uint32_t readOffset = ((dispCapCnt & 0x0C000000) >> 11) + vCount * width * 2;

                uint8_t eva = std::min((dispCapCnt >> 0) & 0x1F, 16U);
                uint8_t evb = std::min((dispCapCnt >> 8) & 0x1F, 16U);

                for (int i = 0; i < width; i++) {
                    uint16_t c1 = rgb6ToRgb5(source[i << resShift]);
                    uint16_t c2 = core->memory.read<uint16_t>(0, base + ((readOffset + i * 2) & 0x1FFFF));

                    uint8_t r = std::min((((c1 >> 0) & 0x1F) * eva + ((c2 >> 0) & 0x1F) * evb) / 16, 31);
                    uint8_t g = std::min((((c1 >> 5) & 0x1F) * eva + ((c2 >> 5) & 0x1F) * evb) / 16, 31);
                    uint8_t b = std::min((((c1 >> 10) & 0x1F) * eva + ((c2 >> 10) & 0x1F) * evb) / 16, 31);

                    uint16_t color = BIT(15) | (b << 10) | (g << 5) | r;
                    core->memory.write<uint16_t>(0, base + ((writeOffset + i * 2) & 0x1FFFF), color);
                }
                break;
            }
            }

            if (vCount + 1 == height) {
                {
                    extern uint32_t g_vramGen;
                    extern uint32_t g_vramTex3DGen[4];
                    g_vramGen++;
                    for (int s = 0; s < 4; s++)
                        g_vramTex3DGen[s]++;
                } // captured image may be used as a texture
                displayCapture = false;
                dispCapCnt &= ~BIT(31);
            }
        }
    }

#ifdef GX3D_ALWAYS
    dirty3D |= BIT(0); // test builds: redraw 3D every frame, like a 60 fps game
#endif
    const int line3d = (vCount + 48) % 263;
    if (frames == 0 && dirty3D && (core->gpu2D[0].readDispCnt() & BIT(3)) && line3d < 192) {
        if (vCount == 215) dirty3D = BIT(1);
        if (line3d == 0 || !core->gpu3DRenderer.isHwFrame()) core->gpu3DRenderer.drawScanline(line3d);
        if (vCount == 143) dirty3D &= ~BIT(1);
    }

    for (int i = 0; i < 2; i++) {
        dispStat[i] |= BIT(1);

        if (dispStat[i] & BIT(4)) core->interpreter[i].sendInterrupt(1);
    }

    core->schedule(NDS_SCANLINE256, 355 * 6);
}

void Gpu::scanline355()
{
    switch (++vCount) {
    case 192:
        if (gpuThreadStack) {
            running = false;
            KThreadJoin(&gpuThread);
            delete[] gpuThreadStack;
            gpuThreadStack = nullptr;
        }

        // All visible lines are snapshotted; flush before vblank DMA or any
        // framebuffer publication. No eligible line supplied capture feedback.
        core->gpu2D[0].finishGx2D();
        core->gpu2D[1].finishGx2D();

        for (int i = 0; i < 2; i++) {
            dispStat[i] |= BIT(0);

            if (dispStat[i] & BIT(3)) core->interpreter[i].sendInterrupt(0);

            core->dma[i].trigger(1);
        }

        if (core->gpu3D.shouldSwap()) core->gpu3D.swapBuffers();

        if (frames == 0 && framebuffers.size() < 2) {
            Buffers buffers;
            buffers.framebuffer = framePool[framePoolIdx];
            framePoolIdx = (framePoolIdx + 1) & 3;
            // v1.111: when the frame is collected before emulation continues (always the case
            // without the 2D thread), the two screens are converted straight from the 2D
            // engines' buffers in getFrame() instead of being copied here first.
            buffers.direct = !Settings::threaded2D && !Settings::highRes3D && Settings::screenFilter != 1 &&
                             framebuffers.empty() && (powCnt1 & BIT(0));
            buffers.topIsA = (powCnt1 & BIT(15)) != 0;
            if (buffers.direct) {
            } else if (powCnt1 & BIT(0)) {
                if (powCnt1 & BIT(15)) {
                    memcpy(&buffers.framebuffer[0], core->gpu2D[0].getFramebuffer(), 256 * 192 * sizeof(uint32_t));
                    memcpy(&buffers.framebuffer[256 * 192], core->gpu2D[1].getFramebuffer(),
                           256 * 192 * sizeof(uint32_t));
                } else {
                    memcpy(&buffers.framebuffer[0], core->gpu2D[1].getFramebuffer(), 256 * 192 * sizeof(uint32_t));
                    memcpy(&buffers.framebuffer[256 * 192], core->gpu2D[0].getFramebuffer(),
                           256 * 192 * sizeof(uint32_t));
                }
            } else {
                memset(buffers.framebuffer, 0, 256 * 192 * 2 * sizeof(uint32_t));
            }

            if (Settings::highRes3D && (core->gpu2D[0].readDispCnt() & BIT(3))) {
                buffers.hiRes3D = new uint32_t[256 * 192 * 4];
                memcpy(buffers.hiRes3D, core->gpu3DRenderer.getLine(0), 256 * 192 * 4 * sizeof(uint32_t));
                buffers.top3D = (powCnt1 & BIT(15));
            }

            PPCIrqState st = PPCIrqLockByMsr();
            framebuffers.push(buffers);
            ready = true;
            PPCIrqUnlockByMsr(st);
        }

        if (frames++ >= Settings::frameskip) frames = 0;
        if (core->gpu3D.skipGeometry) frames = 1;
        core->gpu3D.skipGeometry = false;

        core->actionReplay.applyCheats();
        core->endFrame();
        break;

    case 262:
        dispStat[0] &= ~BIT(0);
        dispStat[1] &= ~BIT(0);
        break;

    case 263:
        vCount = 0;
        core->gpu2D[0].reloadRegisters();
        core->gpu2D[1].reloadRegisters();

        if (Settings::threaded2D && frames == 0 && !gpuThreadStack) {
            running = true;
            gpuThreadStack = new u8[65536];
            KThreadPrepare(&gpuThread, GpuThreadEntry, this, gpuThreadStack + 65536, 0x50);
            KThreadResume(&gpuThread);
        }
        break;
    }

    core->gpu2D[0].updateWindows(vCount);
    core->gpu2D[1].updateWindows(vCount);

    if (vCount < 192 && gpuThreadStack) drawing = 1;

    for (int i = 0; i < 2; i++) {
        if (vCount == ((dispStat[i] >> 8) | ((dispStat[i] & BIT(7)) << 1))) {
            dispStat[i] |= BIT(2);

            if (dispStat[i] & BIT(5)) core->interpreter[i].sendInterrupt(2);
        } else if (dispStat[i] & BIT(2)) {
            dispStat[i] &= ~BIT(2);
        }

        dispStat[i] &= ~BIT(1);
    }

    core->schedule(NDS_SCANLINE355, 355 * 6);
}

void Gpu::drawGbaThreaded()
{
    while (running) {
        while (drawing != 1) {
            if (!running) return;
            KThreadYield();
        }

        core->gpu2D[0].drawGbaScanline(vCount);
        drawing = 0;
    }
}

void Gpu::drawThreaded()
{
    while (running) {
        while (drawing != 1) {
            if (!running) return;
            KThreadYield();
        }

        drawing = 2;
        core->gpu2D[0].drawScanline(vCount);

        PPCIrqState st = PPCIrqLockByMsr();
        int expected = 2;
        if (drawing == expected) {
            drawing = 3;
            PPCIrqUnlockByMsr(st);
            core->gpu2D[1].drawScanline(vCount);
        } else {
            PPCIrqUnlockByMsr(st);
        }

        drawing = 0;
    }
}

void Gpu::writeDispStat(bool cpu, uint16_t mask, uint16_t value)
{
    mask &= 0xFFB8;
    dispStat[cpu] = (dispStat[cpu] & ~mask) | (value & mask);
}

void Gpu::writeDispCapCnt(uint32_t mask, uint32_t value)
{
    mask &= 0xEF3F1F1F;
    dispCapCnt = (dispCapCnt & ~mask) | (value & mask);
}

void Gpu::writePowCnt1(uint16_t mask, uint16_t value)
{
    mask &= 0x820F;
    powCnt1 = (powCnt1 & ~mask) | (value & mask);
}
