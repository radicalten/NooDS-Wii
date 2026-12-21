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

#include <gccore.h>

// A picture (such as a DS) from the SD card with the two DS screens drawn inside it.
struct ScreenOverlay {
    GXTexObj tex; // covers the whole 640x480 space
    // Where each DS screen goes in the 640x480 space: x1, y1, x2, y2.
    float top[4], bottom[4];
};

// Read sd:/noods/overlay.png (any size, at most 4096 wide), once; false if there is none to use.
bool Overlay_Load();
// The picture to draw, or null when the setting is off or nothing was loaded.
const ScreenOverlay *Overlay_Active();
