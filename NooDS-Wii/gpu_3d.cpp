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

#include <cmath>
#include <cstring>
#include "core.h"
#if NOODS_GX_HW_TNL
extern void *Noods_MEM2_Alloc(size_t size);
[[noreturn]] void Noods_FatalOom(const char *what, size_t reqBytes);
uint32_t g_gxHwTnlStats[8] = {}; // [0]=hwFrames, [1]=fallbacks, [2]=batches, [3]=verts, [4]=skinnedBatches,
                                 // [5]=fallbackMask, [6]=posMtx, [7]=projMtx
#endif
#ifndef NOODS_GX_NORMAL_MATH
#define NOODS_GX_NORMAL_MATH 0
#endif
#ifndef NOODS_GX_NORMAL_VERIFY
#define NOODS_GX_NORMAL_VERIFY 0
#endif
#if NOODS_GX_NORMAL_VERIFY
uint32_t g_gxNormalMathStats[4]; // eligible, fallback, checked, mismatches
#endif

Matrix Matrix::operator*(Matrix &mtx)
{
    // Multiply 2 matrices
    Matrix result(G3dNoInit{});
    for (int y = 0; y < 4; y++) {
        const int64_t d0 = data[y * 4 + 0];
        const int64_t d1 = data[y * 4 + 1];
        const int64_t d2 = data[y * 4 + 2];
        const int64_t d3 = data[y * 4 + 3];
        for (int x = 0; x < 4; x++) {
            result.data[y * 4 + x] =
                (d0 * mtx.data[0 + x] + d1 * mtx.data[4 + x] + d2 * mtx.data[8 + x] + d3 * mtx.data[12 + x]) >> 12;
        }
    }
    return result;
}

static inline Matrix multScale(const uint32_t *params, const Matrix &m)
{
    Matrix r(G3dNoInit{});
    const int64_t sx = (int32_t)params[0];
    const int64_t sy = (int32_t)params[1];
    const int64_t sz = (int32_t)params[2];
    for (int x = 0; x < 4; x++) {
        r.data[0 + x] = (sx * m.data[0 + x]) >> 12;
        r.data[4 + x] = (sy * m.data[4 + x]) >> 12;
        r.data[8 + x] = (sz * m.data[8 + x]) >> 12;
        r.data[12 + x] = m.data[12 + x];
    }
    return r;
}

static inline Matrix multTrans(const uint32_t *params, const Matrix &m)
{
    Matrix r(G3dNoInit{});
    const int64_t tx = (int32_t)params[0];
    const int64_t ty = (int32_t)params[1];
    const int64_t tz = (int32_t)params[2];
    for (int x = 0; x < 4; x++) {
        r.data[0 + x] = m.data[0 + x];
        r.data[4 + x] = m.data[4 + x];
        r.data[8 + x] = m.data[8 + x];
        r.data[12 + x] = m.data[12 + x] + ((tx * m.data[0 + x] + ty * m.data[4 + x] + tz * m.data[8 + x]) >> 12);
    }
    return r;
}

static inline Matrix mult33(const uint32_t *params, const Matrix &m)
{
    Matrix r(G3dNoInit{});
    uint32_t u = 0;
    for (int i = 0; i < 9; i++)
        u |= (uint32_t)((int32_t)params[i] + 26754);
    for (int i = 0; i < 12; i++)
        u |= (uint32_t)(m.data[i] + 26754);
    if (__builtin_expect(u < 53508u, 1)) {
        for (int y = 0; y < 3; y++) {
            const int32_t p0 = (int32_t)params[y * 3 + 0];
            const int32_t p1 = (int32_t)params[y * 3 + 1];
            const int32_t p2 = (int32_t)params[y * 3 + 2];
            for (int x = 0; x < 4; x++) {
                r.data[y * 4 + x] = (p0 * m.data[0 + x] + p1 * m.data[4 + x] + p2 * m.data[8 + x]) >> 12;
            }
        }
    } else {
        for (int y = 0; y < 3; y++) {
            const int64_t p0 = (int32_t)params[y * 3 + 0];
            const int64_t p1 = (int32_t)params[y * 3 + 1];
            const int64_t p2 = (int32_t)params[y * 3 + 2];
            for (int x = 0; x < 4; x++) {
                r.data[y * 4 + x] = (p0 * m.data[0 + x] + p1 * m.data[4 + x] + p2 * m.data[8 + x]) >> 12;
            }
        }
    }
    for (int x = 0; x < 4; x++) {
        r.data[12 + x] = m.data[12 + x];
    }
    return r;
}

static inline Matrix mult43(const uint32_t *params, const Matrix &m)
{
    Matrix r(G3dNoInit{});
    uint32_t u = 0;
    for (int i = 0; i < 12; i++)
        u |= (uint32_t)((int32_t)params[i] + 26754);
    for (int i = 0; i < 12; i++)
        u |= (uint32_t)(m.data[i] + 26754);
    if (__builtin_expect(u < 53508u, 1)) {
        for (int y = 0; y < 3; y++) {
            const int32_t p0 = (int32_t)params[y * 3 + 0];
            const int32_t p1 = (int32_t)params[y * 3 + 1];
            const int32_t p2 = (int32_t)params[y * 3 + 2];
            for (int x = 0; x < 4; x++) {
                r.data[y * 4 + x] = (p0 * m.data[0 + x] + p1 * m.data[4 + x] + p2 * m.data[8 + x]) >> 12;
            }
        }
        const int32_t p0 = (int32_t)params[9];
        const int32_t p1 = (int32_t)params[10];
        const int32_t p2 = (int32_t)params[11];
        for (int x = 0; x < 4; x++) {
            r.data[12 + x] = m.data[12 + x] + ((p0 * m.data[0 + x] + p1 * m.data[4 + x] + p2 * m.data[8 + x]) >> 12);
        }
    } else {
        for (int y = 0; y < 3; y++) {
            const int64_t p0 = (int32_t)params[y * 3 + 0];
            const int64_t p1 = (int32_t)params[y * 3 + 1];
            const int64_t p2 = (int32_t)params[y * 3 + 2];
            for (int x = 0; x < 4; x++) {
                r.data[y * 4 + x] = (p0 * m.data[0 + x] + p1 * m.data[4 + x] + p2 * m.data[8 + x]) >> 12;
            }
        }
        const int64_t p0 = (int32_t)params[9];
        const int64_t p1 = (int32_t)params[10];
        const int64_t p2 = (int32_t)params[11];
        for (int x = 0; x < 4; x++) {
            r.data[12 + x] = m.data[12 + x] + ((p0 * m.data[0 + x] + p1 * m.data[4 + x] + p2 * m.data[8 + x]) >> 12);
        }
    }
    return r;
}

int32_t Vector::operator*(Vector &vtr)
{
    // Multiply 2 vectors
    return ((int64_t)x * vtr.x + (int64_t)y * vtr.y + (int64_t)z * vtr.z) >> 12;
}

Vector Vector::operator*(Matrix &mtx)
{
    // Multiply a vector with a matrix
    Vector result;
    result.x = ((int64_t)x * mtx.data[0] + (int64_t)y * mtx.data[4] + (int64_t)z * mtx.data[8]) >> 12;
    result.y = ((int64_t)x * mtx.data[1] + (int64_t)y * mtx.data[5] + (int64_t)z * mtx.data[9]) >> 12;
    result.z = ((int64_t)x * mtx.data[2] + (int64_t)y * mtx.data[6] + (int64_t)z * mtx.data[10]) >> 12;
    return result;
}

Vertex Vertex::operator*(Matrix &mtx)
{
    // Multiply a vertex with a matrix
    Vertex result = *this;
    result.x =
        ((int64_t)x * mtx.data[0] + (int64_t)y * mtx.data[4] + (int64_t)z * mtx.data[8] + (int64_t)w * mtx.data[12]) >>
        12;
    result.y =
        ((int64_t)x * mtx.data[1] + (int64_t)y * mtx.data[5] + (int64_t)z * mtx.data[9] + (int64_t)w * mtx.data[13]) >>
        12;
    result.z =
        ((int64_t)x * mtx.data[2] + (int64_t)y * mtx.data[6] + (int64_t)z * mtx.data[10] + (int64_t)w * mtx.data[14]) >>
        12;
    result.w =
        ((int64_t)x * mtx.data[3] + (int64_t)y * mtx.data[7] + (int64_t)z * mtx.data[11] + (int64_t)w * mtx.data[15]) >>
        12;
    return result;
}

const uint8_t Gpu3D::paramCounts[] = {
    0, 0, 0, 0, 0,  0, 0,  0,  0,  0,  0, 0, 0, 0, 0, 0, // 0x00-0x0F
    1, 0, 1, 1, 1,  0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0, // 0x10-0x1F
    1, 1, 1, 2, 1,  1, 1,  1,  1,  1,  1, 1, 0, 0, 0, 0, // 0x20-0x2F
    1, 1, 1, 1, 32, 0, 0,  0,  0,  0,  0, 0, 0, 0, 0, 0, // 0x30-0x3F
    1, 0, 0, 0, 0,  0, 0,  0,  0,  0,  0, 0, 0, 0, 0, 0, // 0x40-0x4F
    1, 0, 0, 0, 0,  0, 0,  0,  0,  0,  0, 0, 0, 0, 0, 0, // 0x50-0x5F
    1, 0, 0, 0, 0,  0, 0,  0,  0,  0,  0, 0, 0, 0, 0, 0, // 0x60-0x6F
    3, 2, 1, 0, 0,  0, 0,  0,  0,  0,  0, 0, 0, 0, 0, 0, // 0x70-0x7F
};

void Gpu3D::saveState(FILE *file)
{
    // Write state data to the file
    fwrite(&state, sizeof(state), 1, file);
    fwrite(&pipeSize, sizeof(pipeSize), 1, file);
    fwrite(&testQueue, sizeof(testQueue), 1, file);
    fwrite(&matrixQueue, sizeof(matrixQueue), 1, file);
    fwrite(&matrixMode, sizeof(matrixMode), 1, file);
    fwrite(&clipDirty, sizeof(clipDirty), 1, file);
    fwrite(&projection, sizeof(projection), 1, file);
    fwrite(&projectionStack, sizeof(projectionStack), 1, file);
    fwrite(&coordinate, sizeof(coordinate), 1, file);
    fwrite(coordinateStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fwrite(&direction, sizeof(direction), 1, file);
    fwrite(directionStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fwrite(&texture, sizeof(texture), 1, file);
    fwrite(&textureStack, sizeof(textureStack), 1, file);
    fwrite(&clip, sizeof(clip), 1, file);
    fwrite(verticesIn, sizeof(Vertex), sizeof(vertices1) / sizeof(Vertex), file);
    fwrite(verticesOut, sizeof(Vertex), sizeof(vertices2) / sizeof(Vertex), file);
    fwrite(&vertexCountIn, sizeof(vertexCountIn), 1, file);
    fwrite(&vertexCountOut, sizeof(vertexCountOut), 1, file);
    fwrite(&processCount, sizeof(processCount), 1, file);
    fwrite(polygonsIn, sizeof(_Polygon), sizeof(polygons1) / sizeof(_Polygon), file);
    fwrite(polygonsOut, sizeof(_Polygon), sizeof(polygons2) / sizeof(_Polygon), file);
    fwrite(&polygonCountIn, sizeof(polygonCountIn), 1, file);
    fwrite(&polygonCountOut, sizeof(polygonCountOut), 1, file);
    fwrite(&savedVertex, sizeof(savedVertex), 1, file);
    fwrite(&savedPolygon, sizeof(savedPolygon), 1, file);
    fwrite(&s, sizeof(s), 1, file);
    fwrite(&t, sizeof(t), 1, file);
    fwrite(&vertexCount, sizeof(vertexCount), 1, file);
    fwrite(&clockwise, sizeof(clockwise), 1, file);
    fwrite(&polygonType, sizeof(polygonType), 1, file);
    fwrite(&textureCoordMode, sizeof(textureCoordMode), 1, file);
    fwrite(&polygonAttr, sizeof(polygonAttr), 1, file);
    fwrite(&enabledLights, sizeof(enabledLights), 1, file);
    fwrite(&renderBack, sizeof(renderBack), 1, file);
    fwrite(&renderFront, sizeof(renderFront), 1, file);
    fwrite(&diffuseColor, sizeof(diffuseColor), 1, file);
    fwrite(&ambientColor, sizeof(ambientColor), 1, file);
    fwrite(&specularColor, sizeof(specularColor), 1, file);
    fwrite(&emissionColor, sizeof(emissionColor), 1, file);
    fwrite(&shininessEnabled, sizeof(shininessEnabled), 1, file);
    fwrite(lightVector, sizeof(Vector), sizeof(lightVector) / sizeof(Vector), file);
    fwrite(halfVector, sizeof(Vector), sizeof(halfVector) / sizeof(Vector), file);
    fwrite(lightColor, 4, sizeof(lightColor) / 4, file);
    fwrite(shininess, 1, sizeof(shininess), file);
    fwrite(viewport, 2, sizeof(viewport) / 2, file);
    fwrite(viewportNext, 2, sizeof(viewportNext) / 2, file);
    fwrite(&gxFifo, sizeof(gxFifo), 1, file);
    fwrite(&gxStat, sizeof(gxStat), 1, file);
    fwrite(posResult, 4, sizeof(posResult) / 4, file);
    fwrite(vecResult, 2, sizeof(vecResult) / 2, file);
    fwrite(&gxFifoCount, sizeof(gxFifoCount), 1, file);

    // Parse the FIFO and save its entries
    flushRawToEntry();
    uint32_t count = fifo.size();
    fwrite(&count, sizeof(count), 1, file);
    for (uint32_t i = 0; i < count; i++)
        fwrite(&fifo[i], sizeof(fifo[i]), 1, file);
}

void Gpu3D::loadState(FILE *file)
{
    // Read state data from the file
    fread(&state, sizeof(state), 1, file);
    fread(&pipeSize, sizeof(pipeSize), 1, file);
    fread(&testQueue, sizeof(testQueue), 1, file);
    fread(&matrixQueue, sizeof(matrixQueue), 1, file);
    fread(&matrixMode, sizeof(matrixMode), 1, file);
    fread(&clipDirty, sizeof(clipDirty), 1, file);
    clipSmall = 2;
    fread(&projection, sizeof(projection), 1, file);
    fread(&projectionStack, sizeof(projectionStack), 1, file);
    fread(&coordinate, sizeof(coordinate), 1, file);
    fread(coordinateStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fread(&direction, sizeof(direction), 1, file);
#if NOODS_GX_NORMAL_MATH
    directionSmall = 2;
    invalidateNormalCache(); // the derived cache is not serialized
#endif
    fread(directionStack, sizeof(Matrix), sizeof(coordinateStack) / sizeof(Matrix), file);
    fread(&texture, sizeof(texture), 1, file);
    fread(&textureStack, sizeof(textureStack), 1, file);
    fread(&clip, sizeof(clip), 1, file);
    fread(vertices1, sizeof(Vertex), sizeof(vertices1) / sizeof(Vertex), file);
    fread(vertices2, sizeof(Vertex), sizeof(vertices2) / sizeof(Vertex), file);
    fread(&vertexCountIn, sizeof(vertexCountIn), 1, file);
    fread(&vertexCountOut, sizeof(vertexCountOut), 1, file);
    fread(&processCount, sizeof(processCount), 1, file);
    fread(polygons1, sizeof(_Polygon), sizeof(polygons1) / sizeof(_Polygon), file);
    fread(polygons2, sizeof(_Polygon), sizeof(polygons2) / sizeof(_Polygon), file);
    fread(&polygonCountIn, sizeof(polygonCountIn), 1, file);
    fread(&polygonCountOut, sizeof(polygonCountOut), 1, file);
    fread(&savedVertex, sizeof(savedVertex), 1, file);
    fread(&savedPolygon, sizeof(savedPolygon), 1, file);
    fread(&s, sizeof(s), 1, file);
    fread(&t, sizeof(t), 1, file);
    fread(&vertexCount, sizeof(vertexCount), 1, file);
    fread(&clockwise, sizeof(clockwise), 1, file);
    fread(&polygonType, sizeof(polygonType), 1, file);
    fread(&textureCoordMode, sizeof(textureCoordMode), 1, file);
    fread(&polygonAttr, sizeof(polygonAttr), 1, file);
    fread(&enabledLights, sizeof(enabledLights), 1, file);
    fread(&renderBack, sizeof(renderBack), 1, file);
    fread(&renderFront, sizeof(renderFront), 1, file);
    fread(&diffuseColor, sizeof(diffuseColor), 1, file);
    fread(&ambientColor, sizeof(ambientColor), 1, file);
    fread(&specularColor, sizeof(specularColor), 1, file);
    fread(&emissionColor, sizeof(emissionColor), 1, file);
    fread(&shininessEnabled, sizeof(shininessEnabled), 1, file);
    fread(lightVector, sizeof(Vector), sizeof(lightVector) / sizeof(Vector), file);
    fread(halfVector, sizeof(Vector), sizeof(halfVector) / sizeof(Vector), file);
    fread(lightColor, 4, sizeof(lightColor) / 4, file);
    lightCacheDirty = true;
    normalFastIdx = -1;
    invalidateNormalCache();
    fread(shininess, 1, sizeof(shininess), file);
    fread(viewport, 2, sizeof(viewport) / 2, file);
    fread(viewportNext, 2, sizeof(viewportNext) / 2, file);
    fread(&gxFifo, sizeof(gxFifo), 1, file);
    fread(&gxStat, sizeof(gxStat), 1, file);
    fread(posResult, 4, sizeof(posResult) / 4, file);
    fread(vecResult, 2, sizeof(vecResult) / 2, file);
    fread(&gxFifoCount, sizeof(gxFifoCount), 1, file);

    // Reset vertex and polygon buffers
    verticesIn = vertices1;
    verticesOut = vertices2;
    polygonsIn = polygons1;
    polygonsOut = polygons2;

    // Reset the FIFO and refill it with loaded entries
    fifo.clear();
    rawFifo.clear();
    uint32_t count;
    Entry entry(0, 0);
    fread(&count, sizeof(count), 1, file);
    for (uint32_t j = 0; j < count; j++) {
        fread(&entry, sizeof(entry), 1, file);
        fifo.push_back(entry);
    }
#if NOODS_GX_HW_TNL
    hwTnlOut = false;
    resetHwTnlFrame();
#endif
}

namespace {
alignas(32) static const uint8_t kRgb5To6[32] = {0,  3,  5,  7,  9,  11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31,
                                                 33, 35, 37, 39, 41, 43, 45, 47, 49, 51, 53, 55, 57, 59, 61, 63};
alignas(64) static const uint8_t kRgb6To8[64] = {
    0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  44,  48,  52,  56,  60,  65,  69,  73,  77,  81,  85,
    89,  93,  97,  101, 105, 109, 113, 117, 121, 125, 130, 134, 138, 142, 146, 150, 154, 158, 162, 166, 170, 174,
    178, 182, 186, 190, 195, 199, 203, 207, 211, 215, 219, 223, 227, 231, 235, 239, 243, 247, 251, 255};
alignas(32) static const uint8_t kRgb5To8[32] = {0,   12,  20,  28,  36,  44,  52,  60,  69,  77,  85,
                                                 93,  101, 109, 117, 125, 134, 142, 150, 158, 166, 174,
                                                 182, 190, 199, 207, 215, 223, 231, 239, 247, 255};
static inline uint32_t rgb5ToRgb8Fast(uint32_t c)
{
    return ((uint32_t)kRgb5To8[c & 0x1Fu] << 24) | ((uint32_t)kRgb5To8[(c >> 5) & 0x1Fu] << 16) |
           ((uint32_t)kRgb5To8[(c >> 10) & 0x1Fu] << 8);
}
static inline uint32_t rgb6ToRgb8Fast(uint32_t col)
{
    return ((uint32_t)kRgb6To8[col & 0x3Fu] << 24) | ((uint32_t)kRgb6To8[(col >> 6) & 0x3Fu] << 16) |
           ((uint32_t)kRgb6To8[(col >> 12) & 0x3Fu] << 8);
}
} // namespace

uint32_t Gpu3D::rgb5ToRgb6(uint16_t color)
{
    return ((uint32_t)kRgb5To6[(color >> 10) & 0x1Fu] << 12) | ((uint32_t)kRgb5To6[(color >> 5) & 0x1Fu] << 6) |
           (uint32_t)kRgb5To6[color & 0x1Fu];
}

Vertex Gpu3D::intersection(Vertex *vtx1, Vertex *vtx2, int32_t val1, int32_t val2)
{
    // Calculate the interpolation coefficients
    const int64_t d1 = (int64_t)val1 + vtx1->w;
    const int64_t d2 = (int64_t)val2 + vtx2->w;
    const int64_t denom = d2 - d1;
    if (denom == 0) return *vtx1;

    // Interpolate the vertex coordinates (skip divisions when endpoints match)
    Vertex vertex(G3dNoInit{});
    vertex.x = (vtx1->x == vtx2->x) ? vtx1->x : (int32_t)(((d2 * vtx1->x) - (d1 * vtx2->x)) / denom);
    vertex.y = (vtx1->y == vtx2->y) ? vtx1->y : (int32_t)(((d2 * vtx1->y) - (d1 * vtx2->y)) / denom);
    vertex.z = (vtx1->z == vtx2->z) ? vtx1->z : (int32_t)(((d2 * vtx1->z) - (d1 * vtx2->z)) / denom);
    vertex.w = (vtx1->w == vtx2->w) ? vtx1->w : (int32_t)(((d2 * vtx1->w) - (d1 * vtx2->w)) / denom);

    const bool smallD = (d1 > -0x1000000LL && d1 < 0x1000000LL && d2 > -0x1000000LL && d2 < 0x1000000LL);
    if (vtx1->s == vtx2->s) {
        vertex.s = vtx1->s;
    } else if (smallD && (uint32_t)(vtx1->s + 0x40) < 0x80u && (uint32_t)(vtx2->s + 0x40) < 0x80u) {
        vertex.s = (int16_t)(((int32_t)d2 * vtx1->s - (int32_t)d1 * vtx2->s) / (int32_t)denom);
    } else {
        vertex.s = (int16_t)(((d2 * vtx1->s) - (d1 * vtx2->s)) / denom);
    }
    if (vtx1->t == vtx2->t) {
        vertex.t = vtx1->t;
    } else if (smallD && (uint32_t)(vtx1->t + 0x40) < 0x80u && (uint32_t)(vtx2->t + 0x40) < 0x80u) {
        vertex.t = (int16_t)(((int32_t)d2 * vtx1->t - (int32_t)d1 * vtx2->t) / (int32_t)denom);
    } else {
        vertex.t = (int16_t)(((d2 * vtx1->t) - (d1 * vtx2->t)) / denom);
    }

    // Interpolate the vertex color (skip when identical, use 32-bit div when safe)
    const uint32_t c1 = vtx1->color, c2 = vtx2->color;
    if ((c1 & 0x3FFFFu) == (c2 & 0x3FFFFu)) {
        vertex.color = c1;
    } else if (smallD) {
        const int32_t d1s = (int32_t)d1, d2s = (int32_t)d2, dens = (int32_t)denom;
        const uint32_t r1 = (c1 >> 0) & 0x3Fu, r2 = (c2 >> 0) & 0x3Fu;
        const uint32_t g1 = (c1 >> 6) & 0x3Fu, g2 = (c2 >> 6) & 0x3Fu;
        const uint32_t b1 = (c1 >> 12) & 0x3Fu, b2 = (c2 >> 12) & 0x3Fu;
        const uint8_t r = (r1 == r2) ? (uint8_t)r1 : (uint8_t)((d2s * (int32_t)r1 - d1s * (int32_t)r2) / dens);
        const uint8_t g = (g1 == g2) ? (uint8_t)g1 : (uint8_t)((d2s * (int32_t)g1 - d1s * (int32_t)g2) / dens);
        const uint8_t b = (b1 == b2) ? (uint8_t)b1 : (uint8_t)((d2s * (int32_t)b1 - d1s * (int32_t)b2) / dens);
        vertex.color = (c1 & 0xFC0000u) | ((uint32_t)b << 12) | ((uint32_t)g << 6) | r;
    } else {
        const uint32_t r1 = (c1 >> 0) & 0x3Fu, r2 = (c2 >> 0) & 0x3Fu;
        const uint32_t g1 = (c1 >> 6) & 0x3Fu, g2 = (c2 >> 6) & 0x3Fu;
        const uint32_t b1 = (c1 >> 12) & 0x3Fu, b2 = (c2 >> 12) & 0x3Fu;
        const uint8_t r = (r1 == r2) ? (uint8_t)r1 : (uint8_t)(((d2 * r1) - (d1 * r2)) / denom);
        const uint8_t g = (g1 == g2) ? (uint8_t)g1 : (uint8_t)(((d2 * g1) - (d1 * g2)) / denom);
        const uint8_t b = (b1 == b2) ? (uint8_t)b1 : (uint8_t)(((d2 * b1) - (d1 * b2)) / denom);
        vertex.color = (c1 & 0xFC0000u) | ((uint32_t)b << 12) | ((uint32_t)g << 6) | r;
    }
    return vertex;
}

bool Gpu3D::clipPolygon(Vertex *unclipped, Vertex *clipped, uint8_t *size)
{
    // Fast accept/reject and plane bitmask via outcodes
    uint32_t anyOut = 0;
    {
        uint32_t allOut = 0x3F;
        const int n = *size;
        for (int j = 0; j < n; j++) {
            const Vertex &v = unclipped[j];
            const int32_t nw = -v.w;
            uint32_t out = 0;
            if (v.x < nw) out |= 1;
            if (-v.x < nw) out |= 2;
            if (v.y < nw) out |= 4;
            if (-v.y < nw) out |= 8;
            if (v.z < nw) out |= 16;
            if (-v.z < nw) out |= 32;
            allOut &= out;
            anyOut |= out;
        }
        if (!anyOut) return false;
        if (allOut) {
            *size = 0;
            return false;
        }
    }

    return clipPolygonWithMask(unclipped, clipped, size, anyOut);
}

bool Gpu3D::clipPolygonWithMask(Vertex *unclipped, Vertex *clipped, uint8_t *size, uint32_t anyOut)
{
    // Ping-pong buffers without per-plane memcpy, skipping planes with no out-of-bounds vertices
    bool clip = false;
    struct VSlot {
        Vertex v;
        VSlot() : v(G3dNoInit{}) {}
    } scratchSlots[10];
    Vertex *const scratch = &scratchSlots[0].v;
    Vertex *src = unclipped;
    Vertex *dst = clipped;
    int curSize = *size;

    for (int i = 0; i < 6; i++) {
        if (!(anyOut & (1u << i))) continue;
        if (curSize == 0) break;
        int outSize = 0;
        Vertex *previous = &src[curSize - 1];
        for (int j = 0; j < curSize; j++) {
            Vertex *current = &src[j];
            int32_t currentVal, previousVal;
            switch (i) {
            case 0:
                currentVal = current->x;
                previousVal = previous->x;
                break;
            case 1:
                currentVal = -current->x;
                previousVal = -previous->x;
                break;
            case 2:
                currentVal = current->y;
                previousVal = previous->y;
                break;
            case 3:
                currentVal = -current->y;
                previousVal = -previous->y;
                break;
            case 4:
                currentVal = current->z;
                previousVal = previous->z;
                break;
            default:
                currentVal = -current->z;
                previousVal = -previous->z;
                break;
            }
            if (currentVal >= -current->w) {
                if (previousVal < -previous->w) {
                    dst[outSize++] = intersection(current, previous, currentVal, previousVal);
                    clip = true;
                }
                dst[outSize++] = *current;
            } else if (previousVal >= -previous->w) {
                dst[outSize++] = intersection(current, previous, currentVal, previousVal);
                clip = true;
            }
            previous = current;
        }
        curSize = outSize;
        if (dst == clipped) {
            src = clipped;
            dst = scratch;
        } else {
            src = scratch;
            dst = clipped;
        }
    }
    *size = (uint8_t)curSize;
    if (curSize > 0 && src != clipped) memcpy(clipped, src, curSize * sizeof(Vertex));
    return clip;
}


bool Gpu3D::hasReadyRawCommand()
{
    if (rawFifo.entryCount == 0) return false;
    if (rawFifo.decCmds == 0) {
        const uint32_t *const rBuf = rawFifo.buf;
        const uint32_t rMask = rawFifo.cap - 1u;
        while (rawFifo.wordCount > 0) {
            const uint32_t w = rBuf[rawFifo.head];
            rawFifo.head = (rawFifo.head + 1u) & rMask;
            rawFifo.wordCount--;
            if (w != 0) {
                rawFifo.decCmds = w;
                break;
            }
        }
        if (rawFifo.decCmds == 0) return false;
    }
    // entryCount also counts parameterless commands, so it can reach the parameter count while the
    // buffer still lacks the words: the runner then consumes nothing and a zero-delay reschedule
    // would spin forever (Super Mario 64 DS after the title screen).
    const uint32_t need = paramCounts[(uint8_t)rawFifo.decCmds];
    return rawFifo.entryCount >= need && rawFifo.wordCount >= need;
}

void Gpu3D::flushRawToEntry()
{
    if (rawFifo.wordCount == 0 && rawFifo.decCmds == 0) {
        rawFifo.entryCount = 0;
        return;
    }
    fifo.ensureExtra(rawFifo.entryCount);
    const uint32_t *const rBuf = rawFifo.buf;
    const uint32_t rMask = rawFifo.cap - 1u;
    uint32_t rHead = rawFifo.head;
    uint32_t rWords = rawFifo.wordCount;
    uint32_t dec = rawFifo.decCmds;
    uint8_t decCnt = 0;

    while (dec != 0 && paramCounts[dec & 0xFF] == 0) {
        fifo.push_back(Entry((uint8_t)dec, 0));
        dec >>= 8;
    }

    while (rWords > 0) {
        const uint32_t value = rBuf[rHead];
        rHead = (rHead + 1u) & rMask;
        rWords--;
        if (dec == 0) {
            dec = value;
            while (dec != 0 && paramCounts[dec & 0xFF] == 0) {
                fifo.push_back(Entry((uint8_t)dec, 0));
                dec >>= 8;
            }
        } else {
            const uint8_t cmd = (uint8_t)dec;
            fifo.push_back(Entry(cmd, value));
            decCnt++;
            if (decCnt == paramCounts[cmd]) {
                dec >>= 8;
                decCnt = 0;
                while (dec != 0 && paramCounts[dec & 0xFF] == 0) {
                    fifo.push_back(Entry((uint8_t)dec, 0));
                    dec >>= 8;
                }
            }
        }
    }
    rawFifo.clear();
}

__attribute__((noinline)) bool Gpu3D::runRawMultiCmd(uint8_t cmd)
{
    const uint32_t n = paramCounts[cmd];
    if (__builtin_expect(rawFifo.wordCount < n, 0)) return false;
    uint32_t params[32];
    const uint32_t *const rBuf = rawFifo.buf;
    const uint32_t rCap = rawFifo.cap;
    const uint32_t rMask = rCap - 1u;
    uint32_t rHead = rawFifo.head;
    if (__builtin_expect(rHead + n <= rCap, 1)) {
        for (uint32_t k = 0; k < n; ++k)
            params[k] = rBuf[rHead + k];
        rHead = (rHead + n) & rMask;
    } else {
        for (uint32_t k = 0; k < n; ++k) {
            params[k] = rBuf[rHead];
            rHead = (rHead + 1u) & rMask;
        }
    }
    rawFifo.head = rHead;
    rawFifo.wordCount -= n;
    rawFifo.entryCount = (rawFifo.entryCount > n) ? rawFifo.entryCount - n : 0;
    rawFifo.decCmds >>= 8;

    switch (cmd) {
    case 0x16:
        mtxLoad44Cmd(params);
        break;
    case 0x17:
        mtxLoad43Cmd(params);
        break;
    case 0x18:
        mtxMult44Cmd(params);
        break;
    case 0x19:
        mtxMult43Cmd(params);
        break;
    case 0x1A:
        mtxMult33Cmd(params);
        break;
    case 0x1B:
        mtxScaleCmd(params);
        break;
    case 0x1C:
        mtxTransCmd(params);
        break;
    case 0x34:
        shininessCmd(params);
        break;
    case 0x70:
        boxTestCmd(params);
        break;
    case 0x71:
        posTestCmd(params);
        break;
    default:
        break;
    }
    return true;
}

__attribute__((noinline)) bool Gpu3D::runRawTailStep()
{
    const uint32_t *const rBuf = rawFifo.buf;
    const uint32_t rMask = rawFifo.cap - 1u;
    while (rawFifo.decCmds == 0) {
        if (__builtin_expect(rawFifo.wordCount == 0, 0)) return false;
        rawFifo.decCmds = rBuf[rawFifo.head];
        rawFifo.head = (rawFifo.head + 1u) & rMask;
        rawFifo.wordCount--;
    }
    const uint8_t cmd = (uint8_t)rawFifo.decCmds;
    const uint32_t need = paramCounts[cmd];
    if (need > 2u) return runRawMultiCmd(cmd);
    if (__builtin_expect(rawFifo.wordCount < need, 0)) return false;
    uint32_t p0 = 0, p1 = 0;
    if (need >= 1u) {
        p0 = rBuf[rawFifo.head];
        rawFifo.head = (rawFifo.head + 1u) & rMask;
        rawFifo.wordCount--;
    }
    if (need == 2u) {
        p1 = rBuf[rawFifo.head];
        rawFifo.head = (rawFifo.head + 1u) & rMask;
        rawFifo.wordCount--;
    }
    {
        const uint32_t used = need ? need : 1u;
        rawFifo.entryCount = (rawFifo.entryCount > used) ? rawFifo.entryCount - used : 0;
    }
    rawFifo.decCmds >>= 8;

    switch (cmd) {
    case 0x10:
        matrixMode = p0 & 3u;
        break;
    case 0x11:
        mtxPushCmd();
        break;
    case 0x12:
        mtxPopCmd(p0);
        break;
    case 0x13:
        mtxStoreCmd(p0);
        break;
    case 0x14:
        mtxRestoreCmd(p0);
        break;
    case 0x15:
        mtxIdentityCmd();
        break;
    case 0x20:
        savedVertex.color = rgb5ToRgb6((uint16_t)p0);
#if NOODS_GX_HW_TNL
        hwCurRgb8 = rgb5ToRgb8Fast(p0);
        hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
        break;
    case 0x21:
        normalCmd(p0);
        break;
    case 0x22:
        if (__builtin_expect(textureCoordMode != 1, 1)) {
            s = savedVertex.s = (int16_t)(p0);
            t = savedVertex.t = (int16_t)(p0 >> 16);
#if NOODS_GX_HW_TNL
            hwCurST = (p0 << 16) | (p0 >> 16);
#endif
        } else {
            texCoordCmd(p0);
        }
        break;
    case 0x23:
        savedVertex.x = (int16_t)(p0);
        savedVertex.y = (int16_t)(p0 >> 16);
        savedVertex.z = (int16_t)(p1);
        goto do_tail_vtx;
    case 0x24:
        savedVertex.x = ((int32_t)(p0 << 22) >> 22) << 6;
        savedVertex.y = ((int32_t)(p0 << 12) >> 22) << 6;
        savedVertex.z = ((int32_t)(p0 << 2) >> 22) << 6;
        goto do_tail_vtx;
    case 0x25:
        savedVertex.x = (int16_t)(p0);
        savedVertex.y = (int16_t)(p0 >> 16);
        goto do_tail_vtx;
    case 0x26:
        savedVertex.x = (int16_t)(p0);
        savedVertex.z = (int16_t)(p0 >> 16);
        goto do_tail_vtx;
    case 0x27:
        savedVertex.y = (int16_t)(p0);
        savedVertex.z = (int16_t)(p0 >> 16);
        goto do_tail_vtx;
    case 0x28:
        savedVertex.x += (int32_t)(p0 << 22) >> 22;
        savedVertex.y += (int32_t)(p0 << 12) >> 22;
        savedVertex.z += (int32_t)(p0 << 2) >> 22;
        goto do_tail_vtx;
    case 0x29:
        polygonAttr = p0;
        break;
    case 0x2A:
        texImageParamCmd(p0);
        break;
    case 0x2B:
        savedPolygon.paletteAddr = p0 & 0x00001FFFu;
        break;
    case 0x30:
        difAmbCmd(p0);
        break;
    case 0x31:
        speEmiCmd(p0);
        break;
    case 0x32:
        lightVectorCmd(p0);
        break;
    case 0x33:
        lightColorCmd(p0);
        break;
    case 0x40:
        beginVtxsCmd(p0);
        break;
    case 0x41:
        break;
    case 0x50:
        swapBuffersCmd(p0);
        break;
    case 0x60:
        viewportCmd(p0);
        break;
    case 0x72:
        vecTestCmd(p0);
        break;
    default:
        LOG_CRIT("Unknown GXFIFO command: 0x%X\n", cmd);
        break;
    }
    return true;
do_tail_vtx:
#if NOODS_GX_HW_TNL
    if (__builtin_expect(hwFastVtx && hwVertCountIn < HW_MAX_VERTS && !skipGeometry, 1)) {
        uint32_t *w = reinterpret_cast<uint32_t *>(appendHwVert());
        w[0] = ((uint32_t)(uint16_t)savedVertex.x << 16) | (uint16_t)savedVertex.y;
        w[1] = ((uint32_t)(uint16_t)savedVertex.z << 16) | hwPosCur;
        w[2] = hwCurST;
        w[3] = hwCurRgba;
        hwCurBatch->vertCount++;
    } else
#endif
        addVertex();
    return true;
}

#if NOODS_CMD_PROFILE
uint32_t g_cmdTicks[128], g_cmdCnt[128];
static uint32_t s_prevCmd, s_lastTick;
static inline uint32_t cmdTb()
{
    uint32_t t;
    asm volatile("mftb %0" : "=r"(t));
    return t;
}
#define CMD_PROF_HIT(c)                                                                                                \
    do {                                                                                                               \
        uint32_t _t = cmdTb();                                                                                         \
        g_cmdTicks[s_prevCmd & 127] += _t - s_lastTick;                                                                \
        g_cmdCnt[(c) & 127]++;                                                                                         \
        s_prevCmd = (c);                                                                                               \
        s_lastTick = _t;                                                                                               \
    } while (0)
#define CMD_PROF_BEGIN()                                                                                               \
    do {                                                                                                               \
        s_prevCmd = 0x41;                                                                                              \
        s_lastTick = cmdTb();                                                                                          \
    } while (0)
#define CMD_PROF_END()                                                                                                 \
    do {                                                                                                               \
        uint32_t _t = cmdTb();                                                                                         \
        g_cmdTicks[s_prevCmd & 127] += _t - s_lastTick;                                                                \
    } while (0)
#else
#define CMD_PROF_HIT(c)                                                                                                \
    do {                                                                                                               \
    } while (0)
#define CMD_PROF_BEGIN()                                                                                               \
    do {                                                                                                               \
    } while (0)
#define CMD_PROF_END()                                                                                                 \
    do {                                                                                                               \
    } while (0)
#endif

void Gpu3D::runRawCommands()
{
    CMD_PROF_BEGIN();
    uint32_t cycles = 0;
    const uint32_t *const rBuf = rawFifo.buf;
    const uint32_t rCap = rawFifo.cap;
    const uint32_t rMask = rCap - 1u;
    uint32_t rHead = rawFifo.head;
    uint32_t rWords = rawFifo.wordCount;
    uint32_t fCount = rawFifo.entryCount;
    const uint32_t fCountStart = fCount;
    uint32_t dec = rawFifo.decCmds;

    while (cycles < GPU3D_BATCH && fCount > 0) {
        const uint32_t contig = (rHead + rWords <= rCap) ? rWords : (rCap - rHead);
        if (__builtin_expect(contig >= 4u, 1)) {
            const uint32_t *const rStart = rBuf + rHead;
            const uint32_t *rPtr = rStart;
            const uint32_t *const rSafeEnd = rStart + (contig - 4u);
            while (cycles < GPU3D_BATCH && fCount > 0 && rPtr <= rSafeEnd) {
                if (dec == 0) {
                    dec = *rPtr++;
                    if (__builtin_expect(dec == 0, 0)) continue;
                }
                const uint8_t cmd = (uint8_t)dec;
                CMD_PROF_HIT(cmd);
                switch (cmd) {
                case 0x22: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    if (__builtin_expect(textureCoordMode != 1, 1)) {
                        s = savedVertex.s = (int16_t)(p0);
                        t = savedVertex.t = (int16_t)(p0 >> 16);
#if NOODS_GX_HW_TNL
                        hwCurST = (p0 << 16) | (p0 >> 16);
#endif
                    } else {
                        texCoordCmd(p0);
                    }
                    break;
                }
                case 0x21: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    normalCmd(p0);
                    break;
                }
                case 0x23: {
                    const uint32_t p0 = *rPtr++;
                    const uint32_t p1 = *rPtr++;
                    fCount -= 2u;
                    dec >>= 8;
                    savedVertex.x = (int16_t)(p0);
                    savedVertex.y = (int16_t)(p0 >> 16);
                    savedVertex.z = (int16_t)(p1);
                    goto do_fast_vtx;
                }
                case 0x28: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    savedVertex.x += (int32_t)(p0 << 22) >> 22;
                    savedVertex.y += (int32_t)(p0 << 12) >> 22;
                    savedVertex.z += (int32_t)(p0 << 2) >> 22;
                    goto do_fast_vtx;
                }
                case 0x25: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    savedVertex.x = (int16_t)(p0);
                    savedVertex.y = (int16_t)(p0 >> 16);
                    goto do_fast_vtx;
                }
                case 0x26: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    savedVertex.x = (int16_t)(p0);
                    savedVertex.z = (int16_t)(p0 >> 16);
                    goto do_fast_vtx;
                }
                case 0x27: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    savedVertex.y = (int16_t)(p0);
                    savedVertex.z = (int16_t)(p0 >> 16);
                    goto do_fast_vtx;
                }
                case 0x24: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    savedVertex.x = ((int32_t)(p0 << 22) >> 22) << 6;
                    savedVertex.y = ((int32_t)(p0 << 12) >> 22) << 6;
                    savedVertex.z = ((int32_t)(p0 << 2) >> 22) << 6;
                    goto do_fast_vtx;
                }
                case 0x20: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    savedVertex.color = rgb5ToRgb6((uint16_t)p0);
#if NOODS_GX_HW_TNL
                    hwCurRgb8 = rgb5ToRgb8Fast(p0);
                    hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
                    break;
                }
                case 0x40: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    beginVtxsCmd(p0);
                    break;
                }
                case 0x41:
                    fCount--;
                    dec >>= 8;
                    break;
                case 0x10: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    matrixMode = p0 & 3u;
                    break;
                }
                case 0x11:
                    fCount--;
                    dec >>= 8;
                    mtxPushCmd();
                    break;
                case 0x12: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    mtxPopCmd(p0);
                    break;
                }
                case 0x13: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    mtxStoreCmd(p0);
                    break;
                }
                case 0x14: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    mtxRestoreCmd(p0);
                    break;
                }
                case 0x15:
                    fCount--;
                    dec >>= 8;
                    mtxIdentityCmd();
                    break;
                case 0x29: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    polygonAttr = p0;
                    break;
                }
                case 0x2A: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    texImageParamCmd(p0);
                    break;
                }
                case 0x2B: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    savedPolygon.paletteAddr = p0 & 0x00001FFFu;
                    break;
                }
                case 0x30: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    difAmbCmd(p0);
                    break;
                }
                case 0x31: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    speEmiCmd(p0);
                    break;
                }
                case 0x32: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    lightVectorCmd(p0);
                    break;
                }
                case 0x33: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    lightColorCmd(p0);
                    break;
                }
                case 0x50: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    swapBuffersCmd(p0);
                    break;
                }
                case 0x60: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    viewportCmd(p0);
                    break;
                }
                case 0x72: {
                    const uint32_t p0 = *rPtr++;
                    fCount--;
                    dec >>= 8;
                    vecTestCmd(p0);
                    break;
                }
                case 0x16:
                case 0x17:
                case 0x18:
                case 0x19:
                case 0x1A:
                case 0x1B:
                case 0x1C:
                case 0x34:
                case 0x70:
                case 0x71: {
                    const uint32_t used = (uint32_t)(rPtr - rStart);
                    rawFifo.head = (rHead + used) & rMask;
                    rawFifo.wordCount = rWords - used;
                    rawFifo.entryCount = fCount;
                    rawFifo.decCmds = dec;
                    const bool ok = runRawMultiCmd(cmd);
                    rHead = rawFifo.head;
                    rWords = rawFifo.wordCount;
                    fCount = rawFifo.entryCount;
                    dec = rawFifo.decCmds;
                    if (!ok) goto stop_raw_batch;
                    cycles += 2;
                    goto next_raw_segment;
                }
                default:
                    fCount--;
                    dec >>= 8;
                    LOG_CRIT("Unknown GXFIFO command: 0x%X\n", cmd);
                    break;
                }
                cycles += 2;
                continue;
            do_fast_vtx:
#if NOODS_GX_HW_TNL
                if (__builtin_expect(hwFastVtx && hwVertCountIn < HW_MAX_VERTS && !skipGeometry, 1)) {
                    uint32_t *w = reinterpret_cast<uint32_t *>(appendHwVert());
                    w[0] = ((uint32_t)(uint16_t)savedVertex.x << 16) | (uint16_t)savedVertex.y;
                    w[1] = ((uint32_t)(uint16_t)savedVertex.z << 16) | hwPosCur;
                    w[2] = hwCurST;
                    w[3] = hwCurRgba;
                    hwCurBatch->vertCount++;
                } else
#endif
                    addVertex();
                cycles += 2;
            }
            const uint32_t used = (uint32_t)(rPtr - rStart);
            rHead = (rHead + used) & rMask;
            rWords -= used;
            if (cycles >= GPU3D_BATCH || fCount == 0) break;
        }

        // Cold tail / wrap step
        {
            rawFifo.head = rHead;
            rawFifo.wordCount = rWords;
            rawFifo.entryCount = fCount;
            rawFifo.decCmds = dec;
            const bool ok = runRawTailStep();
            rHead = rawFifo.head;
            rWords = rawFifo.wordCount;
            fCount = rawFifo.entryCount;
            dec = rawFifo.decCmds;
            if (!ok) goto stop_raw_batch;
            cycles += 2;
        }
    next_raw_segment:;
    }
stop_raw_batch:
    CMD_PROF_END();
    // The entry count can lag the words already queued, and the fast loop above consumes the words.
    // An unsigned wrap here made the engine look full: it halted the ARM9, which then could not send
    // the data the engine was waiting for (Super Mario 64 DS after the title screen).
    if (__builtin_expect(fCount > 0x80000000u, 0)) fCount = 0;
    rawFifo.head = rHead;
    rawFifo.wordCount = rWords;
    rawFifo.entryCount = fCount;
    rawFifo.decCmds = dec;

    uint32_t pSize = 4u - ((pipeSize + (fCountStart - fCount)) & 1u);
    if (pSize > fCount) pSize = fCount;
    pipeSize = pSize;

    const uint32_t fifoEntries = fCount - pSize;
    const uint32_t statEntries = (fifoEntries > 256u) ? 256u : fifoEntries;
    gxStat = (gxStat & ~0x01FF0000u) | (statEntries << 16);
    if (fifoEntries == 0) gxStat |= BIT(26);
    if (fCount == 0) gxStat &= ~BIT(27);

    if (fifoEntries < 128u && !(gxStat & BIT(25))) {
        gxStat |= BIT(25);
        core->dma[0].trigger(7);
    }

    checkGxFifoIrq();

    if (fifoEntries <= 256u) core->interpreter[0].unhalt(1);

    if (state != GX_HALTED) {
        if (cycles != 0 && hasReadyRawCommand())
            core->schedule(GPU3D_COMMANDS, cycles);
        else
            state = GX_IDLE;
    }
}

void Gpu3D::runCommands()
{
    if (__builtin_expect(fifo.empty(), 1)) {
        if (__builtin_expect(rawFifo.entryCount > 0, 1)) {
            runRawCommands();
            return;
        }
        state = GX_IDLE;
        return;
    }

    CMD_PROF_BEGIN();
    uint32_t cycles = 0;
    uint32_t params[32];
    const Entry *const fBuf = fifo.buf;
    const Entry *const fBufEnd = fBuf + fifo.cap;
    const Entry *fPtr = fBuf + fifo.head;
    uint32_t fCount = fifo.count;
    const uint32_t fCountStart = fCount;

    auto popOne = [&]() __attribute__((always_inline)) {
        if (__builtin_expect(++fPtr == fBufEnd, 0)) fPtr = fBuf;
        fCount--;
    };

    auto popMulti = [&](uint32_t n) __attribute__((always_inline)) -> bool {
        if (__builtin_expect(fCount < n, 0)) return false;
        if (__builtin_expect(fPtr + n <= fBufEnd, 1)) {
            for (uint32_t i = 0; i < n; ++i)
                params[i] = fPtr[i].param;
            fPtr += n;
            if (__builtin_expect(fPtr == fBufEnd, 0)) fPtr = fBuf;
        } else {
            for (uint32_t i = 0; i < n; ++i) {
                params[i] = fPtr->param;
                if (++fPtr == fBufEnd) fPtr = fBuf;
            }
        }
        fCount -= n;
        return true;
    };

    while (cycles < GPU3D_BATCH && fCount > 0) {
        const uint8_t cmd = fPtr->command;
        const uint32_t p0 = fPtr->param;
        CMD_PROF_HIT(cmd + 0x80 * 0);

        switch (cmd) {
        case 0x10:
            popOne();
            matrixMode = p0 & 3u;
            break; // MTX_MODE
        case 0x11:
            popOne();
            mtxPushCmd();
            break; // MTX_PUSH
        case 0x12:
            popOne();
            mtxPopCmd(p0);
            break; // MTX_POP
        case 0x13:
            popOne();
            mtxStoreCmd(p0);
            break; // MTX_STORE
        case 0x14:
            popOne();
            mtxRestoreCmd(p0);
            break; // MTX_RESTORE
        case 0x15:
            popOne();
            mtxIdentityCmd();
            break; // MTX_IDENTITY
        case 0x16:
            if (!popMulti(16)) goto stop_batch;
            mtxLoad44Cmd(params);
            break; // MTX_LOAD_4x4
        case 0x17:
            if (!popMulti(12)) goto stop_batch;
            mtxLoad43Cmd(params);
            break; // MTX_LOAD_4x3
        case 0x18:
            if (!popMulti(16)) goto stop_batch;
            mtxMult44Cmd(params);
            break; // MTX_MULT_4x4
        case 0x19:
            if (!popMulti(12)) goto stop_batch;
            mtxMult43Cmd(params);
            break; // MTX_MULT_4x3
        case 0x1A:
            if (!popMulti(9)) goto stop_batch;
            mtxMult33Cmd(params);
            break; // MTX_MULT_3x3
        case 0x1B:
            if (!popMulti(3)) goto stop_batch;
            mtxScaleCmd(params);
            break; // MTX_SCALE
        case 0x1C:
            if (!popMulti(3)) goto stop_batch;
            mtxTransCmd(params);
            break; // MTX_TRANS
        case 0x20: // COLOR
            popOne();
            savedVertex.color = rgb5ToRgb6((uint16_t)p0);
#if NOODS_GX_HW_TNL
            hwCurRgb8 = rgb5ToRgb8Fast(p0);
            hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
            break;
        case 0x21:
            popOne();
            normalCmd(p0);
            break; // NORMAL
        case 0x22: // TEXCOORD
            popOne();
            if (__builtin_expect(textureCoordMode != 1, 1)) {
                s = savedVertex.s = (int16_t)(p0);
                t = savedVertex.t = (int16_t)(p0 >> 16);
#if NOODS_GX_HW_TNL
                hwCurST = (p0 << 16) | (p0 >> 16);
#endif
            } else {
                texCoordCmd(p0);
            }
            break;
        case 0x23: { // VTX_16 (2 entries)
            if (__builtin_expect(fCount < 2u, 0)) goto stop_batch;
            if (__builtin_expect(++fPtr == fBufEnd, 0)) fPtr = fBuf;
            const uint32_t p1 = fPtr->param;
            if (__builtin_expect(++fPtr == fBufEnd, 0)) fPtr = fBuf;
            fCount -= 2u;
            savedVertex.x = (int16_t)(p0);
            savedVertex.y = (int16_t)(p0 >> 16);
            savedVertex.z = (int16_t)(p1);
            goto do_vtx;
        }
        case 0x24: // VTX_10
            popOne();
            savedVertex.x = ((int32_t)(p0 << 22) >> 22) << 6;
            savedVertex.y = ((int32_t)(p0 << 12) >> 22) << 6;
            savedVertex.z = ((int32_t)(p0 << 2) >> 22) << 6;
            goto do_vtx;
        case 0x25: // VTX_XY
            popOne();
            savedVertex.x = (int16_t)(p0);
            savedVertex.y = (int16_t)(p0 >> 16);
            goto do_vtx;
        case 0x26: // VTX_XZ
            popOne();
            savedVertex.x = (int16_t)(p0);
            savedVertex.z = (int16_t)(p0 >> 16);
            goto do_vtx;
        case 0x27: // VTX_YZ
            popOne();
            savedVertex.y = (int16_t)(p0);
            savedVertex.z = (int16_t)(p0 >> 16);
            goto do_vtx;
        case 0x28: // VTX_DIFF
            popOne();
            savedVertex.x += (int32_t)(p0 << 22) >> 22;
            savedVertex.y += (int32_t)(p0 << 12) >> 22;
            savedVertex.z += (int32_t)(p0 << 2) >> 22;
            goto do_vtx;
        case 0x29:
            popOne();
            polygonAttr = p0;
            break; // POLYGON_ATTR
        case 0x2A:
            popOne();
            texImageParamCmd(p0);
            break; // TEXIMAGE_PARAM
        case 0x2B:
            popOne();
            savedPolygon.paletteAddr = p0 & 0x00001FFFu;
            break; // PLTT_BASE
        case 0x30:
            popOne();
            difAmbCmd(p0);
            break; // DIF_AMB
        case 0x31:
            popOne();
            speEmiCmd(p0);
            break; // SPE_EMI
        case 0x32:
            popOne();
            lightVectorCmd(p0);
            break; // LIGHT_VECTOR
        case 0x33:
            popOne();
            lightColorCmd(p0);
            break; // LIGHT_COLOR
        case 0x34:
            if (!popMulti(32)) goto stop_batch;
            shininessCmd(params);
            break; // SHININESS
        case 0x40:
            popOne();
            beginVtxsCmd(p0);
            break; // BEGIN_VTXS
        case 0x41:
            popOne();
            break; // END_VTXS
        case 0x50:
            popOne();
            swapBuffersCmd(p0);
            break; // SWAP_BUFFERS
        case 0x60:
            popOne();
            viewportCmd(p0);
            break; // VIEWPORT
        case 0x70:
            if (!popMulti(3)) goto stop_batch;
            boxTestCmd(params);
            break; // BOX_TEST
        case 0x71:
            if (!popMulti(2)) goto stop_batch;
            posTestCmd(params);
            break; // POS_TEST
        case 0x72:
            popOne();
            vecTestCmd(p0);
            break; // VEC_TEST
        default:
            popOne();
            LOG_CRIT("Unknown GXFIFO command: 0x%X\n", cmd);
            break;
        }
        cycles += 2;
        continue;
    do_vtx:
#if NOODS_GX_HW_TNL
        if (__builtin_expect(hwFastVtx && hwVertCountIn < HW_MAX_VERTS && !skipGeometry, 1)) {
            uint32_t *w = reinterpret_cast<uint32_t *>(appendHwVert());
            w[0] = ((uint32_t)(uint16_t)savedVertex.x << 16) | (uint16_t)savedVertex.y;
            w[1] = ((uint32_t)(uint16_t)savedVertex.z << 16) | hwPosCur;
            w[2] = hwCurST;
            w[3] = hwCurRgba;
            hwCurBatch->vertCount++;
        } else
#endif
            addVertex();
        cycles += 2;
    }
stop_batch:
    CMD_PROF_END();
    const uint32_t fHead = (uint32_t)(fPtr - fBuf);
    fifo.head = fHead;
    fifo.count = fCount;
    // Pipe size depends only on parity of total popped entries, clamped to remaining fCount
    uint32_t pSize = 4u - ((pipeSize + (fCountStart - fCount)) & 1u);
    if (pSize > fCount) pSize = fCount;
    pipeSize = pSize;

    // Update the FIFO status
    const uint32_t statEntries = (fifo.size() - pipeSize > 256u) ? 256u : (uint32_t)(fifo.size() - pipeSize);
    gxStat = (gxStat & ~0x01FF0000u) | (statEntries << 16); // FIFO entries
    if (fifo.size() - pipeSize == 0) gxStat |= BIT(26);     // FIFO empty
    if (fifo.size() == 0) gxStat &= ~BIT(27);               // Commands not executing

    // If the FIFO becomes less than half full, trigger GXFIFO DMA transfers
    // If the FIFO is already less than half full when a DMA starts, it will automatically activate
    if (fifo.size() - pipeSize < 128 && !(gxStat & BIT(25))) {
        gxStat |= BIT(25);
        core->dma[0].trigger(7);
    }

    // Send a GXFIFO interrupt if enabled
    checkGxFifoIrq();

    // Unhalt the CPU if the FIFO was full but now has space free
    if (fifo.size() - pipeSize <= 256) core->interpreter[0].unhalt(1);

    // Keep executing commands as long as they're ready
    if (state != GX_HALTED) {
        if (!fifo.empty() && fifo.size() >= paramCounts[fifo.front().command])
            core->schedule(GPU3D_COMMANDS, cycles);
        else
            state = GX_IDLE;
    }
}

void Gpu3D::processVertices(bool skipZ)
{
    const int n = vertexCountIn;
    if (processCount == n) {
        memcpy(viewport, viewportNext, sizeof(viewport));
        return;
    }

    // Scale the viewport based on the high-res 3D setting
    const bool resShift = Settings::highRes3D;
    const uint16_t x = viewport[0] << resShift;
    const uint16_t y = viewport[1] << resShift;
    const uint16_t w = viewport[2] << resShift;
    const uint16_t h = viewport[3] << resShift;
    const uint16_t xMask = (0x200 << resShift) - 1;
    const uint16_t yMask = (0x100 << resShift) - 1;

    // Normalize and scale new vertices to the viewport
    const int32_t wi = (int32_t)w, hi = (int32_t)h;
    const bool evenWH = ((wi | hi) & 1) == 0;
    const int32_t wi2 = wi >> 1, hi2 = hi >> 1;
    const double dwScale = (double)w, dhScale = (double)h;
    Vertex *const vBuf = verticesIn;

    if (skipZ && evenWH) {
        // W-buffered pure-GX frame: hardware GX uses v.w exclusively and never reads v.z
        for (int i = processCount; i < n; i++) {
            Vertex &v = vBuf[i];
            const int32_t vw = v.w;
            if (__builtin_expect(vw == 0, 0)) continue;
            const int32_t vx = v.x, vy = v.y;
            if (__builtin_expect(
                    (((uint32_t)(vx + 0x1FFFFF) | (uint32_t)(vy + 0x1FFFFF) | (uint32_t)(vw + 0x1FFFFF)) < 0x3FFFFFu),
                    1)) {
                v.x = (((vx + vw) * wi2) / vw + x) & xMask;
                v.y = (((vw - vy) * hi2) / vw + y) & yMask;
                continue;
            }
            const int32_t lim = 1 << 28;
            if (vw > -lim && vw < lim && vx > -lim && vx < lim && vy > -lim && vy < lim) {
                const double den = (double)(vw * 2);
                const double rx = (double)(vx + vw) * dwScale / den;
                const double ry = (double)(vw - vy) * dhScale / den;
                if (rx > -2.0e9 && rx < 2.0e9 && ry > -2.0e9 && ry < 2.0e9) {
                    v.x = ((int32_t)rx + x) & xMask;
                    v.y = ((int32_t)ry + y) & yMask;
                    continue;
                }
            }
            v.x = (((int64_t)vx + vw) * w / ((int64_t)vw * 2) + x) & xMask;
            v.y = ((-(int64_t)vy + vw) * h / ((int64_t)vw * 2) + y) & yMask;
        }
        processCount = n;
        memcpy(viewport, viewportNext, sizeof(viewport));
        return;
    }

    for (int i = processCount; i < n; i++) {
        Vertex &v = vBuf[i];
        const int32_t vw = v.w;
        if (__builtin_expect(vw == 0, 0)) continue;
        const int32_t vx = v.x, vy = v.y, vz = v.z;
        // Exact 32-bit integer X/Y path (even viewport halves factor & doubles safe range to 2^21)
        if (__builtin_expect(evenWH && (((uint32_t)(vx + 0x1FFFFF) | (uint32_t)(vy + 0x1FFFFF) |
                                         (uint32_t)(vw + 0x1FFFFF)) < 0x3FFFFFu),
                             1)) {
            v.x = (((vx + vw) * wi2) / vw + x) & xMask;
            v.y = (((vw - vy) * hi2) / vw + y) & yMask;
            if (__builtin_expect((uint32_t)(vz + 0x1FFFF) < 0x3FFFFu, 1)) {
                v.z = (int32_t)(((uint32_t)(((int32_t)((uint32_t)vz << 14) / vw) + 0x3FFF)) << 9);
            } else if ((uint32_t)(vz + (1 << 28)) < (1u << 29)) {
                const double rz = (double)vz * 16384.0 / (double)vw;
                if (rz > -4.0e6 && rz < 4.0e6)
                    v.z = (int32_t)(((uint32_t)((int32_t)rz + 0x3FFF)) << 9);
                else
                    v.z = (int32_t)(((((int64_t)vz << 14) / vw) + 0x3FFF) << 9);
            } else {
                v.z = (int32_t)(((((int64_t)vz << 14) / vw) + 0x3FFF) << 9);
            }
            continue;
        }
        if (((uint32_t)(vx + 0xFFFFF) | (uint32_t)(vy + 0xFFFFF) | (uint32_t)(vw + 0xFFFFF)) < 0x1FFFFFu) {
            const int32_t vw2 = vw * 2;
            v.x = (((vx + vw) * wi) / vw2 + x) & xMask;
            v.y = (((vw - vy) * hi) / vw2 + y) & yMask;
            if ((uint32_t)(vz + 0x1FFFF) < 0x3FFFFu) {
                v.z = (int32_t)(((uint32_t)(((int32_t)((uint32_t)vz << 14) / vw) + 0x3FFF)) << 9);
            } else if ((uint32_t)(vz + (1 << 28)) < (1u << 29)) {
                const double rz = (double)vz * 16384.0 / (double)vw;
                if (rz > -4.0e6 && rz < 4.0e6)
                    v.z = (int32_t)(((uint32_t)((int32_t)rz + 0x3FFF)) << 9);
                else
                    v.z = (int32_t)(((((int64_t)vz << 14) / vw) + 0x3FFF) << 9);
            } else {
                v.z = (int32_t)(((((int64_t)vz << 14) / vw) + 0x3FFF) << 9);
            }
            continue;
        }
        // Double precision exact path when every input fits within 2^28
        {
            const int32_t lim = 1 << 28;
            if (vw > -lim && vw < lim && vx > -lim && vx < lim && vy > -lim && vy < lim && vz > -lim && vz < lim) {
                const double den = (double)(vw * 2), dw = (double)vw;
                const double rx = (double)(vx + vw) * dwScale / den;
                const double ry = (double)(vw - vy) * dhScale / den;
                const double rz = (double)vz * 16384.0 / dw;
                if (rx > -2.0e9 && rx < 2.0e9 && ry > -2.0e9 && ry < 2.0e9 && rz > -4.0e6 && rz < 4.0e6) {
                    v.x = ((int32_t)rx + x) & xMask;
                    v.y = ((int32_t)ry + y) & yMask;
                    v.z = (int32_t)(((uint32_t)((int32_t)rz + 0x3FFF)) << 9);
                    continue;
                }
            }
        }
        v.x = (((int64_t)vx + vw) * w / ((int64_t)vw * 2) + x) & xMask;
        v.y = ((-(int64_t)vy + vw) * h / ((int64_t)vw * 2) + y) & yMask;
        v.z = (int32_t)(((((int64_t)vz << 14) / vw) + 0x3FFF) << 9);
    }

    // Count vertices as processed and update the viewport
    processCount = n;
    memcpy(viewport, viewportNext, sizeof(viewport));
}

#if NOODS_GX_HW_TNL
void Gpu3D::initHwTnlBuffers()
{
    if (hwVerts1) return;
    static_assert(HW_MAX_BATCHES * sizeof(HwBatch) <= sizeof(polygons1), "hwBatches exceeds polygons1");
    // Alias HW T&L vertex and batch buffers directly onto vertices1/2 and polygons1/2
    // so HW T&L adds only ~201 KiB of MEM2 (matrices + viewports) and never starves
    // runtime save/heap allocations on large 256 MiB ROMs like Pokemon Black.
    hwVerts1 = (HwVertex *)Noods_MEM2_Alloc(HW_MAX_VERTS * sizeof(HwVertex));
    if (!hwVerts1) Noods_FatalOom("gpu3d_hwVerts1", HW_MAX_VERTS * sizeof(HwVertex));
    hwVerts2 = (HwVertex *)Noods_MEM2_Alloc(HW_MAX_VERTS * sizeof(HwVertex));
    if (!hwVerts2) Noods_FatalOom("gpu3d_hwVerts2", HW_MAX_VERTS * sizeof(HwVertex));
    hwBatches1 = reinterpret_cast<HwBatch *>(polygons1);
    hwBatches2 = reinterpret_cast<HwBatch *>(polygons2);
    hwPosMtx1 = (HwPosMtx *)Noods_MEM2_Alloc(HW_MAX_POS_MTX * sizeof(HwPosMtx));
    if (!hwPosMtx1) Noods_FatalOom("gpu3d_hwPosMtx1", HW_MAX_POS_MTX * sizeof(HwPosMtx));
    hwPosMtx2 = (HwPosMtx *)Noods_MEM2_Alloc(HW_MAX_POS_MTX * sizeof(HwPosMtx));
    if (!hwPosMtx2) Noods_FatalOom("gpu3d_hwPosMtx2", HW_MAX_POS_MTX * sizeof(HwPosMtx));
    hwProjMtx1 = (HwProjMtx *)Noods_MEM2_Alloc(HW_MAX_PROJ_MTX * sizeof(HwProjMtx));
    if (!hwProjMtx1) Noods_FatalOom("gpu3d_hwProjMtx1", HW_MAX_PROJ_MTX * sizeof(HwProjMtx));
    hwProjMtx2 = (HwProjMtx *)Noods_MEM2_Alloc(HW_MAX_PROJ_MTX * sizeof(HwProjMtx));
    if (!hwProjMtx2) Noods_FatalOom("gpu3d_hwProjMtx2", HW_MAX_PROJ_MTX * sizeof(HwProjMtx));
    hwVp1 = (HwViewport *)Noods_MEM2_Alloc(HW_MAX_VIEWPORTS * sizeof(HwViewport));
    if (!hwVp1) Noods_FatalOom("gpu3d_hwVp1", HW_MAX_VIEWPORTS * sizeof(HwViewport));
    hwVp2 = (HwViewport *)Noods_MEM2_Alloc(HW_MAX_VIEWPORTS * sizeof(HwViewport));
    if (!hwVp2) Noods_FatalOom("gpu3d_hwVp2", HW_MAX_VIEWPORTS * sizeof(HwViewport));
    hwVertsIn = (verticesIn == vertices1) ? hwVerts1 : hwVerts2;
    hwVertsOut = (verticesOut == vertices1) ? hwVerts1 : hwVerts2;
    hwBatchesIn = reinterpret_cast<HwBatch *>(polygonsIn);
    hwBatchesOut = reinterpret_cast<HwBatch *>(polygonsOut);
    hwPosMtxIn = hwPosMtx1;
    hwPosMtxOut = hwPosMtx2;
    hwProjMtxIn = hwProjMtx1;
    hwProjMtxOut = hwProjMtx2;
    hwVpIn = hwVp1;
    hwVpOut = hwVp2;
}

void Gpu3D::resetHwTnlFrame()
{
    hwVertCountIn = 0;
    hwBatchCountIn = 0;
    hwPosCountIn = 0;
    hwProjCountIn = 0;
    hwVpCountIn = 0;
    hwPosCur = 0;
    hwProjCur = 0;
    hwVpCur = 0;
    hwCurRgb8 = rgb6ToRgb8Fast(savedVertex.color);
    hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
    hwCurST = ((uint32_t)(uint16_t)savedVertex.s << 16) | (uint16_t)savedVertex.t;
    hwCurBatch = nullptr;
    hwFastVtx = 0;
    hwBatchOpen = false;
    hwTnlFailed = false;
    hwPosDirty = true;
    hwFastVtx = 0;
    hwProjDirty = true;
    hwFastVtx = 0;
    hwVpDirty = true;
    hwFastVtx = 0;
    hwWBufferIn = savedPolygon.wBuffer;
#if NOODS_HW3D && !NOODS_GX_ACCURACY_FALLBACK
    if (hwFallbackNextFrames > 0) {
        hwFallbackNextFrames--;
        hwTnlActive = false;
    } else if (Settings::gx3D && !Settings::highRes3D && !Settings::threaded3D) {
        if (!hwVerts1) initHwTnlBuffers();
        hwTnlActive = (hwVerts1 && hwVerts2 && hwBatches1 && hwBatches2 && hwPosMtx1 && hwPosMtx2 && hwProjMtx1 &&
                       hwProjMtx2 && hwVp1 && hwVp2);
    } else {
        hwTnlActive = false;
    }
#else
    hwTnlActive = false;
#endif
}

bool Gpu3D::snapshotHwPos()
{
    if (hwPosCountIn >= HW_MAX_POS_MTX) {
        hwTnlFailed = true;
        hwFallbackNextFrames = 4;
        g_gxHwTnlStats[5] |= (1u << 3);
        return false;
    }
    const int32_t *c = coordinate.data;
    if (__builtin_expect((c[3] | c[7] | c[11]) != 0 || c[15] != 4096, 0)) {
        hwTnlFailed = true;
        hwFallbackNextFrames = 4;
        g_gxHwTnlStats[5] |= (1u << 0);
        return false;
    }
    constexpr float kInv4096 = 1.0f / 4096.0f;
    HwPosMtx &dst = hwPosMtxIn[hwPosCountIn];
    claimAppended(&dst, sizeof(dst), hwPosMtxIn + HW_MAX_POS_MTX);
    dst.m[0][0] = (float)c[0] * kInv4096;
    dst.m[0][1] = (float)c[4] * kInv4096;
    dst.m[0][2] = (float)c[8] * kInv4096;
    dst.m[0][3] = (float)c[12] * kInv4096;
    dst.m[1][0] = (float)c[1] * kInv4096;
    dst.m[1][1] = (float)c[5] * kInv4096;
    dst.m[1][2] = (float)c[9] * kInv4096;
    dst.m[1][3] = (float)c[13] * kInv4096;
    dst.m[2][0] = (float)c[2] * kInv4096;
    dst.m[2][1] = (float)c[6] * kInv4096;
    dst.m[2][2] = (float)c[10] * kInv4096;
    dst.m[2][3] = (float)c[14] * kInv4096;
    hwPosCur = hwPosCountIn++;
    hwPosDirty = false;
    return true;
}

#ifndef NOODS_GX_HWTNL_GENERAL_PROJ
#define NOODS_GX_HWTNL_GENERAL_PROJ 1
#endif
bool Gpu3D::snapshotHwProj()
{
    if (hwProjCountIn >= HW_MAX_PROJ_MTX) {
        hwTnlFailed = true;
        hwFallbackNextFrames = 4;
        g_gxHwTnlStats[5] |= (1u << 4);
        return false;
    }
    const int32_t *p = projection.data;
    HwProjMtx &dst = hwProjMtxIn[hwProjCountIn];
    memset(dst.m, 0, sizeof(dst.m));
    dst.flipZ = 0;
    dst.foldIntoPos = 0;
    dst.pad = 0;
    if (p[11] != 0 && p[15] == 0 && (p[1] | p[2] | p[3] | p[4] | p[6] | p[7] | p[12] | p[13]) == 0) {
        dst.type = 0; // GX_PERSPECTIVE
        if (p[11] < 0) {
            const float s = 1.0f / -(float)p[11];
            dst.m[0][0] = (float)p[0] * s;
            dst.m[0][2] = (float)p[8] * s;
            dst.m[1][1] = (float)p[5] * s;
            dst.m[1][2] = (float)p[9] * s;
            dst.m[2][2] = 0.5f * ((float)p[10] * s + 1.0f);
            dst.m[2][3] = 0.5f * ((float)p[14] * s);
            dst.m[3][2] = -1.0f;
        } else {
            const float s = 1.0f / (float)p[11];
            dst.flipZ = 1;
            dst.m[0][0] = (float)p[0] * s;
            dst.m[0][2] = -(float)p[8] * s;
            dst.m[1][1] = (float)p[5] * s;
            dst.m[1][2] = -(float)p[9] * s;
            dst.m[2][2] = 0.5f * (-(float)p[10] * s + 1.0f);
            dst.m[2][3] = 0.5f * ((float)p[14] * s);
            dst.m[3][2] = -1.0f;
        }
    } else if (p[11] == 0 && p[15] != 0 && (p[1] | p[2] | p[3] | p[4] | p[6] | p[7] | p[8] | p[9]) == 0) {
        const float s = 1.0f / (float)p[15];
        dst.type = 1; // GX_ORTHOGRAPHIC
        dst.m[0][0] = (float)p[0] * s;
        dst.m[0][3] = (float)p[12] * s;
        dst.m[1][1] = (float)p[5] * s;
        dst.m[1][3] = (float)p[13] * s;
        dst.m[2][2] = 0.5f * ((float)p[10] * s);
        dst.m[2][3] = 0.5f * ((float)p[14] * s - 1.0f);
        dst.m[3][3] = 1.0f;
    } else if ((p[3] | p[7] | p[11]) == 0 && p[15] != 0) {
        const float s = 1.0f / (float)p[15];
        dst.type = 1; // GX_ORTHOGRAPHIC (general affine folded into posMtx)
        dst.foldIntoPos = 1;
        dst.m[0][0] = (float)p[0] * s;
        dst.m[0][1] = (float)p[4] * s;
        dst.m[0][2] = (float)p[8] * s;
        dst.m[0][3] = (float)p[12] * s;
        dst.m[1][0] = (float)p[1] * s;
        dst.m[1][1] = (float)p[5] * s;
        dst.m[1][2] = (float)p[9] * s;
        dst.m[1][3] = (float)p[13] * s;
        dst.m[2][0] = 0.5f * (float)p[2] * s;
        dst.m[2][1] = 0.5f * (float)p[6] * s;
        dst.m[2][2] = 0.5f * (float)p[10] * s;
        dst.m[2][3] = 0.5f * ((float)p[14] * s - 1.0f);
        dst.m[3][3] = 1.0f;
    } else if (NOODS_GX_HWTNL_GENERAL_PROJ && p[15] != 0 && (p[3] | p[7] | p[11]) != 0) {
        // A game that loads a combined view-projection matrix: clip = M * (x,y,z,1) with a general W row.
        // GX can express this when the Z row is a W row multiple plus a constant (a perspective projection times an
        // affine view): Z = a*W + b. Fold M into the position matrix as eye = (X, Y, -W) and load a plain GX
        // perspective projection (m00 = m11 = 1) whose m22/m23 reproduce Z (GX z runs 0.5*(Z - W) over [-1, 0]).
        const double w0 = p[3], w1 = p[7], w2 = p[11];
        const double den = w0 * w0 + w1 * w1 + w2 * w2;
        const double a = ((double)p[2] * w0 + (double)p[6] * w1 + (double)p[10] * w2) / den;
        const double tol = 3.0; // fixed-point rounding of a product of two 12-bit matrices
        const bool zOk = std::fabs((double)p[2] - a * w0) <= tol && std::fabs((double)p[6] - a * w1) <= tol &&
                         std::fabs((double)p[10] - a * w2) <= tol;
        if (!zOk) {
            hwTnlFailed = true;
            hwFallbackNextFrames = 4;
            g_gxHwTnlStats[5] |= (1u << 1);
            return false;
        }
        const double b = ((double)p[14] - a * (double)p[15]) * (1.0 / 4096.0);
        dst.type = 0;
        dst.foldIntoPos = 2; // general: m[0..2] = X, Y, -W rows; m[3][0..1] = GX m22, m23
        const float k = 1.0f / 4096.0f;
        dst.m[0][0] = (float)p[0] * k;
        dst.m[0][1] = (float)p[4] * k;
        dst.m[0][2] = (float)p[8] * k;
        dst.m[0][3] = (float)p[12] * k;
        dst.m[1][0] = (float)p[1] * k;
        dst.m[1][1] = (float)p[5] * k;
        dst.m[1][2] = (float)p[9] * k;
        dst.m[1][3] = (float)p[13] * k;
        dst.m[2][0] = -(float)p[3] * k;
        dst.m[2][1] = -(float)p[7] * k;
        dst.m[2][2] = -(float)p[11] * k;
        dst.m[2][3] = -(float)p[15] * k;
        dst.m[3][0] = (float)(0.5 * (1.0 - a));
        dst.m[3][1] = (float)(0.5 * b);
    } else {
        hwTnlFailed = true;
        hwFallbackNextFrames = 4;
        g_gxHwTnlStats[5] |= (1u << 1);
        return false;
    }
    hwProjCur = (uint8_t)(hwProjCountIn++);
    hwProjDirty = false;
    return true;
}

bool Gpu3D::snapshotHwVp()
{
    if (hwVpCountIn >= HW_MAX_VIEWPORTS) {
        hwTnlFailed = true;
        hwFallbackNextFrames = 4;
        g_gxHwTnlStats[5] |= (1u << 5);
        return false;
    }
    HwViewport &vp = hwVpIn[hwVpCountIn];
    vp.x = viewport[0];
    vp.y = viewport[1];
    vp.w = viewport[2];
    vp.h = viewport[3];
    hwVpCur = (uint8_t)(hwVpCountIn++);
    hwVpDirty = false;
    return true;
}

void Gpu3D::startHwBatch()
{
    if (hwTnlFailed) return;
    // Reuse previous empty batch if it recorded 0 vertices
    if (hwBatchOpen && hwBatchCountIn > 0 && hwBatchesIn[hwBatchCountIn - 1].vertCount == 0) {
        hwBatchCountIn--;
    }
    if (hwBatchCountIn >= HW_MAX_BATCHES) {
        hwTnlFailed = true;
        hwFallbackNextFrames = 4;
        g_gxHwTnlStats[5] |= (1u << 6);
        return;
    }
    HwBatch &b = hwBatchesIn[hwBatchCountIn++];
    claimAppended(&b, sizeof(b), hwBatchesIn + HW_MAX_BATCHES);
    b.textureAddr = savedPolygon.textureAddr;
    b.paletteAddr = savedPolygon.paletteAddr << (4 - (savedPolygon.textureFmt == 2));
    b.sizeS = savedPolygon.sizeS;
    b.sizeT = savedPolygon.sizeT;
    b.firstVert = hwVertCountIn;
    b.vertCount = 0;
    b.posMtxIdx = hwPosCur;
    b.projMtxIdx = hwProjCur;
    b.vpIdx = hwVpCur;
    b.primType = (uint8_t)polygonType;
    b.cullMode = (renderFront && renderBack) ? 0 : (renderFront ? 1 : (renderBack ? 2 : 3));
    b.textureFmt = savedPolygon.textureFmt;
    b.mode = savedPolygon.mode;
    b.alpha = savedPolygon.alpha;
    b.id = savedPolygon.id;
    b.flags = 0;
    b.bits = (savedPolygon.repeatS ? 1u : 0u) | (savedPolygon.repeatT ? 2u : 0u) | (savedPolygon.flipS ? 4u : 0u) |
             (savedPolygon.flipT ? 8u : 0u) | (savedPolygon.transparent0 ? 16u : 0u) |
             (savedPolygon.transNewDepth ? 32u : 0u) | (savedPolygon.depthTestEqual ? 64u : 0u) |
             (savedPolygon.fog ? 128u : 0u);
    hwCurBatch = &b;
    hwFastVtx = 0;
    hwBatchOpen = true;
}

void Gpu3D::splitHwBatchIfActive()
{
    if (!hwBatchOpen || hwTnlFailed || hwBatchCountIn == 0) return;
    HwBatch &prev = hwBatchesIn[hwBatchCountIn - 1];
    if (prev.vertCount == 0) {
        prev.textureAddr = savedPolygon.textureAddr;
        prev.paletteAddr = savedPolygon.paletteAddr << (4 - (savedPolygon.textureFmt == 2));
        prev.sizeS = savedPolygon.sizeS;
        prev.sizeT = savedPolygon.sizeT;
        prev.textureFmt = savedPolygon.textureFmt;
        prev.bits = (prev.bits & 0xE0u) | (savedPolygon.repeatS ? 1u : 0u) | (savedPolygon.repeatT ? 2u : 0u) |
                    (savedPolygon.flipS ? 4u : 0u) | (savedPolygon.flipT ? 8u : 0u) |
                    (savedPolygon.transparent0 ? 16u : 0u);
        return;
    }
    const uint16_t prevFirst = prev.firstVert;
    const uint16_t prevCount = prev.vertCount;
    const uint8_t ptype = prev.primType;
    const uint16_t prevPos = prev.posMtxIdx;
    const uint8_t prevProj = prev.projMtxIdx;
    const uint8_t prevVp = prev.vpIdx;
    startHwBatch();
    if (hwTnlFailed) return;
    const bool oddTriRestart = (ptype == 2 && (prevCount & 1u) != 0);
    const uint32_t needVerts = oddTriRestart ? 3u : 2u;
    if ((ptype == 2 || ptype == 3) && prevCount >= 2 && hwVertCountIn + needVerts <= HW_MAX_VERTS) {
        HwBatch &nb = hwBatchesIn[hwBatchCountIn - 1];
        nb.posMtxIdx = prevPos;
        nb.projMtxIdx = prevProj;
        nb.vpIdx = prevVp;
        if (oddTriRestart) {
            // Insert one degenerate vertex so triangle winding stays identical across the strip split.
            *appendHwVert() = hwVertsIn[prevFirst + prevCount - 2];
            *appendHwVert() = hwVertsIn[prevFirst + prevCount - 2];
            *appendHwVert() = hwVertsIn[prevFirst + prevCount - 1];
            nb.vertCount = 3;
            if (hwVertsIn[nb.firstVert].mtxIdx != nb.posMtxIdx || hwVertsIn[nb.firstVert + 2].mtxIdx != nb.posMtxIdx)
                nb.flags |= HW_FLAG_SKINNED;
        } else {
            *appendHwVert() = hwVertsIn[prevFirst + prevCount - 2];
            *appendHwVert() = hwVertsIn[prevFirst + prevCount - 1];
            nb.vertCount = 2;
            if (hwVertsIn[nb.firstVert].mtxIdx != nb.posMtxIdx || hwVertsIn[nb.firstVert + 1].mtxIdx != nb.posMtxIdx)
                nb.flags |= HW_FLAG_SKINNED;
        }
    }
}

void Gpu3D::addVertexHw()
{
    if (__builtin_expect(!hwBatchOpen | hwTnlFailed, 0)) return;
    if (__builtin_expect(hwVertCountIn >= HW_MAX_VERTS, 0)) {
        hwTnlFailed = true;
        hwFastVtx = 0;
        hwFallbackNextFrames = 4;
        g_gxHwTnlStats[5] |= (1u << 7);
        return;
    }
    if (__builtin_expect((uint8_t)hwPosDirty | (uint8_t)hwProjDirty | (uint8_t)hwVpDirty, 0)) {
        if (hwPosDirty && !snapshotHwPos()) {
            hwFastVtx = 0;
            return;
        }
        if (hwProjDirty && !snapshotHwProj()) {
            hwFastVtx = 0;
            return;
        }
        if (hwVpDirty && !snapshotHwVp()) {
            hwFastVtx = 0;
            return;
        }
    }

    HwBatch &b = hwBatchesIn[hwBatchCountIn - 1];
    hwCurBatch = &b;
    if (__builtin_expect(b.vertCount == 0, 0)) {
        b.posMtxIdx = hwPosCur;
        b.projMtxIdx = hwProjCur;
        b.vpIdx = hwVpCur;
    } else if (__builtin_expect((hwPosCur != b.posMtxIdx) | (hwProjCur != b.projMtxIdx), 0)) {
        if (hwPosCur != b.posMtxIdx) b.flags |= HW_FLAG_SKINNED;
        if (hwProjCur != b.projMtxIdx) {
            hwTnlFailed = true;
            hwFastVtx = 0;
            hwFallbackNextFrames = 4;
            g_gxHwTnlStats[5] |= (1u << 2);
            return;
        }
    }

    HwVertex &v = *appendHwVert();
    const int32_t x = savedVertex.x, y = savedVertex.y, z = savedVertex.z;
    v.x = (int16_t)x;
    v.y = (int16_t)y;
    v.z = (int16_t)z;
    v.mtxIdx = hwPosCur;

    if (__builtin_expect(textureCoordMode == 3, 0)) {
        const int32_t *tm = texture.data;
        const int32_t rx =
            (int32_t)((((int64_t)x * tm[0] + (int64_t)y * tm[4] + (int64_t)z * tm[8]) >> 12) + ((int32_t)s << 12));
        const int32_t ry =
            (int32_t)((((int64_t)x * tm[1] + (int64_t)y * tm[5] + (int64_t)z * tm[9]) >> 12) + ((int32_t)t << 12));
        v.s = (int16_t)(rx >> 12);
        v.t = (int16_t)(ry >> 12);
        hwFastVtx = 0;
    } else {
        uint32_t *w = reinterpret_cast<uint32_t *>(&v);
        w[2] = hwCurST;
        hwFastVtx = 1;
    }

    v.rgba = hwCurRgba;
    b.vertCount++;
}
#endif

void Gpu3D::swapBuffers()
{
#if NOODS_GX_HW_TNL
    if (hwTnlActive) {
        if (hwBatchOpen && hwBatchCountIn > 0 && hwBatchesIn[hwBatchCountIn - 1].vertCount == 0) hwBatchCountIn--;
        if (!hwTnlFailed) {
            SWAP(verticesOut, verticesIn);
            SWAP(polygonsOut, polygonsIn);
            hwVertsIn = (verticesIn == vertices1) ? hwVerts1 : hwVerts2;
            hwVertsOut = (verticesOut == vertices1) ? hwVerts1 : hwVerts2;
            hwBatchesIn = reinterpret_cast<HwBatch *>(polygonsIn);
            hwBatchesOut = reinterpret_cast<HwBatch *>(polygonsOut);
            SWAP(hwPosMtxOut, hwPosMtxIn);
            SWAP(hwProjMtxOut, hwProjMtxIn);
            SWAP(hwVpOut, hwVpIn);
            hwVertCountOut = hwVertCountIn;
            hwBatchCountOut = hwBatchCountIn;
            hwPosCountOut = hwPosCountIn;
            hwProjCountOut = hwProjCountIn;
            hwVpCountOut = hwVpCountIn;
            hwWBufferOut = hwWBufferIn;
            hwTnlOut = true;
            g_gxHwTnlStats[0]++;
            g_gxHwTnlStats[2] += hwBatchCountOut;
            g_gxHwTnlStats[3] += hwVertCountOut;
            g_gxHwTnlStats[6] += hwPosCountOut;
            g_gxHwTnlStats[7] += hwProjCountOut;
#if NOODS_V161_GX_OVERLAY
            // Keep large commercial frames on HW T&L. For small untextured frames
            // (e.g. polygon accuracy suites, wireframe/edge/AA/line tests), route
            // the next few frames through the geometry engine so prepareGxOverlay()
            // and NOODS_GX_SPAN_COVERAGE can execute on GX.
            if (hwBatchCountOut > 0 && hwBatchCountOut <= NOODS_GX_OVERLAY_MAX_POLYS) {
                bool allUntextured = true;
                for (int bi = 0; bi < hwBatchCountOut; ++bi) {
                    if (hwBatchesOut[bi].textureFmt != 0) {
                        allUntextured = false;
                        break;
                    }
                }
                if (allUntextured && hwFallbackNextFrames < 16) hwFallbackNextFrames = 16;
            }
#endif
        } else {
            hwTnlOut = false;
            g_gxHwTnlStats[1]++;
        }
        vertexCountOut = 0;
        polygonCountOut = 0;
        vertexCountIn = 0;
        polygonCountIn = 0;
        vertexCount = 0;
        processCount = 0;
        resetHwTnlFrame();
        core->gpu.invalidate3D();
        if ((!fifo.empty() && fifo.size() >= paramCounts[fifo.front().command]) ||
            (fifo.empty() && hasReadyRawCommand())) {
            core->schedule(GPU3D_COMMANDS, 2);
            state = GX_RUNNING;
        } else {
            state = GX_IDLE;
        }
        return;
    }
    hwTnlOut = false;
#endif
    // On pure-GX commercial frames (above overlay threshold), GX never reads p->wShift,
    // and when W-buffering is active GX never reads v.z either.
#if NOODS_HW3D && !NOODS_GX_ACCURACY_FALLBACK
    const bool pureGx =
        Settings::gx3D && !Settings::highRes3D && !Settings::threaded3D && polygonCountIn > NOODS_GX_OVERLAY_MAX_POLYS;
    const bool skipZ = pureGx && polygonsIn[0].wBuffer;
#else
    const bool pureGx = false;
    const bool skipZ = false;
#endif

    // Process final vertices and reset the count
    processVertices(skipZ);
    processCount = 0;

    // Determine each polygon's W-shift value (only used by the software 3D renderer)
    if (!pureGx) {
        for (int i = 0; i < polygonCountIn; i++) {
            _Polygon *p = &polygonsIn[i];

            // Find the polygon's greatest W value
            uint32_t value = verticesIn[p->vertices].w;
            for (int j = 1; j < p->size; j++)
                if ((uint32_t)verticesIn[p->vertices + j].w > value) value = verticesIn[p->vertices + j].w;

            // Reduce precision in 4-bit increments until the value fits in a 16-bit range
            while ((value >> p->wShift) > 0xFFFF)
                p->wShift += 4;

            // If precision wasn't reduced, increase it until the value doesn't fit in a 16-bit range
            if (p->wShift == 0 && value != 0)
                while ((value << -(p->wShift - 4)) <= 0xFFFF)
                    p->wShift -= 4;
        }
    }

    // Swap the vertex buffers
    SWAP(verticesOut, verticesIn);
    vertexCountOut = vertexCountIn;
    vertexCountIn = 0;
    vertexCount = 0;

    // Swap the polygon buffers
    SWAP(polygonsOut, polygonsIn);
    polygonCountOut = polygonCountIn;
    polygonCountIn = 0;
#if NOODS_GX_HW_TNL && NOODS_V161_GX_OVERLAY
    if (polygonCountOut > 0 && polygonCountOut <= NOODS_GX_OVERLAY_MAX_POLYS) {
        bool allUntextured = true;
        for (int pi = 0; pi < polygonCountOut; ++pi) {
            if (polygonsOut[pi].textureFmt != 0) {
                allUntextured = false;
                break;
            }
        }
        if (allUntextured && hwFallbackNextFrames < 16) hwFallbackNextFrames = 16;
    }
#endif
#if NOODS_GX_HW_TNL
    if (hwVerts1) {
        hwVertsIn = (verticesIn == vertices1) ? hwVerts1 : hwVerts2;
        hwVertsOut = (verticesOut == vertices1) ? hwVerts1 : hwVerts2;
        hwBatchesIn = reinterpret_cast<HwBatch *>(polygonsIn);
        hwBatchesOut = reinterpret_cast<HwBatch *>(polygonsOut);
    }
    resetHwTnlFrame();
#endif

    // Invalidate the 3D so a new frame is drawn
    core->gpu.invalidate3D();

    // Unhalt the GXFIFO, and start executing commands if one is ready
    if ((!fifo.empty() && fifo.size() >= paramCounts[fifo.front().command]) || (fifo.empty() && hasReadyRawCommand())) {
        core->schedule(GPU3D_COMMANDS, 2);
        state = GX_RUNNING;
    } else {
        state = GX_IDLE;
    }
}

void Gpu3D::updateClipMatrix()
{
    if (clipDirty) {
        const int32_t *p = projection.data;
        if (__builtin_expect((p[1] | p[2] | p[3] | p[4] | p[6] | p[7] | p[8] | p[9] | p[12] | p[13]) == 0, 1)) {
            const int32_t *cd = coordinate.data;
            int32_t *out = clip.data;
            const int64_t p0 = p[0], p5 = p[5], p10 = p[10], p11 = p[11], p14 = p[14], p15 = p[15];
            for (int y = 0; y < 4; y++) {
                const int64_t c0 = cd[y * 4 + 0];
                const int64_t c1 = cd[y * 4 + 1];
                const int64_t c2 = cd[y * 4 + 2];
                const int64_t c3 = cd[y * 4 + 3];
                out[y * 4 + 0] = (c0 * p0) >> 12;
                out[y * 4 + 1] = (c1 * p5) >> 12;
                out[y * 4 + 2] = (c2 * p10 + c3 * p14) >> 12;
                out[y * 4 + 3] = (c2 * p11 + c3 * p15) >> 12;
            }
        } else {
            clip = coordinate * projection;
        }
        clipDirty = false;
    }
    const int32_t *m = clip.data;
    uint64_t maxSum = 0;
    for (int c = 0; c < 4; c++) {
        const uint64_t a0 = (uint64_t)(m[c] < 0 ? -(int64_t)m[c] : (int64_t)m[c]);
        const uint64_t a1 = (uint64_t)(m[4 + c] < 0 ? -(int64_t)m[4 + c] : (int64_t)m[4 + c]);
        const uint64_t a2 = (uint64_t)(m[8 + c] < 0 ? -(int64_t)m[8 + c] : (int64_t)m[8 + c]);
        const uint64_t colSum = a0 + a1 + a2;
        clipColMax[c] =
            (colSum == 0ULL) ? 0x7FFFFFFFu : ((colSum >= 0x80000000ULL) ? 0u : (uint32_t)(0x7FFFFFFFULL / colSum));
        if (colSum > maxSum) maxSum = colSum;
    }
    clipMaxCoord =
        (maxSum == 0ULL) ? 0x7FFFFFFFu : ((maxSum >= 0x80000000ULL) ? 0u : (uint32_t)(0x7FFFFFFFULL / maxSum));
    clipSmall = (clipMaxCoord > 0x8000u) ? 1 : (clipMaxCoord ? 3 : 0);
}

void Gpu3D::addVertexSlow(Vertex &v, int32_t x, int32_t y, int32_t z)
{
    const int32_t *m = clip.data;
    const uint32_t ax = (uint32_t)(x < 0 ? -x : x);
    const uint32_t ay = (uint32_t)(y < 0 ? -y : y);
    const uint32_t az = (uint32_t)(z < 0 ? -z : z);
    uint32_t am = (ax > ay) ? ax : ay;
    if (az > am) am = az;
    if (am < clipMaxCoord) {
        v.x = (int32_t)((uint32_t)m[12] + (uint32_t)((x * m[0] + y * m[4] + z * m[8]) >> 12));
        v.y = (int32_t)((uint32_t)m[13] + (uint32_t)((x * m[1] + y * m[5] + z * m[9]) >> 12));
        v.z = (int32_t)((uint32_t)m[14] + (uint32_t)((x * m[2] + y * m[6] + z * m[10]) >> 12));
        v.w = (int32_t)((uint32_t)m[15] + (uint32_t)((x * m[3] + y * m[7] + z * m[11]) >> 12));
        return;
    }
    const int64_t lx = x, ly = y, lz = z;
    v.x = (am < clipColMax[0]) ? (int32_t)((uint32_t)m[12] + (uint32_t)((x * m[0] + y * m[4] + z * m[8]) >> 12))
                               : (int32_t)((uint32_t)m[12] + (uint32_t)((lx * m[0] + ly * m[4] + lz * m[8]) >> 12));
    v.y = (am < clipColMax[1]) ? (int32_t)((uint32_t)m[13] + (uint32_t)((x * m[1] + y * m[5] + z * m[9]) >> 12))
                               : (int32_t)((uint32_t)m[13] + (uint32_t)((lx * m[1] + ly * m[5] + lz * m[9]) >> 12));
    v.z = (am < clipColMax[2]) ? (int32_t)((uint32_t)m[14] + (uint32_t)((x * m[2] + y * m[6] + z * m[10]) >> 12))
                               : (int32_t)((uint32_t)m[14] + (uint32_t)((lx * m[2] + ly * m[6] + lz * m[10]) >> 12));
    v.w = (am < clipColMax[3]) ? (int32_t)((uint32_t)m[15] + (uint32_t)((x * m[3] + y * m[7] + z * m[11]) >> 12))
                               : (int32_t)((uint32_t)m[15] + (uint32_t)((lx * m[3] + ly * m[7] + lz * m[11]) >> 12));
}

void Gpu3D::texCoordMode3(Vertex &v, int32_t x, int32_t y, int32_t z)
{
    const int32_t *tm = texture.data;
    const int32_t rx =
        (int32_t)((((int64_t)x * tm[0] + (int64_t)y * tm[4] + (int64_t)z * tm[8]) >> 12) + ((int32_t)s << 12));
    const int32_t ry =
        (int32_t)((((int64_t)x * tm[1] + (int64_t)y * tm[5] + (int64_t)z * tm[9]) >> 12) + ((int32_t)t << 12));
    v.s = rx >> 12;
    v.t = ry >> 12;
}

void Gpu3D::addVertex()
{
    if (__builtin_expect(skipGeometry, 0)) return;
#if NOODS_GX_HW_TNL
    if (__builtin_expect(hwTnlActive, 1)) {
        addVertexHw();
        return;
    }
#endif
    // Set the new vertex
    if (vertexCountIn >= 6144) return;
    Vertex &v = verticesIn[vertexCountIn];
    const int32_t x = savedVertex.x, y = savedVertex.y, z = savedVertex.z;
    v.color = savedVertex.color;

    // Transform the texture coordinates
    if (__builtin_expect(textureCoordMode == 3, 0)) {
        texCoordMode3(v, x, y, z);
    } else {
        v.s = savedVertex.s;
        v.t = savedVertex.t;
    }

    // Update the clip matrix & column bound lazily via cold out-of-line helper
    if (__builtin_expect(clipDirty || clipSmall == 2, 0)) updateClipMatrix();

    // Transform the vertex: w is always 1<<12.
    if (__builtin_expect(clipSmall == 1 &&
                             (((uint32_t)(x + 0x8000) | (uint32_t)(y + 0x8000) | (uint32_t)(z + 0x8000)) < 0x10000u),
                         1)) {
        const int32_t *m = clip.data;
        v.x = (int32_t)((uint32_t)m[12] + (uint32_t)((x * m[0] + y * m[4] + z * m[8]) >> 12));
        v.y = (int32_t)((uint32_t)m[13] + (uint32_t)((x * m[1] + y * m[5] + z * m[9]) >> 12));
        v.z = (int32_t)((uint32_t)m[14] + (uint32_t)((x * m[2] + y * m[6] + z * m[10]) >> 12));
        v.w = (int32_t)((uint32_t)m[15] + (uint32_t)((x * m[3] + y * m[7] + z * m[11]) >> 12));
    } else {
        addVertexSlow(v, x, y, z);
    }

    // Move to the next vertex
    vertexCountIn++;
    vertexCount++;

    // Move to the next polygon if one has been completed
    switch (polygonType) {
    case 0:
        if (vertexCount == 3) {
            addPolygon();
            vertexCount = 0;
        }
        break; // Separate triangles
    case 1:
        if (vertexCount == 4) {
            addPolygon();
            vertexCount = 0;
        }
        break; // Separate quads
    case 2:
        if (vertexCount >= 3) addPolygon();
        break; // Triangle strips
    case 3:
        if (vertexCount >= 4 && (vertexCount & 1) == 0) addPolygon();
        break; // Quad strips
    }
}

void Gpu3D::addPolygon()
{
    // Set the polygon vertex information
    if (polygonCountIn >= 2048) return;
    int size = 3 + (polygonType & 1);
    savedPolygon.size = size;
    savedPolygon.vertices = vertexCountIn - size;

    Vertex *const unclipped = &verticesIn[savedPolygon.vertices];

    // Branchless single-pass 6-plane frustum outcode check BEFORE 64-bit cross/dot product.
    // Frustum outcode is vertex-order independent, so quad strips need no pre-cull reorder copy.
    uint32_t anyOut = 0, allOut = 0x3Fu;
    for (int j = 0; j < size; j++) {
        const Vertex &v = unclipped[j];
        const int32_t vx = v.x, vy = v.y, vz = v.z, vw = v.w;
        uint32_t out;
        if (__builtin_expect((((uint32_t)(vx + 0x40000000) | (uint32_t)(vy + 0x40000000) | (uint32_t)(vz + 0x40000000) |
                               (uint32_t)(vw + 0x40000000)) < 0x80000000u),
                             1)) {
            out = (((uint32_t)(vx + vw) >> 31)) | (((uint32_t)(vw - vx) >> 31) << 1) |
                  (((uint32_t)(vy + vw) >> 31) << 2) | (((uint32_t)(vw - vy) >> 31) << 3) |
                  (((uint32_t)(vz + vw) >> 31) << 4) | (((uint32_t)(vw - vz) >> 31) << 5);
        } else {
            const int32_t nw = -vw;
            out = (uint32_t)(vx < nw) | ((uint32_t)(-vx < nw) << 1) | ((uint32_t)(vy < nw) << 2) |
                  ((uint32_t)(-vy < nw) << 3) | ((uint32_t)(vz < nw) << 4) | ((uint32_t)(-vz < nw) << 5);
        }
        allOut &= out;
        anyOut |= out;
    }

    bool cull = false;
    if (allOut) {
        if (polygonType == 2) clockwise = !clockwise;
        cull = true;
    }
#if NOODS_HW3D && !NOODS_GX_ACCURACY_FALLBACK
    else if (__builtin_expect(renderFront && renderBack && Settings::gx3D && !Settings::highRes3D &&
                                  !Settings::threaded3D && polygonCountIn > NOODS_GX_OVERLAY_MAX_POLYS,
                              0)) {
        // Pure-GX hardware renderer never reads savedPolygon.clockwise; skip cross+dot on double-sided polygons
        if (polygonType == 2) clockwise = !clockwise;
    }
#endif
    else {
        // Get the components of the second and third vertices, relative to the first
        // For quad strips (polygonType == 3), vertex order is (0, 1, 3, 2)
        const Vertex &v0 = unclipped[0];
        const Vertex &v1 = unclipped[1];
        const Vertex &v2 = unclipped[polygonType == 3 ? 3 : 2];
        const int32_t x1i = v1.x - v0.x;
        const int32_t y1i = v1.y - v0.y;
        const int32_t w1i = v1.w - v0.w;
        const int32_t x2i = v2.x - v0.x;
        const int32_t y2i = v2.y - v0.y;
        const int32_t w2i = v2.w - v0.w;

        int64_t dot;
        if ((((uint32_t)(x1i + 0x7FFF) | (uint32_t)(y1i + 0x7FFF) | (uint32_t)(w1i + 0x7FFF) |
              (uint32_t)(x2i + 0x7FFF) | (uint32_t)(y2i + 0x7FFF) | (uint32_t)(w2i + 0x7FFF)) < 0xFFFFu)) {
            const int32_t xc = y1i * w2i - w1i * y2i;
            const int32_t yc = w1i * x2i - x1i * w2i;
            const int32_t wc = x1i * y2i - y1i * x2i;
            dot = (int64_t)xc * v0.x + (int64_t)yc * v0.y + (int64_t)wc * v0.w;
        } else {
            const int64_t x1 = x1i, y1 = y1i, w1 = w1i;
            const int64_t x2 = x2i, y2 = y2i, w2 = w2i;
            int64_t xc = y1 * w2 - w1 * y2;
            int64_t yc = w1 * x2 - x1 * w2;
            int64_t wc = x1 * y2 - y1 * x2;
            const uint64_t hi = (uint64_t)(xc ^ (xc >> 63)) | (uint64_t)(yc ^ (yc >> 63)) | (uint64_t)(wc ^ (wc >> 63));
            const uint32_t top = (uint32_t)(hi >> 31);
            if (__builtin_expect(top != 0, 0)) {
                const int shift = ((32 - __builtin_clz(top)) + 3) & ~3;
                xc >>= shift;
                yc >>= shift;
                wc >>= shift;
            }
            dot = (int64_t)(int32_t)xc * v0.x + (int64_t)(int32_t)yc * v0.y + (int64_t)(int32_t)wc * v0.w;
        }

        // Separate from vertex store order, the renderer needs to know the raw polygon orientation to calculate edges
        savedPolygon.clockwise = (dot < 0);

        // Every other triangle strip polygon is stored clockwise instead of counter-clockwise
        if (polygonType == 2) {
            if (clockwise) dot = -dot;
            clockwise = !clockwise;
        }

        cull = (!renderFront && dot > 0) || (!renderBack && dot < 0);
    }

    // Discard polygons that should be culled or are outside of the view area
    if (cull) {
        switch (polygonType) {
        case 0:
        case 1:
            vertexCountIn -= size;
            return;
        case 2:
            if (vertexCount == 3) {
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 2] = verticesIn[vertexCountIn - 1];
                vertexCountIn--;
                vertexCount--;
            } else if (vertexCountIn < 6144) {
                verticesIn[vertexCountIn - 0] = verticesIn[vertexCountIn - 1];
                verticesIn[vertexCountIn - 1] = verticesIn[vertexCountIn - 2];
                vertexCountIn++;
                vertexCount = 2;
            }
            return;
        case 3:
            if (vertexCount == 4) {
                verticesIn[vertexCountIn - 4] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 1];
                vertexCountIn -= 2;
                vertexCount -= 2;
            } else {
                vertexCount = 2;
            }
            return;
        }
    }

    if (__builtin_expect(anyOut != 0, 0)) {
        clipAndStorePolygon(unclipped, anyOut, size);
        return;
    }

    // Set the new unclipped polygon
    polygonsIn[polygonCountIn] = savedPolygon;
    polygonsIn[polygonCountIn].crossed = (polygonType == 3);
    polygonsIn[polygonCountIn].paletteAddr <<= 4 - (savedPolygon.textureFmt == 2);
    polygonCountIn++;
}

void Gpu3D::clipAndStorePolygon(Vertex *unclipped, uint32_t anyOut, uint8_t size)
{
    struct VSlot {
        Vertex v;
        VSlot() : v(G3dNoInit{}) {}
    } quadSlots[4], clippedSlots[10];
    if (polygonType == 3) {
        Vertex *const qb = &quadSlots[0].v;
        qb[0] = unclipped[0];
        qb[1] = unclipped[1];
        qb[2] = unclipped[3];
        qb[3] = unclipped[2];
        unclipped = qb;
    }
    Vertex *const clipped = &clippedSlots[0].v;
    const bool clip = clipPolygonWithMask(unclipped, clipped, &savedPolygon.size, anyOut);

    if (savedPolygon.size == 0) {
        switch (polygonType) {
        case 0:
        case 1:
            vertexCountIn -= size;
            return;
        case 2:
            if (vertexCount == 3) {
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 2] = verticesIn[vertexCountIn - 1];
                vertexCountIn--;
                vertexCount--;
            } else if (vertexCountIn < 6144) {
                verticesIn[vertexCountIn - 0] = verticesIn[vertexCountIn - 1];
                verticesIn[vertexCountIn - 1] = verticesIn[vertexCountIn - 2];
                vertexCountIn++;
                vertexCount = 2;
            }
            return;
        case 3:
            if (vertexCount == 4) {
                verticesIn[vertexCountIn - 4] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 1];
                vertexCountIn -= 2;
                vertexCount -= 2;
            } else {
                vertexCount = 2;
            }
            return;
        }
    }

    if (clip) {
        switch (polygonType) {
        case 0:
        case 1:
            vertexCountIn -= size;
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn++] = clipped[i];
            }
            break;
        case 2: {
            const Vertex keep1 = unclipped[1];
            const Vertex keep2 = unclipped[2];
            vertexCountIn -= (vertexCount == 3) ? 3 : 1;
            savedPolygon.vertices = vertexCountIn;
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn++] = clipped[i];
            }
            if (vertexCountIn < 6144) verticesIn[vertexCountIn++] = keep1;
            if (vertexCountIn < 6144) verticesIn[vertexCountIn++] = keep2;
            vertexCount = 2;
            break;
        }
        case 3:
            vertexCountIn -= (vertexCount == 4) ? 4 : 2;
            savedPolygon.vertices = vertexCountIn;
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn++] = clipped[i];
            }
            for (int i = 0; i < 2; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn++] = unclipped[3 - i];
            }
            vertexCount = 2;
            break;
        }
    }

    polygonsIn[polygonCountIn] = savedPolygon;
    polygonsIn[polygonCountIn].crossed = (polygonType == 3 && !clip);
    polygonsIn[polygonCountIn].paletteAddr <<= 4 - (savedPolygon.textureFmt == 2);
    polygonCountIn++;
}

void Gpu3D::mtxModeCmd(uint32_t param)
{
    // Set the matrix mode
    matrixMode = param & 0x00000003;
}

void Gpu3D::mtxPushCmd()
{
    // Push the current matrix onto a stack
    switch (matrixMode) {
    case 0: // Projection stack
        if (!(gxStat & BIT(13))) {
            // Push to the single projection stack slot and increment the pointer
            projectionStack = projection;
            gxStat |= BIT(13);
        } else {
            // Indicate a matrix stack overflow error
            gxStat |= BIT(15);
        }
        break;

    case 1:
    case 2: { // Coordinate and directional stacks
        // Get the stack pointer to push to
        uint8_t pointer = (gxStat >> 8) & 0x1F;

        // Indicate a matrix stack overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (pointer >= 30) gxStat |= BIT(15);

        // Push to the current coordinate and directional stack slots and increment the pointer
        if (pointer < 31) {
            coordinateStack[pointer] = coordinate;
            directionStack[pointer] = direction;
            gxStat += BIT(8);
        }
        break;
    }

    case 3: // Texture stack
        // Push to the single texture stack slot
        textureStack = texture;
        break;
    }

    // Clear the busy bit if no more matrix commands are queued
    if (--matrixQueue == 0) gxStat &= ~BIT(14);
}

void Gpu3D::mtxPopCmd(uint32_t param)
{
    // Pop a matrix from a stack
    switch (matrixMode) {
    case 0: // Projection stack
        if (gxStat & BIT(13)) {
            // Pop from the single projection stack slot and decrement the pointer
            gxStat &= ~BIT(13);
            projection = projectionStack;
            clipDirty = true;
#if NOODS_GX_HW_TNL
            hwProjDirty = true;
            hwFastVtx = 0;
#endif
        } else {
            // Indicate a matrix stack underflow error
            gxStat |= BIT(15);
        }
        break;

    case 1:
    case 2: { // Coordinate and directional stacks
        // Get the stack pointer to pop from
        uint8_t pointer = ((gxStat >> 8) & 0x1F) - ((int8_t)(param << 2) >> 2);

        // Indicate a matrix stack underflow or overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (pointer >= 30) gxStat |= BIT(15);

        // Pop from the current coordinate and directional stack slots and update the pointer
        if (pointer < 31) {
            gxStat = (gxStat & ~0x1F00) | (pointer << 8);
            coordinate = coordinateStack[pointer];
            direction = directionStack[pointer];
#if NOODS_GX_NORMAL_MATH
            directionSmall = 2;
            invalidateNormalCache();
#endif
            clipDirty = true;
#if NOODS_GX_HW_TNL
            hwPosDirty = true;
            hwFastVtx = 0;
#endif
        }
        break;
    }

    case 3: // Texture stack
        // Pop from the single texture stack slot
        texture = textureStack;
        break;
    }

    // Clear the busy bit if no more matrix commands are queued
    if (--matrixQueue == 0) gxStat &= ~BIT(14);
}

void Gpu3D::mtxStoreCmd(uint32_t param)
{
    // Store a matrix to the stack
    switch (matrixMode) {
    case 0: // Projection stack
        // Store to the single projection stack slot
        projectionStack = projection;
        break;

    case 1:
    case 2: { // Coordinate and directional stacks
        // Get the stack address to store to
        int address = param & 0x0000001F;

        // Indicate a matrix stack overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (address == 31) gxStat |= BIT(15);

        // Store to the current coordinate and directional stack slots
        coordinateStack[address] = coordinate;
        directionStack[address] = direction;
        break;
    }

    case 3: // Texture stack
        // Store to the single texture stack slot
        textureStack = texture;
        break;
    }
}

void Gpu3D::mtxRestoreCmd(uint32_t param)
{
    // Restore a matrix from the stack
    switch (matrixMode) {
    case 0: // Projection stack
        // Restore from the single projection stack slot
        projection = projectionStack;
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1:
    case 2: { // Coordinate and directional stacks
        // Get the stack address to store to
        int address = param & 0x0000001F;

        // Indicate a matrix stack overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (address == 31) gxStat |= BIT(15);

        // Restore from the current coordinate and directional stack slots
        coordinate = coordinateStack[address];
        direction = directionStack[address];
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;
    }

    case 3: // Texture stack
        // Restore from the single texture stack slot
        texture = textureStack;
        break;
    }
}

void Gpu3D::mtxIdentityCmd()
{
    // Set a matrix to the identity matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = Matrix();
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1: // Coordinate stack
        coordinate = Matrix();
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 2: // Coordinate and directional stacks
        coordinate = Matrix();
        direction = Matrix();
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = Matrix();
        break;
    }
}

void Gpu3D::mtxLoad44Cmd(const uint32_t *params)
{
    // Convert the parameters to a 4x4 matrix
    Matrix matrix = *(Matrix *)&params[0];

    // Set a matrix to the 4x4 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = matrix;
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1: // Coordinate stack
        coordinate = matrix;
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 2: // Coordinate and directional stacks
        coordinate = matrix;
        direction = matrix;
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = matrix;
        break;
    }
}

void Gpu3D::mtxLoad43Cmd(const uint32_t *params)
{
    // Convert the parameters to a 4x3 matrix
    Matrix matrix;
    for (int i = 0; i < 4; i++)
        memcpy(&matrix.data[i * 4], &params[i * 3], 3 * sizeof(int32_t));

    // Set a matrix to the 4x3 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = matrix;
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1: // Coordinate stack
        coordinate = matrix;
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 2: // Coordinate and directional stacks
        coordinate = matrix;
        direction = matrix;
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = matrix;
        break;
    }
}

void Gpu3D::mtxMult44Cmd(const uint32_t *params)
{
    // Convert the parameters to a 4x4 matrix
    Matrix matrix = *(Matrix *)&params[0];

    // Multiply a matrix by the 4x4 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = matrix * projection;
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1: // Coordinate stack
        coordinate = matrix * coordinate;
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 2: // Coordinate and directional stacks
        coordinate = matrix * coordinate;
        direction = matrix * direction;
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = matrix * texture;
        break;
    }
}

void Gpu3D::mtxMult43Cmd(const uint32_t *params)
{
    // Multiply a matrix by the 4x3 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = mult43(params, projection);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1: // Coordinate stack
        coordinate = mult43(params, coordinate);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 2: // Coordinate and directional stacks
        coordinate = mult43(params, coordinate);
        direction = mult43(params, direction);
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = mult43(params, texture);
        break;
    }
}

void Gpu3D::mtxMult33Cmd(const uint32_t *params)
{
    // Multiply a matrix by the 3x3 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = mult33(params, projection);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1: // Coordinate stack
        coordinate = mult33(params, coordinate);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 2: // Coordinate and directional stacks
        coordinate = mult33(params, coordinate);
        direction = mult33(params, direction);
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = mult33(params, texture);
        break;
    }
}

void Gpu3D::mtxScaleCmd(const uint32_t *params)
{
    // Multiply a matrix by the scale matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = multScale(params, projection);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1:
    case 2: // Coordinate stack
        coordinate = multScale(params, coordinate);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = multScale(params, texture);
        break;
    }
}

void Gpu3D::mtxTransCmd(const uint32_t *params)
{
    // Multiply a matrix by the translation matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = multTrans(params, projection);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwProjDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 1: // Coordinate stack
        coordinate = multTrans(params, coordinate);
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 2: // Coordinate and directional stacks
        coordinate = multTrans(params, coordinate);
        direction = multTrans(params, direction);
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
        invalidateNormalCache();
#endif
        clipDirty = true;
#if NOODS_GX_HW_TNL
        hwPosDirty = true;
        hwFastVtx = 0;
#endif
        break;

    case 3: // Texture stack
        texture = multTrans(params, texture);
        break;
    }
}

void Gpu3D::colorCmd(uint32_t param)
{
    // Set the vertex color
    savedVertex.color = rgb5ToRgb6(param);
#if NOODS_GX_HW_TNL
    hwCurRgb8 = rgb5ToRgb8Fast(param);
    hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
}

void Gpu3D::rebuildLightCache()
{
    emiR = (emissionColor >> 0) & 0x3F;
    emiG = (emissionColor >> 6) & 0x3F;
    emiB = (emissionColor >> 12) & 0x3F;
    const int32_t specR = (specularColor >> 0) & 0x3F, specG = (specularColor >> 6) & 0x3F,
                  specB = (specularColor >> 12) & 0x3F;
    const int32_t diffR = (diffuseColor >> 0) & 0x3F, diffG = (diffuseColor >> 6) & 0x3F,
                  diffB = (diffuseColor >> 12) & 0x3F;
    const int32_t ambR = (ambientColor >> 0) & 0x3F, ambG = (ambientColor >> 6) & 0x3F,
                  ambB = (ambientColor >> 12) & 0x3F;
    for (int i = 0; i < 4; i++) {
        const uint32_t lc = lightColor[i];
        const int32_t lr = (lc >> 0) & 0x3F;
        const int32_t lg = (lc >> 6) & 0x3F;
        const int32_t lb = (lc >> 12) & 0x3F;
        specLR[i] = specR * lr;
        specLG[i] = specG * lg;
        specLB[i] = specB * lb;
        diffLR[i] = diffR * lr;
        diffLG[i] = diffG * lg;
        diffLB[i] = diffB * lb;
        ambLR[i] = (ambR * lr) >> 6;
        ambLG[i] = (ambG * lg) >> 6;
        ambLB[i] = (ambB * lb) >> 6;
        const int32_t br = emiR + ambLR[i];
        const int32_t bg = emiG + ambLG[i];
        const int32_t bb = emiB + ambLB[i];
        lightBaseR[i] = br;
        lightBaseG[i] = bg;
        lightBaseB[i] = bb;
        const int32_t cr = (br > 0x3F) ? 0x3F : br;
        const int32_t cg = (bg > 0x3F) ? 0x3F : bg;
        const int32_t cb = (bb > 0x3F) ? 0x3F : bb;
        lightBaseColor[i] = (cb << 12) | (cg << 6) | cr;
    }
    lightFlags = (specularColor ? 1u : 0u) | (diffuseColor ? 2u : 0u) | (ambientColor ? 4u : 0u);
    lightCacheDirty = false;
}

#ifndef NOODS_NORMAL_HASH_MUL
#define NOODS_NORMAL_HASH_MUL 1
#endif
#ifndef NOODS_NORMAL_HASH
#if NOODS_NORMAL_HASH_MUL
#define NOODS_NORMAL_HASH(k) (((k) * 0x9E3779B1u) >> (32 - NOODS_NORMAL_CACHE_BITS))
#else
#define NOODS_NORMAL_HASH(k) ((((k) ^ ((k) >> 10) ^ ((k) >> 20))) & (kNormalCacheSize - 1u))
#endif
#endif
#if NOODS_CMD_PROFILE
uint32_t g_nrm[16];
#define NRM_CNT(i) (g_nrm[i]++)
#else
#define NRM_CNT(i)                                                                                                     \
    do {                                                                                                               \
    } while (0)
#endif
void Gpu3D::normalCmd(uint32_t param)
{
#if NOODS_GX_NORMAL_MATH
    if (__builtin_expect(textureCoordMode != 2, 1)) {
        const uint32_t key = param & 0x3FFFFFFFu;
        NormalCacheEntry &ce = normalCache[NOODS_NORMAL_HASH(key)];
        if (__builtin_expect(ce.epoch == normalCacheEpoch && ce.key == key, 1)) {
            NRM_CNT(0);
            savedVertex.color = ce.color;
#if NOODS_GX_HW_TNL
            hwCurRgb8 = ce.rgb8;
            hwCurRgba = ce.rgb8 | (uint32_t)hwBatchAlpha8;
#endif
            return;
        }
        if (__builtin_expect((uint32_t)normalFastIdx < 4u && directionSmall == 1, 1)) {
            const int32_t ix = (int32_t)(param << 22) >> 22;
            const int32_t iy = (int32_t)(param << 12) >> 22;
            const int32_t iz = (int32_t)(param << 2) >> 22;
            const int32_t *m = direction.data;
            const int32_t nx = (ix * m[0] + iy * m[4] + iz * m[8]) >> 9;
            const int32_t ny = (ix * m[1] + iy * m[5] + iz * m[9]) >> 9;
            const int32_t nz = (ix * m[2] + iy * m[6] + iz * m[10]) >> 9;
            NRM_CNT(1);
            int32_t dl = -((fastLvX * nx + fastLvY * ny + fastLvZ * nz) >> 12);
            if (dl <= 0) {
                savedVertex.color = fastBaseColor;
#if NOODS_GX_HW_TNL
                hwCurRgb8 = fastBaseRgb8;
                hwCurRgba = fastBaseRgb8 | (uint32_t)hwBatchAlpha8;
#endif
                ce.key = key;
                ce.epoch = normalCacheEpoch;
                ce.color = fastBaseColor;
#if NOODS_GX_HW_TNL
                ce.rgb8 = fastBaseRgb8;
#endif
                return;
            }
            if (dl > (1 << 12)) dl = (1 << 12);
            int32_t r = fastBaseR + ((fastDiffR * dl) >> 18);
            int32_t g = fastBaseG + ((fastDiffG * dl) >> 18);
            int32_t b = fastBaseB + ((fastDiffB * dl) >> 18);
            if (r > 0x3F) r = 0x3F;
            if (g > 0x3F) g = 0x3F;
            if (b > 0x3F) b = 0x3F;
            const uint32_t col = (b << 12) | (g << 6) | r;
            savedVertex.color = col;
#if NOODS_GX_HW_TNL
            const uint32_t rgb8 =
                ((uint32_t)kRgb6To8[r] << 24) | ((uint32_t)kRgb6To8[g] << 16) | ((uint32_t)kRgb6To8[b] << 8);
            hwCurRgb8 = rgb8;
            hwCurRgba = rgb8 | (uint32_t)hwBatchAlpha8;
            ce.rgb8 = rgb8;
#endif
            ce.key = key;
            ce.epoch = normalCacheEpoch;
            ce.color = col;
            return;
        }
        NRM_CNT(2);
        if (normalFastIdx >= 0) NRM_CNT(3);
        if (directionSmall != 1) NRM_CNT(4);
        normalCmdSlow(param);
        ce.key = key;
        ce.epoch = normalCacheEpoch;
        ce.color = savedVertex.color;
#if NOODS_GX_HW_TNL
        ce.rgb8 = hwCurRgb8;
#endif
        return;
    }
#endif
    normalCmdSlow(param);
}

void Gpu3D::normalCmdSlow(uint32_t param)
{
    // Get the normal vector directly into registers
    const int32_t ix = ((int32_t)(param << 22) >> 22) << 3;
    const int32_t iy = ((int32_t)(param << 12) >> 22) << 3;
    const int32_t iz = ((int32_t)(param << 2) >> 22) << 3;

    // Transform the texture coordinates
    if (__builtin_expect(textureCoordMode == 2, 0)) {
        const int32_t *tm = texture.data;
        const int32_t rx =
            (int32_t)((((int64_t)ix * tm[0] + (int64_t)iy * tm[4] + (int64_t)iz * tm[8]) >> 12) + ((int32_t)s << 12));
        const int32_t ry =
            (int32_t)((((int64_t)ix * tm[1] + (int64_t)iy * tm[5] + (int64_t)iz * tm[9]) >> 12) + ((int32_t)t << 12));
        savedVertex.s = rx >> 12;
        savedVertex.t = ry >> 12;
#if NOODS_GX_HW_TNL
        hwCurST = ((uint32_t)(uint16_t)savedVertex.s << 16) | (uint16_t)savedVertex.t;
#endif
    }

    // Set the base vertex color; if no lights are enabled, skip the normal transform and lighting loop
    if (!enabledLights) {
        savedVertex.color = emissionColor;
#if NOODS_GX_HW_TNL
        hwCurRgb8 = rgb6ToRgb8Fast(emissionColor);
        hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
        return;
    }

    // Transform normal by directional matrix (32-bit exact when directionSmall != 0)
    int32_t nx, ny, nz;
    const int32_t *m = direction.data;
#if NOODS_GX_NORMAL_MATH
    if (__builtin_expect(directionSmall == 2, 0)) {
        uint8_t ds = 1; // 1 = |m| < 43690 (guarantees |nx,ny,nz| < 0x20000), 3 = |m| < 131072, 0 = 64-bit
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) {
                const int32_t v = m[row * 4 + col];
                if (v <= -131072 || v >= 131072) {
                    ds = 0;
                    break;
                }
                if (v <= -43690 || v >= 43690) ds = 3;
            }
        directionSmall = ds;
    }
    if (__builtin_expect(directionSmall != 0, 1)) {
        nx = (ix * m[0] + iy * m[4] + iz * m[8]) >> 12;
        ny = (ix * m[1] + iy * m[5] + iz * m[9]) >> 12;
        nz = (ix * m[2] + iy * m[6] + iz * m[10]) >> 12;
    } else
#endif
    {
        nx = (int32_t)(((int64_t)ix * m[0] + (int64_t)iy * m[4] + (int64_t)iz * m[8]) >> 12);
        ny = (int32_t)(((int64_t)ix * m[1] + (int64_t)iy * m[5] + (int64_t)iz * m[9]) >> 12);
        nz = (int32_t)(((int64_t)ix * m[2] + (int64_t)iy * m[6] + (int64_t)iz * m[10]) >> 12);
    }

    if (__builtin_expect(lightCacheDirty, 0)) rebuildLightCache();

    const uint8_t lflags = lightFlags;
#if NOODS_CMD_PROFILE
    NRM_CNT(6 + __builtin_popcount(enabledLights & 15u));
    NRM_CNT(11 + (lflags & 3u));
#endif
#if NOODS_GX_NORMAL_MATH
    // Populate single-light no-specular fast index when preconditions hold
    if (normalFastIdx < 0 && textureCoordMode != 2 && (enabledLights & (enabledLights - 1)) == 0 &&
        (lflags & 3u) == 2u) {
        const int i = __builtin_ctz((unsigned)enabledLights);
        const Vector &lv = lightVector[i];
        if (((uint32_t)(lv.x + 5460) | (uint32_t)(lv.y + 5460) | (uint32_t)(lv.z + 5460)) < 10920u) {
            normalFastIdx = (int8_t)i;
            fastLvX = lv.x;
            fastLvY = lv.y;
            fastLvZ = lv.z;
            fastDiffR = diffLR[i];
            fastDiffG = diffLG[i];
            fastDiffB = diffLB[i];
            fastBaseR = lightBaseR[i];
            fastBaseG = lightBaseG[i];
            fastBaseB = lightBaseB[i];
            fastBaseColor = lightBaseColor[i];
            fastBaseRgb8 = rgb6ToRgb8Fast(fastBaseColor);
        }
    }
#endif

    int32_t r = emiR, g = emiG, b = emiB;
    if (__builtin_expect((((uint32_t)(nx + 0x20000) | (uint32_t)(ny + 0x20000) | (uint32_t)(nz + 0x20000)) < 0x40000u),
                         1)) {
        if (__builtin_expect((lflags & 1u) == 0, 1)) {
            for (uint8_t lmask = enabledLights; lmask; lmask &= (uint8_t)(lmask - 1)) {
                const int i = __builtin_ctz((unsigned)lmask);
                if (lflags & 2u) {
                    const Vector &lv = lightVector[i];
                    int diffuseLevel = -((lv.x * nx + lv.y * ny + lv.z * nz) >> 12);
                    if (diffuseLevel > 0) {
                        if (diffuseLevel > (1 << 12)) diffuseLevel = (1 << 12);
                        r += (diffLR[i] * diffuseLevel) >> 18;
                        g += (diffLG[i] * diffuseLevel) >> 18;
                        b += (diffLB[i] * diffuseLevel) >> 18;
                    }
                }
                if (lflags & 4u) {
                    r += ambLR[i];
                    g += ambLG[i];
                    b += ambLB[i];
                }
                if (r > 0x3F) r = 0x3F;
                if (g > 0x3F) g = 0x3F;
                if (b > 0x3F) b = 0x3F;
            }
            savedVertex.color = (b << 12) | (g << 6) | r;
#if NOODS_GX_HW_TNL
            hwCurRgb8 = ((uint32_t)kRgb6To8[r] << 24) | ((uint32_t)kRgb6To8[g] << 16) | ((uint32_t)kRgb6To8[b] << 8);
            hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
            return;
        }
        for (uint8_t lmask = enabledLights; lmask; lmask &= (uint8_t)(lmask - 1)) {
            const int i = __builtin_ctz((unsigned)lmask);
            if (lflags & 1u) {
                const Vector &hv = halfVector[i];
                int shininessLevel = -((hv.x * nx + hv.y * ny + hv.z * nz) >> 12);
                if (shininessLevel > 0) {
                    if (shininessLevel > (1 << 12)) shininessLevel = (1 << 12);
                    shininessLevel = (shininessLevel * shininessLevel) >> 12;
                    if (shininessEnabled) shininessLevel = shininess[shininessLevel >> 5] << 4;
                    if (shininessLevel) {
                        r += (specLR[i] * shininessLevel) >> 18;
                        g += (specLG[i] * shininessLevel) >> 18;
                        b += (specLB[i] * shininessLevel) >> 18;
                    }
                } else if (shininessEnabled && shininess[0]) {
                    const int s0 = shininess[0] << 4;
                    r += (specLR[i] * s0) >> 18;
                    g += (specLG[i] * s0) >> 18;
                    b += (specLB[i] * s0) >> 18;
                }
            }
            if (lflags & 2u) {
                const Vector &lv = lightVector[i];
                int diffuseLevel = -((lv.x * nx + lv.y * ny + lv.z * nz) >> 12);
                if (diffuseLevel > 0) {
                    if (diffuseLevel > (1 << 12)) diffuseLevel = (1 << 12);
                    r += (diffLR[i] * diffuseLevel) >> 18;
                    g += (diffLG[i] * diffuseLevel) >> 18;
                    b += (diffLB[i] * diffuseLevel) >> 18;
                }
            }
            if (lflags & 4u) {
                r += ambLR[i];
                g += ambLG[i];
                b += ambLB[i];
            }
            if (r > 0x3F) r = 0x3F;
            if (g > 0x3F) g = 0x3F;
            if (b > 0x3F) b = 0x3F;
        }
    } else {
        for (uint8_t lmask = enabledLights; lmask; lmask &= (uint8_t)(lmask - 1)) {
            const int i = __builtin_ctz((unsigned)lmask);
            if (lflags & 1u) {
                const Vector &hv = halfVector[i];
                int shininessLevel = -(int)(((int64_t)hv.x * nx + (int64_t)hv.y * ny + (int64_t)hv.z * nz) >> 12);
                if (shininessLevel > 0) {
                    if (shininessLevel > (1 << 12)) shininessLevel = (1 << 12);
                    shininessLevel = (shininessLevel * shininessLevel) >> 12;
                    if (shininessEnabled) shininessLevel = shininess[shininessLevel >> 5] << 4;
                    if (shininessLevel) {
                        r += (specLR[i] * shininessLevel) >> 18;
                        g += (specLG[i] * shininessLevel) >> 18;
                        b += (specLB[i] * shininessLevel) >> 18;
                    }
                } else if (shininessEnabled && shininess[0]) {
                    const int s0 = shininess[0] << 4;
                    r += (specLR[i] * s0) >> 18;
                    g += (specLG[i] * s0) >> 18;
                    b += (specLB[i] * s0) >> 18;
                }
            }
            if (lflags & 2u) {
                const Vector &lv = lightVector[i];
                int diffuseLevel = -(int)(((int64_t)lv.x * nx + (int64_t)lv.y * ny + (int64_t)lv.z * nz) >> 12);
                if (diffuseLevel > 0) {
                    if (diffuseLevel > (1 << 12)) diffuseLevel = (1 << 12);
                    r += (diffLR[i] * diffuseLevel) >> 18;
                    g += (diffLG[i] * diffuseLevel) >> 18;
                    b += (diffLB[i] * diffuseLevel) >> 18;
                }
            }
            if (lflags & 4u) {
                r += ambLR[i];
                g += ambLG[i];
                b += ambLB[i];
            }
            if (r > 0x3F) r = 0x3F;
            if (g > 0x3F) g = 0x3F;
            if (b > 0x3F) b = 0x3F;
        }
    }

    // Set the new vertex color
    savedVertex.color = (b << 12) | (g << 6) | r;
#if NOODS_GX_HW_TNL
    hwCurRgb8 = ((uint32_t)kRgb6To8[r] << 24) | ((uint32_t)kRgb6To8[g] << 16) | ((uint32_t)kRgb6To8[b] << 8);
    hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
}

void Gpu3D::texCoordCmd(uint32_t param)
{
    // Set the untransformed texture coordinates
    s = (int16_t)(param >> 0);
    t = (int16_t)(param >> 16);

    // Transform the texture coordinates
    if (textureCoordMode == 1) {
        // Multiply the vertex (s, t, 1/16, 1/16) with the texture matrix
        // v1.117: only the two result rows that are used are computed
        const int32_t *m = texture.data;
        const int64_t vx = s << 8, vy = t << 8, vz = 1 << 8, vw = 1 << 8;
        const int32_t rx = (int32_t)((vx * m[0] + vy * m[4] + vz * m[8] + vw * m[12]) >> 12);
        const int32_t ry = (int32_t)((vx * m[1] + vy * m[5] + vz * m[9] + vw * m[13]) >> 12);

        // Save the transformed coordinates
        savedVertex.s = rx >> 8;
        savedVertex.t = ry >> 8;
    } else {
        savedVertex.s = s;
        savedVertex.t = t;
    }
#if NOODS_GX_HW_TNL
    hwCurST = ((uint32_t)(uint16_t)savedVertex.s << 16) | (uint16_t)savedVertex.t;
#endif
}

void Gpu3D::vtx16Cmd(const uint32_t *params)
{
    // Set the X, Y, and Z coordinates
    savedVertex.x = (int16_t)(params[0] >> 0);
    savedVertex.y = (int16_t)(params[0] >> 16);
    savedVertex.z = (int16_t)(params[1]);
    addVertex();
}

void Gpu3D::vtx10Cmd(uint32_t param)
{
    // Set the X, Y, and Z coordinates
    savedVertex.x = (int16_t)((param & 0x000003FF) << 6);
    savedVertex.y = (int16_t)((param & 0x000FFC00) >> 4);
    savedVertex.z = (int16_t)((param & 0x3FF00000) >> 14);
    addVertex();
}

void Gpu3D::vtxXYCmd(uint32_t param)
{
    // Set the X and Y coordinates
    savedVertex.x = (int16_t)(param >> 0);
    savedVertex.y = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxXZCmd(uint32_t param)
{
    // Set the X and Z coordinates
    savedVertex.x = (int16_t)(param >> 0);
    savedVertex.z = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxYZCmd(uint32_t param)
{
    // Set the Y and Z coordinates
    savedVertex.y = (int16_t)(param >> 0);
    savedVertex.z = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxDiffCmd(uint32_t param)
{
    // Add offsets to the X, Y, and Z coordinates
    savedVertex.x += ((int16_t)((param & 0x000003FF) << 6) / 8) >> 3;
    savedVertex.y += ((int16_t)((param & 0x000FFC00) >> 4) / 8) >> 3;
    savedVertex.z += ((int16_t)((param & 0x3FF00000) >> 14) / 8) >> 3;
    addVertex();
}

void Gpu3D::polygonAttrCmd(uint32_t param)
{
    // Set the polygon attributes
    // Values are not actually applied until the next vertex list
    polygonAttr = param;
}

void Gpu3D::texImageParamCmd(uint32_t param)
{
    // Set the texture parameters
    savedPolygon.textureAddr = (param & 0x0000FFFF) << 3;
    savedPolygon.sizeS = 8 << ((param & 0x00700000) >> 20);
    savedPolygon.sizeT = 8 << ((param & 0x03800000) >> 23);
    savedPolygon.repeatS = param & BIT(16);
    savedPolygon.repeatT = param & BIT(17);
    savedPolygon.flipS = param & BIT(18);
    savedPolygon.flipT = param & BIT(19);
    savedPolygon.textureFmt = (param & 0x1C000000) >> 26;
    savedPolygon.transparent0 = param & BIT(29);
    const int newTexMode = (param & 0xC0000000) >> 30;
    if (newTexMode != textureCoordMode) {
        textureCoordMode = newTexMode;
#if NOODS_GX_HW_TNL
        if (newTexMode == 3) hwFastVtx = 0;
#endif
        normalFastIdx = -1;
        invalidateNormalCache();
    }
#if NOODS_GX_HW_TNL
    if (hwTnlActive && hwBatchOpen) splitHwBatchIfActive();
#endif
}

void Gpu3D::plttBaseCmd(uint32_t param)
{
    // Set the palette base address
    savedPolygon.paletteAddr = param & 0x00001FFF;
#if NOODS_GX_HW_TNL
    if (hwTnlActive && hwBatchOpen) splitHwBatchIfActive();
#endif
}

void Gpu3D::difAmbCmd(uint32_t param)
{
    // Set the diffuse and ambient reflection colors
    diffuseColor = rgb5ToRgb6(param >> 0);
    ambientColor = rgb5ToRgb6(param >> 16);
    lightCacheDirty = true;
    normalFastIdx = -1;
    invalidateNormalCache();

    // Directly set the vertex color
    if (param & BIT(15)) savedVertex.color = diffuseColor;
#if NOODS_GX_HW_TNL
    hwCurRgb8 = rgb5ToRgb8Fast(param);
    hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
}

void Gpu3D::speEmiCmd(uint32_t param)
{
    // Set the specular reflection and emission colors
    specularColor = rgb5ToRgb6(param >> 0);
    emissionColor = rgb5ToRgb6(param >> 16);
    lightCacheDirty = true;
    normalFastIdx = -1;
    invalidateNormalCache();

    // Set the shininess table toggle
    shininessEnabled = param & BIT(15);
}

void Gpu3D::lightVectorCmd(uint32_t param)
{
    // Set one of the light vectors
    lightVector[param >> 30].x = ((int16_t)((param & 0x000003FF) << 6)) >> 3;
    lightVector[param >> 30].y = ((int16_t)((param & 0x000FFC00) >> 4)) >> 3;
    lightVector[param >> 30].z = ((int16_t)((param & 0x3FF00000) >> 14)) >> 3;

    // Multiply the light vector by the directional matrix
    lightVector[param >> 30] = lightVector[param >> 30] * direction;

    // Set one of the half vectors
    halfVector[param >> 30].x = (lightVector[param >> 30].x) / 2;
    halfVector[param >> 30].y = (lightVector[param >> 30].y) / 2;
    halfVector[param >> 30].z = (lightVector[param >> 30].z - (1 << 12)) / 2;
    normalFastIdx = -1;
    invalidateNormalCache();
}

void Gpu3D::lightColorCmd(uint32_t param)
{
    // Set one of the light colors
    lightColor[param >> 30] = rgb5ToRgb6(param);
    lightCacheDirty = true;
    normalFastIdx = -1;
    invalidateNormalCache();
}

void Gpu3D::shininessCmd(const uint32_t *params)
{
    // Set the values of the specular reflection shininess table
    for (int i = 0; i < 32; i++) {
        shininess[i * 4 + 0] = params[i] >> 0;
        shininess[i * 4 + 1] = params[i] >> 8;
        shininess[i * 4 + 2] = params[i] >> 16;
        shininess[i * 4 + 3] = params[i] >> 24;
    }
#if NOODS_GX_NORMAL_MATH
    invalidateNormalCache();
#endif
}

void Gpu3D::beginVtxsCmd(uint32_t param)
{
#if NOODS_GX_HW_TNL
    if (__builtin_expect(hwTnlActive, 1)) {
        if (__builtin_expect(memcmp(viewport, viewportNext, sizeof(viewport)) != 0, 0)) {
            memcpy(viewport, viewportNext, sizeof(viewport));
            hwVpDirty = true;
            hwFastVtx = 0;
        }
        polygonType = param & 0x00000003;
        vertexCount = 0;
        clockwise = false;
        const uint8_t newLights = polygonAttr & 0x0000000F;
        if (newLights != enabledLights) {
            enabledLights = newLights;
            normalFastIdx = -1;
            invalidateNormalCache();
        }
        savedPolygon.mode = (polygonAttr & 0x00000030) >> 4;
        renderBack = polygonAttr & BIT(6);
        renderFront = polygonAttr & BIT(7);
        savedPolygon.transNewDepth = polygonAttr & BIT(11);
        savedPolygon.depthTestEqual = polygonAttr & BIT(14);
        savedPolygon.fog = polygonAttr & BIT(15);
        savedPolygon.alpha = ((polygonAttr & 0x001F0000) >> 16) * 2;
        if (savedPolygon.alpha > 0) savedPolygon.alpha++;
        savedPolygon.id = (polygonAttr & 0x3F000000) >> 24;
        hwBatchAlpha8 = (uint8_t)((savedPolygon.alpha << 2) | (savedPolygon.alpha >> 4));
        hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
        if (hwBatchCountIn == 0) hwWBufferIn = savedPolygon.wBuffer;
        startHwBatch();
        return;
    }
#endif
    // Clipping a polygon strip starts a new strip with the last 2 vertices of the old one
    // Discard these vertices if they're unused
    if (vertexCount < 3 + (polygonType & 1)) vertexCountIn -= vertexCount;

    // Only flush pending vertices when the viewport actually changed; swapBuffers() processes the rest in one batch
    if (__builtin_expect(memcmp(viewport, viewportNext, sizeof(viewport)) != 0, 0)) processVertices();
    polygonType = param & 0x00000003;
    vertexCount = 0;
    clockwise = false;

    // Apply the polygon attributes
    const uint8_t newLights = polygonAttr & 0x0000000F;
    if (newLights != enabledLights) {
        enabledLights = newLights;
        normalFastIdx = -1;
        invalidateNormalCache();
    }
    savedPolygon.mode = (polygonAttr & 0x00000030) >> 4;
    renderBack = polygonAttr & BIT(6);
    renderFront = polygonAttr & BIT(7);
    savedPolygon.transNewDepth = polygonAttr & BIT(11);
    savedPolygon.depthTestEqual = polygonAttr & BIT(14);
    savedPolygon.fog = polygonAttr & BIT(15);
    savedPolygon.alpha = ((polygonAttr & 0x001F0000) >> 16) * 2;
    if (savedPolygon.alpha > 0) savedPolygon.alpha++;
    savedPolygon.id = (polygonAttr & 0x3F000000) >> 24;
}

void Gpu3D::swapBuffersCmd(uint32_t param)
{
    // Set the W-buffering toggle
    savedPolygon.wBuffer = param & BIT(1);

    // Halt the geometry engine
    // The buffers will be swapped and the engine unhalted on next V-blank
    state = GX_HALTED;
}

void Gpu3D::viewportCmd(uint32_t param)
{
    // Set the viewport dimensions to apply for the next vertex list
    viewportNext[0] = ((param >> 0) & 0xFF) & 0x1FF;
    viewportNext[1] = (191 - ((param >> 24) & 0xFF)) & 0xFF;
    viewportNext[2] = (((param >> 16) & 0xFF) - viewportNext[0] + 1) & 0x1FF;
    viewportNext[3] = ((191 - ((param >> 8) & 0xFF)) - viewportNext[1] + 1) & 0xFF;
}

void Gpu3D::boxTestCmd(const uint32_t *params)
{
    // Store the parameters (X-pos, Y-pos, Z-pos, width, height, depth)
    int16_t boxTestCoords[6] = {(int16_t)params[0],         (int16_t)(params[0] >> 16), (int16_t)params[1],
                                (int16_t)(params[1] >> 16), (int16_t)params[2],         (int16_t)(params[2] >> 16)};

    // Add positions to the offsets so everything is a 16-bit position
    boxTestCoords[3] += boxTestCoords[0];
    boxTestCoords[4] += boxTestCoords[1];
    boxTestCoords[5] += boxTestCoords[2];

    // Define the coordinate indices that make up the box vertices
    static const uint8_t indices[8 * 3] = {0, 1, 2, 3, 1, 2, 0, 4, 2, 0, 1, 5, 3, 4, 2, 3, 1, 5, 0, 4, 5, 3, 4, 5};

    // Update the clip matrix if necessary
    if (clipDirty) {
        clip = coordinate * projection;
        clipDirty = false;
        clipSmall = 2;
    }

    // Get the transformed vertices of the box
    Vertex vertices[8];
    for (int i = 0; i < 8; i++) {
        vertices[i].x = boxTestCoords[indices[i * 3 + 0]];
        vertices[i].y = boxTestCoords[indices[i * 3 + 1]];
        vertices[i].z = boxTestCoords[indices[i * 3 + 2]];
        vertices[i].w = 1 << 12;
        vertices[i] = vertices[i] * clip;
    }

    // Arrange the vertices to represent the faces of the box
    Vertex faces[6][4] = {
        {vertices[0], vertices[1], vertices[4], vertices[2]}, {vertices[3], vertices[5], vertices[7], vertices[6]},
        {vertices[3], vertices[5], vertices[1], vertices[0]}, {vertices[6], vertices[7], vertices[4], vertices[2]},
        {vertices[0], vertices[3], vertices[6], vertices[2]}, {vertices[1], vertices[5], vertices[7], vertices[4]}};

    // Clear the busy bit if no more test commands are queued
    if ((testQueue -= 3) == 0) gxStat &= ~BIT(0);

    // Clip the faces of the box
    // If any of the faces are in view, set the result bit
    for (int i = 0; i < 6; i++) {
        uint8_t size = 4;
        Vertex clipped[10];
        clipPolygon(faces[i], clipped, &size);

        if (size > 0) {
            gxStat |= BIT(1);
            return;
        }
    }

    // Clear the result bit if none of the faces were in view
    gxStat &= ~BIT(1);
}

void Gpu3D::posTestCmd(const uint32_t *params)
{
    // Set the X, Y, and Z coordinates, overwriting the saved vertex
    savedVertex.x = (int16_t)(params[0] >> 0);
    savedVertex.y = (int16_t)(params[0] >> 16);
    savedVertex.z = (int16_t)(params[1]);
    savedVertex.w = 1 << 12;

    // Update the clip matrix if necessary
    if (clipDirty) {
        clip = coordinate * projection;
        clipDirty = false;
        clipSmall = 2;
    }

    // Multiply the vertex with the clip matrix and set the result
    Vertex vertex = savedVertex * clip;
    posResult[0] = vertex.x;
    posResult[1] = vertex.y;
    posResult[2] = vertex.z;
    posResult[3] = vertex.w;

    // Clear the busy bit if no more test commands are queued
    if ((testQueue -= 2) == 0) gxStat &= ~BIT(0);
}

void Gpu3D::vecTestCmd(uint32_t param)
{
    // Set the vector components
    Vertex vector;
    vector.x = ((int16_t)((param & 0x000003FF) << 6)) >> 3;
    vector.y = ((int16_t)((param & 0x000FFC00) >> 4)) >> 3;
    vector.z = ((int16_t)((param & 0x3FF00000) >> 14)) >> 3;

    // Multiply the vector with the directional matrix and set the result
    // The result has 4-bit signs and 12-bit fractions
    vector = vector * direction;
    vecResult[0] = ((int16_t)(vector.x << 3)) >> 3;
    vecResult[1] = ((int16_t)(vector.y << 3)) >> 3;
    vecResult[2] = ((int16_t)(vector.z << 3)) >> 3;

    // Clear the busy bit if no more test commands are queued
    if (--testQueue == 0) gxStat &= ~BIT(0);
}

void Gpu3D::addEntry(Entry entry)
{
    if (__builtin_expect(rawFifo.wordCount != 0 || rawFifo.decCmds != 0, 0)) flushRawToEntry();
    if (fifo.size() - pipeSize == 0 && pipeSize < 4) {
        // Move data directly into the pipe if the FIFO is empty and the pipe isn't full
        fifo.push_back(entry);
        pipeSize++;

        // Update the FIFO status
        gxStat |= BIT(27); // Commands executing
    } else {
        // If the FIFO is full, halt the CPU until space is free
        if (fifo.size() - pipeSize >= 256) core->interpreter[0].halt(1);

        // Move data into the FIFO
        fifo.push_back(entry);

        // Update the FIFO status
        const uint32_t statEntries = (fifo.size() - pipeSize > 256u) ? 256u : (uint32_t)(fifo.size() - pipeSize);
        gxStat = (gxStat & ~0x01FF0000u) | (statEntries << 16); // FIFO entries
        gxStat &= ~BIT(26);                                     // FIFO not empty

        // If the FIFO is half full or more, disable GXFIFO DMA transfers
        if (fifo.size() - pipeSize >= 128 && (gxStat & BIT(25))) gxStat &= ~BIT(25);
    }

    switch (entry.command) {
    case 0x11:
    case 0x12: // MTX_PUSH, MTX_POP
        // Track queued matrix commands and set the busy bit until they finish
        matrixQueue++;
        gxStat |= BIT(14);
        break;

    case 0x70:
    case 0x71:
    case 0x72: // BOX_TEST, POS_TEST, VEC_TEST
        // Track queued test commands and set the busy bit until they finish
        testQueue++;
        gxStat |= BIT(0);
        break;
    }

    // Start executing commands if one is ready
    if (state == GX_IDLE && fifo.size() >= paramCounts[fifo.front().command]) {
        // v1.113: an idle geometry engine starts GPU3D_IDLE_DELAY cycles after a command
        // arrives instead of 2. A game that writes its commands one by one then gets them run
        // in batches; before, every single command was its own scheduler event, and each
        // event also cut short the CPU block that was running.
        core->schedule(GPU3D_COMMANDS, GPU3D_IDLE_DELAY);
        state = GX_RUNNING;
    }
}

void Gpu3D::writeGxFifo(uint32_t mask, uint32_t value)
{
    if (__builtin_expect(rawFifo.wordCount != 0 || rawFifo.decCmds != 0, 0)) flushRawToEntry();
    if (gxFifo == 0) {
        // Read new packed commands
        gxFifo = value & mask;
    } else {
        // Add a command parameter
        Entry entry(gxFifo, value & mask);
        addEntry(entry);
        gxFifoCount++;

        // Move to the next command once all parameters have been sent
        if (gxFifoCount == paramCounts[gxFifo & 0xFF]) {
            gxFifo >>= 8;
            gxFifoCount = 0;
        }
    }

    // Add entries for commands with no parameters
    while (gxFifo != 0 && paramCounts[gxFifo & 0xFF] == 0) {
        Entry entry(gxFifo, 0);
        addEntry(entry);
        gxFifo >>= 8;
    }
}

void Gpu3D::writeGxFifoBulk(const uint8_t *src, uint32_t wordCount)
{
    if (!wordCount) return;

    const bool aligned = (((uintptr_t)src & 3u) == 0u);
    // The raw FIFO is decoded again from its own words, so it may only take this burst if its
    // reader will see the header of any command the writer is part-way through. That holds at a
    // command boundary (gxFifo == 0), or when the raw FIFO still holds this stream (every entry
    // path flushes it first, so the pending header is in it). A header written by the CPU to
    // GXFIFO with its parameters following by DMA (Super Mario 64 DS) is in neither: those
    // parameters must go to the entry FIFO, or the reader takes them for headers and runs stray
    // MTX_PUSH/POP and BOX_TEST commands that were never queued, leaving GXSTAT busy for good.
    const bool rawInSync = (gxFifo == 0) || rawFifo.wordCount != 0 || rawFifo.decCmds != 0;
    if (__builtin_expect(fifo.empty() && aligned && rawInSync, 1)) {
        rawFifo.ensureExtra(wordCount);
        const uint32_t rCap = rawFifo.cap;
        const uint32_t rMask = rCap - 1u;
        const uint32_t rTail = (rawFifo.head + rawFifo.wordCount) & rMask;
        const uint32_t first = (rTail + wordCount <= rCap) ? wordCount : (rCap - rTail);
        const uint32_t *const src32 = (const uint32_t *)src;

        auto copySwap = [](uint32_t *dst, const uint32_t *s, uint32_t n) __attribute__((always_inline)) {
            uint32_t k = 0;
            for (; k + 4u <= n; k += 4u) {
#ifdef ENDIAN_BIG
                dst[k + 0] = __builtin_bswap32(s[k + 0]);
                dst[k + 1] = __builtin_bswap32(s[k + 1]);
                dst[k + 2] = __builtin_bswap32(s[k + 2]);
                dst[k + 3] = __builtin_bswap32(s[k + 3]);
#else
                dst[k + 0] = s[k + 0];
                dst[k + 1] = s[k + 1];
                dst[k + 2] = s[k + 2];
                dst[k + 3] = s[k + 3];
#endif
            }
            for (; k < n; ++k) {
#ifdef ENDIAN_BIG
                dst[k] = __builtin_bswap32(s[k]);
#else
                dst[k] = s[k];
#endif
            }
        };

        copySwap(rawFifo.buf + rTail, src32, first);
        if (__builtin_expect(first < wordCount, 0)) copySwap(rawFifo.buf, src32 + first, wordCount - first);
        rawFifo.wordCount += wordCount;

        // Valid non-queue commands (excludes 0x00 NOP, 0x11/0x12 mtxQueue, 0x70-0x72 testQueue)
        static const uint8_t kFastOk[256] = {
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x00..0x0F
            1, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, // 0x10..0x1F
            1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, // 0x20..0x2F
            1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x30..0x3F
            1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x40..0x4F
            1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x50..0x5F
            1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x60..0x6F
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x70..0x7F
        };
        static const uint8_t kEntryAdd[256] = {
            0, 1, 1, 1, 1,  1, 1,  1,  1,  1,  1, 1, 1, 1, 1, 1, // 0x00..0x0F
            1, 1, 1, 1, 1,  1, 16, 12, 16, 12, 9, 3, 3, 1, 1, 1, // 0x10..0x1F
            1, 1, 1, 2, 1,  1, 1,  1,  1,  1,  1, 1, 1, 1, 1, 1, // 0x20..0x2F
            1, 1, 1, 1, 32, 1, 1,  1,  1,  1,  1, 1, 1, 1, 1, 1, // 0x30..0x3F
            1, 1, 1, 1, 1,  1, 1,  1,  1,  1,  1, 1, 1, 1, 1, 1, // 0x40..0x4F
            1, 1, 1, 1, 1,  1, 1,  1,  1,  1,  1, 1, 1, 1, 1, 1, // 0x50..0x5F
            1, 1, 1, 1, 1,  1, 1,  1,  1,  1,  1, 1, 1, 1, 1, 1, // 0x60..0x6F
            3, 2, 1, 1, 1,  1, 1,  1,  1,  1,  1, 1, 1, 1, 1, 1, // 0x70..0x7F
        };

        uint32_t gf = gxFifo;
        uint8_t gfCnt = gxFifoCount;
        uint32_t mQueue = matrixQueue;
        uint32_t tQueue = testQueue;
        uint32_t addedEntries = 0;
        uint32_t i = 0;

        auto readHostWord = [&](uint32_t idx) __attribute__((always_inline)) -> uint32_t {
            if (__builtin_expect(first == wordCount, 1)) return rawFifo.buf[rTail + idx];
            return rawFifo.buf[(rTail + idx) & rMask];
        };

        auto drainZeroParams = [&]() __attribute__((always_inline)) {
            while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                const uint8_t zc = (uint8_t)gf;
                addedEntries++;
                if (__builtin_expect((uint32_t)(zc - 0x11u) <= 1u, 0))
                    mQueue++;
                else if (__builtin_expect((uint32_t)(zc - 0x70u) <= 2u, 0))
                    tQueue++;
                gf >>= 8;
            }
        };

        // Finish any command carried over from the previous DMA burst
        while (i < wordCount && gf != 0) {
            const uint8_t cmd = (uint8_t)gf;
            const uint8_t need = paramCounts[cmd];
            const uint32_t rem = (uint32_t)(need - gfCnt);
            const uint32_t avail = wordCount - i;
            const uint32_t take = (avail < rem) ? avail : rem;
            addedEntries += take;
            if (__builtin_expect((uint32_t)(cmd - 0x11u) <= 1u, 0))
                mQueue += take;
            else if (__builtin_expect((uint32_t)(cmd - 0x70u) <= 2u, 0))
                tQueue += take;
            i += take;
            gfCnt += (uint8_t)take;
            if (gfCnt == need) {
                gf >>= 8;
                gfCnt = 0;
                drainZeroParams();
            }
        }

        // O(headers) scan: handles all 4-packed non-queue commands (including VTX_16 & END_VTXS)
        while (i < wordCount) {
            const uint32_t hdr = readHostWord(i++);
            const uint8_t c0 = (uint8_t)hdr;
            const uint8_t c1 = (uint8_t)(hdr >> 8);
            const uint8_t c2 = (uint8_t)(hdr >> 16);
            const uint8_t c3 = (uint8_t)(hdr >> 24);
            if (__builtin_expect((kFastOk[c0] & kFastOk[c1] & kFastOk[c2] & kFastOk[c3]), 1)) {
                const uint32_t pw = (uint32_t)paramCounts[c0] + paramCounts[c1] + paramCounts[c2] + paramCounts[c3];
                if (__builtin_expect(i + pw <= wordCount, 1)) {
                    addedEntries += (uint32_t)kEntryAdd[c0] + kEntryAdd[c1] + kEntryAdd[c2] + kEntryAdd[c3];
                    i += pw;
                    continue;
                }
            }
            gf = hdr;
            drainZeroParams();
            while (i < wordCount && gf != 0) {
                const uint8_t cmd = (uint8_t)gf;
                const uint8_t need = paramCounts[cmd];
                const uint32_t avail = wordCount - i;
                const uint32_t take = (avail < need) ? avail : need;
                addedEntries += take;
                if (__builtin_expect((uint32_t)(cmd - 0x11u) <= 1u, 0))
                    mQueue += take;
                else if (__builtin_expect((uint32_t)(cmd - 0x70u) <= 2u, 0))
                    tQueue += take;
                i += take;
                if (take < need) {
                    gfCnt = (uint8_t)take;
                    break;
                }
                gf >>= 8;
                drainZeroParams();
            }
        }

        gxFifo = gf;
        gxFifoCount = gfCnt;
        if (mQueue != matrixQueue) {
            matrixQueue = mQueue;
            gxStat |= BIT(14);
        }
        if (tQueue != testQueue) {
            testQueue = tQueue;
            gxStat |= BIT(0);
        }

        if (addedEntries > 0) {
            uint32_t pSize = pipeSize;
            const uint32_t fCountBefore = rawFifo.entryCount;
            bool pushedPipe = false;
            bool pushedFifo = false;
            if (fCountBefore == pSize && pSize < 4u) {
                const uint32_t pipeRoom = 4u - pSize;
                const uint32_t toPipe = (addedEntries < pipeRoom) ? addedEntries : pipeRoom;
                pSize += toPipe;
                pushedPipe = (toPipe > 0);
                pushedFifo = (addedEntries > toPipe);
            } else {
                pushedFifo = true;
            }
            const uint32_t fCount = fCountBefore + addedEntries;
            rawFifo.entryCount = fCount;
            pipeSize = pSize;
            if (pushedPipe) gxStat |= BIT(27);
            if (pushedFifo) {
                const uint32_t fifoEntries = fCount - pSize;
                const uint32_t statEntries = (fifoEntries > 256u) ? 256u : fifoEntries;
                gxStat = (gxStat & ~0x01FF0000u) | (statEntries << 16);
                gxStat &= ~BIT(26);
                if (fifoEntries >= 128u) gxStat &= ~BIT(25);
                if (fifoEntries >= 257u) core->interpreter[0].halt(1);
            }
            if (state == GX_IDLE && hasReadyRawCommand()) {
                core->schedule(GPU3D_COMMANDS, GPU3D_IDLE_DELAY);
                state = GX_RUNNING;
            }
        }
        return;
    }

    // Fallback when EntryFifo already has entries or unaligned source
    if (__builtin_expect(rawFifo.wordCount != 0 || rawFifo.decCmds != 0, 0)) flushRawToEntry();

    // Worst case: every 32-bit word is 4 zero-parameter packed commands.
    fifo.ensureExtra(wordCount * 4u);

    uint32_t gf = gxFifo;
    uint8_t gfCnt = gxFifoCount;
    uint32_t pSize = pipeSize;
    uint32_t fCount = fifo.count;
    const uint32_t fHead = fifo.head;
    const uint32_t fMask = fifo.cap - 1u;
    uint32_t fTail = (fHead + fCount) & fMask;
    Entry *const fBuf = fifo.buf;
    uint32_t mQueue = matrixQueue;
    uint32_t tQueue = testQueue;
    bool pushedPipe = false;
    bool pushedFifo = false;

    const uint32_t *const src32 = (const uint32_t *)src;

    auto pushEntry = [&](uint8_t cmd, uint32_t param) __attribute__((always_inline)) {
        if (__builtin_expect(fCount == pSize && pSize < 4u, 0)) {
            pSize++;
            pushedPipe = true;
        } else {
            pushedFifo = true;
        }
        Entry &e = fBuf[fTail];
        e.command = cmd;
        e.param = param;
        fTail = (fTail + 1u) & fMask;
        fCount++;
        if (__builtin_expect((uint32_t)(cmd - 0x11u) <= 1u, 0))
            mQueue++;
        else if (__builtin_expect((uint32_t)(cmd - 0x70u) <= 2u, 0))
            tQueue++;
    };

    auto pushFifoOnly = [&](uint8_t cmd, uint32_t param) __attribute__((always_inline)) {
        Entry &e = fBuf[fTail];
        e.command = cmd;
        e.param = param;
        fTail = (fTail + 1u) & fMask;
        fCount++;
        if (__builtin_expect((uint32_t)(cmd - 0x11u) <= 1u, 0))
            mQueue++;
        else if (__builtin_expect((uint32_t)(cmd - 0x70u) <= 2u, 0))
            tQueue++;
    };

    uint32_t i = 0;
    // Drain pipe prefix if pipe is not yet full (rare during DMA bursts).
    if (__builtin_expect(fCount == pSize && pSize < 4u, 0)) {
        for (; i < wordCount && fCount == pSize && pSize < 4u; ++i) {
            const uint32_t value =
#ifdef ENDIAN_BIG
                __builtin_expect(aligned, 1) ? __builtin_bswap32(src32[i]) :
#endif
                                             U8TO32(src, i * 4u);
            if (gf == 0) {
                gf = value;
                while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                    pushEntry((uint8_t)gf, 0);
                    gf >>= 8;
                }
            } else {
                const uint8_t cmd = (uint8_t)gf;
                pushEntry(cmd, value);
                gfCnt++;
                if (gfCnt == paramCounts[cmd]) {
                    gf >>= 8;
                    gfCnt = 0;
                    while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                        pushEntry((uint8_t)gf, 0);
                        gf >>= 8;
                    }
                }
            }
        }
    }

    // Fast main loop: pipe is full or FIFO already non-empty, so all pushes go to FIFO.
    const uint32_t fCountBeforeMain = fCount;
    const uint32_t fCap = fifo.cap;
    static const uint8_t kFast1[256] = {
        // 1 for non-special 1-param commands (excludes 0x12 MTX_POP and 0x72 VEC_TEST).
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x00..0x0F
        1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x10..0x1F (0x10 MTX_MODE, 0x13 MTX_STORE, 0x14 MTX_RESTORE)
        1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, // 0x20..0x2F (0x20..0x22, 0x24..0x2B; 0x23 VTX_16 is 2-param)
        1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x30..0x3F (0x30..0x33)
        1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x40..0x4F (0x40 BEGIN_VTXS)
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x50..0x5F
        1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x60..0x6F (0x60 VIEWPORT)
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x70..0x7F
    };
#ifdef ENDIAN_BIG
    if (__builtin_expect(aligned, 1)) {
        for (; i < wordCount; ++i) {
            const uint32_t value = __builtin_bswap32(src32[i]);
            if (gf == 0) {
                const uint8_t c0 = (uint8_t)value;
                const uint8_t c1 = (uint8_t)(value >> 8);
                const uint8_t c2 = (uint8_t)(value >> 16);
                const uint8_t c3 = (uint8_t)(value >> 24);
                if (__builtin_expect((kFast1[c0] & kFast1[c1] & kFast1[c2] & kFast1[c3]) && (i + 4u < wordCount) &&
                                         (fTail + 4u <= fCap),
                                     1)) {
                    Entry *dst = fBuf + fTail;
                    dst[0].command = c0;
                    dst[0].param = __builtin_bswap32(src32[i + 1u]);
                    dst[1].command = c1;
                    dst[1].param = __builtin_bswap32(src32[i + 2u]);
                    dst[2].command = c2;
                    dst[2].param = __builtin_bswap32(src32[i + 3u]);
                    dst[3].command = c3;
                    dst[3].param = __builtin_bswap32(src32[i + 4u]);
                    fTail = (fTail + 4u) & fMask;
                    fCount += 4u;
                    i += 4u;
                    continue;
                }
                gf = value;
                while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                    pushFifoOnly((uint8_t)gf, 0);
                    gf >>= 8;
                }
            } else {
                const uint8_t cmd = (uint8_t)gf;
                pushFifoOnly(cmd, value);
                gfCnt++;
                if (gfCnt == paramCounts[cmd]) {
                    gf >>= 8;
                    gfCnt = 0;
                    while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                        pushFifoOnly((uint8_t)gf, 0);
                        gf >>= 8;
                    }
                }
            }
        }
    } else
#endif
    {
        for (; i < wordCount; ++i) {
            const uint32_t value = U8TO32(src, i * 4u);
            if (gf == 0) {
                gf = value;
                while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                    pushFifoOnly((uint8_t)gf, 0);
                    gf >>= 8;
                }
            } else {
                const uint8_t cmd = (uint8_t)gf;
                pushFifoOnly(cmd, value);
                gfCnt++;
                if (gfCnt == paramCounts[cmd]) {
                    gf >>= 8;
                    gfCnt = 0;
                    while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                        pushFifoOnly((uint8_t)gf, 0);
                        gf >>= 8;
                    }
                }
            }
        }
    }
    if (fCount != fCountBeforeMain) pushedFifo = true;

    gxFifo = gf;
    gxFifoCount = gfCnt;
    pipeSize = pSize;
    fifo.count = fCount;

    if (mQueue != matrixQueue) {
        matrixQueue = mQueue;
        gxStat |= BIT(14);
    }
    if (tQueue != testQueue) {
        testQueue = tQueue;
        gxStat |= BIT(0);
    }
    if (pushedPipe) gxStat |= BIT(27);
    if (pushedFifo) {
        const uint32_t fifoEntries = fCount - pSize;
        const uint32_t statEntries = (fifoEntries > 256u) ? 256u : fifoEntries;
        gxStat = (gxStat & ~0x01FF0000u) | (statEntries << 16);
        gxStat &= ~BIT(26);
        if (fifoEntries >= 128u) gxStat &= ~BIT(25);
        if (fifoEntries >= 257u) core->interpreter[0].halt(1);
    }

    if (state == GX_IDLE && fCount > 0 && fCount >= paramCounts[fBuf[fHead].command]) {
        core->schedule(GPU3D_COMMANDS, GPU3D_IDLE_DELAY);
        state = GX_RUNNING;
    }
}

void Gpu3D::writeMtxMode(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x10, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxPush(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x11, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxPop(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x12, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxStore(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x13, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxRestore(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x14, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxIdentity(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x15, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxLoad44(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x16, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxLoad43(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x17, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxMult44(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x18, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxMult43(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x19, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxMult33(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x1A, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxScale(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x1B, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxTrans(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x1C, value & mask);
    addEntry(entry);
}

void Gpu3D::writeColor(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x20, value & mask);
    addEntry(entry);
}

void Gpu3D::writeNormal(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x21, value & mask);
    addEntry(entry);
}

void Gpu3D::writeTexCoord(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x22, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtx16(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x23, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtx10(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x24, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxXY(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x25, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxXZ(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x26, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxYZ(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x27, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxDiff(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x28, value & mask);
    addEntry(entry);
}

void Gpu3D::writePolygonAttr(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x29, value & mask);
    addEntry(entry);
}

void Gpu3D::writeTexImageParam(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x2A, value & mask);
    addEntry(entry);
}

void Gpu3D::writePlttBase(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x2B, value & mask);
    addEntry(entry);
}

void Gpu3D::writeDifAmb(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x30, value & mask);
    addEntry(entry);
}

void Gpu3D::writeSpeEmi(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x31, value & mask);
    addEntry(entry);
}

void Gpu3D::writeLightVector(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x32, value & mask);
    addEntry(entry);
}

void Gpu3D::writeLightColor(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x33, value & mask);
    addEntry(entry);
}

void Gpu3D::writeShininess(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x34, value & mask);
    addEntry(entry);
}

void Gpu3D::writeBeginVtxs(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x40, value & mask);
    addEntry(entry);
}

void Gpu3D::writeEndVtxs(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x41, value & mask);
    addEntry(entry);
}

void Gpu3D::writeSwapBuffers(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x50, value & mask);
    addEntry(entry);
}

void Gpu3D::writeViewport(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x60, value & mask);
    addEntry(entry);
}

void Gpu3D::writeBoxTest(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x70, value & mask);
    addEntry(entry);
}

void Gpu3D::writePosTest(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x71, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVecTest(uint32_t mask, uint32_t value)
{
    // Add an entry to the FIFO
    Entry entry(0x72, value & mask);
    addEntry(entry);
}

void Gpu3D::checkGxFifoIrq()
{
    switch ((gxStat & 0xC0000000) >> 30) {
    case 1:
        if (gxStat & BIT(25)) core->interpreter[0].sendInterrupt(21);
        break;
    case 2:
        if (gxStat & BIT(26)) core->interpreter[0].sendInterrupt(21);
        break;
    }
}

void Gpu3D::writeGxStat(uint32_t mask, uint32_t value)
{
    // Clear the error bit and reset the projection stack pointer
    if (value & BIT(15)) gxStat &= ~0xA000;

    // Write to the GXSTAT register
    mask &= 0xC0000000;
    gxStat = (gxStat & ~mask) | (value & mask);

    // GXFIFO IRQ is level-triggered: fire immediately if the newly selected
    // FIFO threshold condition is already satisfied.
    if (mask) checkGxFifoIrq();
}

uint32_t Gpu3D::readRamCount()
{
    // Read from the RAM_COUNT register
#if NOODS_GX_HW_TNL
    if (hwTnlActive) {
        uint32_t estPolys = 0;
        for (uint16_t i = 0; i < hwBatchCountIn; ++i) {
            const HwBatch &b = hwBatchesIn[i];
            const uint32_t n = b.vertCount;
            switch (b.primType) {
            case 0:
                estPolys += n / 3u;
                break;
            case 1:
                estPolys += n >> 2;
                break;
            case 2:
                if (n >= 3u) estPolys += n - 2u;
                break;
            default:
                if (n >= 4u) estPolys += (n - 2u) >> 1;
                break;
            }
        }
        const uint32_t vc = (hwVertCountIn < 6144u) ? hwVertCountIn : 6144u;
        const uint32_t pc = (estPolys < 2048u) ? estPolys : 2048u;
        return (vc << 16) | pc;
    }
#endif
    return (vertexCountIn << 16) | polygonCountIn;
}

uint32_t Gpu3D::readClipMtxResult(int index)
{
    // Update the clip matrix if necessary
    if (clipDirty) {
        clip = coordinate * projection;
        clipDirty = false;
        clipSmall = 2;
    }

    // Read from one of the CLIPMTX_RESULT registers
    return clip.data[index];
}

uint32_t Gpu3D::readVecMtxResult(int index)
{
    // Read from one of the VECMTX_RESULT registers
    return direction.data[(index / 3) * 4 + index % 3];
}
