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

#include <cstddef>
#include <cstdint>
#include <cstdio>

// Control how many cycles of 3D GPU commands are batched
// 512 gives bit-identical MKDS output to 128 (verified by framebuffer hashes) but ~4% less scheduler overhead
#ifndef GPU3D_BATCH
#define GPU3D_BATCH 512
#endif

// Cycles between a command reaching an idle geometry engine and the engine starting on it.
// Games that feed the FIFO a few words at a time otherwise wake the engine (and cut the running CPU block)
// for almost every word. 256 gives bit-identical framebuffer/memory hashes on Pokemon White 2 and ~5-7% less
// emulation time; 1024 hangs it, so do not raise this much further.
#ifndef GPU3D_IDLE_DELAY
#define GPU3D_IDLE_DELAY 256
#endif

// Print critical logs in red if enabled
#if LOG_LEVEL > 0
#define LOG_CRIT(...) printf("\x1b[31m" __VA_ARGS__)
#else
#define LOG_CRIT(...) (0)
#endif

// Print warning logs in yellow if enabled
#if LOG_LEVEL > 1
#define LOG_WARN(...) printf("\x1b[33m" __VA_ARGS__)
#else
#define LOG_WARN(...) (0)
#endif

// Print info logs normally if enabled
#if LOG_LEVEL > 2
#define LOG_INFO(...) printf("\x1b[0m" __VA_ARGS__)
#else
#define LOG_INFO(...) (0)
#endif

// Compatibility toggle for systems that don't have fdopen
#ifdef NO_FDOPEN
#define fdopen(...)    (0)
#define ftruncate(...) (0)
#else
#include <unistd.h>
#endif

// Macro to handle differing mkdir arguments on Windows
#ifdef WINDOWS
#define MKDIR_ARGS
#else
#define MKDIR_ARGS , 0777
#endif

// Macro to force inlining
#ifdef _MSC_VER
#define FORCE_INLINE __forceinline
#else
#define FORCE_INLINE inline __attribute__((always_inline))
#endif

// A store to a cache line that is not in the cache reads the line from memory first, even when
// all of it is about to be overwritten. dcbz claims the line zeroed instead. Only for a line
// that is written before anything reads it and that holds nothing else.
// NOODS_CLAIM_LINES=2 (test builds) fills the line with 0xA5 instead: a claim that is not
// followed by a full overwrite then shows in the frame and list hashes, where zeros can hide.
// =3 (test builds) stops on an uncached address, where dcbz is an exception on a real Wii.
#ifndef NOODS_CLAIM_LINES
#define NOODS_CLAIM_LINES 1
#endif
static inline void claimCacheLine(void *line)
{
#if NOODS_CLAIM_LINES == 2
    __builtin_memset(line, 0xA5, 32);
#elif defined(GEKKO) && NOODS_CLAIM_LINES
#if NOODS_CLAIM_LINES == 3
    if ((uintptr_t)line - 0x80000000u >= 0x40000000u) __builtin_trap();
#endif
    // Names the 32 bytes as the output, so the compiler need not forget everything else it holds.
    struct Line {
        uint8_t bytes[32];
    };
    __asm__ volatile("dcbz %y0" : "=Z"(*static_cast<Line *>(line)));
#else
    (void)line;
#endif
}

// For a buffer filled front to back: claims the lines that start inside the record about to be
// written. What lies past the record is not in use yet, and nothing before it is touched.
static inline void claimAppended(void *record, size_t size, const void *bufferEnd)
{
    uint8_t *line = (uint8_t *)(((uintptr_t)record + 31u) & ~(uintptr_t)31u);
    for (; line < (uint8_t *)record + size && line + 32 <= (const uint8_t *)bufferEnd; line += 32)
        claimCacheLine(line);
}

// For a block about to be overwritten from start to end: claims the lines that lie wholly in it.
static inline void claimRange(void *start, size_t bytes)
{
    uint8_t *line = (uint8_t *)(((uintptr_t)start + 31u) & ~(uintptr_t)31u);
    for (uint8_t *const end = (uint8_t *)start + bytes; line + 32 <= end; line += 32)
        claimCacheLine(line);
}

// Simple bit macro
#define BIT(i) (1 << (i))

// Macro to swap two values
#define SWAP(a, b)                                                                                                     \
    {                                                                                                                  \
        auto c = a;                                                                                                    \
        a = b;                                                                                                         \
        b = c;                                                                                                         \
    }

// Macros that read a value larger than 8 bits from an 8-bit array
#ifdef ENDIAN_BIG
#define U8TO16(data, index) __builtin_bswap16(*(uint16_t *)&(data)[index])
#define U8TO32(data, index) __builtin_bswap32(*(uint32_t *)&(data)[index])
#define U8TO64(data, index) __builtin_bswap64(*(uint64_t *)&(data)[index])
#else
#define U8TO16(data, index) (*(uint16_t *)&(data)[index])
#define U8TO32(data, index) (*(uint32_t *)&(data)[index])
#define U8TO64(data, index) (*(uint64_t *)&(data)[index])
#endif

// Macro that stores a 32-bit value to an 8-bit array
#ifdef ENDIAN_BIG
#define U32TO8(data, index, value) (*(uint32_t *)&(data)[index] = __builtin_bswap32(value))
#else
#define U32TO8(data, index, value) (*(uint32_t *)&(data)[index] = (value))
#endif
