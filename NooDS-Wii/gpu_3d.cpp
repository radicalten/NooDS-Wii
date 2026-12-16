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
#include "core.h"
#ifndef NOODS_GX_NORMAL_MATH
#define NOODS_GX_NORMAL_MATH 0
#endif
#ifndef NOODS_GX_NORMAL_VERIFY
#define NOODS_GX_NORMAL_VERIFY 0
#endif
#if NOODS_GX_NORMAL_VERIFY
uint32_t g_gxNormalMathStats[4]; // eligible, fallback, checked, mismatches
#endif

Matrix Matrix::operator*(Matrix &mtx) {
    // Multiply 2 matrices
    Matrix result;
    for (int y = 0; y < 4; y++) {
        const int64_t d0 = data[y * 4 + 0];
        const int64_t d1 = data[y * 4 + 1];
        const int64_t d2 = data[y * 4 + 2];
        const int64_t d3 = data[y * 4 + 3];
        for (int x = 0; x < 4; x++) {
            result.data[y * 4 + x] = (d0 * mtx.data[0 + x] + d1 * mtx.data[4 + x] +
                d2 * mtx.data[8 + x] + d3 * mtx.data[12 + x]) >> 12;
        }
    }
    return result;
}

static inline Matrix multScale(const uint32_t *params, const Matrix &m) {
    Matrix r;
    const int64_t sx = (int32_t)params[0];
    const int64_t sy = (int32_t)params[1];
    const int64_t sz = (int32_t)params[2];
    for (int x = 0; x < 4; x++) {
        r.data[0 + x]  = (sx * m.data[0 + x]) >> 12;
        r.data[4 + x]  = (sy * m.data[4 + x]) >> 12;
        r.data[8 + x]  = (sz * m.data[8 + x]) >> 12;
        r.data[12 + x] = m.data[12 + x];
    }
    return r;
}

static inline Matrix multTrans(const uint32_t *params, const Matrix &m) {
    Matrix r;
    const int64_t tx = (int32_t)params[0];
    const int64_t ty = (int32_t)params[1];
    const int64_t tz = (int32_t)params[2];
    for (int x = 0; x < 4; x++) {
        r.data[0 + x]  = m.data[0 + x];
        r.data[4 + x]  = m.data[4 + x];
        r.data[8 + x]  = m.data[8 + x];
        r.data[12 + x] = m.data[12 + x] + ((tx * m.data[0 + x] + ty * m.data[4 + x] + tz * m.data[8 + x]) >> 12);
    }
    return r;
}

static inline Matrix mult33(const uint32_t *params, const Matrix &m) {
    Matrix r;
    for (int y = 0; y < 3; y++) {
        const int64_t p0 = (int32_t)params[y * 3 + 0];
        const int64_t p1 = (int32_t)params[y * 3 + 1];
        const int64_t p2 = (int32_t)params[y * 3 + 2];
        for (int x = 0; x < 4; x++) {
            r.data[y * 4 + x] = (p0 * m.data[0 + x] + p1 * m.data[4 + x] + p2 * m.data[8 + x]) >> 12;
        }
    }
    for (int x = 0; x < 4; x++) {
        r.data[12 + x] = m.data[12 + x];
    }
    return r;
}

static inline Matrix mult43(const uint32_t *params, const Matrix &m) {
    Matrix r;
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
    return r;
}

int32_t Vector::operator*(Vector &vtr) {
    // Multiply 2 vectors
    return ((int64_t)x * vtr.x + (int64_t)y * vtr.y + (int64_t)z * vtr.z) >> 12;
}

Vector Vector::operator*(Matrix &mtx) {
    // Multiply a vector with a matrix
    Vector result;
    result.x = ((int64_t)x * mtx.data[0] + (int64_t)y * mtx.data[4] + (int64_t)z * mtx.data[8]) >> 12;
    result.y = ((int64_t)x * mtx.data[1] + (int64_t)y * mtx.data[5] + (int64_t)z * mtx.data[9]) >> 12;
    result.z = ((int64_t)x * mtx.data[2] + (int64_t)y * mtx.data[6] + (int64_t)z * mtx.data[10]) >> 12;
    return result;
}

Vertex Vertex::operator*(Matrix &mtx) {
    // Multiply a vertex with a matrix
    Vertex result = *this;
    result.x = ((int64_t)x * mtx.data[0] + (int64_t)y * mtx.data[4] + (int64_t)z * mtx.data[8] + (int64_t)w * mtx.data[12]) >> 12;
    result.y = ((int64_t)x * mtx.data[1] + (int64_t)y * mtx.data[5] + (int64_t)z * mtx.data[9] + (int64_t)w * mtx.data[13]) >> 12;
    result.z = ((int64_t)x * mtx.data[2] + (int64_t)y * mtx.data[6] + (int64_t)z * mtx.data[10] + (int64_t)w * mtx.data[14]) >> 12;
    result.w = ((int64_t)x * mtx.data[3] + (int64_t)y * mtx.data[7] + (int64_t)z * mtx.data[11] + (int64_t)w * mtx.data[15]) >> 12;
    return result;
}

const uint8_t Gpu3D::paramCounts[] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x00-0x0F
    1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0, // 0x10-0x1F
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, // 0x20-0x2F
    1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x30-0x3F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x40-0x4F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x50-0x5F
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x60-0x6F
    3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, // 0x70-0x7F
};

void Gpu3D::saveState(FILE *file) {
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

void Gpu3D::loadState(FILE *file) {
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
    directionSmall = 2; // the derived cache is not serialized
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
}

uint32_t Gpu3D::rgb5ToRgb6(uint16_t color) {
    // Convert an RGB5 value to an RGB6 value (the way the 3D engine does it)
    uint8_t r = ((color >> 0) & 0x1F) * 2; if (r > 0) r++;
    uint8_t g = ((color >> 5) & 0x1F) * 2; if (g > 0) g++;
    uint8_t b = ((color >> 10) & 0x1F) * 2; if (b > 0) b++;
    return (b << 12) | (g << 6) | r;
}

Vertex Gpu3D::intersection(Vertex *vtx1, Vertex *vtx2, int32_t val1, int32_t val2) {
    // Calculate the interpolation coefficients
    int64_t d1 = val1 + vtx1->w;
    int64_t d2 = val2 + vtx2->w;
    if (d2 == d1) return *vtx1;

    // Interpolate the vertex coordinates
    Vertex vertex;
    vertex.x = ((d2 * vtx1->x) - (d1 * vtx2->x)) / (d2 - d1);
    vertex.y = ((d2 * vtx1->y) - (d1 * vtx2->y)) / (d2 - d1);
    vertex.z = ((d2 * vtx1->z) - (d1 * vtx2->z)) / (d2 - d1);
    vertex.w = ((d2 * vtx1->w) - (d1 * vtx2->w)) / (d2 - d1);
    vertex.s = ((d2 * vtx1->s) - (d1 * vtx2->s)) / (d2 - d1);
    vertex.t = ((d2 * vtx1->t) - (d1 * vtx2->t)) / (d2 - d1);

    // Interpolate the vertex color
    uint8_t r = ((d2 * ((vtx1->color >> 0) & 0x3F)) - (d1 * ((vtx2->color >> 0) & 0x3F))) / (d2 - d1);
    uint8_t g = ((d2 * ((vtx1->color >> 6) & 0x3F)) - (d1 * ((vtx2->color >> 6) & 0x3F))) / (d2 - d1);
    uint8_t b = ((d2 * ((vtx1->color >> 12) & 0x3F)) - (d1 * ((vtx2->color >> 12) & 0x3F))) / (d2 - d1);
    vertex.color = (vtx1->color & 0xFC0000) | (b << 12) | (g << 6) | r;
    return vertex;
}

bool Gpu3D::clipPolygon(Vertex *unclipped, Vertex *clipped, uint8_t *size) {
    // v1.112: most polygons are entirely inside the view volume, and many of the rest are
    // entirely beyond one of its planes. Both cases are decided here without running the
    // six clipping passes; the outcome is the same as the full algorithm's.
    {
        uint32_t allOut = 0x3F, anyOut = 0;
        for (int j = 0; j < *size; j++) {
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
        if (allOut) { *size = 0; return false; }
    }

    // Start with the original unclipped vertices
    bool clip = false;
    Vertex vertices[10];
    memcpy(vertices, unclipped, *size * sizeof(Vertex));

    // Clip a polygon using the Sutherland-Hodgman algorithm
    for (int i = 0; i < 6; i++) {
        int oldSize = *size;
        *size = 0;
        for (int j = 0; j < oldSize; j++) {
            // Get the unclipped vertices 
            Vertex *current = &vertices[j];
            Vertex *previous = &vertices[(j - 1 + oldSize) % oldSize];

            // Choose which coordinates to check based on the current side being clipped against
            int32_t currentVal, previousVal;
            switch (i) {
                case 0: currentVal = current->x; previousVal = previous->x; break;
                case 1: currentVal = -current->x; previousVal = -previous->x; break;
                case 2: currentVal = current->y; previousVal = previous->y; break;
                case 3: currentVal = -current->y; previousVal = -previous->y; break;
                case 4: currentVal = current->z; previousVal = previous->z; break;
                case 5: currentVal = -current->z; previousVal = -previous->z; break;
            }

            // Add the clipped vertices
            if (currentVal >= -current->w) { // Current vertex in bounds
                if (previousVal < -previous->w) { // Previous vertex not in bounds
                    clipped[(*size)++] = intersection(current, previous, currentVal, previousVal);
                    clip = true;
                }
                clipped[(*size)++] = *current;
            }
            else if (previousVal >= -previous->w) { // Previous vertex in bounds
                clipped[(*size)++] = intersection(current, previous, currentVal, previousVal);
                clip = true;
            }
        }

        // Update the current vertices
        memcpy(vertices, clipped, *size * sizeof(Vertex));
    }
    return clip;
}

bool Gpu3D::hasReadyRawCommand() {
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
    return rawFifo.entryCount >= paramCounts[(uint8_t)rawFifo.decCmds];
}

void Gpu3D::flushRawToEntry() {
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

__attribute__((noinline))
bool Gpu3D::runRawMultiCmd(uint8_t cmd) {
    const uint32_t n = paramCounts[cmd];
    if (__builtin_expect(rawFifo.wordCount < n, 0)) return false;
    uint32_t params[32];
    const uint32_t *const rBuf = rawFifo.buf;
    const uint32_t rCap = rawFifo.cap;
    const uint32_t rMask = rCap - 1u;
    uint32_t rHead = rawFifo.head;
    if (__builtin_expect(rHead + n <= rCap, 1)) {
        for (uint32_t k = 0; k < n; ++k) params[k] = rBuf[rHead + k];
        rHead = (rHead + n) & rMask;
    } else {
        for (uint32_t k = 0; k < n; ++k) {
            params[k] = rBuf[rHead];
            rHead = (rHead + 1u) & rMask;
        }
    }
    rawFifo.head = rHead;
    rawFifo.wordCount -= n;
    rawFifo.entryCount -= n;
    rawFifo.decCmds >>= 8;

    switch (cmd) {
        case 0x16: mtxLoad44Cmd(params); break;
        case 0x17: mtxLoad43Cmd(params); break;
        case 0x18: mtxMult44Cmd(params); break;
        case 0x19: mtxMult43Cmd(params); break;
        case 0x1A: mtxMult33Cmd(params); break;
        case 0x1B: mtxScaleCmd(params); break;
        case 0x1C: mtxTransCmd(params); break;
        case 0x34: shininessCmd(params); break;
        case 0x70: boxTestCmd(params); break;
        case 0x71: posTestCmd(params); break;
        default: break;
    }
    return true;
}

__attribute__((noinline))
bool Gpu3D::runRawTailStep() {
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
    if (need > 2u)
        return runRawMultiCmd(cmd);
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
    rawFifo.entryCount -= (need ? need : 1u);
    rawFifo.decCmds >>= 8;

    switch (cmd) {
        case 0x10: matrixMode = p0 & 3u; break;
        case 0x11: mtxPushCmd(); break;
        case 0x12: mtxPopCmd(p0); break;
        case 0x13: mtxStoreCmd(p0); break;
        case 0x14: mtxRestoreCmd(p0); break;
        case 0x15: mtxIdentityCmd(); break;
        case 0x20:
            savedVertex.color = rgb5ToRgb6((uint16_t)p0);
#if NOODS_GX_HW_TNL
            hwCurRgb8 = rgb5ToRgb8Fast(p0);
            hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
            break;
        case 0x21: normalCmd(p0); break;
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
            savedVertex.x = (int16_t)(p0); savedVertex.y = (int16_t)(p0 >> 16); savedVertex.z = (int16_t)(p1);
            goto do_tail_vtx;
        case 0x24:
            savedVertex.x = ((int32_t)(p0 << 22) >> 22) << 6;
            savedVertex.y = ((int32_t)(p0 << 12) >> 22) << 6;
            savedVertex.z = ((int32_t)(p0 << 2) >> 22) << 6;
            goto do_tail_vtx;
        case 0x25: savedVertex.x = (int16_t)(p0); savedVertex.y = (int16_t)(p0 >> 16); goto do_tail_vtx;
        case 0x26: savedVertex.x = (int16_t)(p0); savedVertex.z = (int16_t)(p0 >> 16); goto do_tail_vtx;
        case 0x27: savedVertex.y = (int16_t)(p0); savedVertex.z = (int16_t)(p0 >> 16); goto do_tail_vtx;
        case 0x28:
            savedVertex.x += (int32_t)(p0 << 22) >> 22;
            savedVertex.y += (int32_t)(p0 << 12) >> 22;
            savedVertex.z += (int32_t)(p0 << 2) >> 22;
            goto do_tail_vtx;
        case 0x29: polygonAttr = p0; break;
        case 0x2A: texImageParamCmd(p0); break;
        case 0x2B: savedPolygon.paletteAddr = p0 & 0x00001FFFu; break;
        case 0x30: difAmbCmd(p0); break;
        case 0x31: speEmiCmd(p0); break;
        case 0x32: lightVectorCmd(p0); break;
        case 0x33: lightColorCmd(p0); break;
        case 0x40: beginVtxsCmd(p0); break;
        case 0x41: break;
        case 0x50: swapBuffersCmd(p0); break;
        case 0x60: viewportCmd(p0); break;
        case 0x72: vecTestCmd(p0); break;
        default: LOG_CRIT("Unknown GXFIFO command: 0x%X\n", cmd); break;
    }
    return true;
do_tail_vtx:
#if NOODS_GX_HW_TNL
    if (__builtin_expect(hwFastVtx && hwVertCountIn < HW_MAX_VERTS, 1)) {
        uint32_t *w = reinterpret_cast<uint32_t*>(&hwVertsIn[hwVertCountIn++]);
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

void Gpu3D::runRawCommands() {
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
                switch (cmd) {
                    case 0x22: {
                        const uint32_t p0 = *rPtr++;
                        fCount--; dec >>= 8;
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
                        fCount--; dec >>= 8;
                        normalCmd(p0);
                        break;
                    }
                    case 0x23: {
                        const uint32_t p0 = *rPtr++;
                        const uint32_t p1 = *rPtr++;
                        fCount -= 2u; dec >>= 8;
                        savedVertex.x = (int16_t)(p0);
                        savedVertex.y = (int16_t)(p0 >> 16);
                        savedVertex.z = (int16_t)(p1);
                        goto do_fast_vtx;
                    }
                    case 0x28: {
                        const uint32_t p0 = *rPtr++;
                        fCount--; dec >>= 8;
                        savedVertex.x += (int32_t)(p0 << 22) >> 22;
                        savedVertex.y += (int32_t)(p0 << 12) >> 22;
                        savedVertex.z += (int32_t)(p0 << 2) >> 22;
                        goto do_fast_vtx;
                    }
                    case 0x25: {
                        const uint32_t p0 = *rPtr++;
                        fCount--; dec >>= 8;
                        savedVertex.x = (int16_t)(p0);
                        savedVertex.y = (int16_t)(p0 >> 16);
                        goto do_fast_vtx;
                    }
                    case 0x26: {
                        const uint32_t p0 = *rPtr++;
                        fCount--; dec >>= 8;
                        savedVertex.x = (int16_t)(p0);
                        savedVertex.z = (int16_t)(p0 >> 16);
                        goto do_fast_vtx;
                    }
                    case 0x27: {
                        const uint32_t p0 = *rPtr++;
                        fCount--; dec >>= 8;
                        savedVertex.y = (int16_t)(p0);
                        savedVertex.z = (int16_t)(p0 >> 16);
                        goto do_fast_vtx;
                    }
                    case 0x24: {
                        const uint32_t p0 = *rPtr++;
                        fCount--; dec >>= 8;
                        savedVertex.x = ((int32_t)(p0 << 22) >> 22) << 6;
                        savedVertex.y = ((int32_t)(p0 << 12) >> 22) << 6;
                        savedVertex.z = ((int32_t)(p0 << 2) >> 22) << 6;
                        goto do_fast_vtx;
                    }
                    case 0x20: {
                        const uint32_t p0 = *rPtr++;
                        fCount--; dec >>= 8;
                        savedVertex.color = rgb5ToRgb6((uint16_t)p0);
#if NOODS_GX_HW_TNL
                        hwCurRgb8 = rgb5ToRgb8Fast(p0);
                        hwCurRgba = hwCurRgb8 | (uint32_t)hwBatchAlpha8;
#endif
                        break;
                    }
                    case 0x40: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; beginVtxsCmd(p0); break; }
                    case 0x41: fCount--; dec >>= 8; break;
                    case 0x10: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; matrixMode = p0 & 3u; break; }
                    case 0x11: fCount--; dec >>= 8; mtxPushCmd(); break;
                    case 0x12: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; mtxPopCmd(p0); break; }
                    case 0x13: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; mtxStoreCmd(p0); break; }
                    case 0x14: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; mtxRestoreCmd(p0); break; }
                    case 0x15: fCount--; dec >>= 8; mtxIdentityCmd(); break;
                    case 0x29: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; polygonAttr = p0; break; }
                    case 0x2A: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; texImageParamCmd(p0); break; }
                    case 0x2B: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; savedPolygon.paletteAddr = p0 & 0x00001FFFu; break; }
                    case 0x30: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; difAmbCmd(p0); break; }
                    case 0x31: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; speEmiCmd(p0); break; }
                    case 0x32: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; lightVectorCmd(p0); break; }
                    case 0x33: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; lightColorCmd(p0); break; }
                    case 0x50: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; swapBuffersCmd(p0); break; }
                    case 0x60: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; viewportCmd(p0); break; }
                    case 0x72: { const uint32_t p0 = *rPtr++; fCount--; dec >>= 8; vecTestCmd(p0); break; }
                    case 0x16: case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C:
                    case 0x34: case 0x70: case 0x71: {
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
                        fCount--; dec >>= 8;
                        LOG_CRIT("Unknown GXFIFO command: 0x%X\n", cmd);
                        break;
                }
                cycles += 2;
                continue;
            do_fast_vtx:
#if NOODS_GX_HW_TNL
                if (__builtin_expect(hwFastVtx && hwVertCountIn < HW_MAX_VERTS, 1)) {
                    uint32_t *w = reinterpret_cast<uint32_t*>(&hwVertsIn[hwVertCountIn++]);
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
    next_raw_segment:
        ;
    }
stop_raw_batch:
    rawFifo.head = rHead;
    rawFifo.wordCount = rWords;
    rawFifo.entryCount = fCount;
    rawFifo.decCmds = dec;

    uint32_t pSize = 4u - ((pipeSize + (fCountStart - fCount)) & 1u);
    if (pSize > fCount) pSize = fCount;
    pipeSize = pSize;

    const uint32_t fifoEntries = fCount - pSize;
    gxStat = (gxStat & ~0x01FF0000u) | (fifoEntries << 16);
    if (fifoEntries == 0) gxStat |= BIT(26);
    if (fCount == 0) gxStat &= ~BIT(27);

    if (fifoEntries < 128u && !(gxStat & BIT(25))) {
        gxStat |= BIT(25);
        core->dma[0].trigger(7);
    }

    checkGxFifoIrq();

    if (fifoEntries <= 256u)
        core->interpreter[0].unhalt(1);

    if (state != GX_HALTED) {
        if (hasReadyRawCommand())
            core->schedule(GPU3D_COMMANDS, cycles);
        else
            state = GX_IDLE;
    }
}

void Gpu3D::runCommands() {
    if (__builtin_expect(fifo.empty() && rawFifo.entryCount > 0, 1)) {
        runRawCommands();
        return;
    }
    // Run a batch of geometry commands
    uint32_t cycles = 0;
    while (cycles < GPU3D_BATCH) {
        // Fetch the next geometry command
        Entry entry = fifo.front();
        int count = paramCounts[entry.command];
        // v1.117: parameters go into a small array on the stack (no command has more than 32)
        uint32_t params[32];

        // If the command has multiple parameters, fetch them all
        if (count > 1) {
            for (int i = 0; i < count; i++) {
                params[i] = fifo[i].param;
            }
            fifo.pop_front_n(count);
        }
        else {
            count = 1;
            fifo.pop_front();
        }

        // Execute the geometry command
        switch (entry.command) {
            case 0x10: mtxModeCmd(entry.param); break; // MTX_MODE
            case 0x11: mtxPushCmd(); break; // MTX_PUSH
            case 0x12: mtxPopCmd(entry.param); break; // MTX_POP
            case 0x13: mtxStoreCmd(entry.param); break; // MTX_STORE
            case 0x14: mtxRestoreCmd(entry.param); break; // MTX_RESTORE
            case 0x15: mtxIdentityCmd(); break; // MTX_IDENTITY
            case 0x16: mtxLoad44Cmd(params); break; // MTX_LOAD_4x4
            case 0x17: mtxLoad43Cmd(params); break; // MTX_LOAD_4x3
            case 0x18: mtxMult44Cmd(params); break; // MTX_MULT_4x4
            case 0x19: mtxMult43Cmd(params); break; // MTX_MULT_4x3
            case 0x1A: mtxMult33Cmd(params); break; // MTX_MULT_3x3
            case 0x1B: mtxScaleCmd(params); break; // MTX_SCALE
            case 0x1C: mtxTransCmd(params); break; // MTX_TRANS
            case 0x20: colorCmd(entry.param); break; // COLOR
            case 0x21: normalCmd(entry.param); break; // NORMAL
            case 0x22: texCoordCmd(entry.param); break; // TEXCOORD
            case 0x23: vtx16Cmd(params); break; // VTX_16
            case 0x24: vtx10Cmd(entry.param); break; // VTX_10
            case 0x25: vtxXYCmd(entry.param); break; // VTX_XY
            case 0x26: vtxXZCmd(entry.param); break; // VTX_XZ
            case 0x27: vtxYZCmd(entry.param); break; // VTX_YZ
            case 0x28: vtxDiffCmd(entry.param); break; // VTX_DIFF
            case 0x29: polygonAttrCmd(entry.param); break; // POLYGON_ATTR
            case 0x2A: texImageParamCmd(entry.param); break; // TEXIMAGE_PARAM
            case 0x2B: plttBaseCmd(entry.param); break; // PLTT_BASE
            case 0x30: difAmbCmd(entry.param); break; // DIF_AMB
            case 0x31: speEmiCmd(entry.param); break; // SPE_EMI
            case 0x32: lightVectorCmd(entry.param); break; // LIGHT_VECTOR
            case 0x33: lightColorCmd(entry.param); break; // LIGHT_COLOR
            case 0x34: shininessCmd(params); break; // SHININESS
            case 0x40: beginVtxsCmd(entry.param); break; // BEGIN_VTXS
            case 0x41: break; // END_VTXS
            case 0x50: swapBuffersCmd(entry.param); break; // SWAP_BUFFERS
            case 0x60: viewportCmd(entry.param); break; // VIEWPORT
            case 0x70: boxTestCmd(params); break; // BOX_TEST
            case 0x71: posTestCmd(params); break; // POS_TEST
            case 0x72: vecTestCmd(entry.param); break; // VEC_TEST

        default:
            LOG_CRIT("Unknown GXFIFO command: 0x%X\n", entry.command);
            break;
        }

        // On hardware, FIFO entries are moved into a pipe before being executed
        // The pipe can hold 4 entries, and is refilled when it runs half empty (2 entries)
        // As long as there are enough entries, set the pipe size to 3 or 4 depending on when it would refill
        pipeSize = 4 - ((pipeSize + count) & 1);
        if (pipeSize > fifo.size()) pipeSize = fifo.size();

        // End a batch early if there aren't enough parameters
        cycles += 2;
        if (fifo.empty() || fifo.size() < paramCounts[fifo.front().command])
            break;
    }

    // Update the FIFO status
    gxStat = (gxStat & ~0x01FF0000) | ((fifo.size() - pipeSize) << 16); // FIFO entries
    if (fifo.size() - pipeSize == 0) gxStat |= BIT(26); // FIFO empty
    if (fifo.size() == 0) gxStat &= ~BIT(27); // Commands not executing

    // If the FIFO becomes less than half full, trigger GXFIFO DMA transfers
    // If the FIFO is already less than half full when a DMA starts, it will automatically activate
    if (fifo.size() - pipeSize < 128 && !(gxStat & BIT(25))) {
        gxStat |= BIT(25);
        core->dma[0].trigger(7);
    }

    // Send a GXFIFO interrupt if enabled
    checkGxFifoIrq();

    // Unhalt the CPU if the FIFO was full but now has space free
    if (fifo.size() - pipeSize <= 256)
        core->interpreter[0].unhalt(1);

    // Keep executing commands as long as they're ready
    if (state != GX_HALTED) {
        if (!fifo.empty() && fifo.size() >= paramCounts[fifo.front().command])
            core->schedule(GPU3D_COMMANDS, cycles);
        else
            state = GX_IDLE;
    }
}

void Gpu3D::processVertices() {
    // Scale the viewport based on the high-res 3D setting
    bool resShift = Settings::highRes3D;
    uint16_t x = viewport[0] << resShift;
    uint16_t y = viewport[1] << resShift;
    uint16_t w = viewport[2] << resShift;
    uint16_t h = viewport[3] << resShift;
    uint16_t xMask = (0x200 << resShift) - 1;
    uint16_t yMask = (0x100 << resShift) - 1;

    // Normalize and scale new vertices to the viewport
    // X coordinates are 9-bit and Y coordinates are 8-bit; invalid viewports can cause wraparound
    // Z coordinates (and depth values in general) are 24-bit
    for (int i = processCount; i < vertexCountIn; i++) {
        // v1.110: the three 64-bit divisions per vertex are done in double precision when
        // every input is small enough for that to be exact (numerator below 2^53, result
        // truncated toward zero exactly as the integer division does).
        {
            const int32_t vx = verticesIn[i].x, vy = verticesIn[i].y, vz = verticesIn[i].z, vw = verticesIn[i].w;
            const int32_t lim = 1 << 28;
            if (vw != 0 && vw > -lim && vw < lim && vx > -lim && vx < lim && vy > -lim && vy < lim && vz > -lim && vz < lim) {
                const double den = (double)(vw * 2), dw = (double)vw;
                const double rx = (double)(vx + vw) * (double)w / den;
                const double ry = (double)(vw - vy) * (double)h / den;
                const double rz = (double)vz * 16384.0 / dw;
                if (rx > -2.0e9 && rx < 2.0e9 && ry > -2.0e9 && ry < 2.0e9 && rz > -4.0e6 && rz < 4.0e6) {
                    verticesIn[i].x = ((int32_t)rx + x) & xMask;
                    verticesIn[i].y = ((int32_t)ry + y) & yMask;
                    verticesIn[i].z = (int32_t)(((uint32_t)((int32_t)rz + 0x3FFF)) << 9);
                    continue;
                }
            }
        }
        if (verticesIn[i].w != 0) {
            verticesIn[i].x = (( (int64_t)verticesIn[i].x + verticesIn[i].w) * w / (verticesIn[i].w * 2) + x) & xMask;
            verticesIn[i].y = ((-(int64_t)verticesIn[i].y + verticesIn[i].w) * h / (verticesIn[i].w * 2) + y) & yMask;
            verticesIn[i].z = (((((int64_t)verticesIn[i].z << 14) / verticesIn[i].w) + 0x3FFF) << 9);
        }
    }

    // Count vertices as processed and update the viewport
    processCount = vertexCountIn;
    memcpy(viewport, viewportNext, sizeof(viewport));
}

void Gpu3D::swapBuffers() {
    // Process final vertices and reset the count
    processVertices();
    processCount = 0;

    // Determine each polygon's W-shift value to be used for reducing (or expanding) W values to 16 bits
    for (int i = 0; i < polygonCountIn; i++) {
        _Polygon *p = &polygonsIn[i];

        // Find the polygon's greatest W value
        uint32_t value = verticesIn[p->vertices].w;
        for (int j = 1; j < p->size; j++)
            if ((uint32_t)verticesIn[p->vertices + j].w > value)
                value = verticesIn[p->vertices + j].w;

        // Reduce precision in 4-bit increments until the value fits in a 16-bit range
        while ((value >> p->wShift) > 0xFFFF)
            p->wShift += 4;

        // If precision wasn't reduced, increase it until the value doesn't fit in a 16-bit range
        if (p->wShift == 0 && value != 0)
            while ((value << -(p->wShift - 4)) <= 0xFFFF)
                p->wShift -= 4;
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

    // Invalidate the 3D so a new frame is drawn
    core->gpu.invalidate3D();

    // Unhalt the GXFIFO, and start executing commands if one is ready
    if ((!fifo.empty() && fifo.size() >= paramCounts[fifo.front().command]) || (fifo.empty() && hasReadyRawCommand())) {
        core->schedule(GPU3D_COMMANDS, 2);
        state = GX_RUNNING;
    }
    else {
        state = GX_IDLE;
    }
}

void Gpu3D::addVertex() {
    // Set the new vertex
    if (vertexCountIn >= 6144) return;
    verticesIn[vertexCountIn] = savedVertex;
    verticesIn[vertexCountIn].w = 1 << 12;

    // Transform the texture coordinates
    if (textureCoordMode == 3) {
        // Get the texture matrix with the texture coordinates
        Matrix matrix = texture;
        matrix.data[12] = (int32_t)s << 12;
        matrix.data[13] = (int32_t)t << 12;

        // Multiply the vertex with the texture matrix
        Vertex vertex = verticesIn[vertexCountIn] * matrix;

        // Save the transformed coordinates
        verticesIn[vertexCountIn].s = vertex.x >> 12;
        verticesIn[vertexCountIn].t = vertex.y >> 12;
    }

    // Update the clip matrix if necessary
    if (clipDirty) {
        clip = coordinate * projection;
        clipDirty = false;
        clipSmall = 2;
    }

    // Transform the vertex
    // v1.117: w is always 1.0 here and x/y/z nearly always fit in 16 bits. When the upper
    // three rows of the clip matrix are below 4.0 in magnitude, the three products of a row
    // add up within 32 bits, and (sum + m[12 + i] * 4096) >> 12 is m[12 + i] + (sum >> 12):
    // twelve 32-bit multiplies instead of sixteen 64-bit ones, same result bit for bit.
    {
        Vertex &v = verticesIn[vertexCountIn];
        const int32_t *m = clip.data;
        if (clipSmall == 2) {
            clipSmall = 1;
            for (int i = 0; i < 12; i++)
                if (m[i] <= -0x4000 || m[i] >= 0x4000) clipSmall = 0;
        }
        const int32_t x = v.x, y = v.y, z = v.z;
        if (clipSmall && (((uint32_t)(x + 0x8000) | (uint32_t)(y + 0x8000) | (uint32_t)(z + 0x8000)) < 0x10000u)) {
            v.x = (int32_t)((uint32_t)m[12] + (uint32_t)((x * m[0] + y * m[4] + z * m[8]) >> 12));
            v.y = (int32_t)((uint32_t)m[13] + (uint32_t)((x * m[1] + y * m[5] + z * m[9]) >> 12));
            v.z = (int32_t)((uint32_t)m[14] + (uint32_t)((x * m[2] + y * m[6] + z * m[10]) >> 12));
            v.w = (int32_t)((uint32_t)m[15] + (uint32_t)((x * m[3] + y * m[7] + z * m[11]) >> 12));
        }
        else {
            v = v * clip;
        }
    }

    // Move to the next vertex
    vertexCountIn++;
    vertexCount++;

    // Move to the next polygon if one has been completed
    switch (polygonType) {
        case 0: if (vertexCount % 3 == 0) addPolygon(); break; // Separate triangles
        case 1: if (vertexCount % 4 == 0) addPolygon(); break; // Separate quads
        case 2: if (vertexCount >= 3) addPolygon(); break; // Triangle strips
        case 3: if (vertexCount >= 4 && vertexCount % 2 == 0) addPolygon(); break; // Quad strips
    }
}

void Gpu3D::addPolygon() {
    // Set the polygon vertex information
    if (polygonCountIn >= 2048) return;
    int size = 3 + (polygonType & 1);
    savedPolygon.size = size;
    savedPolygon.vertices = vertexCountIn - size;

    // Save a copy of the unclipped vertices
    Vertex unclipped[4];
    memcpy(unclipped, &verticesIn[savedPolygon.vertices], size * sizeof(Vertex));

    // Rearrange quad strip vertices to be counter-clockwise
    if (polygonType == 3)
        SWAP(unclipped[2], unclipped[3]);

    // Get the components of the second and third vertices, relative to the first
    int64_t x1 = unclipped[1].x - unclipped[0].x;
    int64_t y1 = unclipped[1].y - unclipped[0].y;
    int64_t w1 = unclipped[1].w - unclipped[0].w;
    int64_t x2 = unclipped[2].x - unclipped[0].x;
    int64_t y2 = unclipped[2].y - unclipped[0].y;
    int64_t w2 = unclipped[2].w - unclipped[0].w;

    // Calculate the 3D cross product of the vertices
    int64_t xc = y1 * w2 - w1 * y2;
    int64_t yc = w1 * x2 - x1 * w2;
    int64_t wc = x1 * y2 - y1 * x2;

    // Reduce the result to 32 bits to avoid overflow
    while (xc != (int32_t)xc || yc != (int32_t)yc || wc != (int32_t)wc) {
        xc >>= 4;
        yc >>= 4;
        wc >>= 4;
    }

    // Calculate the dot product of the cross product and the first vertex to determine 2D orientation
    int64_t dot = xc * unclipped[0].x + yc * unclipped[0].y + wc * unclipped[0].w;

    // Separate from vertex store order, the renderer needs to know the raw polygon orientation to calculate edges
    savedPolygon.clockwise = (dot < 0);

    // Every other triangle strip polygon is stored clockwise instead of counter-clockwise
    // Keep track of this, and reverse the dot product of clockwise polygons to accomodate
    if (polygonType == 2) {
        if (clockwise) dot = -dot;
        clockwise = !clockwise;
    }

    // Check if the polygon should be culled, and clip it if not
    Vertex clipped[10];
    bool cull = (!renderFront && dot > 0) || (!renderBack && dot < 0);
    bool clip = cull ? false : clipPolygon(unclipped, clipped, &savedPolygon.size);

    // Discard polygons that should be culled or are outside of the view area
    if (cull || savedPolygon.size == 0) {
        switch (polygonType) {
        case 0: case 1: // Separate polygons
            // Discard the vertices
            vertexCountIn -= size;
            return;

        case 2: // Triangle strips
            if (vertexCount == 3) { // First triangle in the strip
                // Discard the first vertex, but keep the other 2 for the next triangle
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 2] = verticesIn[vertexCountIn - 1];
                vertexCountIn--;
                vertexCount--;
            }
            else if (vertexCountIn < 6144) {
                // End the previous strip, and start a new one with the last 2 vertices
                verticesIn[vertexCountIn - 0] = verticesIn[vertexCountIn - 1];
                verticesIn[vertexCountIn - 1] = verticesIn[vertexCountIn - 2];
                vertexCountIn++;
                vertexCount = 2;
            }
            return;

        case 3: // Quad strips
            if (vertexCount == 4) { // First quad in the strip
                // Discard the first 2 vertices, but keep the other 2 for the next quad
                verticesIn[vertexCountIn - 4] = verticesIn[vertexCountIn - 2];
                verticesIn[vertexCountIn - 3] = verticesIn[vertexCountIn - 1];
                vertexCountIn -= 2;
                vertexCount -= 2;
            }
            else {
                // End the previous strip, and start a new one with the last 2 vertices
                vertexCount = 2;
            }
            return;
        }
    }

    // Update the vertices of clipped polygons
    if (clip) {
        switch (polygonType) {
        case 0: case 1: // Separate polygons
            // Remove the unclipped vertices
            vertexCountIn -= size;

            // Add the clipped vertices
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = clipped[i];
                vertexCountIn++;
            }
            break;

        case 2: // Triangle strips
            // Remove the unclipped vertices
            vertexCountIn -= (vertexCount == 3) ? 3 : 1;
            savedPolygon.vertices = vertexCountIn;

            // Add the clipped vertices
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = clipped[i];
                vertexCountIn++;
            }

            // End the previous strip, and start a new one with the last 2 vertices
            for (int i = 0; i < 2; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = unclipped[1 + i];
                vertexCountIn++;
            }
            vertexCount = 2;
            break;

        case 3: // Quad strips
            // Remove the unclipped vertices
            vertexCountIn -= (vertexCount == 4) ? 4 : 2;
            savedPolygon.vertices = vertexCountIn;

            // Add the clipped vertices
            for (int i = 0; i < savedPolygon.size; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = clipped[i];
                vertexCountIn++;
            }

            // End the previous strip, and start a new one with the last 2 vertices
            for (int i = 0; i < 2; i++) {
                if (vertexCountIn >= 6144) return;
                verticesIn[vertexCountIn] = unclipped[3 - i];
                vertexCountIn++;
            }
            vertexCount = 2;
            break;
        }
    }

    // Set the new polygon
    polygonsIn[polygonCountIn] = savedPolygon;
    polygonsIn[polygonCountIn].crossed = (polygonType == 3 && !clip);
    polygonsIn[polygonCountIn].paletteAddr <<= 4 - (savedPolygon.textureFmt == 2);

    // Move to the next polygon
    polygonCountIn++;
}

void Gpu3D::mtxModeCmd(uint32_t param) {
    // Set the matrix mode
    matrixMode = param & 0x00000003;
}

void Gpu3D::mtxPushCmd() {
    // Push the current matrix onto a stack
    switch (matrixMode) {
    case 0: // Projection stack
        if (!(gxStat & BIT(13))) {
            // Push to the single projection stack slot and increment the pointer
            projectionStack = projection;
            gxStat |= BIT(13);
        }
        else {
            // Indicate a matrix stack overflow error
            gxStat |= BIT(15);
        }
        break;

    case 1: case 2: { // Coordinate and directional stacks
        // Get the stack pointer to push to
        uint8_t pointer = (gxStat >> 8) & 0x1F;

        // Indicate a matrix stack overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (pointer >= 30)
            gxStat |= BIT(15);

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
    if (--matrixQueue == 0)
        gxStat &= ~BIT(14);
}

void Gpu3D::mtxPopCmd(uint32_t param) {
    // Pop a matrix from a stack
    switch (matrixMode) {
    case 0: // Projection stack
        if (gxStat & BIT(13)) {
            // Pop from the single projection stack slot and decrement the pointer
            gxStat &= ~BIT(13);
            projection = projectionStack;
            clipDirty = true;
        }
        else {
            // Indicate a matrix stack underflow error
            gxStat |= BIT(15);
        }
        break;

    case 1: case 2: { // Coordinate and directional stacks
        // Get the stack pointer to pop from
        uint8_t pointer = ((gxStat >> 8) & 0x1F) - ((int8_t)(param << 2) >> 2);

        // Indicate a matrix stack underflow or overflow error
        // Even though the 31st slot exists, it still causes an overflow error
        if (pointer >= 30)
            gxStat |= BIT(15);

        // Pop from the current coordinate and directional stack slots and update the pointer
        if (pointer < 31) {
            gxStat = (gxStat & ~0x1F00) | (pointer << 8);
            coordinate = coordinateStack[pointer];
            direction = directionStack[pointer];
#if NOODS_GX_NORMAL_MATH
            directionSmall = 2;
#endif
            clipDirty = true;
        }
        break;
    }

    case 3: // Texture stack
        // Pop from the single texture stack slot
        texture = textureStack;
        break;
    }

    // Clear the busy bit if no more matrix commands are queued
    if (--matrixQueue == 0)
        gxStat &= ~BIT(14);
}

void Gpu3D::mtxStoreCmd(uint32_t param) {
    // Store a matrix to the stack
    switch (matrixMode) {
    case 0: // Projection stack
        // Store to the single projection stack slot
        projectionStack = projection;
        break;

    case 1: case 2: { // Coordinate and directional stacks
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

void Gpu3D::mtxRestoreCmd(uint32_t param) {
    // Restore a matrix from the stack
    switch (matrixMode) {
    case 0: // Projection stack
        // Restore from the single projection stack slot
        projection = projectionStack;
        clipDirty = true;
        break;

    case 1: case 2: { // Coordinate and directional stacks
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
#endif
        clipDirty = true;
        break;
   }

    case 3: // Texture stack
        // Restore from the single texture stack slot
        texture = textureStack;
        break;
    }
}

void Gpu3D::mtxIdentityCmd() {
    // Set a matrix to the identity matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = Matrix();
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = Matrix();
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = Matrix();
        direction = Matrix();
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
#endif
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = Matrix();
        break;
    }
}

void Gpu3D::mtxLoad44Cmd(const uint32_t *params) {
    // Convert the parameters to a 4x4 matrix
    Matrix matrix = *(Matrix*)&params[0];

    // Set a matrix to the 4x4 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = matrix;
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = matrix;
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = matrix;
        direction = matrix;
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
#endif
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = matrix;
        break;
    }
}

void Gpu3D::mtxLoad43Cmd(const uint32_t *params) {
    // Convert the parameters to a 4x3 matrix
    Matrix matrix;
    for (int i = 0; i < 4; i++)
        memcpy(&matrix.data[i * 4], &params[i * 3], 3 * sizeof(int32_t));

    // Set a matrix to the 4x3 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = matrix;
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = matrix;
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = matrix;
        direction = matrix;
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
#endif
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = matrix;
        break;
    }
}

void Gpu3D::mtxMult44Cmd(const uint32_t *params) {
    // Convert the parameters to a 4x4 matrix
    Matrix matrix = *(Matrix*)&params[0];

    // Multiply a matrix by the 4x4 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = matrix * projection;
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = matrix * coordinate;
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = matrix * coordinate;
        direction = matrix * direction;
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
#endif
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = matrix * texture;
        break;
    }
}

void Gpu3D::mtxMult43Cmd(const uint32_t *params) {
    // Multiply a matrix by the 4x3 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = mult43(params, projection);
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = mult43(params, coordinate);
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = mult43(params, coordinate);
        direction = mult43(params, direction);
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
#endif
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = mult43(params, texture);
        break;
    }
}

void Gpu3D::mtxMult33Cmd(const uint32_t *params) {
    // Multiply a matrix by the 3x3 matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = mult33(params, projection);
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = mult33(params, coordinate);
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = mult33(params, coordinate);
        direction = mult33(params, direction);
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
#endif
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = mult33(params, texture);
        break;
    }
}

void Gpu3D::mtxScaleCmd(const uint32_t *params) {
    // Multiply a matrix by the scale matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = multScale(params, projection);
        clipDirty = true;
        break;

    case 1: case 2: // Coordinate stack
        coordinate = multScale(params, coordinate);
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = multScale(params, texture);
        break;
    }
}

void Gpu3D::mtxTransCmd(const uint32_t *params) {
    // Multiply a matrix by the translation matrix
    switch (matrixMode) {
    case 0: // Projection stack
        projection = multTrans(params, projection);
        clipDirty = true;
        break;

    case 1: // Coordinate stack
        coordinate = multTrans(params, coordinate);
        clipDirty = true;
        break;

    case 2: // Coordinate and directional stacks
        coordinate = multTrans(params, coordinate);
        direction = multTrans(params, direction);
#if NOODS_GX_NORMAL_MATH
        directionSmall = 2;
#endif
        clipDirty = true;
        break;

    case 3: // Texture stack
        texture = multTrans(params, texture);
        break;
    }
}

void Gpu3D::colorCmd(uint32_t param) {
    // Set the vertex color
    savedVertex.color = rgb5ToRgb6(param);
}

void Gpu3D::normalCmd(uint32_t param) {
    // Get the normal vector
    Vertex normalVector;
    normalVector.x = ((int16_t)((param & 0x000003FF) << 6)) >> 3;
    normalVector.y = ((int16_t)((param & 0x000FFC00) >> 4)) >> 3;
    normalVector.z = ((int16_t)((param & 0x3FF00000) >> 14)) >> 3;

    // Transform the texture coordinates
    if (textureCoordMode == 2) {
        // Get the normal vector as a vertex
        Vertex vertex = normalVector;
        vertex.w = 1 << 12;

        // Get the texture matrix with the texture coordinates
        Matrix matrix = texture;
        matrix.data[12] = s << 12;
        matrix.data[13] = t << 12;

        // Multiply the vertex with the matrix
        vertex = vertex * matrix;

        // Save the transformed coordinates
        savedVertex.s = vertex.x >> 12;
        savedVertex.t = vertex.y >> 12;
    }

    // Input components are in [-4096, 4088], w=0. If all nine used
    // coefficients have magnitude < 131072, every three-product sum fits in
    // signed 32 bits (3*4096*131071 < INT32_MAX). The reference's fourth
    // component is unused by all subsequent lighting calculations.
#if NOODS_GX_NORMAL_MATH
    if (directionSmall == 2) {
        directionSmall = 1;
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) {
                const int32_t v = direction.data[row * 4 + col];
                if (v <= -131072 || v >= 131072) directionSmall = 0;
            }
    }
    if (directionSmall) {
#if NOODS_GX_NORMAL_VERIFY
        const Vertex reference = normalVector * direction;
        ++g_gxNormalMathStats[0];
#endif
        const int32_t x = normalVector.x, y = normalVector.y, z = normalVector.z;
        const int32_t *m = direction.data;
        normalVector.x = (x * m[0] + y * m[4] + z * m[8]) >> 12;
        normalVector.y = (x * m[1] + y * m[5] + z * m[9]) >> 12;
        normalVector.z = (x * m[2] + y * m[6] + z * m[10]) >> 12;
#if NOODS_GX_NORMAL_VERIFY
        ++g_gxNormalMathStats[2];
        if (normalVector.x != reference.x || normalVector.y != reference.y || normalVector.z != reference.z) ++g_gxNormalMathStats[3];
#endif
    } else {
#if NOODS_GX_NORMAL_VERIFY
        ++g_gxNormalMathStats[1];
#endif
        normalVector = normalVector * direction;
    }
#else
    normalVector = normalVector * direction;
#endif

    // Set the base vertex color
    savedVertex.color = emissionColor;

    // Calculate the vertex color
    // This is a translation of the pseudocode from GBATEK to C++
    for (int i = 0; i < 4; i++) {
        if (enabledLights & BIT(i)) {
            int diffuseLevel = -(lightVector[i] * normalVector);
            if (diffuseLevel < (0 << 12)) diffuseLevel = (0 << 12);
            if (diffuseLevel > (1 << 12)) diffuseLevel = (1 << 12);

            int shininessLevel = -(halfVector[i] * normalVector);
            if (shininessLevel < (0 << 12)) shininessLevel = (0 << 12);
            if (shininessLevel > (1 << 12)) shininessLevel = (1 << 12);
            shininessLevel = (shininessLevel * shininessLevel) >> 12;

            if (shininessEnabled) shininessLevel = shininess[shininessLevel >> 5] << 4;

            int r = (savedVertex.color >> 0) & 0x3F;
            int g = (savedVertex.color >> 6) & 0x3F;
            int b = (savedVertex.color >> 12) & 0x3F;

            r += (((specularColor >> 0) & 0x3F) * ((lightColor[i] >> 0) & 0x3F) * shininessLevel) >> 18;
            g += (((specularColor >> 6) & 0x3F) * ((lightColor[i] >> 6) & 0x3F) * shininessLevel) >> 18;
            b += (((specularColor >> 12) & 0x3F) * ((lightColor[i] >> 12) & 0x3F) * shininessLevel) >> 18;

            r += (((diffuseColor >> 0) & 0x3F) * ((lightColor[i] >> 0) & 0x3F) * diffuseLevel) >> 18;
            g += (((diffuseColor >> 6) & 0x3F) * ((lightColor[i] >> 6) & 0x3F) * diffuseLevel) >> 18;
            b += (((diffuseColor >> 12) & 0x3F) * ((lightColor[i] >> 12) & 0x3F) * diffuseLevel) >> 18;

            r += ((ambientColor >> 0) & 0x3F) * ((lightColor[i] >> 0) & 0x3F) >> 6;
            g += ((ambientColor >> 6) & 0x3F) * ((lightColor[i] >> 6) & 0x3F) >> 6;
            b += ((ambientColor >> 12) & 0x3F) * ((lightColor[i] >> 12) & 0x3F) >> 6;

            if (r < 0) r = 0; if (r > 0x3F) r = 0x3F;
            if (g < 0) g = 0; if (g > 0x3F) g = 0x3F;
            if (b < 0) b = 0; if (b > 0x3F) b = 0x3F;

            savedVertex.color = (b << 12) | (g << 6) | r;
        }
    }
}

void Gpu3D::texCoordCmd(uint32_t param) {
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
    }
    else {
        savedVertex.s = s;
        savedVertex.t = t;
    }
}

void Gpu3D::vtx16Cmd(const uint32_t *params) {
    // Set the X, Y, and Z coordinates
    savedVertex.x = (int16_t)(params[0] >> 0);
    savedVertex.y = (int16_t)(params[0] >> 16);
    savedVertex.z = (int16_t)(params[1]);
    addVertex();
}

void Gpu3D::vtx10Cmd(uint32_t param) {
    // Set the X, Y, and Z coordinates
    savedVertex.x = (int16_t)((param & 0x000003FF) << 6);
    savedVertex.y = (int16_t)((param & 0x000FFC00) >> 4);
    savedVertex.z = (int16_t)((param & 0x3FF00000) >> 14);
    addVertex();
}

void Gpu3D::vtxXYCmd(uint32_t param) {
    // Set the X and Y coordinates
    savedVertex.x = (int16_t)(param >> 0);
    savedVertex.y = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxXZCmd(uint32_t param) {
    // Set the X and Z coordinates
    savedVertex.x = (int16_t)(param >> 0);
    savedVertex.z = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxYZCmd(uint32_t param) {
    // Set the Y and Z coordinates
    savedVertex.y = (int16_t)(param >> 0);
    savedVertex.z = (int16_t)(param >> 16);
    addVertex();
}

void Gpu3D::vtxDiffCmd(uint32_t param) {
    // Add offsets to the X, Y, and Z coordinates
    savedVertex.x += ((int16_t)((param & 0x000003FF) << 6) / 8) >> 3;
    savedVertex.y += ((int16_t)((param & 0x000FFC00) >> 4) / 8) >> 3;
    savedVertex.z += ((int16_t)((param & 0x3FF00000) >> 14) / 8) >> 3;
    addVertex();
}

void Gpu3D::polygonAttrCmd(uint32_t param) {
    // Set the polygon attributes
    // Values are not actually applied until the next vertex list
    polygonAttr = param;
}

void Gpu3D::texImageParamCmd(uint32_t param) {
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
    textureCoordMode = (param & 0xC0000000) >> 30;
}

void Gpu3D::plttBaseCmd(uint32_t param) {
    // Set the palette base address
    savedPolygon.paletteAddr = param & 0x00001FFF;
}

void Gpu3D::difAmbCmd(uint32_t param) {
    // Set the diffuse and ambient reflection colors
    diffuseColor = rgb5ToRgb6(param >> 0);
    ambientColor = rgb5ToRgb6(param >> 16);

    // Directly set the vertex color
    if (param & BIT(15))
        savedVertex.color = diffuseColor;
}

void Gpu3D::speEmiCmd(uint32_t param) {
    // Set the specular reflection and emission colors
    specularColor = rgb5ToRgb6(param >> 0);
    emissionColor = rgb5ToRgb6(param >> 16);

    // Set the shininess table toggle
    shininessEnabled = param & BIT(15);
}

void Gpu3D::lightVectorCmd(uint32_t param) {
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
}

void Gpu3D::lightColorCmd(uint32_t param) {
    // Set one of the light colors
    lightColor[param >> 30] = rgb5ToRgb6(param);
}

void Gpu3D::shininessCmd(const uint32_t *params) {
    // Set the values of the specular reflection shininess table
    for (int i = 0; i < 32; i++) {
        shininess[i * 4 + 0] = params[i] >> 0;
        shininess[i * 4 + 1] = params[i] >> 8;
        shininess[i * 4 + 2] = params[i] >> 16;
        shininess[i * 4 + 3] = params[i] >> 24;
    }
}

void Gpu3D::beginVtxsCmd(uint32_t param) {
    // Clipping a polygon strip starts a new strip with the last 2 vertices of the old one
    // Discard these vertices if they're unused
    if (vertexCount < 3 + (polygonType & 1))
        vertexCountIn -= vertexCount;

    // Process the previous vertex list and start a new one
    processVertices();
    polygonType = param & 0x00000003;
    vertexCount = 0;
    clockwise = false;

    // Apply the polygon attributes
    enabledLights = polygonAttr & 0x0000000F;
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

void Gpu3D::swapBuffersCmd(uint32_t param) {
    // Set the W-buffering toggle
    savedPolygon.wBuffer = param & BIT(1);

    // Halt the geometry engine
    // The buffers will be swapped and the engine unhalted on next V-blank
    state = GX_HALTED;
}

void Gpu3D::viewportCmd(uint32_t param) {
    // Set the viewport dimensions to apply for the next vertex list
    viewportNext[0] = ((param >> 0) & 0xFF) & 0x1FF;
    viewportNext[1] = (191 - ((param >> 24) & 0xFF)) & 0xFF;
    viewportNext[2] = (((param >> 16) & 0xFF) - viewportNext[0] + 1) & 0x1FF;
    viewportNext[3] = ((191 - ((param >> 8) & 0xFF)) - viewportNext[1] + 1) & 0xFF;
}

void Gpu3D::boxTestCmd(const uint32_t *params) {
    // Store the parameters (X-pos, Y-pos, Z-pos, width, height, depth)
    int16_t boxTestCoords[6] = {
        (int16_t)params[0], (int16_t)(params[0] >> 16),
        (int16_t)params[1], (int16_t)(params[1] >> 16),
        (int16_t)params[2], (int16_t)(params[2] >> 16)
    };

    // Add positions to the offsets so everything is a 16-bit position
    boxTestCoords[3] += boxTestCoords[0];
    boxTestCoords[4] += boxTestCoords[1];
    boxTestCoords[5] += boxTestCoords[2];

    // Define the coordinate indices that make up the box vertices
    static const uint8_t indices[8 * 3] = {
        0, 1, 2,
        3, 1, 2,
        0, 4, 2,
        0, 1, 5,
        3, 4, 2,
        3, 1, 5,
        0, 4, 5,
        3, 4, 5
    };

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
        { vertices[0], vertices[1], vertices[4], vertices[2] },
        { vertices[3], vertices[5], vertices[7], vertices[6] },
        { vertices[3], vertices[5], vertices[1], vertices[0] },
        { vertices[6], vertices[7], vertices[4], vertices[2] },
        { vertices[0], vertices[3], vertices[6], vertices[2] },
        { vertices[1], vertices[5], vertices[7], vertices[4] }
    };

    // Clear the busy bit if no more test commands are queued
    if ((testQueue -= 3) == 0)
        gxStat &= ~BIT(0);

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

void Gpu3D::posTestCmd(const uint32_t *params) {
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
    if ((testQueue -= 2) == 0)
        gxStat &= ~BIT(0);
}

void Gpu3D::vecTestCmd(uint32_t param) {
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
    if (--testQueue == 0)
        gxStat &= ~BIT(0);
}

void Gpu3D::addEntry(Entry entry) {
    if (__builtin_expect(rawFifo.wordCount != 0 || rawFifo.decCmds != 0, 0))
        flushRawToEntry();
    if (fifo.size() - pipeSize == 0 && pipeSize < 4) {
        // Move data directly into the pipe if the FIFO is empty and the pipe isn't full
        fifo.push_back(entry);
        pipeSize++;

        // Update the FIFO status
        gxStat |= BIT(27); // Commands executing
    }
    else {
        // If the FIFO is full, halt the CPU until space is free
        if (fifo.size() - pipeSize >= 256)
            core->interpreter[0].halt(1);

        // Move data into the FIFO
        fifo.push_back(entry);

        // Update the FIFO status
        gxStat = (gxStat & ~0x01FF0000) | ((fifo.size() - pipeSize) << 16); // FIFO entries
        gxStat &= ~BIT(26); // FIFO not empty

        // If the FIFO is half full or more, disable GXFIFO DMA transfers
        if (fifo.size() - pipeSize >= 128 && (gxStat & BIT(25)))
            gxStat &= ~BIT(25);
    }

    switch (entry.command) {
    case 0x11: case 0x12: // MTX_PUSH, MTX_POP
        // Track queued matrix commands and set the busy bit until they finish
        matrixQueue++;
        gxStat |= BIT(14);
        break;

    case 0x70: case 0x71: case 0x72: // BOX_TEST, POS_TEST, VEC_TEST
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

void Gpu3D::writeGxFifo(uint32_t mask, uint32_t value) {
    if (__builtin_expect(rawFifo.wordCount != 0 || rawFifo.decCmds != 0, 0))
        flushRawToEntry();
    if (gxFifo == 0) {
        // Read new packed commands
        gxFifo = value & mask;
    }
    else {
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

void Gpu3D::writeGxFifoBulk(const uint8_t *src, uint32_t wordCount) {
    if (!wordCount) return;

    const bool aligned = (((uintptr_t)src & 3u) == 0u);
    if (__builtin_expect(fifo.empty() && aligned, 1)) {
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
        if (__builtin_expect(first < wordCount, 0))
            copySwap(rawFifo.buf, src32 + first, wordCount - first);
        rawFifo.wordCount += wordCount;

        // Valid non-queue commands (excludes 0x00 NOP, 0x11/0x12 mtxQueue, 0x70-0x72 testQueue)
        static const uint8_t kFastOk[256] = {
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x00..0x0F
            1,0,0,1,1,1,1,1,1,1,1,1,1,0,0,0, // 0x10..0x1F
            1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0, // 0x20..0x2F
            1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0, // 0x30..0x3F
            1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x40..0x4F
            1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x50..0x5F
            1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x60..0x6F
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x70..0x7F
        };
        static const uint8_t kEntryAdd[256] = {
            0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, // 0x00..0x0F
            1,1,1,1,1,1,16,12,16,12,9,3,3,1,1,1, // 0x10..0x1F
            1,1,1,2,1,1,1,1,1,1,1,1,1,1,1,1, // 0x20..0x2F
            1,1,1,1,32,1,1,1,1,1,1,1,1,1,1,1, // 0x30..0x3F
            1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, // 0x40..0x4F
            1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, // 0x50..0x5F
            1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1, // 0x60..0x6F
            3,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1, // 0x70..0x7F
        };

        uint32_t gf = gxFifo;
        uint8_t gfCnt = gxFifoCount;
        uint32_t mQueue = matrixQueue;
        uint32_t tQueue = testQueue;
        uint32_t addedEntries = 0;
        uint32_t i = 0;

        auto readHostWord = [&](uint32_t idx) __attribute__((always_inline)) -> uint32_t {
            if (__builtin_expect(first == wordCount, 1))
                return rawFifo.buf[rTail + idx];
            return rawFifo.buf[(rTail + idx) & rMask];
        };

        auto drainZeroParams = [&]() __attribute__((always_inline)) {
            while (gf != 0 && paramCounts[gf & 0xFF] == 0) {
                const uint8_t zc = (uint8_t)gf;
                addedEntries++;
                if (__builtin_expect((uint32_t)(zc - 0x11u) <= 1u, 0)) mQueue++;
                else if (__builtin_expect((uint32_t)(zc - 0x70u) <= 2u, 0)) tQueue++;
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
            if (__builtin_expect((uint32_t)(cmd - 0x11u) <= 1u, 0)) mQueue += take;
            else if (__builtin_expect((uint32_t)(cmd - 0x70u) <= 2u, 0)) tQueue += take;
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
                if (__builtin_expect((uint32_t)(cmd - 0x11u) <= 1u, 0)) mQueue += take;
                else if (__builtin_expect((uint32_t)(cmd - 0x70u) <= 2u, 0)) tQueue += take;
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
            if (pushedPipe)
                gxStat |= BIT(27);
            if (pushedFifo) {
                const uint32_t fifoEntries = fCount - pSize;
                gxStat = (gxStat & ~0x01FF0000u) | (fifoEntries << 16);
                gxStat &= ~BIT(26);
                if (fifoEntries >= 128u)
                    gxStat &= ~BIT(25);
                if (fifoEntries >= 257u)
                    core->interpreter[0].halt(1);
            }
            if (state == GX_IDLE && hasReadyRawCommand()) {
                core->schedule(GPU3D_COMMANDS, GPU3D_IDLE_DELAY);
                state = GX_RUNNING;
            }
        }
        return;
    }

    // Fallback when EntryFifo already has entries or unaligned source
    if (__builtin_expect(rawFifo.wordCount != 0 || rawFifo.decCmds != 0, 0))
        flushRawToEntry();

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
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x00..0x0F
        1,0,0,1,1,0,0,0,0,0,0,0,0,0,0,0, // 0x10..0x1F (0x10 MTX_MODE, 0x13 MTX_STORE, 0x14 MTX_RESTORE)
        1,1,1,0,1,1,1,1,1,1,1,1,0,0,0,0, // 0x20..0x2F (0x20..0x22, 0x24..0x2B; 0x23 VTX_16 is 2-param)
        1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0, // 0x30..0x3F (0x30..0x33)
        1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x40..0x4F (0x40 BEGIN_VTXS)
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x50..0x5F
        1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x60..0x6F (0x60 VIEWPORT)
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 0x70..0x7F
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
                if (__builtin_expect((kFast1[c0] & kFast1[c1] & kFast1[c2] & kFast1[c3]) &&
                                     (i + 4u < wordCount) && (fTail + 4u <= fCap), 1)) {
                    Entry *dst = fBuf + fTail;
                    dst[0].command = c0; dst[0].param = __builtin_bswap32(src32[i + 1u]);
                    dst[1].command = c1; dst[1].param = __builtin_bswap32(src32[i + 2u]);
                    dst[2].command = c2; dst[2].param = __builtin_bswap32(src32[i + 3u]);
                    dst[3].command = c3; dst[3].param = __builtin_bswap32(src32[i + 4u]);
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
    if (fCount != fCountBeforeMain)
        pushedFifo = true;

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
    if (pushedPipe)
        gxStat |= BIT(27);
    if (pushedFifo) {
        const uint32_t fifoEntries = fCount - pSize;
        gxStat = (gxStat & ~0x01FF0000u) | (fifoEntries << 16);
        gxStat &= ~BIT(26);
        if (fifoEntries >= 128u)
            gxStat &= ~BIT(25);
        if (fifoEntries >= 257u)
            core->interpreter[0].halt(1);
    }

    if (state == GX_IDLE && fCount > 0 && fCount >= paramCounts[fBuf[fHead].command]) {
        core->schedule(GPU3D_COMMANDS, GPU3D_IDLE_DELAY);
        state = GX_RUNNING;
    }
}

void Gpu3D::writeMtxMode(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x10, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxPush(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x11, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxPop(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x12, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxStore(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x13, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxRestore(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x14, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxIdentity(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x15, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxLoad44(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x16, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxLoad43(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x17, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxMult44(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x18, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxMult43(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x19, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxMult33(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x1A, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxScale(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x1B, value & mask);
    addEntry(entry);
}

void Gpu3D::writeMtxTrans(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x1C, value & mask);
    addEntry(entry);
}

void Gpu3D::writeColor(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x20, value & mask);
    addEntry(entry);
}

void Gpu3D::writeNormal(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x21, value & mask);
    addEntry(entry);
}

void Gpu3D::writeTexCoord(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x22, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtx16(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x23, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtx10(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x24, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxXY(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x25, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxXZ(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x26, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxYZ(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x27, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVtxDiff(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x28, value & mask);
    addEntry(entry);
}

void Gpu3D::writePolygonAttr(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x29, value & mask);
    addEntry(entry);
}

void Gpu3D::writeTexImageParam(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x2A, value & mask);
    addEntry(entry);
}

void Gpu3D::writePlttBase(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x2B, value & mask);
    addEntry(entry);
}

void Gpu3D::writeDifAmb(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x30, value & mask);
    addEntry(entry);
}

void Gpu3D::writeSpeEmi(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x31, value & mask);
    addEntry(entry);
}

void Gpu3D::writeLightVector(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x32, value & mask);
    addEntry(entry);
}

void Gpu3D::writeLightColor(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x33, value & mask);
    addEntry(entry);
}

void Gpu3D::writeShininess(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x34, value & mask);
    addEntry(entry);
}

void Gpu3D::writeBeginVtxs(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x40, value & mask);
    addEntry(entry);
}

void Gpu3D::writeEndVtxs(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x41, value & mask);
    addEntry(entry);
}

void Gpu3D::writeSwapBuffers(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x50, value & mask);
    addEntry(entry);
}

void Gpu3D::writeViewport(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x60, value & mask);
    addEntry(entry);
}

void Gpu3D::writeBoxTest(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x70, value & mask);
    addEntry(entry);
}

void Gpu3D::writePosTest(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x71, value & mask);
    addEntry(entry);
}

void Gpu3D::writeVecTest(uint32_t mask, uint32_t value) {
    // Add an entry to the FIFO
    Entry entry(0x72, value & mask);
    addEntry(entry);
}

void Gpu3D::checkGxFifoIrq() {
    switch ((gxStat & 0xC0000000) >> 30) {
        case 1: if (gxStat & BIT(25)) core->interpreter[0].sendInterrupt(21); break;
        case 2: if (gxStat & BIT(26)) core->interpreter[0].sendInterrupt(21); break;
    }
}

void Gpu3D::writeGxStat(uint32_t mask, uint32_t value) {
    // Clear the error bit and reset the projection stack pointer
    if (value & BIT(15))
        gxStat &= ~0xA000;

    // Write to the GXSTAT register
    mask &= 0xC0000000;
    gxStat = (gxStat & ~mask) | (value & mask);

    // GXFIFO IRQ is level-triggered: fire immediately if the newly selected
    // FIFO threshold condition is already satisfied.
    if (mask)
        checkGxFifoIrq();
}

uint32_t Gpu3D::readRamCount() {
    // Read from the RAM_COUNT register
    return (vertexCountIn << 16) | polygonCountIn;
}

uint32_t Gpu3D::readClipMtxResult(int index) {
    // Update the clip matrix if necessary
    if (clipDirty) {
        clip = coordinate * projection;
        clipDirty = false;
        clipSmall = 2;
    }

    // Read from one of the CLIPMTX_RESULT registers
    return clip.data[index];
}

uint32_t Gpu3D::readVecMtxResult(int index) {
    // Read from one of the VECMTX_RESULT registers
    return direction.data[(index / 3) * 4 + index % 3];
}
