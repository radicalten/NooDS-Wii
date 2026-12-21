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

class Core;

// Feeds a Wii Speak or a USB microphone (libwiiinput's drivers) to the DS microphone.
namespace Mic
{
void open();            // look for a microphone on a background thread; returns at once
void close();           // stop and release it (waits for a search in progress)
void feed(Core *core);  // emulator thread, before each emulated frame
const char *status();   // for the settings menu
} // namespace Mic
