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

#include "overlay.h"

#include <malloc.h>
#include <math.h>
#include <png.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "settings.h"

extern void *Noods_MEM2_Alloc(size_t size);
extern void Noods_MEM2_Free(void *ptr);

static const int OUT_W = 640, OUT_H = 480;

static ScreenOverlay s_overlay;
static u16 *s_texData = nullptr;
static bool s_loaded = false;

struct Rect {
    float x, y, w, h;
};

// Screen openings of the picture sizes we know, in the picture's own pixels.
static bool KnownRects(int width, int height, Rect *top, Rect *bottom)
{
    if (width == 854 && height == 480) {
        *top = {294, 13, 266, 198};
        *bottom = {294, 282, 266, 198};
        return true;
    }
    if (width == 1280 && height == 720) {
        *top = {507, 100, 269, 202};
        *bottom = {511, 380, 259, 196};
        return true;
    }
    return false;
}

// overlay.txt names the openings for any other picture: "top X Y W H" and "bottom X Y W H".
static bool ReadRects(Rect *top, Rect *bottom)
{
    FILE *file = fopen("sd:/noods/overlay.txt", "r");
    if (!file) return false;
    bool haveTop = false, haveBottom = false;
    char line[128], name[16];
    Rect r;
    while (fgets(line, sizeof(line), file)) {
        if (sscanf(line, "%15s %f %f %f %f", name, &r.x, &r.y, &r.w, &r.h) != 5 || !(r.w > 0) || !(r.h > 0)) continue;
        if (!strcmp(name, "top")) {
            *top = r;
            haveTop = true;
        } else if (!strcmp(name, "bottom")) {
            *bottom = r;
            haveBottom = true;
        }
    }
    fclose(file);
    return haveTop && haveBottom;
}

// Scales the picture to the TV as its rows arrive, so it never has to fit in memory whole.
struct Scaler {
    int width, height;
    float cropX, visibleW; // the part of the picture that is shown, in its pixels
    int outRow;
    u32 rowsAdded;
    u16 line[OUT_W * 3];
    u32 sum[OUT_W * 3];

    int rowBegin(int row) const
    {
        return row * height / OUT_H;
    }
    int rowEnd(int row) const
    {
        const int begin = rowBegin(row), end = (row + 1) * height / OUT_H;
        return end > begin ? end : begin + 1;
    }

    void emit(int row)
    {
        static const u8 bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
        // RGB565 texture tiles are 4x4 texels.
        u16 *tiles = s_texData + (row / 4) * OUT_W * 4 + (row & 3) * 4;
        for (int x = 0; x < OUT_W; x++) {
            const u32 d = bayer[row & 3][x & 3];
            u32 r = sum[x * 3] / rowsAdded + d / 2, g = sum[x * 3 + 1] / rowsAdded + d / 4,
                b = sum[x * 3 + 2] / rowsAdded + d / 2;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            tiles[(x / 4) * 16 + (x & 3)] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        }
    }

    void addRow(int y, const u8 *rgb)
    {
        for (int x = 0; x < OUT_W; x++) {
            int begin = (int)floorf(cropX + x * visibleW / OUT_W);
            int end = (int)floorf(cropX + (x + 1) * visibleW / OUT_W);
            if (end <= begin) end = begin + 1;
            u32 r = 0, g = 0, b = 0;
            for (int i = begin; i < end; i++) {
                if (i < 0 || i >= width) continue; // black beside a narrow picture
                r += rgb[i * 3];
                g += rgb[i * 3 + 1];
                b += rgb[i * 3 + 2];
            }
            const u32 n = end - begin;
            line[x * 3] = r / n;
            line[x * 3 + 1] = g / n;
            line[x * 3 + 2] = b / n;
        }
        while (outRow < OUT_H && y >= rowBegin(outRow)) {
            if (y == rowBegin(outRow)) {
                memset(sum, 0, sizeof(sum));
                rowsAdded = 0;
            }
            for (int i = 0; i < OUT_W * 3; i++)
                sum[i] += line[i];
            rowsAdded++;
            if (y + 1 < rowEnd(outRow)) break; // more rows go into this one
            emit(outRow++);
        }
    }
};

static bool DecodePng(FILE *file, Scaler *scaler, bool wide)
{
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    u8 *volatile row = nullptr;
    volatile bool ok = false;
    if (info && !setjmp(png_jmpbuf(png))) {
        png_init_io(png, file);
        png_read_info(png, info);
        const u32 width = png_get_image_width(png, info), height = png_get_image_height(png, info);
        if (width > 0 && width <= 4096 && height > 0 && height <= 4096 &&
            png_get_interlace_type(png, info) == PNG_INTERLACE_NONE) {
            png_set_expand(png);
            png_set_strip_16(png);
            png_set_strip_alpha(png);
            png_set_gray_to_rgb(png);
            png_read_update_info(png, info);

            scaler->width = width;
            scaler->height = height;
            // Fill the height and cut the sides to the TV's shape.
            scaler->visibleW = height * (wide ? 16.0f / 9.0f : 4.0f / 3.0f);
            scaler->cropX = (width - scaler->visibleW) * 0.5f;
            scaler->outRow = 0;
            if (png_get_rowbytes(png, info) == width * 3) row = (u8 *)malloc(width * 3);
            if (row) {
                for (u32 y = 0; y < height; y++) {
                    png_read_row(png, row, nullptr);
                    scaler->addRow(y, row);
                }
                ok = true;
            }
        }
    }
    free(row);
    png_destroy_read_struct(&png, &info, nullptr);
    return ok;
}

bool Overlay_Load()
{
    if (s_loaded) return true;
    FILE *file = fopen("sd:/noods/overlay.png", "rb");
    if (!file) return false;

    const size_t size = OUT_W * OUT_H * sizeof(u16);
    s_texData = (u16 *)Noods_MEM2_Alloc(size);
    Scaler *scaler = (Scaler *)malloc(sizeof(Scaler));
    Rect top, bottom;
    bool ok = s_texData && scaler && DecodePng(file, scaler, CONF_GetAspectRatio() == CONF_ASPECT_16_9);
    fclose(file);
    if (ok) ok = ReadRects(&top, &bottom) || KnownRects(scaler->width, scaler->height, &top, &bottom);
    if (ok) {
        const float scaleX = OUT_W / scaler->visibleW, scaleY = (float)OUT_H / scaler->height;
        auto place = [&](const Rect &r, float *out) {
            out[0] = (r.x - scaler->cropX) * scaleX;
            out[1] = r.y * scaleY;
            out[2] = (r.x + r.w - scaler->cropX) * scaleX;
            out[3] = (r.y + r.h) * scaleY;
        };
        place(top, s_overlay.top);
        place(bottom, s_overlay.bottom);
        DCFlushRange(s_texData, size);
        GX_InitTexObj(&s_overlay.tex, s_texData, OUT_W, OUT_H, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
        GX_InitTexObjFilterMode(&s_overlay.tex, GX_LINEAR, GX_LINEAR);
        s_loaded = true;
    } else {
        Noods_MEM2_Free(s_texData);
        s_texData = nullptr;
    }
    free(scaler);
    SYS_Report("[NOODS] OVERLAY loaded=%d\n", (int)ok);
    return ok;
}

const ScreenOverlay *Overlay_Active()
{
    return (Settings::screenOverlay && s_loaded) ? &s_overlay : nullptr;
}
