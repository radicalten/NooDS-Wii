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

#include "mic.h"

#if NOODS_MIC
#include <gccore.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>

extern "C" {
#include <input_usbmic.h>
#include <input_wiispeak.h>
#include "wii_os.h"
}

#include "core.h"
#include "settings.h"

namespace Mic {

enum State { IDLE, SEARCHING, NONE, WII_SPEAK, USB_MIC };

static volatile State s_state = IDLE;
static volatile bool s_cancel = false;
static volatile bool s_feeding = false; // the emulator thread is reading samples
static bool s_threadStarted = false;
static KThread s_thread;
alignas(32) static u8 s_stack[16 * 1024];

static u32 s_rate = 0;
static bool s_primed = false;
static u32 s_cycleRemainder = 0;

// One DS frame, in the units Spi::sendMicData times samples with.
static const u32 FRAME_CYCLES = 263 * 355 * 6;
static const u32 MAX_FRAME_SAMPLES = 1024; // 48 kHz needs about 803
static s16 s_samples[MAX_FRAME_SAMPLES];

static bool openWiiSpeak()
{
    // The Wii Speak does nothing until it is sent its firmware, which is not ours to ship.
    FILE *file = fopen("sd:/noods/pmic_firm.bin", "rb");
    if (!file) return false;
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    bool ok = false;
    if (size > 0 && size <= 256 * 1024) {
        if (void *firmware = memalign(32, size)) {
            if (fread(firmware, 1, size, file) == (size_t)size) {
                const s32 ret = WS_Open(firmware, size);
                if (ret == WS_OK) {
                    WS_SetFreq(WS_FREQ_16KHZ);
                    WS_SetSignalProcessing(false);
                    ok = WS_Start() >= 0;
                    if (!ok) WS_Close();
                }
                SYS_Report("[NOODS] MIC Wii Speak open=%d ok=%d\n", (int)ret, (int)ok);
            }
            free(firmware);
        }
    }
    fclose(file);
    if (ok) s_rate = WS_FreqToHz(WS_FREQ_16KHZ);
    return ok;
}

static bool openUsbMic()
{
    um_info info = {};
    const s32 ret = UM_Open(&info);
    bool ok = false;
    if (ret == UM_OK) {
        ok = info.rate > 0 && UM_Start() >= 0;
        if (!ok) UM_Close();
    }
    SYS_Report("[NOODS] MIC USB open=%d ok=%d rate=%u\n", (int)ret, (int)ok, (unsigned)info.rate);
    if (ok) s_rate = info.rate;
    return ok;
}

static sptr searchThread(void *)
{
    State found = NONE;
    if (openWiiSpeak())
        found = WII_SPEAK;
    else if (!s_cancel && openUsbMic())
        found = USB_MIC;
    s_primed = false;
    s_cycleRemainder = 0;
    PPCCompilerBarrier();
    s_state = found;
    return 0;
}

static void joinThread()
{
    if (!s_threadStarted) return;
    KThreadJoin(&s_thread);
    s_threadStarted = false;
}

void open()
{
    if (!Settings::microphone || s_state == SEARCHING || s_state == WII_SPEAK || s_state == USB_MIC) return;
    joinThread(); // an earlier search that found nothing has already finished
    s_cancel = false;
    s_state = SEARCHING;
    WS_SetCancel([]() -> bool { return s_cancel; });
    // Above the emulator thread, or it would never get to run; it mostly waits for USB.
    KThreadPrepare(&s_thread, searchThread, nullptr, s_stack, sizeof(s_stack), 0x4C);
    s_threadStarted = true;
    KThreadResume(&s_thread);
}

void close()
{
    s_cancel = true;
    joinThread();
    const State was = s_state;
    s_state = IDLE;
    while (s_feeding)
        KThreadSleepMs(1);
    if (was == WII_SPEAK) {
        WS_Stop();
        WS_Close();
    } else if (was == USB_MIC) {
        UM_Stop();
        UM_Close();
    }
}

static void feedFrom(Core *core)
{
    const State state = s_state;
    if ((state != WII_SPEAK && state != USB_MIC) || core->gbaMode) return;
    const bool speak = (state == WII_SPEAK);
    auto read = [speak](s16 *dst, u32 count) { return speak ? WS_Read(dst, count) : UM_Read(dst, count); };

    // As many samples as the DS plays through in one frame, carrying the fraction over.
    const u32 step = (60 * FRAME_CYCLES) / s_rate;
    s_cycleRemainder += FRAME_CYCLES;
    u32 count = s_cycleRemainder / step;
    s_cycleRemainder %= step;
    if (count > MAX_FRAME_SAMPLES) count = MAX_FRAME_SAMPLES;

    // Samples arrive in bursts, so keep about two frames in hand. When games run slower than
    // the microphone, the backlog is dropped before the delay gets noticeable.
    u32 waiting = speak ? WS_Available() : UM_Available();
    if (!s_primed && waiting < count * 3) return;
    s_primed = true;
    if (waiting > count * 8) {
        while (waiting > count * 3) {
            const u32 dropped = read(s_samples, count);
            if (!dropped) break;
            waiting -= dropped;
        }
    }
    const u32 got = read(s_samples, count);
    if (got < count) s_primed = false; // ran dry: build the reserve up again
    if (got) core->spi.sendMicData(s_samples, got, s_rate);
}

void feed(Core *core)
{
    s_feeding = true;
    PPCCompilerBarrier();
    feedFrom(core);
    PPCCompilerBarrier();
    s_feeding = false;
}

const char *status()
{
    if (!Settings::microphone) return "Off";
    switch (s_state) {
    case SEARCHING:
        return "Searching";
    case NONE:
        return "None found";
    case WII_SPEAK:
        return "Wii Speak";
    case USB_MIC:
        return "USB";
    default:
        return "On";
    }
}

} // namespace Mic

#else

namespace Mic {
void open() {}
void close() {}
void feed(Core *) {}
const char *status()
{
    return "Off";
}
} // namespace Mic

#endif
