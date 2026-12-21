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

// Threads, locks, interrupt masking and time on libogc2.

#include <gctypes.h>
#include <ogc/lwp.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/machine/processor.h>
#include <ogc/mutex.h>
#include <ogc/system.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

// The JIT's assembler has functions of these names.
#undef mfspr
#undef mtspr

typedef intptr_t sptr;
typedef uintptr_t uptr;

// --- Interrupts -------------------------------------------------------------

typedef u32 PPCIrqState;

static inline PPCIrqState PPCIrqLockByMsr()
{
    u32 level;
    _CPU_ISR_Disable(level);
    return level;
}

static inline void PPCIrqUnlockByMsr(PPCIrqState level)
{
    _CPU_ISR_Restore(level);
}

static inline void PPCCompilerBarrier()
{
    __asm__ __volatile__("" : : : "memory");
}

// --- Time (time base ticks) ---------------------------------------------------

static inline u64 PPCGetTickCount()
{
    u32 high, low, again;
    do {
        __asm__ __volatile__("mftbu %0\n\tmftb %1\n\tmftbu %2" : "=r"(high), "=r"(low), "=r"(again));
    } while (high != again);
    return ((u64)high << 32) | low;
}

static inline u64 PPCTicksToUs(u64 ticks)
{
    return ticks_to_microsecs(ticks);
}

static inline u64 PPCUsToTicks(u64 us)
{
    return microsecs_to_ticks(us);
}

static inline u64 PPCMsToTicks(u64 ms)
{
    return millisecs_to_ticks(ms);
}

// --- Threads ------------------------------------------------------------------

typedef sptr (*KThreadFn)(void *);

// Priorities run from 0 (most urgent) to 127; the main thread has 63.
static const u16 KTHR_MAIN_PRIO = 0x3F;

struct KThread {
    lwp_t handle = LWP_THREAD_NULL;
    KThreadFn entry = nullptr;
    void *arg = nullptr;
    void *stack = nullptr;
    u32 stackSize = 0;
    u16 priority = KTHR_MAIN_PRIO;
};

static inline void KThreadPrepare(KThread *thread, KThreadFn entry, void *arg, void *stack, u32 stackSize, u16 priority)
{
    thread->handle = LWP_THREAD_NULL;
    thread->entry = entry;
    thread->arg = arg;
    thread->stack = stack;
    thread->stackSize = stackSize;
    thread->priority = priority;
}

static inline void *KThreadStart(void *param)
{
    KThread *thread = (KThread *)param;
    return (void *)thread->entry(thread->arg);
}

// Start a prepared thread. A thread that can't be started is a fatal error, as nothing here can go on without it.
static inline void KThreadResume(KThread *thread)
{
    const s32 result = LWP_CreateThread(&thread->handle, KThreadStart, thread, thread->stack, thread->stackSize,
                                        LWP_PRIO_HIGHEST - thread->priority);
    if (result < 0) {
        thread->handle = LWP_THREAD_NULL;
        SYS_Report("[NOODS] could not start a thread (%d)\n", (int)result);
        abort();
    }
}

// Waits for the thread to end; harmless for one that was never started or has been joined.
static inline sptr KThreadJoin(KThread *thread)
{
    if (thread->handle == LWP_THREAD_NULL) return 0;
    void *result = nullptr;
    LWP_JoinThread(thread->handle, &result);
    thread->handle = LWP_THREAD_NULL;
    return (sptr)result;
}

[[noreturn]] static inline void KThreadExit(sptr result)
{
    LWP_ExitThread((void *)result);
}

static inline void KThreadYield()
{
    LWP_YieldThread();
}

static inline void KThreadSleepTicks(u64 ticks)
{
    const u64 ns = ticks_to_nanosecs(ticks);
    struct timespec length;
    length.tv_sec = ns / 1000000000ULL;
    length.tv_nsec = ns % 1000000000ULL;
    nanosleep(&length, nullptr);
}

static inline void KThreadSleepUs(u64 us)
{
    KThreadSleepTicks(PPCUsToTicks(us));
}

static inline void KThreadSleepMs(u64 ms)
{
    KThreadSleepTicks(PPCMsToTicks(ms));
}
