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
#include <algorithm>

extern "C" {
#include <tuxedo/thread.h>
#include <tuxedo/ppc/intrinsics.h>
#include <tuxedo/ppc/clock.h>
}

#include "core.h"

// ---------------------------------------------------------------------------
// Static tables
// ---------------------------------------------------------------------------
const int Spu::indexTable[] = {-1, -1, -1, -1, 2, 4, 6, 8};

const int16_t Spu::adpcmTable[] = {
    0x0007, 0x0008, 0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x000E, 0x0010, 0x0011, 0x0013, 0x0015, 0x0017,
    0x0019, 0x001C, 0x001F, 0x0022, 0x0025, 0x0029, 0x002D, 0x0032, 0x0037, 0x003C, 0x0042, 0x0049, 0x0050,
    0x0058, 0x0061, 0x006B, 0x0076, 0x0082, 0x008F, 0x009D, 0x00AD, 0x00BE, 0x00D1, 0x00E6, 0x00FD, 0x0117,
    0x0133, 0x0151, 0x0173, 0x0198, 0x01C1, 0x01EE, 0x0220, 0x0256, 0x0292, 0x02D4, 0x031C, 0x036C, 0x03C3,
    0x0424, 0x048E, 0x0502, 0x0583, 0x0610, 0x06AB, 0x0756, 0x0812, 0x08E0, 0x09C3, 0x0ABD, 0x0BD0, 0x0CFF,
    0x0E4C, 0x0FBA, 0x114C, 0x1307, 0x14EE, 0x1706, 0x1954, 0x1BDC, 0x1EA5, 0x21B6, 0x2515, 0x28CA, 0x2CDF,
    0x315B, 0x364B, 0x3BB9, 0x41B2, 0x4844, 0x4F7E, 0x5771, 0x602F, 0x69CE, 0x7462, 0x7FFF};

// ---------------------------------------------------------------------------
// Constructor / Destructor
// ---------------------------------------------------------------------------
Spu::Spu(Core *core) : core(core)
{
    ringWrite = 0;
    ringRead = 0;
    lastPopSample = 0;
    memset(ringBuf, 0, sizeof(ringBuf));
    memset(&waitQueue1, 0, sizeof(waitQueue1));
    memset(&waitQueue2, 0, sizeof(waitQueue2));
}

Spu::~Spu()
{
    // buffers[] are inline arrays — nothing to free.
}

// ---------------------------------------------------------------------------
// saveState
// ---------------------------------------------------------------------------
void Spu::saveState(FILE *file)
{
    if (!core->gbaMode) syncNdsSpu();
    fwrite(&gbaFrameSequencer, sizeof(gbaFrameSequencer), 1, file);
    fwrite(gbaSoundTimers, sizeof(int32_t), 4, file);
    fwrite(gbaEnvelopes, sizeof(int8_t), 3, file);
    fwrite(gbaEnvTimers, sizeof(int8_t), 3, file);
    fwrite(&gbaSweepTimer, sizeof(gbaSweepTimer), 1, file);
    fwrite(&gbaWaveDigit, sizeof(gbaWaveDigit), 1, file);
    fwrite(&gbaNoiseValue, sizeof(gbaNoiseValue), 1, file);
    fwrite(gbaWaveRam, sizeof(gbaWaveRam), 1, file);
    fwrite(&gbaSampleA, sizeof(gbaSampleA), 1, file);
    fwrite(&gbaSampleB, sizeof(gbaSampleB), 1, file);
    fwrite(&enabled, sizeof(enabled), 1, file);

    fwrite(adpcmValue, sizeof(int32_t), 16, file);
    fwrite(adpcmLoopValue, sizeof(int32_t), 16, file);
    fwrite(adpcmIndex, sizeof(int8_t), 16, file);
    fwrite(adpcmLoopIndex, sizeof(int8_t), 16, file);
    fwrite(adpcmToggle, sizeof(bool), 16, file);

    fwrite(dutyCycles, sizeof(uint8_t), 6, file);
    fwrite(noiseValues, sizeof(uint16_t), 2, file);
    fwrite(soundCurrent, sizeof(uint32_t), 16, file);
    fwrite(soundTimers, sizeof(uint16_t), 16, file);
    fwrite(sndCapCurrent, sizeof(uint32_t), 2, file);
    fwrite(sndCapTimers, sizeof(uint16_t), 2, file);

    fwrite(gbaSoundCntL, sizeof(uint8_t), 2, file);
    fwrite(gbaSoundCntH, sizeof(uint16_t), 4, file);
    fwrite(gbaSoundCntX, sizeof(uint16_t), 4, file);
    fwrite(&gbaMainSoundCntL, sizeof(gbaMainSoundCntL), 1, file);
    fwrite(&gbaMainSoundCntH, sizeof(gbaMainSoundCntH), 1, file);
    fwrite(&gbaMainSoundCntX, sizeof(gbaMainSoundCntX), 1, file);
    fwrite(&gbaSoundBias, sizeof(gbaSoundBias), 1, file);

    fwrite(soundCnt, sizeof(uint32_t), 16, file);
    fwrite(soundSad, sizeof(uint32_t), 16, file);
    fwrite(soundTmr, sizeof(uint16_t), 16, file);
    fwrite(soundPnt, sizeof(uint16_t), 16, file);
    fwrite(soundLen, sizeof(uint32_t), 16, file);
    fwrite(&mainSoundCnt, sizeof(mainSoundCnt), 1, file);
    fwrite(&soundBias, sizeof(soundBias), 1, file);
    fwrite(sndCapCnt, sizeof(uint8_t), 2, file);
    fwrite(sndCapDad, sizeof(uint32_t), 2, file);
    fwrite(sndCapLen, sizeof(uint16_t), 2, file);

    for (int i = 0; i < 2; i++) {
        uint32_t count = (uint32_t)gbaFifos[i].size();
        fwrite(&count, sizeof(count), 1, file);
        for (uint32_t j = 0; j < count; j++)
            fwrite(&gbaFifos[i][j], sizeof(int8_t), 1, file);
    }
}

// ---------------------------------------------------------------------------
// loadState
// ---------------------------------------------------------------------------
void Spu::loadState(FILE *file)
{
    fread(&gbaFrameSequencer, sizeof(gbaFrameSequencer), 1, file);
    fread(gbaSoundTimers, sizeof(int32_t), 4, file);
    fread(gbaEnvelopes, sizeof(int8_t), 3, file);
    fread(gbaEnvTimers, sizeof(int8_t), 3, file);
    fread(&gbaSweepTimer, sizeof(gbaSweepTimer), 1, file);
    fread(&gbaWaveDigit, sizeof(gbaWaveDigit), 1, file);
    fread(&gbaNoiseValue, sizeof(gbaNoiseValue), 1, file);
    fread(gbaWaveRam, sizeof(gbaWaveRam), 1, file);
    fread(&gbaSampleA, sizeof(gbaSampleA), 1, file);
    fread(&gbaSampleB, sizeof(gbaSampleB), 1, file);
    fread(&enabled, sizeof(enabled), 1, file);

    fread(adpcmValue, sizeof(int32_t), 16, file);
    fread(adpcmLoopValue, sizeof(int32_t), 16, file);
    fread(adpcmIndex, sizeof(int8_t), 16, file);
    fread(adpcmLoopIndex, sizeof(int8_t), 16, file);
    fread(adpcmToggle, sizeof(bool), 16, file);

    fread(dutyCycles, sizeof(uint8_t), 6, file);
    fread(noiseValues, sizeof(uint16_t), 2, file);
    fread(soundCurrent, sizeof(uint32_t), 16, file);
    fread(soundTimers, sizeof(uint16_t), 16, file);
    fread(sndCapCurrent, sizeof(uint32_t), 2, file);
    fread(sndCapTimers, sizeof(uint16_t), 2, file);

    fread(gbaSoundCntL, sizeof(uint8_t), 2, file);
    fread(gbaSoundCntH, sizeof(uint16_t), 4, file);
    fread(gbaSoundCntX, sizeof(uint16_t), 4, file);
    fread(&gbaMainSoundCntL, sizeof(gbaMainSoundCntL), 1, file);
    fread(&gbaMainSoundCntH, sizeof(gbaMainSoundCntH), 1, file);
    fread(&gbaMainSoundCntX, sizeof(gbaMainSoundCntX), 1, file);
    fread(&gbaSoundBias, sizeof(gbaSoundBias), 1, file);

    fread(soundCnt, sizeof(uint32_t), 16, file);
    fread(soundSad, sizeof(uint32_t), 16, file);
    fread(soundTmr, sizeof(uint16_t), 16, file);
    fread(soundPnt, sizeof(uint16_t), 16, file);
    fread(soundLen, sizeof(uint32_t), 16, file);
    fread(&mainSoundCnt, sizeof(mainSoundCnt), 1, file);
    fread(&soundBias, sizeof(soundBias), 1, file);
    fread(sndCapCnt, sizeof(uint8_t), 2, file);
    fread(sndCapDad, sizeof(uint32_t), 2, file);
    fread(sndCapLen, sizeof(uint16_t), 2, file);

    for (int i = 0; i < 2; i++) {
        gbaFifos[i].clear();
        uint32_t count = 0;
        fread(&count, sizeof(count), 1, file);
        for (uint32_t j = 0; j < count; j++) {
            int8_t value = 0;
            fread(&value, sizeof(value), 1, file);
            gbaFifos[i].push_back(value);
        }
    }

    // Restore the ring buffer to a clean state so drainSamples() does not
    // serve stale pre-load data.
    PPCIrqState st = PPCIrqLockByMsr();
    memset(ringBuf, 0, sizeof(ringBuf));
    ringWrite = 0;
    ringRead = 0;
    lastPopSample = 0;
    PPCIrqUnlockByMsr(st);
    ndsBatchStartCycle = 0;
    ndsBatchCount = 1;
    spuSilentBatch = 1;
}

// ---------------------------------------------------------------------------
// getSamples
//
// Called from the audio thread.
// dst  : caller-owned buffer, must hold at least `count` uint32_t words.
// count: number of stereo sample pairs requested (≤ SPU_BUF_FRAMES).
//
// Each word is packed:  bits 15..0  = left  (int16_t)
//                       bits 31..16 = right (int16_t)
//
// Returns true  → dst filled with fresh emulator audio.
// Returns false → dst filled with the last known sample repeated (silence).
// ---------------------------------------------------------------------------
int Spu::drainSamples(uint32_t *dst, int maxCount, uint32_t *availAfter, int minCount)
{
    if (maxCount <= 0) {
        if (availAfter) *availAfter = ringWrite - ringRead;
        return 0;
    }

    uint32_t n = 0;
    {
        PPCIrqState st = PPCIrqLockByMsr();
        uint32_t rd = ringRead;
        uint32_t avail = ringWrite - rd;
        if (avail >= (uint32_t)minCount) {
            n = (avail < (uint32_t)maxCount) ? avail : (uint32_t)maxCount;
            for (uint32_t i = 0; i < n; i++)
                dst[i] = ringBuf[(rd + i) & SPU_RING_MASK];
            if (n > 0) {
                ringRead = rd + n;
                lastPopSample = dst[n - 1];
            }
        }
        if (availAfter) *availAfter = avail - n;
        PPCIrqUnlockByMsr(st);
    }

    if (n > 0 && Settings::fpsLimiter == 1) KThrQueueUnblockAllByValue(&waitQueue1, 1);

    return (int)n;
}

bool Spu::getSamples(uint32_t *dst, int count)
{
    if (count <= 0) return false;
    int got = drainSamples(dst, count, nullptr, count);
    if (got == 0) {
        uint32_t hold = lastPopSample;
        for (int i = 0; i < count; i++)
            dst[i] = hold;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// pushSample
//
// Called from the emulator thread (runSample / runGbaSample).
// Enqueues one packed stereo sample into the 4096-sample ring buffer and
// applies back-pressure only if the ring exceeds SPU_TARGET_LATENCY (~62 ms).
// ---------------------------------------------------------------------------
void Spu::pushSample(int16_t sampleLeft, int16_t sampleRight)
{
    // v1.76: when audio emulation is off, do not enqueue or throttle — previously
    // the ring filled (audio thread never drains) and fpsLimiter==1 caused
    // 30 ms stalls per sample, dropping displayed FPS to 0 after ~62 ms.
    if (!Settings::emulateAudio) return;

    const uint32_t packed = ((uint32_t)(uint16_t)sampleRight << 16) | ((uint32_t)(uint16_t)sampleLeft & 0xFFFF);

    extern volatile bool g_wiiAudioHardwareActive;
    if ((Settings::fpsLimiter == 1 && g_wiiAudioHardwareActive) || Settings::fpsLimiter == 2) {
        if ((ringWrite - ringRead) >= SPU_TARGET_LATENCY) {
            u64 start = PPCGetTickCount();
            u64 timeout = PPCUsToTicks(Settings::fpsLimiter == 2 ? 1000000 : 30000);
            while ((ringWrite - ringRead) >= SPU_TARGET_LATENCY) {
                if (PPCGetTickCount() - start > timeout) break;
                KThreadSleepUs(250);
            }
        }
    }

    PPCIrqState st = PPCIrqLockByMsr();
    uint32_t wr = ringWrite;
    if ((wr - ringRead) >= SPU_RING_SIZE) ringRead = wr - (SPU_RING_SIZE - 1);
    ringBuf[wr & SPU_RING_MASK] = packed;
    ringWrite = wr + 1;
    PPCIrqUnlockByMsr(st);
}

void Spu::pushSamplesBatch(const uint32_t *packed, uint32_t count)
{
    if (!Settings::emulateAudio || count == 0) return;

    extern volatile bool g_wiiAudioHardwareActive;
    if ((Settings::fpsLimiter == 1 && g_wiiAudioHardwareActive) || Settings::fpsLimiter == 2) {
        if ((ringWrite - ringRead) >= SPU_TARGET_LATENCY) {
            u64 start = PPCGetTickCount();
            u64 timeout = PPCUsToTicks(Settings::fpsLimiter == 2 ? 1000000 : 30000);
            while ((ringWrite - ringRead) >= SPU_TARGET_LATENCY) {
                if (PPCGetTickCount() - start > timeout) break;
                KThreadSleepUs(250);
            }
        }
    }

    PPCIrqState st = PPCIrqLockByMsr();
    uint32_t wr = ringWrite;
    if ((wr + count - ringRead) >= SPU_RING_SIZE) ringRead = (wr + count) - (SPU_RING_SIZE - 1u);
    for (uint32_t i = 0; i < count; ++i)
        ringBuf[(wr + i) & SPU_RING_MASK] = packed[i];
    ringWrite = wr + count;
    PPCIrqUnlockByMsr(st);
}

// ---------------------------------------------------------------------------
// runGbaSample
//
// Scheduled every 512 GBA cycles (≈ 32768 Hz).
// Mixes all four legacy GBA sound channels plus the two DMA FIFOs and
// calls pushSample() with the result.
// ---------------------------------------------------------------------------
void Spu::wakeSpuSchedule()
{
    if (spuSilentBatch <= 1) return;
    const SchedTask targetTask = core->gbaMode ? GBA_SPU_SAMPLE : NDS_SPU_SAMPLE;
    const uint32_t step = core->gbaMode ? 512u : 1024u;
    const uint32_t shift = core->gbaMode ? 9u : 10u;

    for (size_t idx = 0; idx < core->events.size(); idx++) {
        if (core->events[idx].task == targetTask) {
            core->events.eraseAt(idx);
            uint32_t elapsed = (core->globalCycles >= spuSilentNextCycle - spuSilentBatch * step)
                                   ? (core->globalCycles - (spuSilentNextCycle - spuSilentBatch * step))
                                   : 0u;
            uint32_t done = std::min<uint32_t>(spuSilentBatch - 1u, elapsed >> shift);
            int16_t dc = 0;
            if (Settings::emulateAudio) {
                if (core->gbaMode) {
                    int32_t bias = gbaSoundBias & 0x3FF;
                    dc = (int16_t)((std::max(0, std::min(0x3FF, bias)) - 0x200) << 6);
                } else if (Settings::audio16Bit) {
                    dc = (int16_t)(std::max(0, std::min<int32_t>(0xFFFF, soundBias << 6)) - 0x8000);
                } else {
                    dc = (int16_t)((std::max(0, std::min<int32_t>(0x3FF, soundBias)) - 0x200) << 6);
                }
            }
            for (uint32_t k = 0; k < done; k++)
                pushSample(dc, dc);
            uint32_t base = spuSilentNextCycle - spuSilentBatch * step;
            uint32_t nextCyc = base + (done + 1u) * step;
            uint32_t delta = (nextCyc > core->globalCycles) ? (nextCyc - core->globalCycles) : 1u;
            spuSilentBatch = 1;
            core->schedule(targetTask, delta);
            return;
        }
    }
    spuSilentBatch = 1;
}

void Spu::runGbaSample()
{
    if (!Settings::emulateAudio || !(gbaMainSoundCntX & BIT(7))) {
        const uint32_t prevBatch = spuSilentBatch;
        spuSilentBatch = 32;
        spuSilentNextCycle = core->globalCycles + 32u * 512u;
        core->schedule(GBA_SPU_SAMPLE, 32u * 512u);

        if (Settings::emulateAudio) {
            int32_t bias = gbaSoundBias & 0x3FF;
            int16_t dc = (int16_t)((std::max(0, std::min(0x3FF, bias)) - 0x200) << 6);
            for (uint32_t k = 0; k < prevBatch; k++)
                pushSample(dc, dc);
        }
        return;
    }

    spuSilentBatch = 1;
    // Reschedule immediately so the next sample fires on time.
    core->schedule(GBA_SPU_SAMPLE, 512);

    int32_t sampleLeft = 0;
    int32_t sampleRight = 0;

    // Only mix when the master sound enable bit is set.
    if (gbaMainSoundCntX & BIT(7)) {
        int32_t data[4] = {};

        // ---- Channels 0 and 1: Square-wave with envelope and optional sweep ----
        for (int i = 0; i < 2; i++) {
            if (!(gbaMainSoundCntX & BIT(i))) continue;

            // Sweep (channel 0 only).
            if (i == 0 && gbaFrameSequencer % 256 == 128 && (gbaSoundCntL[0] & 0x70) && --gbaSweepTimer <= 0) {
                uint16_t freq = gbaSoundCntX[0] & 0x07FF;
                int shift = gbaSoundCntL[0] & 0x07;
                int delta = freq >> shift;
                if (gbaSoundCntL[0] & BIT(3)) delta = -delta;

                freq += delta;

                if (freq < 0x800) {
                    gbaSoundCntX[0] = (gbaSoundCntX[0] & ~0x07FF) | freq;
                    gbaSweepTimer = (gbaSoundCntL[0] & 0x70) >> 4;
                } else {
                    // Overflow → silence this channel.
                    gbaMainSoundCntX &= ~BIT(0);
                    continue;
                }
            }

            // Advance the frequency timer (counts up from 0; overflows at 2048).
            gbaSoundTimers[i] -= 4;
            while (gbaSoundTimers[i] <= 0)
                gbaSoundTimers[i] += 2048 - (gbaSoundCntX[i] & 0x07FF);

            // Duty cycle threshold (in timer ticks above zero).
            int period = 2048 - (gbaSoundCntX[i] & 0x07FF);
            int duty;
            switch ((gbaSoundCntH[i] & 0x00C0) >> 6) {
            case 0:
                duty = period * 7 / 8;
                break;
            case 1:
                duty = period * 6 / 8;
                break;
            case 2:
                duty = period * 4 / 8;
                break;
            case 3:
                duty = period * 2 / 8;
                break;
            default:
                duty = 0;
                break;
            }

            data[i] = (gbaSoundTimers[i] < duty) ? -0x80 : 0x80;

            // Length counter.
            if (gbaFrameSequencer % 128 == 0 && (gbaSoundCntX[i] & BIT(14)) && (gbaSoundCntH[i] & 0x003F)) {
                gbaSoundCntH[i] = (gbaSoundCntH[i] & ~0x003F) | ((gbaSoundCntH[i] & 0x003F) - 1);
                if ((gbaSoundCntH[i] & 0x003F) == 0) gbaMainSoundCntX &= ~BIT(i);
            }

            // Volume envelope (ticks at frame-sequencer step 448).
            if (gbaFrameSequencer == 448 && --gbaEnvTimers[i] <= 0) {
                if (gbaEnvTimers[i] == 0) {
                    if ((gbaSoundCntH[i] & BIT(11)) && gbaEnvelopes[i] < 15)
                        gbaEnvelopes[i]++;
                    else if (!(gbaSoundCntH[i] & BIT(11)) && gbaEnvelopes[i] > 0)
                        gbaEnvelopes[i]--;
                } else {
                    // Reload envelope volume from initial-volume field.
                    gbaEnvelopes[i] = (gbaSoundCntH[i] & 0xF000) >> 12;
                }
                gbaEnvTimers[i] = (gbaSoundCntH[i] & 0x0700) >> 8;
            }

            data[i] = data[i] * gbaEnvelopes[i] / 15;
        }

        // ---- Channel 2: Wave ----
        if ((gbaMainSoundCntX & BIT(2)) && (gbaSoundCntL[1] & BIT(7))) {
            gbaSoundTimers[2] -= 64;
            while (gbaSoundTimers[2] <= 0) {
                gbaSoundTimers[2] += 2048 - (gbaSoundCntX[2] & 0x07FF);
                gbaWaveDigit = (gbaWaveDigit + 1) % 64;
            }

            // Select which wave-RAM bank to read from.
            int bank = (gbaSoundCntL[1] & BIT(6)) >> 6;
            if ((gbaSoundCntL[1] & BIT(5)) && gbaWaveDigit >= 32) bank = !bank;

            // Each byte in wave-RAM holds two 4-bit samples.
            data[2] = gbaWaveRam[bank][(gbaWaveDigit % 32) / 2];
            if (gbaWaveDigit & 1)
                data[2] &= 0x0F;
            else
                data[2] >>= 4;

            // Length counter.
            if (gbaFrameSequencer % 128 == 0 && (gbaSoundCntX[2] & BIT(14)) && (gbaSoundCntH[2] & 0x00FF)) {
                gbaSoundCntH[2] = (gbaSoundCntH[2] & ~0x00FF) | ((gbaSoundCntH[2] & 0x00FF) - 1);
                if ((gbaSoundCntH[2] & 0x00FF) == 0) gbaMainSoundCntX &= ~BIT(2);
            }

            // Volume shift.
            switch ((gbaSoundCntH[2] & 0xE000) >> 13) {
            case 0:
                data[2] >>= 4;
                break; // mute
            case 1:
                data[2] >>= 0;
                break; // 100 %
            case 2:
                data[2] >>= 1;
                break; //  50 %
            case 3:
                data[2] >>= 2;
                break; //  25 %
            default:
                data[2] = data[2] * 3 / 4;
                break; // 75 %
            }

            // Scale to same range as the square channels.
            data[2] = data[2] * 0x100 / 0xF;
        }

        // ---- Channel 3: Noise ----
        if (gbaMainSoundCntX & BIT(3)) {
            gbaSoundTimers[3] -= 16;
            while (gbaSoundTimers[3] <= 0) {
                int divisor = (gbaSoundCntX[3] & 0x0007) * 16;
                if (divisor == 0) divisor = 8;
                gbaSoundTimers[3] += divisor << ((gbaSoundCntX[3] & 0x00F0) >> 4);

                // LFSR step.
                gbaNoiseValue &= ~BIT(15);
                if (gbaNoiseValue & BIT(0)) {
                    uint16_t xorMask = (gbaSoundCntH[3] & BIT(3)) ? 0x60 : 0x6000;
                    gbaNoiseValue = (uint16_t)(BIT(15) | ((gbaNoiseValue >> 1) ^ xorMask));
                } else {
                    gbaNoiseValue >>= 1;
                }
            }

            data[3] = (gbaNoiseValue & BIT(15)) ? 0x80 : -0x80;

            // Length counter.
            if (gbaFrameSequencer % 128 == 0 && (gbaSoundCntX[3] & BIT(14)) && (gbaSoundCntH[3] & 0x003F)) {
                gbaSoundCntH[3] = (gbaSoundCntH[3] & ~0x003F) | ((gbaSoundCntH[3] & 0x003F) - 1);
                if ((gbaSoundCntH[3] & 0x003F) == 0) gbaMainSoundCntX &= ~BIT(3);
            }

            // Volume envelope (shares gbaEnvelopes[2] and gbaEnvTimers[2]).
            if (gbaFrameSequencer == 448 && --gbaEnvTimers[2] <= 0) {
                if (gbaEnvTimers[2] == 0) {
                    if ((gbaSoundCntH[3] & BIT(11)) && gbaEnvelopes[2] < 15)
                        gbaEnvelopes[2]++;
                    else if (!(gbaSoundCntH[3] & BIT(11)) && gbaEnvelopes[2] > 0)
                        gbaEnvelopes[2]--;
                } else {
                    gbaEnvelopes[2] = (gbaSoundCntH[3] & 0xF000) >> 12;
                }
                gbaEnvTimers[2] = (gbaSoundCntH[3] & 0x0700) >> 8;
            }

            data[3] = data[3] * gbaEnvelopes[2] / 15;
        }

        // ---- Mix legacy channels into left/right ----
        for (int i = 0; i < 4; i++) {
            // Master volume shift for legacy channels.
            switch (gbaMainSoundCntH & 0x0003) {
            case 0:
                data[i] >>= 2;
                break; // 25 %
            case 1:
                data[i] >>= 1;
                break; // 50 %
            case 2:
                data[i] >>= 0;
                break; // 100 %
                // case 3: prohibited by hardware — leave as-is
            }

            if (gbaMainSoundCntL & BIT(12 + i)) sampleLeft += data[i] * ((gbaMainSoundCntL & 0x0070) >> 4) / 7;
            if (gbaMainSoundCntL & BIT(8 + i)) sampleRight += data[i] * (gbaMainSoundCntL & 0x0007) / 7;
        }

        // ---- Mix DMA FIFO A ----
        if (gbaMainSoundCntH & BIT(9)) sampleLeft += gbaSampleA << ((gbaMainSoundCntH & BIT(2)) ? 2 : 1);
        if (gbaMainSoundCntH & BIT(8)) sampleRight += gbaSampleA << ((gbaMainSoundCntH & BIT(2)) ? 2 : 1);

        // ---- Mix DMA FIFO B ----
        if (gbaMainSoundCntH & BIT(13)) sampleLeft += gbaSampleB << ((gbaMainSoundCntH & BIT(3)) ? 2 : 1);
        if (gbaMainSoundCntH & BIT(12)) sampleRight += gbaSampleB << ((gbaMainSoundCntH & BIT(3)) ? 2 : 1);

        // Advance the frame sequencer (0–511).
        gbaFrameSequencer = (gbaFrameSequencer + 1) % 512;
    }

    // Apply bias, clamp to 10-bit range, then scale to 16-bit.
    int32_t bias = gbaSoundBias & 0x3FF;
    sampleLeft = (std::max(0, std::min(0x3FF, sampleLeft + bias)) - 0x200) << 6;
    sampleRight = (std::max(0, std::min(0x3FF, sampleRight + bias)) - 0x200) << 6;

    pushSample((int16_t)sampleLeft, (int16_t)sampleRight);
}

// ---------------------------------------------------------------------------
// runSample
//
// Scheduled every 1024 ARM7 cycles (512 * 2) → 32768 Hz.
// Mixes all 16 NDS SPU channels, runs the two capture units, applies master
// volume and bias, and calls pushSample() with the final stereo pair.
// ---------------------------------------------------------------------------
static FORCE_INLINE uint8_t spuRead8(Core *core, uint32_t addr)
{
    if (uint8_t *page = core->memory.readMap7[addr >> 12]) return page[addr & 0xFFFu];
    return core->memory.read<uint8_t>(1, addr);
}

static FORCE_INLINE uint16_t spuRead16(Core *core, uint32_t addr)
{
    if (uint8_t *page = core->memory.readMap7[addr >> 12]) {
        const uint8_t *p = page + (addr & 0xFFEu);
#ifdef ENDIAN_BIG
        if (((uintptr_t)p & 1u) == 0) {
            uint16_t raw;
            __builtin_memcpy(&raw, p, 2);
            return __builtin_bswap16(raw);
        }
#endif
        return (uint16_t)(p[0] | (p[1] << 8));
    }
    return core->memory.read<uint16_t>(1, addr);
}

static constexpr uint32_t NDS_SPU_BATCH_SIZE = 64u;

void Spu::syncNdsSpu()
{
    if (core->gbaMode || ndsBatchCount <= 1u) return;
    const uint32_t now = core->globalCycles;
    const uint32_t elapsed = (now >= ndsBatchStartCycle) ? (now - ndsBatchStartCycle) : 0u;
    const uint32_t due = std::min<uint32_t>(ndsBatchCount - 1u, elapsed >> 10);
    if (due == 0) return;

    if (!Settings::emulateAudio || (!enabled && !(sndCapCnt[0] & BIT(7)) && !(sndCapCnt[1] & BIT(7)))) {
        if (Settings::emulateAudio) {
            int16_t dc = Settings::audio16Bit
                             ? (int16_t)(std::max(0, std::min<int32_t>(0xFFFF, soundBias << 6)) - 0x8000)
                             : (int16_t)((std::max(0, std::min<int32_t>(0x3FF, soundBias)) - 0x200) << 6);
            uint32_t packed = ((uint32_t)(uint16_t)dc << 16) | ((uint32_t)(uint16_t)dc & 0xFFFFu);
            uint32_t buf[NDS_SPU_BATCH_SIZE];
            for (uint32_t k = 0; k < due; ++k)
                buf[k] = packed;
            pushSamplesBatch(buf, due);
        }
    } else if ((sndCapCnt[0] | sndCapCnt[1]) & BIT(7)) {
        mixNdsSamplesWithCapture(due);
    } else {
        mixNdsSamples(due);
    }

    ndsBatchStartCycle += due << 10;
    ndsBatchCount -= due;
}

void Spu::wakeNdsSpu()
{
    if (core->gbaMode || ndsBatchCount <= 1u) return;
    syncNdsSpu();
    if (ndsBatchCount <= 1u) return;

    for (size_t idx = 0; idx < core->events.size(); idx++) {
        if (core->events[idx].task == NDS_SPU_SAMPLE) {
            core->events.eraseAt(idx);
            const uint32_t nextCyc = ndsBatchStartCycle + 1024u;
            const uint32_t delta = (nextCyc > core->globalCycles) ? (nextCyc - core->globalCycles) : 1u;
            ndsBatchCount = 1u;
            core->schedule(NDS_SPU_SAMPLE, delta);
            return;
        }
    }
    ndsBatchCount = 1u;
}

void Spu::mixNdsSamples(uint32_t count)
{
    mixNdsSamplesCore(count, false);
}

void Spu::mixNdsSamplesCore(uint32_t count, bool withCapture)
{
    int32_t mixL[NDS_SPU_BATCH_SIZE];
    int32_t mixR[NDS_SPU_BATCH_SIZE];
    int32_t ch1L[NDS_SPU_BATCH_SIZE];
    int32_t ch1R[NDS_SPU_BATCH_SIZE];
    int32_t ch3L[NDS_SPU_BATCH_SIZE];
    int32_t ch3R[NDS_SPU_BATCH_SIZE];

    memset(mixL, 0, count * sizeof(int32_t));
    memset(mixR, 0, count * sizeof(int32_t));

    const uint32_t outSelL = (mainSoundCnt & 0x0300u) >> 8;
    const uint32_t outSelR = (mainSoundCnt & 0x0C00u) >> 10;
    const bool needCh1 = (outSelL == 1 || outSelL == 3 || outSelR == 1 || outSelR == 3);
    const bool needCh3 = (outSelL == 2 || outSelL == 3 || outSelR == 2 || outSelR == 3);
    if (needCh1) {
        memset(ch1L, 0, count * sizeof(int32_t));
        memset(ch1R, 0, count * sizeof(int32_t));
    }
    if (needCh3) {
        memset(ch3L, 0, count * sizeof(int32_t));
        memset(ch3R, 0, count * sizeof(int32_t));
    }

    uint8_t **const readMap7 = core->memory.readMap7;

    // Channel-outer, run-length inner: hoist per-channel register decode, combined
    // volume*pan gains, ADPCM/PSG state, and 4 KiB page lookups across the batch,
    // and emit contiguous constant-sample runs between timer overflows.
    for (uint32_t mask = enabled; mask; mask &= mask - 1) {
        const int i = __builtin_ctz(mask);
        const uint32_t cnt = soundCnt[i];
        const uint8_t format = (cnt >> 29) & 0x3;
        const bool isLoop = (((cnt >> 27) & 0x3) == 1);
        const uint16_t tmr = soundTmr[i];
        const uint32_t loopAddr = soundSad[i] + soundPnt[i] * 4u;
        const uint32_t endAddr = loopAddr + soundLen[i] * 4u;

        int divShift = (cnt >> 8) & 0x3;
        if (divShift == 3) divShift = 4;
        const int k = 4 - divShift;
        const int32_t roundBias = 127 >> k;
        const int panShift = 6 + divShift;

        int mulFactor = cnt & 0x7F;
        if (mulFactor == 127) mulFactor = 128;
        int pan = (cnt >> 16) & 0x7F;
        if (pan == 127) pan = 128;
        const int32_t gainL = mulFactor * (128 - pan);
        const int32_t gainR = mulFactor * pan;

        const bool skipMixer = ((i == 1 && (mainSoundCnt & BIT(12))) || (i == 3 && (mainSoundCnt & BIT(13))));
        const bool recordCh1 = (i == 1 && needCh1);
        const bool recordCh3 = (i == 3 && needCh3);
        const bool fastMixOnly = (!recordCh1 && !recordCh3 && !skipMixer);
        const bool silentGain = (mulFactor == 0 && !recordCh1 && !recordCh3);

        uint16_t timer = soundTimers[i];
        uint32_t curAddr = soundCurrent[i];
        uint32_t cachedPageIdx = curAddr >> 12;
        uint8_t *cachedPage = readMap7[cachedPageIdx];

        auto read8Fast = [&](uint32_t addr) __attribute__((always_inline)) -> uint8_t {
            const uint32_t pIdx = addr >> 12;
            if (__builtin_expect(pIdx != cachedPageIdx, 0)) {
                cachedPageIdx = pIdx;
                cachedPage = readMap7[pIdx];
            }
            if (__builtin_expect(cachedPage != nullptr, 1)) return cachedPage[addr & 0xFFFu];
            return core->memory.read<uint8_t>(1, addr);
        };

        auto read16Fast = [&](uint32_t addr) __attribute__((always_inline)) -> uint16_t {
            const uint32_t pIdx = addr >> 12;
            if (__builtin_expect(pIdx != cachedPageIdx, 0)) {
                cachedPageIdx = pIdx;
                cachedPage = readMap7[pIdx];
            }
            if (__builtin_expect(cachedPage != nullptr, 1)) {
                const uint8_t *p = cachedPage + (addr & 0xFFEu);
#ifdef ENDIAN_BIG
                if (((uintptr_t)p & 1u) == 0) {
                    uint16_t raw;
                    __builtin_memcpy(&raw, p, 2);
                    return __builtin_bswap16(raw);
                }
#endif
                return (uint16_t)(p[0] | (p[1] << 8));
            }
            return core->memory.read<uint16_t>(1, addr);
        };

        auto emitRun = [&](uint32_t sStart, uint32_t sEnd, int32_t dL, int32_t dR) __attribute__((always_inline)) {
            if (silentGain) return;
            if (fastMixOnly) {
                for (uint32_t s = sStart; s < sEnd; ++s) {
                    mixL[s] += dL;
                    mixR[s] += dR;
                }
            } else {
                for (uint32_t s = sStart; s < sEnd; ++s) {
                    if (recordCh1) {
                        ch1L[s] = dL;
                        ch1R[s] = dR;
                    } else if (recordCh3) {
                        ch3L[s] = dL;
                        ch3R[s] = dR;
                    }
                    if (!skipMixer) {
                        mixL[s] += dL;
                        mixR[s] += dR;
                    }
                }
            }
        };

        if (format == 2) {
            int32_t aVal = adpcmValue[i];
            int8_t aIdx = adpcmIndex[i];
            bool aTog = adpcmToggle[i];
            int32_t aLoopVal = adpcmLoopValue[i];
            int8_t aLoopIdx = adpcmLoopIndex[i];
            uint8_t curByte = 0;
            bool hasCurByte = false;

            int32_t prodL = aVal * gainL;
            int32_t prodR = aVal * gainR;
            int32_t dataLeft = (prodL + ((prodL >> 31) & roundBias)) >> panShift;
            int32_t dataRight = (prodR + ((prodR >> 31) & roundBias)) >> panShift;

            uint32_t s = 0;
            while (s < count) {
                const uint32_t run = ((0x10000u - (uint32_t)timer) + 511u) >> 9;
                const uint32_t rem = count - s;
                if (run > rem) {
                    emitRun(s, count, dataLeft, dataRight);
                    timer = (uint16_t)(timer + (rem << 9));
                    break;
                }
                emitRun(s, s + run, dataLeft, dataRight);
                s += run;
                timer = (uint16_t)(timer + (run << 9));

                bool overflow;
                bool stopped = false;
                do {
                    timer += tmr;
                    overflow = (timer < tmr);

                    uint8_t nibble;
                    if (!aTog) {
                        if (__builtin_expect(curAddr == loopAddr, 0)) {
                            aLoopVal = aVal;
                            aLoopIdx = aIdx;
                        }
                        curByte = read8Fast(curAddr);
                        hasCurByte = true;
                        nibble = curByte & 0x0F;
                        aTog = true;
                    } else {
                        if (__builtin_expect(!hasCurByte, 0)) {
                            curByte = read8Fast(curAddr);
                        }
                        nibble = curByte >> 4;
                        aTog = false;
                        hasCurByte = false;
                        curAddr++;
                    }
                    const int32_t step = adpcmTable[aIdx];
                    int32_t diff = step >> 3;
                    if (nibble & 1) diff += step >> 2;
                    if (nibble & 2) diff += step >> 1;
                    if (nibble & 4) diff += step;
                    if (nibble & 8) {
                        aVal -= diff;
                        if (aVal < -0x7FFF) aVal = -0x7FFF;
                    } else {
                        aVal += diff;
                        if (aVal > 0x7FFF) aVal = 0x7FFF;
                    }
                    int32_t idx = aIdx + indexTable[nibble & 0x7];
                    if (idx < 0) idx = 0;
                    if (idx > 88) idx = 88;
                    aIdx = (int8_t)idx;

                    if (__builtin_expect(curAddr >= endAddr, 0)) {
                        if (isLoop) {
                            curAddr = loopAddr;
                            aVal = aLoopVal;
                            aIdx = aLoopIdx;
                            aTog = false;
                            hasCurByte = false;
                        } else {
                            soundCnt[i] &= ~BIT(31);
                            enabled &= ~BIT(i);
                            stopped = true;
                            break;
                        }
                    }
                } while (overflow);

                if (stopped) break;

                prodL = aVal * gainL;
                prodR = aVal * gainR;
                dataLeft = (prodL + ((prodL >> 31) & roundBias)) >> panShift;
                dataRight = (prodR + ((prodR >> 31) & roundBias)) >> panShift;
            }

            adpcmValue[i] = aVal;
            adpcmIndex[i] = aIdx;
            adpcmToggle[i] = aTog;
            adpcmLoopValue[i] = aLoopVal;
            adpcmLoopIndex[i] = aLoopIdx;
        } else if (format == 1) {
            int32_t data = (int16_t)read16Fast(curAddr);
            int32_t prodL = data * gainL;
            int32_t prodR = data * gainR;
            int32_t dataLeft = (prodL + ((prodL >> 31) & roundBias)) >> panShift;
            int32_t dataRight = (prodR + ((prodR >> 31) & roundBias)) >> panShift;

            uint32_t s = 0;
            while (s < count) {
                const uint32_t run = ((0x10000u - (uint32_t)timer) + 511u) >> 9;
                const uint32_t rem = count - s;
                if (run > rem) {
                    emitRun(s, count, dataLeft, dataRight);
                    timer = (uint16_t)(timer + (rem << 9));
                    break;
                }
                emitRun(s, s + run, dataLeft, dataRight);
                s += run;
                timer = (uint16_t)(timer + (run << 9));

                bool overflow;
                bool stopped = false;
                do {
                    timer += tmr;
                    overflow = (timer < tmr);
                    curAddr += 2;
                    if (__builtin_expect(curAddr >= endAddr, 0)) {
                        if (isLoop) {
                            curAddr = loopAddr;
                        } else {
                            soundCnt[i] &= ~BIT(31);
                            enabled &= ~BIT(i);
                            stopped = true;
                            break;
                        }
                    }
                } while (overflow);

                if (stopped) break;

                data = (int16_t)read16Fast(curAddr);
                prodL = data * gainL;
                prodR = data * gainR;
                dataLeft = (prodL + ((prodL >> 31) & roundBias)) >> panShift;
                dataRight = (prodR + ((prodR >> 31) & roundBias)) >> panShift;
            }
        } else if (format == 0) {
            int32_t data = (int8_t)read8Fast(curAddr) << 8;
            int32_t prodL = data * gainL;
            int32_t prodR = data * gainR;
            int32_t dataLeft = (prodL + ((prodL >> 31) & roundBias)) >> panShift;
            int32_t dataRight = (prodR + ((prodR >> 31) & roundBias)) >> panShift;

            uint32_t s = 0;
            while (s < count) {
                const uint32_t run = ((0x10000u - (uint32_t)timer) + 511u) >> 9;
                const uint32_t rem = count - s;
                if (run > rem) {
                    emitRun(s, count, dataLeft, dataRight);
                    timer = (uint16_t)(timer + (rem << 9));
                    break;
                }
                emitRun(s, s + run, dataLeft, dataRight);
                s += run;
                timer = (uint16_t)(timer + (run << 9));

                bool overflow;
                bool stopped = false;
                do {
                    timer += tmr;
                    overflow = (timer < tmr);
                    curAddr += 1;
                    if (__builtin_expect(curAddr >= endAddr, 0)) {
                        if (isLoop) {
                            curAddr = loopAddr;
                        } else {
                            soundCnt[i] &= ~BIT(31);
                            enabled &= ~BIT(i);
                            stopped = true;
                            break;
                        }
                    }
                } while (overflow);

                if (stopped) break;

                data = (int8_t)read8Fast(curAddr) << 8;
                prodL = data * gainL;
                prodR = data * gainR;
                dataLeft = (prodL + ((prodL >> 31) & roundBias)) >> panShift;
                dataRight = (prodR + ((prodR >> 31) & roundBias)) >> panShift;
            }
        } else {
            // Format 3: PSG square (ch 8-13) or Noise (ch 14-15)
            const bool isPsg = (i >= 8 && i <= 13);
            const bool isNoise = (i >= 14);
            const uint8_t duty = isPsg ? (uint8_t)(7 - ((cnt >> 24) & 0x7)) : 0u;
            uint8_t dc = isPsg ? dutyCycles[i - 8] : 0u;
            uint16_t nv = isNoise ? noiseValues[i - 14] : 0u;

            const int32_t posL = (0x7FFF * gainL + ((0x7FFF * gainL >> 31) & roundBias)) >> panShift;
            const int32_t posR = (0x7FFF * gainR + ((0x7FFF * gainR >> 31) & roundBias)) >> panShift;
            const int32_t negL = (-0x7FFF * gainL + ((-0x7FFF * gainL >> 31) & roundBias)) >> panShift;
            const int32_t negR = (-0x7FFF * gainR + ((-0x7FFF * gainR >> 31) & roundBias)) >> panShift;

            auto curLevel = [&]() __attribute__((always_inline)) -> bool {
                if (isPsg) return dc < duty;
                if (isNoise) return (nv & BIT(15)) != 0;
                return false;
            };

            bool neg = curLevel();
            int32_t dataLeft = (isPsg || isNoise) ? (neg ? negL : posL) : 0;
            int32_t dataRight = (isPsg || isNoise) ? (neg ? negR : posR) : 0;

            uint32_t s = 0;
            while (s < count) {
                const uint32_t run = ((0x10000u - (uint32_t)timer) + 511u) >> 9;
                const uint32_t rem = count - s;
                if (run > rem) {
                    emitRun(s, count, dataLeft, dataRight);
                    timer = (uint16_t)(timer + (rem << 9));
                    break;
                }
                emitRun(s, s + run, dataLeft, dataRight);
                s += run;
                timer = (uint16_t)(timer + (run << 9));

                bool overflow;
                do {
                    timer += tmr;
                    overflow = (timer < tmr);
                    if (isPsg) {
                        dc = (dc + 1) & 7;
                    } else if (isNoise) {
                        uint16_t v = nv & ~BIT(15);
                        if (v & 1)
                            nv = (uint16_t)(BIT(15) | ((v >> 1) ^ 0x6000));
                        else
                            nv = v >> 1;
                    }
                } while (overflow);

                if (isPsg || isNoise) {
                    neg = curLevel();
                    dataLeft = neg ? negL : posL;
                    dataRight = neg ? negR : posR;
                }
            }

            if (isPsg)
                dutyCycles[i - 8] = dc;
            else if (isNoise)
                noiseValues[i - 14] = nv;
        }

        soundTimers[i] = timer;
        soundCurrent[i] = curAddr;
    }

    if (withCapture) {
        uint8_t **const writeMap7 = core->memory.writeMap7;
        for (int c = 0; c < 2; ++c) {
            const uint8_t capCnt = sndCapCnt[c];
            if (!(capCnt & BIT(7))) continue;
            const uint16_t capTmr = soundTmr[1 + (c << 1)];
            const uint32_t capDad = sndCapDad[c];
            const uint32_t capEnd = capDad + sndCapLen[c] * 4u;
            const bool is8Bit = (capCnt & BIT(3)) != 0;
            const bool oneShot = (capCnt & BIT(2)) != 0;
            const int32_t *const srcMix = (c == 0) ? mixL : mixR;
            uint16_t capTimer = sndCapTimers[c];
            uint32_t capAddr = sndCapCurrent[c];
            uint32_t cachedPageIdx = capAddr >> 12;
            uint8_t *cachedPage = writeMap7[cachedPageIdx];

            uint32_t s = 0;
            bool stopped = false;
            while (s < count) {
                const uint32_t run = ((0x10000u - (uint32_t)capTimer) + 511u) >> 9;
                const uint32_t rem = count - s;
                if (run > rem) {
                    capTimer = (uint16_t)(capTimer + (rem << 9));
                    break;
                }
                const uint32_t hitSample = s + run - 1u;
                s += run;
                capTimer = (uint16_t)(capTimer + (run << 9));

                int32_t sample = srcMix[hitSample];
                if (sample > 0x7FFFFF) sample = 0x7FFFFF;
                if (sample < -0x800000) sample = -0x800000;

                bool overflow;
                do {
                    capTimer += capTmr;
                    overflow = (capTimer < capTmr);
                    const uint32_t pIdx = capAddr >> 12;
                    if (__builtin_expect(pIdx != cachedPageIdx, 0)) {
                        cachedPageIdx = pIdx;
                        cachedPage = writeMap7[pIdx];
                    }
                    if (is8Bit) {
                        const uint8_t v = (uint8_t)(sample >> 16);
                        if (__builtin_expect(cachedPage != nullptr && (((uintptr_t)cachedPage & 1u) == 0u), 1))
                            cachedPage[capAddr & 0xFFFu] = v;
                        else
                            core->memory.write<uint8_t>(1, capAddr, v);
                        capAddr += 1u;
                    } else {
                        const uint16_t v = (uint16_t)(sample >> 8);
                        if (__builtin_expect(cachedPage != nullptr && (((uintptr_t)cachedPage & 1u) == 0u), 1)) {
                            uint8_t *p = cachedPage + (capAddr & 0xFFEu);
#ifdef ENDIAN_BIG
                            if (((uintptr_t)p & 1u) == 0u) {
                                const uint16_t raw = __builtin_bswap16(v);
                                __builtin_memcpy(p, &raw, 2);
                            } else
#endif
                            {
                                p[0] = (uint8_t)v;
                                p[1] = (uint8_t)(v >> 8);
                            }
                        } else {
                            core->memory.write<uint16_t>(1, capAddr, v);
                        }
                        capAddr += 2u;
                    }
                    if (__builtin_expect(capAddr >= capEnd, 0)) {
                        if (oneShot) {
                            sndCapCnt[c] &= ~BIT(7);
                            stopped = true;
                            break;
                        } else {
                            capAddr = capDad;
                        }
                    }
                } while (overflow);
                if (stopped) break;
            }
            sndCapTimers[c] = capTimer;
            sndCapCurrent[c] = capAddr;
        }
    }

    int masterVol = mainSoundCnt & 0x007F;
    if (masterVol == 127) masterVol = 128;
    const bool is16Bit = Settings::audio16Bit;
    const int32_t bias = soundBias;
    const int32_t bias16 = bias << 6;

    uint32_t packedBuf[NDS_SPU_BATCH_SIZE];
    if (outSelL == 0 && outSelR == 0) {
        if (is16Bit) {
            for (uint32_t s = 0; s < count; ++s) {
                const int64_t mL = (int64_t)mixL[s] * masterVol;
                const int64_t mR = (int64_t)mixR[s] * masterVol;
                int32_t sampleLeft = (int32_t)((mL + ((mL >> 63) & 127)) >> 15) + bias16;
                int32_t sampleRight = (int32_t)((mR + ((mR >> 63) & 127)) >> 15) + bias16;
                if (sampleLeft < 0)
                    sampleLeft = 0;
                else if (sampleLeft > 0xFFFF)
                    sampleLeft = 0xFFFF;
                if (sampleRight < 0)
                    sampleRight = 0;
                else if (sampleRight > 0xFFFF)
                    sampleRight = 0xFFFF;
                packedBuf[s] = ((uint32_t)(uint16_t)(int16_t)(sampleRight - 0x8000) << 16) |
                               ((uint32_t)(uint16_t)(int16_t)(sampleLeft - 0x8000) & 0xFFFFu);
            }
        } else {
            for (uint32_t s = 0; s < count; ++s) {
                const int64_t mL = (int64_t)mixL[s] * masterVol;
                const int64_t mR = (int64_t)mixR[s] * masterVol;
                int32_t sampleLeft = ((int32_t)((mL + ((mL >> 63) & 127)) >> 15) >> 6) + bias;
                int32_t sampleRight = ((int32_t)((mR + ((mR >> 63) & 127)) >> 15) >> 6) + bias;
                if (sampleLeft < 0)
                    sampleLeft = 0;
                else if (sampleLeft > 0x3FF)
                    sampleLeft = 0x3FF;
                if (sampleRight < 0)
                    sampleRight = 0;
                else if (sampleRight > 0x3FF)
                    sampleRight = 0x3FF;
                packedBuf[s] = ((uint32_t)(uint16_t)(int16_t)((sampleRight - 0x200) << 6) << 16) |
                               ((uint32_t)(uint16_t)(int16_t)((sampleLeft - 0x200) << 6) & 0xFFFFu);
            }
        }
    } else {
        for (uint32_t s = 0; s < count; ++s) {
            int32_t sampleLeft;
            switch (outSelL) {
            case 0:
                sampleLeft = mixL[s];
                break;
            case 1:
                sampleLeft = ch1L[s];
                break;
            case 2:
                sampleLeft = ch3L[s];
                break;
            case 3:
                sampleLeft = ch1L[s] + ch3L[s];
                break;
            default:
                sampleLeft = mixL[s];
                break;
            }
            int32_t sampleRight;
            switch (outSelR) {
            case 0:
                sampleRight = mixR[s];
                break;
            case 1:
                sampleRight = ch1R[s];
                break;
            case 2:
                sampleRight = ch3R[s];
                break;
            case 3:
                sampleRight = ch1R[s] + ch3R[s];
                break;
            default:
                sampleRight = mixR[s];
                break;
            }

            const int64_t mL = (int64_t)sampleLeft * masterVol;
            const int64_t mR = (int64_t)sampleRight * masterVol;
            sampleLeft = (int32_t)((mL + ((mL >> 63) & 127)) >> 15);
            sampleRight = (int32_t)((mR + ((mR >> 63) & 127)) >> 15);

            if (is16Bit) {
                sampleLeft = std::max(0, std::min<int32_t>(0xFFFF, sampleLeft + bias16)) - 0x8000;
                sampleRight = std::max(0, std::min<int32_t>(0xFFFF, sampleRight + bias16)) - 0x8000;
            } else {
                sampleLeft = (std::max(0, std::min<int32_t>(0x3FF, (sampleLeft >> 6) + bias)) - 0x200) << 6;
                sampleRight = (std::max(0, std::min<int32_t>(0x3FF, (sampleRight >> 6) + bias)) - 0x200) << 6;
            }

            packedBuf[s] =
                ((uint32_t)(uint16_t)(int16_t)sampleRight << 16) | ((uint32_t)(uint16_t)(int16_t)sampleLeft & 0xFFFFu);
        }
    }

    pushSamplesBatch(packedBuf, count);
}

void Spu::mixNdsSamplesWithCapture(uint32_t count)
{
    // Check whether either active capture unit's write range in this batch can
    // overlap any active playback channel's read range. When disjoint (the common
    // reverb/delay-line case), run the fast channel-outer mixer + batched capture.
    bool canBatch = true;
    struct Range {
        uint32_t a0, a1, b0, b1;
        int c;
    };
    Range capRanges[2];
    int capRangeCount = 0;
    for (int c = 0; c < 2; ++c) {
        if (!(sndCapCnt[c] & BIT(7))) continue;
        const uint32_t capDad = sndCapDad[c];
        const uint32_t capLenBytes = sndCapLen[c] * 4u;
        const uint32_t capEnd = capDad + capLenBytes;
        const uint32_t capCur = sndCapCurrent[c];
        if (capLenBytes == 0 || capCur < capDad || capCur >= capEnd) {
            canBatch = false;
            break;
        }
        const uint32_t capStep = 0x10000u - (uint32_t)soundTmr[1 + (c << 1)];
        const uint32_t capTicks = (uint32_t)sndCapTimers[c] + count * 512u;
        const uint32_t capWrites = (capTicks < 0x10000u) ? 0u : (1u + (capTicks - 0x10000u) / capStep);
        const uint32_t capBytes = capWrites << ((sndCapCnt[c] & BIT(3)) ? 0u : 1u);
        if (capBytes == 0) continue;
        if (capBytes >= capLenBytes) {
            canBatch = false;
            break;
        }
        Range r;
        r.c = c;
        r.a0 = capCur;
        if (capCur + capBytes <= capEnd) {
            r.a1 = capCur + capBytes;
            r.b0 = r.b1 = 0;
        } else {
            r.a1 = capEnd;
            if (sndCapCnt[c] & BIT(2)) {
                r.b0 = r.b1 = 0;
            } else {
                r.b0 = capDad;
                r.b1 = capDad + (capCur + capBytes - capEnd);
            }
        }
        capRanges[capRangeCount++] = r;
    }

    if (canBatch && capRangeCount > 0) {
        auto overlaps = [](uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1) -> bool {
            return (x0 < y1) && (y0 < x1);
        };
        for (uint32_t mask = enabled; mask && canBatch; mask &= mask - 1) {
            const int i = __builtin_ctz(mask);
            const uint32_t cnt = soundCnt[i];
            const uint8_t format = (cnt >> 29) & 0x3;
            if (format == 3) continue;
            const uint32_t chCur = soundCurrent[i];
            const uint32_t chLoop = soundSad[i] + soundPnt[i] * 4u;
            const uint32_t chEnd = chLoop + soundLen[i] * 4u;
            const uint32_t chStep = 0x10000u - (uint32_t)soundTmr[i];
            const uint32_t chTicks = (uint32_t)soundTimers[i] + count * 512u;
            const uint32_t chSteps = (chTicks < 0x10000u) ? 0u : (1u + (chTicks - 0x10000u) / chStep);
            const uint32_t chBytes =
                (format == 1) ? (chSteps * 2u + 2u) : (format == 0 ? (chSteps + 1u) : ((chSteps >> 1) + 2u));
            const uint32_t chA0 = chCur;
            const uint32_t chA1 = (chCur + chBytes <= chEnd || chEnd <= chCur) ? (chCur + chBytes) : chEnd;
            const bool chWrap = (((cnt >> 27) & 0x3) == 1) && (chEnd > chCur) && (chCur + chBytes > chEnd);
            const uint32_t chB0 = chLoop;
            const uint32_t chB1 = chWrap ? (chLoop + (chCur + chBytes - chEnd)) : chLoop;
            for (int r = 0; r < capRangeCount; ++r) {
                const Range &cr = capRanges[r];
                // A channel playing back a capture buffer in lockstep with the capture unit (same
                // position, step, timer phase and wrap points; the usual reverb setup) reads each
                // address in the same sample as it is written, before the write, and never an
                // address written earlier in the batch, so mixing first and capturing after it
                // gives the per-sample result.
                {
                    const int c = cr.c;
                    const uint32_t capDad = sndCapDad[c];
                    if (chCur == sndCapCurrent[c] && soundTmr[i] == soundTmr[1 + (c << 1)] &&
                        soundTimers[i] == sndCapTimers[c] && format == ((sndCapCnt[c] & BIT(3)) ? 0 : 1) &&
                        ((cnt >> 27) & 0x3) == 1 && !(sndCapCnt[c] & BIT(2)) && chLoop == capDad &&
                        chEnd == capDad + sndCapLen[c] * 4u)
                        continue;
                }
                if (overlaps(chA0, chA1, cr.a0, cr.a1) || (cr.b1 > cr.b0 && overlaps(chA0, chA1, cr.b0, cr.b1)) ||
                    (chWrap &&
                     (overlaps(chB0, chB1, cr.a0, cr.a1) || (cr.b1 > cr.b0 && overlaps(chB0, chB1, cr.b0, cr.b1))))) {
                    canBatch = false;
                    break;
                }
            }
        }
    }

    if (canBatch) {
        mixNdsSamplesCore(count, true);
        return;
    }

    uint32_t packedBuf[NDS_SPU_BATCH_SIZE];

    for (uint32_t s = 0; s < count; ++s) {
        int32_t mixerLeft = 0, mixerRight = 0;
        int32_t channelsLeft[2] = {};
        int32_t channelsRight[2] = {};

        for (uint32_t mask = enabled; mask; mask &= mask - 1) {
            const int i = __builtin_ctz(mask);
            const uint32_t cnt = soundCnt[i];
            const uint8_t format = (cnt >> 29) & 0x3;
            int32_t data = 0;

            switch (format) {
            case 0:
                data = (int8_t)spuRead8(core, soundCurrent[i]) << 8;
                break;
            case 1:
                data = (int16_t)spuRead16(core, soundCurrent[i]);
                break;
            case 2:
                data = adpcmValue[i];
                break;
            case 3:
                if (i >= 8 && i <= 13) {
                    uint8_t duty = 7 - ((cnt >> 24) & 0x7);
                    data = (dutyCycles[i - 8] < duty) ? -0x7FFF : 0x7FFF;
                } else if (i >= 14) {
                    data = (noiseValues[i - 14] & BIT(15)) ? -0x7FFF : 0x7FFF;
                }
                break;
            }

            soundTimers[i] += 512;
            bool overflow = (soundTimers[i] < 512);
            if (overflow) {
                const uint16_t tmr = soundTmr[i];
                const uint32_t loopAddr = soundSad[i] + soundPnt[i] * 4u;
                const uint32_t endAddr = loopAddr + soundLen[i] * 4u;
                do {
                    soundTimers[i] += tmr;
                    overflow = (soundTimers[i] < tmr);
                    switch (format) {
                    case 0:
                        soundCurrent[i] += 1;
                        break;
                    case 1:
                        soundCurrent[i] += 2;
                        break;
                    case 2: {
                        if (soundCurrent[i] == loopAddr && !adpcmToggle[i]) {
                            adpcmLoopValue[i] = adpcmValue[i];
                            adpcmLoopIndex[i] = adpcmIndex[i];
                        }
                        uint8_t byte = spuRead8(core, soundCurrent[i]);
                        uint8_t nibble = adpcmToggle[i] ? (byte >> 4) : (byte & 0x0F);
                        int32_t step = adpcmTable[adpcmIndex[i]];
                        int32_t diff = step >> 3;
                        if (nibble & 1) diff += step >> 2;
                        if (nibble & 2) diff += step >> 1;
                        if (nibble & 4) diff += step;
                        int32_t val = adpcmValue[i];
                        if (nibble & 8) {
                            val -= diff;
                            if (val < -0x7FFF) val = -0x7FFF;
                        } else {
                            val += diff;
                            if (val > 0x7FFF) val = 0x7FFF;
                        }
                        adpcmValue[i] = val;
                        int32_t idx = adpcmIndex[i] + indexTable[nibble & 0x7];
                        if (idx < 0) idx = 0;
                        if (idx > 88) idx = 88;
                        adpcmIndex[i] = (int8_t)idx;
                        adpcmToggle[i] = !adpcmToggle[i];
                        if (!adpcmToggle[i]) soundCurrent[i]++;
                        break;
                    }
                    case 3:
                        if (i >= 8 && i <= 13) {
                            dutyCycles[i - 8] = (dutyCycles[i - 8] + 1) & 7;
                        } else if (i >= 14) {
                            uint16_t nv = noiseValues[i - 14] & ~BIT(15);
                            if (nv & 1)
                                noiseValues[i - 14] = (uint16_t)(BIT(15) | ((nv >> 1) ^ 0x6000));
                            else
                                noiseValues[i - 14] = nv >> 1;
                        }
                        break;
                    }
                    if (format != 3 && soundCurrent[i] >= endAddr) {
                        if (((cnt >> 27) & 0x3) == 1) {
                            soundCurrent[i] = loopAddr;
                            if (format == 2) {
                                adpcmValue[i] = adpcmLoopValue[i];
                                adpcmIndex[i] = adpcmLoopIndex[i];
                                adpcmToggle[i] = false;
                            }
                        } else {
                            soundCnt[i] &= ~BIT(31);
                            enabled &= ~BIT(i);
                            break;
                        }
                    }
                } while (overflow);
            }

            int divShift = (cnt >> 8) & 0x3;
            if (divShift == 3) divShift = 4;
            const int k = 4 - divShift;
            const int32_t roundBias = 127 >> k;
            const int panShift = 6 + divShift;

            int mulFactor = cnt & 0x7F;
            if (mulFactor == 127) mulFactor = 128;
            const int32_t scaled = data * mulFactor;

            int pan = (cnt >> 16) & 0x7F;
            if (pan == 127) pan = 128;
            const int32_t prodL = scaled * (128 - pan);
            const int32_t prodR = scaled * pan;
            const int32_t dataLeft = (prodL + ((prodL >> 31) & roundBias)) >> panShift;
            const int32_t dataRight = (prodR + ((prodR >> 31) & roundBias)) >> panShift;

            if (i == 1 || i == 3) {
                channelsLeft[i >> 1] = dataLeft;
                channelsRight[i >> 1] = dataRight;
                if (mainSoundCnt & BIT(12 + (i >> 1))) continue;
            }
            mixerLeft += dataLeft;
            mixerRight += dataRight;
        }

        for (int i = 0; i < 2; i++) {
            if (!(sndCapCnt[i] & BIT(7))) continue;
            sndCapTimers[i] += 512;
            bool overflow = (sndCapTimers[i] < 512);
            while (overflow) {
                sndCapTimers[i] += soundTmr[1 + (i << 1)];
                overflow = (sndCapTimers[i] < soundTmr[1 + (i << 1)]);
                int32_t sample = (i == 0) ? mixerLeft : mixerRight;
                if (sample > 0x7FFFFF) sample = 0x7FFFFF;
                if (sample < -0x800000) sample = -0x800000;
                if (sndCapCnt[i] & BIT(3)) {
                    core->memory.write<uint8_t>(1, sndCapCurrent[i], (uint8_t)(sample >> 16));
                    sndCapCurrent[i] += 1;
                } else {
                    core->memory.write<uint16_t>(1, sndCapCurrent[i], (uint16_t)(sample >> 8));
                    sndCapCurrent[i] += 2;
                }
                if (sndCapCurrent[i] >= sndCapDad[i] + sndCapLen[i] * 4) {
                    if (sndCapCnt[i] & BIT(2)) {
                        sndCapCnt[i] &= ~BIT(7);
                        break;
                    } else {
                        sndCapCurrent[i] = sndCapDad[i];
                    }
                }
            }
        }

        int32_t sampleLeft;
        switch ((mainSoundCnt & 0x0300) >> 8) {
        case 0:
            sampleLeft = mixerLeft;
            break;
        case 1:
            sampleLeft = channelsLeft[0];
            break;
        case 2:
            sampleLeft = channelsLeft[1];
            break;
        case 3:
            sampleLeft = channelsLeft[0] + channelsLeft[1];
            break;
        default:
            sampleLeft = mixerLeft;
            break;
        }
        int32_t sampleRight;
        switch ((mainSoundCnt & 0x0C00) >> 10) {
        case 0:
            sampleRight = mixerRight;
            break;
        case 1:
            sampleRight = channelsRight[0];
            break;
        case 2:
            sampleRight = channelsRight[1];
            break;
        case 3:
            sampleRight = channelsRight[0] + channelsRight[1];
            break;
        default:
            sampleRight = mixerRight;
            break;
        }

        int masterVol = mainSoundCnt & 0x007F;
        if (masterVol == 127) masterVol = 128;
        const int64_t mL = (int64_t)sampleLeft * masterVol;
        const int64_t mR = (int64_t)sampleRight * masterVol;
        sampleLeft = (int32_t)((mL + ((mL >> 63) & 127)) >> 15);
        sampleRight = (int32_t)((mR + ((mR >> 63) & 127)) >> 15);

        if (Settings::audio16Bit) {
            sampleLeft = std::max(0, std::min<int32_t>(0xFFFF, sampleLeft + (soundBias << 6))) - 0x8000;
            sampleRight = std::max(0, std::min<int32_t>(0xFFFF, sampleRight + (soundBias << 6))) - 0x8000;
        } else {
            sampleLeft = (std::max(0, std::min<int32_t>(0x3FF, (sampleLeft >> 6) + soundBias)) - 0x200) << 6;
            sampleRight = (std::max(0, std::min<int32_t>(0x3FF, (sampleRight >> 6) + soundBias)) - 0x200) << 6;
        }

        packedBuf[s] =
            ((uint32_t)(uint16_t)(int16_t)sampleRight << 16) | ((uint32_t)(uint16_t)(int16_t)sampleLeft & 0xFFFFu);
    }

    pushSamplesBatch(packedBuf, count);
}

void Spu::runSample()
{
    const uint32_t toMix = ndsBatchCount;
    const uint32_t now = core->globalCycles;

    if (toMix > 0) {
        if (!Settings::emulateAudio || (!enabled && !(sndCapCnt[0] & BIT(7)) && !(sndCapCnt[1] & BIT(7)))) {
            if (Settings::emulateAudio) {
                int16_t dc = Settings::audio16Bit
                                 ? (int16_t)(std::max(0, std::min<int32_t>(0xFFFF, soundBias << 6)) - 0x8000)
                                 : (int16_t)((std::max(0, std::min<int32_t>(0x3FF, soundBias)) - 0x200) << 6);
                uint32_t packed = ((uint32_t)(uint16_t)dc << 16) | ((uint32_t)(uint16_t)dc & 0xFFFFu);
                uint32_t buf[NDS_SPU_BATCH_SIZE];
                for (uint32_t k = 0; k < toMix; ++k)
                    buf[k] = packed;
                pushSamplesBatch(buf, toMix);
            }
        } else if ((sndCapCnt[0] | sndCapCnt[1]) & BIT(7)) {
            mixNdsSamplesWithCapture(toMix);
        } else {
            mixNdsSamples(toMix);
        }
    }

    const uint32_t nextBatch = NDS_SPU_BATCH_SIZE;
    ndsBatchStartCycle = now;
    ndsBatchCount = nextBatch;
    core->schedule(NDS_SPU_SAMPLE, nextBatch * 1024u);
}

// ---------------------------------------------------------------------------
// startChannel
//
// Initialises per-channel state when a channel is enabled via soundCnt or
// mainSoundCnt.  Called from writeSoundCnt, writeSoundSad, writeMainSoundCnt.
// ---------------------------------------------------------------------------
void Spu::startChannel(int channel)
{
    soundCurrent[channel] = soundSad[channel];
    soundTimers[channel] = soundTmr[channel];

    switch ((soundCnt[channel] & 0x60000000) >> 29) {
    case 2: {
        // ADPCM: read the 4-byte header at the start address.
        uint32_t header = core->memory.read<uint32_t>(1, soundSad[channel]);
        adpcmValue[channel] = (int16_t)(header & 0xFFFF);
        adpcmIndex[channel] = (header & 0x007F0000) >> 16;
        if (adpcmIndex[channel] > 88) adpcmIndex[channel] = 88;
        adpcmToggle[channel] = false;
        soundCurrent[channel] += 4; // skip the header word
        break;
    }
    case 3:
        if (channel >= 8 && channel <= 13)
            dutyCycles[channel - 8] = 0;
        else if (channel >= 14)
            noiseValues[channel - 14] = 0x7FFF;
        break;
    }

    enabled |= BIT(channel);
}

// ---------------------------------------------------------------------------
// gbaFifoTimer
//
// Called by the timer overflow logic when timer 0 or 1 fires.
// Advances the FIFO sample pointers and triggers DMA refill as needed.
// ---------------------------------------------------------------------------
void Spu::gbaFifoTimer(int timer)
{
    // FIFO A is driven by the timer selected in bit 10 of gbaMainSoundCntH.
    if (((gbaMainSoundCntH & BIT(10)) >> 10) == timer) {
        if (!gbaFifos[0].empty()) {
            gbaSampleA = gbaFifos[0].front();
            gbaFifos[0].pop_front();
        }
        if (gbaFifos[0].size() <= 16) core->dma[1].trigger(3, 0x02);
    }

    // FIFO B is driven by the timer selected in bit 14 of gbaMainSoundCntH.
    if (((gbaMainSoundCntH & BIT(14)) >> 14) == timer) {
        if (!gbaFifos[1].empty()) {
            gbaSampleB = gbaFifos[1].front();
            gbaFifos[1].pop_front();
        }
        if (gbaFifos[1].size() <= 16) core->dma[1].trigger(3, 0x04);
    }
}

// ---------------------------------------------------------------------------
// GBA register writers
// ---------------------------------------------------------------------------
void Spu::writeGbaSoundCntL(int channel, uint8_t value)
{
    if (!(gbaMainSoundCntX & BIT(7))) return;
    // Channel 0 exposes all 7 bits; channel 1 only the wave-RAM control bits.
    uint8_t mask = (channel == 0) ? 0x7F : 0xE0;
    gbaSoundCntL[channel / 2] = (gbaSoundCntL[channel / 2] & ~mask) | (value & mask);
    if (channel != 0 && !(gbaSoundCntL[1] & BIT(7))) gbaMainSoundCntX &= ~BIT(2);
}

void Spu::writeGbaSoundCntH(int channel, uint16_t mask, uint16_t value)
{
    if (!(gbaMainSoundCntX & BIT(7))) return;
    switch (channel) {
    case 2:
        mask &= 0xE0FF;
        break; // wave: no duty, no envelope
    case 3:
        mask &= 0xFF3F;
        break; // noise: no frequency
    }
    gbaSoundCntH[channel] = (gbaSoundCntH[channel] & ~mask) | (value & mask);
    if (channel != 2 && !(gbaSoundCntH[channel] & 0xF800)) gbaMainSoundCntX &= ~BIT(channel);
}

void Spu::writeGbaSoundCntX(int channel, uint16_t mask, uint16_t value)
{
    if (!(gbaMainSoundCntX & BIT(7))) return;
    mask &= (channel == 3) ? 0x40FF : 0x47FF;
    gbaSoundCntX[channel] = (gbaSoundCntX[channel] & ~mask) | (value & mask);

    if (!(value & BIT(15))) return;

    bool dacOn = (channel == 2) ? ((gbaSoundCntL[1] & BIT(7)) != 0) : ((gbaSoundCntH[channel] & 0xF800) != 0);
    if (dacOn) gbaMainSoundCntX |= BIT(channel);
    switch (channel) {
    case 0:
        gbaSweepTimer = (gbaSoundCntL[0] & 0x70) >> 4;
        // fall through
    case 1:
        gbaEnvelopes[channel] = (gbaSoundCntH[channel] & 0xF000) >> 12;
        gbaEnvTimers[channel] = (gbaSoundCntH[channel] & 0x0700) >> 8;
        gbaSoundTimers[channel] = 2048 - (gbaSoundCntX[channel] & 0x07FF);
        break;
    case 2:
        gbaWaveDigit = 0;
        gbaSoundTimers[2] = 2048 - (gbaSoundCntX[2] & 0x07FF);
        break;
    case 3: {
        gbaNoiseValue = (gbaSoundCntH[3] & BIT(3)) ? 0x40 : 0x4000;
        gbaEnvelopes[2] = (gbaSoundCntH[3] & 0xF000) >> 12;
        gbaEnvTimers[2] = (gbaSoundCntH[3] & 0x0700) >> 8;
        int divisor = (gbaSoundCntX[3] & 0x0007) * 16;
        if (divisor == 0) divisor = 8;
        gbaSoundTimers[3] = divisor << ((gbaSoundCntX[3] & 0x00F0) >> 4);
        break;
    }
    }
}

void Spu::writeGbaMainSoundCntL(uint16_t mask, uint16_t value)
{
    if (!(gbaMainSoundCntX & BIT(7))) return;
    mask &= 0xFF77;
    gbaMainSoundCntL = (gbaMainSoundCntL & ~mask) | (value & mask);
}

void Spu::writeGbaMainSoundCntH(uint16_t mask, uint16_t value)
{
    mask &= 0x770F;
    gbaMainSoundCntH = (gbaMainSoundCntH & ~mask) | (value & mask);
    if (value & BIT(11)) gbaFifos[0].clear();
    if (value & BIT(15)) gbaFifos[1].clear();
}

void Spu::writeGbaMainSoundCntX(uint8_t value)
{
    const bool wasEnabled = (gbaMainSoundCntX & BIT(7)) != 0;
    gbaMainSoundCntX = (gbaMainSoundCntX & ~0x80) | (value & 0x80);

    if (!(gbaMainSoundCntX & BIT(7))) {
        // Power off: silence all legacy channels.
        for (int i = 0; i < 2; i++)
            gbaSoundCntL[i] = 0;
        for (int i = 0; i < 4; i++) {
            gbaSoundCntH[i] = 0;
            gbaSoundCntX[i] = 0;
        }
        gbaMainSoundCntL = 0;
        gbaMainSoundCntX &= ~0x0F; // clear channel-active bits
        gbaFrameSequencer = 0;
    } else if (!wasEnabled) {
        wakeSpuSchedule();
    }
}

void Spu::writeGbaSoundBias(uint16_t mask, uint16_t value)
{
    mask &= 0xC3FE;
    gbaSoundBias = (gbaSoundBias & ~mask) | (value & mask);
}

void Spu::writeGbaWaveRam(int index, uint8_t value)
{
    // Write to the bank that is NOT currently playing.
    gbaWaveRam[!(gbaSoundCntL[1] & BIT(6))][index] = value;
}

void Spu::writeGbaFifoA(uint32_t mask, uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8)
        if (gbaFifos[0].size() < 32 && (mask & (0xFF << shift))) gbaFifos[0].push_back((int8_t)(value >> shift));
}

void Spu::writeGbaFifoB(uint32_t mask, uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8)
        if (gbaFifos[1].size() < 32 && (mask & (0xFF << shift))) gbaFifos[1].push_back((int8_t)(value >> shift));
}

// ---------------------------------------------------------------------------
// NDS register writers
// ---------------------------------------------------------------------------
void Spu::writeSoundCnt(int channel, uint32_t mask, uint32_t value)
{
    syncNdsSpu();
    bool enable = !(soundCnt[channel] & BIT(31)) && (value & mask & BIT(31));

    mask &= 0xFF7F837F;
    soundCnt[channel] = (soundCnt[channel] & ~mask) | (value & mask);

    if (enable && (mainSoundCnt & BIT(15)) &&
        (soundSad[channel] != 0 || ((soundCnt[channel] & 0x60000000) >> 29) == 3)) {
        startChannel(channel);
    } else if (!(soundCnt[channel] & BIT(31))) {
        enabled &= ~BIT(channel);
    }
}

void Spu::writeSoundSad(int channel, uint32_t mask, uint32_t value)
{
    syncNdsSpu();
    mask &= 0x07FFFFFC;
    soundSad[channel] = (soundSad[channel] & ~mask) | (value & mask);

    // For non-PSG channels: starting the channel requires a valid address.
    if (((soundCnt[channel] & 0x60000000) >> 29) != 3) {
        if (soundSad[channel] != 0 && (mainSoundCnt & BIT(15)) && (soundCnt[channel] & BIT(31))) {
            startChannel(channel);
        } else {
            enabled &= ~BIT(channel);
        }
    }
}

void Spu::writeSoundTmr(int channel, uint16_t mask, uint16_t value)
{
    syncNdsSpu();
    soundTmr[channel] = (soundTmr[channel] & ~mask) | (value & mask);
}

void Spu::writeSoundPnt(int channel, uint16_t mask, uint16_t value)
{
    syncNdsSpu();
    soundPnt[channel] = (soundPnt[channel] & ~mask) | (value & mask);
}

void Spu::writeSoundLen(int channel, uint32_t mask, uint32_t value)
{
    syncNdsSpu();
    mask &= 0x003FFFFF;
    soundLen[channel] = (soundLen[channel] & ~mask) | (value & mask);
}

void Spu::writeMainSoundCnt(uint16_t mask, uint16_t value)
{
    syncNdsSpu();
    bool enable = !(mainSoundCnt & BIT(15)) && (value & BIT(15));
    mask &= 0xBF7F;
    mainSoundCnt = (mainSoundCnt & ~mask) | (value & mask);

    if (enable) {
        // Start all channels that were already configured.
        for (int i = 0; i < 16; i++) {
            if ((soundCnt[i] & BIT(31)) && (soundSad[i] != 0 || ((soundCnt[i] & 0x60000000) >> 29) == 3)) {
                startChannel(i);
            }
        }
    } else if (!(mainSoundCnt & BIT(15))) {
        enabled = 0;
    }
}

void Spu::writeSoundBias(uint16_t mask, uint16_t value)
{
    syncNdsSpu();
    mask &= 0x03FF;
    soundBias = (soundBias & ~mask) | (value & mask);
}

void Spu::writeSndCapCnt(int channel, uint8_t value)
{
    syncNdsSpu();
    if (!(sndCapCnt[channel] & BIT(7)) && (value & BIT(7))) {
        // Starting capture: reset the capture address and timer.
        sndCapCurrent[channel] = sndCapDad[channel];
        sndCapTimers[channel] = soundTmr[1 + (channel << 1)];
        sndCapCnt[channel] = value & 0x8F;
        return;
    }
    sndCapCnt[channel] = value & 0x8F;
}

void Spu::writeSndCapDad(int channel, uint32_t mask, uint32_t value)
{
    syncNdsSpu();
    mask &= 0x07FFFFFC;
    sndCapDad[channel] = (sndCapDad[channel] & ~mask) | (value & mask);
    // Reset current pointer whenever the base address changes.
    sndCapCurrent[channel] = sndCapDad[channel];
    sndCapTimers[channel] = soundTmr[1 + (channel << 1)];
}

void Spu::writeSndCapLen(int channel, uint16_t mask, uint16_t value)
{
    syncNdsSpu();
    sndCapLen[channel] = (sndCapLen[channel] & ~mask) | (value & mask);
}

// ---------------------------------------------------------------------------
// GBA register readers
// ---------------------------------------------------------------------------
uint8_t Spu::readGbaSoundCntL(int channel)
{
    return gbaSoundCntL[channel / 2];
}

uint16_t Spu::readGbaSoundCntH(int channel)
{
    // Write-only fields return 0.
    uint16_t mask = (channel == 2) ? ~0x00FFu : ~0x003Fu;
    return gbaSoundCntH[channel] & mask;
}

uint16_t Spu::readGbaSoundCntX(int channel)
{
    // Frequency bits (10-0) are write-only on channels 0-2; channel 3 noise clock bits (7-0) are readable.
    return gbaSoundCntX[channel] & (uint16_t)((channel == 3) ? 0x40FFu : 0x4000u);
}

uint8_t Spu::readGbaWaveRam(int index)
{
    // Read from the bank that is NOT currently playing.
    return gbaWaveRam[!(gbaSoundCntL[1] & BIT(6))][index];
}
