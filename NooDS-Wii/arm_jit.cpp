/*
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

#include <cstddef>
#include <cstdint>
#include <cstring>

// Same-width, basic-block-local load forwarding. Never removes a guest-state
// store or changes branch displacements. Unknown instructions and stores are
// barriers; every statically addressed branch target starts with empty facts.
namespace NoodsJit {
inline unsigned forwardPpcGuestLoads(uint32_t *code, size_t words, int usrOffset)
{
    if (words > 4096) return 0;
    // Only the first `words` entries are used: clearing all 4096 on every block was most of
    // this pass's cost.
    bool target[4096];
    std::memset(target, 0, words);
    for (size_t i = 0; i < words; ++i) {
        const uint32_t w = code[i], op = w >> 26;
        if ((op == 18 || op == 16) && (w & 2u)) return 0; // absolute-branch target not analysed
        if (op != 18 && op != 16) continue;
        const int32_t displacement = op == 16 ? (int32_t)(int16_t)(w & 0xFFFCu) : ((int32_t)(w << 6) >> 6) & ~3;
        const int64_t at = (int64_t)i * 4 + displacement;
        if (at >= 0 && at < (int64_t)words * 4 && !(at & 3)) target[at / 4] = true;
    }
    // tag[r] (the guest cell register r holds) is meaningful only where bit r of `known` is set,
    // so forgetting everything at a barrier or branch target is one store.
    int tag[32];
    uint32_t known = 0;
    auto clear = [&]() { known = 0; };
    auto kill = [&](unsigned r) {
        if (r == 31)
            clear();
        else
            known &= ~(1u << r);
    };
    auto setTag = [&](unsigned r, int off) {
        tag[r] = off;
        known |= 1u << r;
    };
    auto tracked = [](unsigned r) { return (r >= 3 && r <= 12) || (r >= 28 && r <= 30); };
    auto guestCell = [&](int off) {
        const int n = off - usrOffset;
        return n >= 0 && !(n & 3) && (n < 8 * 4 || n == 15 * 4);
    };
    clear();
    unsigned replaced = 0;
    for (size_t i = 0; i < words; ++i) {
        if (target[i]) clear();
        const uint32_t w = code[i];
        const unsigned op = w >> 26, rt = (w >> 21) & 31, ra = (w >> 16) & 31;
        const int off = (int16_t)w;
        if (op == 32) { // lwz
            int source = -1;
            if (ra == 31 && guestCell(off) && tracked(rt)) {
                for (unsigned r = 0; r < 32; ++r)
                    if (((known >> r) & 1u) && tag[r] == off && tracked(r)) {
                        source = (int)r;
                        break;
                    }
            }
            kill(rt);
            if (source >= 0) {
                // mr rt,source = or rt,source,source, without touching CR/XER.
                code[i] = (31u << 26) | ((unsigned)source << 21) | (rt << 16) | ((unsigned)source << 11) | (444u << 1);
                ++replaced;
            }
            if (rt != 31 && ra == 31 && guestCell(off) && tracked(rt)) setTag(rt, off);
            continue;
        }
        if (op == 36) { // stw
            if (ra != 31 || (off & 3)) {
                clear();
                continue;
            }
            // Aligned stores through the Interpreter base only alias an exact
            // word. Every other/indirect/partial store is a barrier below.
            for (unsigned r = 0; r < 32; ++r)
                if (((known >> r) & 1u) && tag[r] == off) known &= ~(1u << r);
            if (guestCell(off) && tracked(rt)) setTag(rt, off);
            continue;
        }
        switch (op) {
        case 7:
        case 8:
        case 12:
        case 13:
        case 14:
        case 15: // D-form arithmetic -> RT
        case 34:
        case 40:
        case 42: // non-updating byte/halfword loads -> RT
            kill(rt);
            break;
        case 20:
        case 21:
        case 23: // rotates -> RA
        case 24:
        case 25:
        case 26:
        case 27:
        case 28:
        case 29: // logical immediates -> RA
            kill(ra);
            break;
        case 10:
        case 11: // compare immediate, CR only
            break;
        case 31: {
            const unsigned xo = (w >> 1) & 1023;
            switch (xo) {
            // Whitelist only register-only operations. Killing BOTH RT and RA
            // is intentionally conservative across their two destination layouts.
            case 0:
            case 8:
            case 10:
            case 11:
            case 19:
            case 24:
            case 26:
            case 28:
            case 32:
            case 40:
            case 60:
            case 75:
            case 104:
            case 124:
            case 136:
            case 138:
            case 144:
            case 200:
            case 202:
            case 232:
            case 234:
            case 235:
            case 266:
            case 284:
            case 316:
            case 339:
            case 412:
            case 444:
            case 459:
            case 476:
            case 491:
            case 536:
            case 792:
            case 824:
            case 922:
            case 954:
                kill(rt);
                kill(ra);
                break;
            default:
                clear();
                break;
            }
            break;
        }
        default:
            clear();
            break; // branches, calls, update loads, foreign stores, unknowns
        }
    }
    return replaced;
}
} // namespace NoodsJit

#pragma GCC diagnostic ignored "-Winvalid-offsetof"

#include <cstring>
#include <cstdlib>
#include <algorithm>
#ifdef GEKKO
#include <gccore.h>
#endif

#if NOODS_MPU_PURE_JIT && NOODS_JIT_POLL_SKIP
#error "MPU_PURE_JIT is not compatible with JIT_POLL_SKIP"
#endif
#if NOODS_MPU_PURE_JIT
uint32_t g_mpuPureJitStats[4]; // marked compiles, fast dispatches, slow dispatches, blocked
#endif
#include "arm_jit.h"


#include "core.h"
#include "wii_video.h"
#if NOODS_ACWW_SAMPLE
// Sampled fast-dispatch heads and fallback handlers, NOT all executed instructions.
struct AcwwSite {
    uint32_t pc, op, count;
    uint32_t thumb;
};
static AcwwSite s_acSites[4][4096] = {};
static uint32_t s_acDrops[4] = {};
uint32_t g_acSampleRng[4] = {0x124aef95u, 0x8d632acfu, 0x73fb5ad1u, 0x379ab531u};
void AcwwSampleRecord(unsigned stream, uint32_t pc, uint32_t opcode, bool thumb)
{
    unsigned hash = (pc ^ (pc >> 17) ^ (opcode >> 16) ^ (opcode * 2654435761u) ^ (thumb ? 0x7f4a7c15u : 0u)) & 4095u;
    for (unsigned i = 0; i < 64; i++) {
        AcwwSite &e = s_acSites[stream][(hash + i) & 4095u];
        if (!e.count) {
            e.pc = pc;
            e.op = opcode;
            e.thumb = thumb;
            e.count = 1;
            return;
        }
        if (e.pc == pc && e.op == opcode && e.thumb == (unsigned)thumb) {
            ++e.count;
            return;
        }
    }
    ++s_acDrops[stream];
}
static inline void acwwMaybeSample(unsigned stream, uint32_t pc, uint32_t opcode, bool thumb)
{
    uint32_t v = g_acSampleRng[stream] * 1664525u + 1013904223u;
    g_acSampleRng[stream] = v;
    if ((v >> 20) == 0u) AcwwSampleRecord(stream, pc, opcode, thumb);
}
#endif

#ifndef NOODS_JIT_RANGE_INVALIDATE
#define NOODS_JIT_RANGE_INVALIDATE 1
#endif

#ifndef NOODS_JIT_SHARED_SMC
#define NOODS_JIT_SHARED_SMC 1
#endif

#ifndef NOODS_JIT_LINE_ALIGN
#define NOODS_JIT_LINE_ALIGN 0
#endif

#ifndef NOODS_JIT_ENTRY_ONLY
#define NOODS_JIT_ENTRY_ONLY 0
#endif
static uint32_t s_sequentialPC[2], s_sequentialSuppressed;
static bool s_sequentialThumb[2];
// Optional ARM9 MRS/MSR CPSR emitters are disabled pending a demonstrated
// end-to-end benefit and further validation. See v1p191 errata.
//
//
//
//
//
//
//
#ifndef NOODS_JIT_PSR_COMPILE
#define NOODS_JIT_PSR_COMPILE 0
#endif
#ifndef NOODS_JIT_CODEGEN_KIB
#define NOODS_JIT_CODEGEN_KIB 1
#endif
#ifndef NOODS_JIT_HOT_VISITS
#define NOODS_JIT_HOT_VISITS 16
#endif
static_assert(NOODS_JIT_HOT_VISITS >= 3 && NOODS_JIT_HOT_VISITS < 255, "hot threshold must fit candidate counter");
static uint32_t s_codegenVi, s_codegenDeferred;
static uint64_t s_codegenTotal;
static uint32_t s_forwardBlocks, s_forwardLoads;
static uint32_t s_codegenBytes;
static bool codegenAllowed()
{
#if NOODS_JIT_CODEGEN_KIB > 0
    const uint32_t vi = Wii_VideoRetraceCount();
    if (vi != s_codegenVi) {
        s_codegenVi = vi;
        s_codegenBytes = 0;
    }
    if (s_codegenBytes >= NOODS_JIT_CODEGEN_KIB * 1024u) {
        ++s_codegenDeferred;
        return false;
    }
#endif
    return true;
}

#ifndef NOODS_V130_JIT
#define NOODS_V130_JIT 1
#endif

#if NOODS_JIT_STATS
#define JIT_STAT(...)                                                                                                  \
    do {                                                                                                               \
        __VA_ARGS__;                                                                                                   \
    } while (0)
#else
#define JIT_STAT(...)                                                                                                  \
    do {                                                                                                               \
    } while (0)
#endif

// v1.81: inline translation of predicated (conditional) ARM data-processing
// instructions with a PPC condition-register guard. Set -DNOODS_V181_COND=0 to
// restore the v1.80 behaviour (predicated instructions end a block).
#ifndef NOODS_V181_COND
#define NOODS_V181_COND 1
#endif

// v1.103 block-shape options.
//   NOODS_SINGLE_BLOCK  a lone translatable instruction is compiled as a one-instruction
//                       block instead of permanently rejecting its site (on by default).
//   NOODS_PAGE_TAIL     blocks may start in the last 128 bytes of a 4 KB page (on by default).
//   NOODS_STORE_EXIT    while the ARM9 runs alone (ARM7 halted), blocks continue past
//                       stores instead of ending two instructions after the first one. A
//                       store that takes its slow path still ends the block at the old
//                       place. These blocks live in their own table (blockTable[2]); with
//                       both CPUs running the old block shapes are used, because there the
//                       block length decides how the two CPUs interleave.
#ifndef NOODS_STORE_EXIT
#define NOODS_STORE_EXIT 1
#endif
#ifndef NOODS_SIDE_EXIT
#define NOODS_SIDE_EXIT NOODS_STORE_EXIT
#endif
#ifndef NOODS_SINGLE_BLOCK
#define NOODS_SINGLE_BLOCK 1
#endif
#ifndef NOODS_PAGE_TAIL
#define NOODS_PAGE_TAIL 1
#endif

// Diagnostics only: count the ARM7 Thumb fallback instruction families (bits 15:10).
#ifndef NOODS_JIT_THUMB_HIST
#define NOODS_JIT_THUMB_HIST 0
#endif
#if NOODS_JIT_THUMB_HIST
static uint32_t s_thumbFallback7[64];
#endif
#ifndef NOODS_JIT_LOAD_HIST
#define NOODS_JIT_LOAD_HIST 0
#endif
#if NOODS_JIT_LOAD_HIST
static uint32_t s_leadingLoadCount[2][256];
static uint32_t s_leadingLoadLast[2][256];
#endif

// Diagnostics: per-guest-PC dispatch profile (block hits, stub hits, interpreter
// fallbacks) per CPU/ISA. Opt-in; used to decide which opcode classes are worth
// translating natively.
#ifndef NOODS_JIT_HOTPC
#define NOODS_JIT_HOTPC 0
#endif
#if NOODS_JIT_HOTPC
#define FBPC_SLOTS 16384
enum FbKind { FBK_BLOCK = 0, FBK_STUB = 1, FBK_FALLBACK = 2, FBK_KINDS = 3 };
struct FbSite {
    uint32_t pc;
    uint32_t opcode;
    uint32_t n[FBK_KINDS];
};
static FbSite s_fbSite[4][FBPC_SLOTS];
static inline void fbSiteRecord(int idx, uint32_t pc, uint32_t opcode, int kind)
{
    FbSite *tab = s_fbSite[idx];
    uint32_t key = (pc ^ (pc >> 9) ^ (opcode >> 13)) & (FBPC_SLOTS - 1);
    for (uint32_t probe = 0; probe < 2048; probe++) {
        FbSite &e = tab[(key + probe) & (FBPC_SLOTS - 1)];
        uint32_t total = e.n[0] + e.n[1] + e.n[2];
        if (total == 0) {
            e.pc = pc;
            e.opcode = opcode;
            e.n[kind] = 1;
            return;
        }
        if (e.pc == pc) {
            e.n[kind]++;
            e.opcode = opcode;
            return;
        }
    }
}
#endif

#if NOODS_JIT_PROFILE
extern "C" {
#include <tuxedo/ppc/clock.h>
}
// Guest-timebase profiling of dispatch categories. Buckets:
// 0 block, 1 stub, 2 fallback LDR/STR/halfword, 3 fallback LDM/STM, 4 fallback B/BL,
// 5 fallback other ARM, 6 fallback Thumb, 7 fallback ARM9 CP15
static uint64_t s_profTicks[2][16];
static uint64_t s_profCount[2][16];
static int s_profLast = -1;
static const char *const s_profNames[16] = {"block",
                                            "stub",
                                            "fb_mem",
                                            "fb_ldm",
                                            "fb_branch",
                                            "fb_arm_other",
                                            "fb_thumb",
                                            "fb_cp15",
                                            "block_loadfirst",
                                            "fb_pcdst",
                                            "fb_halfword",
                                            "",
                                            "",
                                            "",
                                            "",
                                            ""};

struct ProfGuard {
    int cpuIdx;
    uint32_t opcode;
    bool thumb;
    uint32_t t0;
    ProfGuard(bool arm7, uint32_t op, bool th) : cpuIdx(arm7 ? 1 : 0), opcode(op), thumb(th)
    {
        s_profLast = -1;
        t0 = PPCGetTickCount();
    }
    ~ProfGuard()
    {
        uint32_t dt = PPCGetTickCount() - t0;
        int b = s_profLast;
        if (b < 0) {
            if (thumb)
                b = 6;
            else if (cpuIdx == 0 && (opcode & 0x0F000010u) == 0x0E000010u)
                b = 7;
            else {
                uint32_t c = (opcode >> 25) & 7;
                bool halfword = (c == 0) && (opcode & 0x90u) == 0x90u && (opcode & 0x60u) != 0;
                bool pcDst = ((opcode >> 12) & 0xFu) == 0xFu && c != 5;
                if (pcDst && !halfword)
                    b = 9;
                else if (halfword)
                    b = 10;
                else if ((c == 2) || (c == 3))
                    b = 2;
                else if (c == 4)
                    b = 3;
                else if (c == 5)
                    b = 4;
                else
                    b = 5;
            }
        }
        s_profTicks[cpuIdx][b] += dt;
        s_profCount[cpuIdx][b]++;
    }
};
#define PROF_GUARD(arm7, op, th) ProfGuard _profGuard((arm7), (op), (th))
#define PROF_MARK(v)             (s_profLast = (v))
#else
#define PROF_GUARD(arm7, op, th) ((void)0)
#define PROF_MARK(v)             ((void)0)
#endif

void *Noods_MEM2_Alloc(size_t size);
[[noreturn]] void Noods_FatalOom(const char *what, size_t reqBytes);

// R15 value (guest address of the instruction + 2*step) of the instruction being emitted; used by helper slow paths.
static uint32_t s_emitInstrR15 = 0;

static inline void emitLoadTablePtr(uint32_t *&p, uint8_t dst, uint8_t idx, uint32_t baseAddr, uint8_t tmp = JitPpc::R4)
{
    int16_t lo = (int16_t)(baseAddr & 0xFFFFu);
    uint16_t hi = (uint16_t)((baseAddr - (uint32_t)(int32_t)lo) >> 16);
    *p++ = JitPpc::addis(tmp, idx, (int16_t)hi);
    *p++ = JitPpc::lwz(dst, tmp, lo);
}

// Same-base-register page-table & alignment hoisting state (up to 3 concurrent bases: R10 + free R27/R26)
static constexpr int MAX_HOIST_SLOTS = 3;
struct HoistSlotState {
    bool active;
    uint8_t ppcReg;
    int8_t baseReg;
    uint16_t endIdx;
    int32_t spanLo;
    int32_t spanHi;
    bool forRead;
    bool forWrite;
    bool aligned4;
    bool aligned2;
};
static HoistSlotState s_hoist[MAX_HOIST_SLOTS];
static inline void clearAllHoistSlots()
{
    for (int s = 0; s < MAX_HOIST_SLOTS; s++)
        s_hoist[s].active = false;
}
static inline void emitInvalidateAllHoist(uint32_t *&p)
{
    for (int s = 0; s < MAX_HOIST_SLOTS; s++) {
        if (s_hoist[s].active) *p++ = JitPpc::li(s_hoist[s].ppcReg, 0);
    }
}
static inline int findHoistSlot(uint8_t baseReg, int32_t off, uint8_t sz, bool isWrite)
{
    for (int s = 0; s < MAX_HOIST_SLOTS; s++) {
        const HoistSlotState &hs = s_hoist[s];
        if (!hs.active) continue;
        if (isWrite ? !hs.forWrite : !hs.forRead) continue;
        if ((uint8_t)hs.baseReg != baseReg) continue;
        if (off < hs.spanLo || (off + (int32_t)sz - 1) > hs.spanHi) continue;
        bool baseAligned = (sz == 1) || (sz == 2 && (hs.aligned2 || hs.aligned4)) || (sz == 4 && hs.aligned4);
        if (baseAligned) return s;
    }
    return -1;
}

static bool decodeHoistMemOp(bool thumb, bool arm7, uint32_t op, uint8_t &baseReg, int32_t &off, uint8_t &sizeBytes,
                             bool &isStore, uint8_t &rd)
{
    if (thumb) {
        uint16_t o = (uint16_t)op;
        uint16_t top5 = o & 0xF800u;
        if (top5 == 0x9800u || top5 == 0x9000u) { // LDR/STR Rd, [SP, #imm8<<2]
            baseReg = 13;
            off = (int32_t)((o & 0xFFu) << 2);
            sizeBytes = 4;
            isStore = (top5 == 0x9000u);
            rd = (uint8_t)((o >> 8) & 7u);
            return true;
        }
        if (top5 == 0x6800u || top5 == 0x6000u) { // LDR/STR Rd, [Rb, #imm5<<2]
            baseReg = (uint8_t)((o >> 3) & 7u);
            off = (int32_t)(((o >> 6) & 0x1Fu) << 2);
            sizeBytes = 4;
            isStore = (top5 == 0x6000u);
            rd = (uint8_t)(o & 7u);
            return true;
        }
        if (top5 == 0x7800u || top5 == 0x7000u) { // LDRB/STRB Rd, [Rb, #imm5]
            baseReg = (uint8_t)((o >> 3) & 7u);
            off = (int32_t)((o >> 6) & 0x1Fu);
            sizeBytes = 1;
            isStore = (top5 == 0x7000u);
            rd = (uint8_t)(o & 7u);
            return true;
        }
        if (top5 == 0x8800u || top5 == 0x8000u) { // LDRH/STRH Rd, [Rb, #imm5<<1]
            baseReg = (uint8_t)((o >> 3) & 7u);
            off = (int32_t)(((o >> 6) & 0x1Fu) << 1);
            sizeBytes = 2;
            isStore = (top5 == 0x8000u);
            rd = (uint8_t)(o & 7u);
            return true;
        }
        return false;
    } else {
        if ((op >> 28) != 0xEu) return false;
        bool isLd = false, isSt = false;
        const bool single = (op & 0x0C000000u) == 0x04000000u;
        if (single) {
            if ((op & (1u << 25)) != 0) return false; // register offset
            bool pre = (op & (1u << 24)) != 0;
            bool wb = ((op & (1u << 21)) != 0) || !pre;
            if (!pre || wb) return false;
            isLd = (op & (1u << 20)) != 0;
            isSt = !isLd;
            sizeBytes = (op & (1u << 22)) ? 1 : 4;
            uint32_t rawOff = op & 0xFFFu;
            off = (op & (1u << 23)) ? (int32_t)rawOff : -(int32_t)rawOff;
        } else if ((op & 0x0E000090u) == 0x00000090u && ((op >> 5) & 3u) != 0u) {
            if ((op & (1u << 22)) == 0) return false; // register offset
            bool pre = (op & (1u << 24)) != 0;
            bool wb = ((op & (1u << 21)) != 0) || !pre;
            if (!pre || wb) return false;
            uint8_t sh = (uint8_t)((op >> 5) & 3u);
            bool lBit = (op & (1u << 20)) != 0;
            if (lBit) {
                isLd = true;
                sizeBytes = (sh == 2u) ? 1 : 2;
            } else if (sh == 1u) {
                isSt = true;
                sizeBytes = 2;
            } else
                return false; // LDRD/STRD
            uint32_t rawOff = ((op >> 4) & 0xF0u) | (op & 0xFu);
            off = (op & (1u << 23)) ? (int32_t)rawOff : -(int32_t)rawOff;
        } else {
            return false;
        }
        (void)arm7;
        baseReg = (uint8_t)((op >> 16) & 0xFu);
        rd = (uint8_t)((op >> 12) & 0xFu);
        if (baseReg >= 15 || rd >= 15) return false;
        if (sizeBytes == 4 && (off & 3) != 0) return false;
        if (sizeBytes == 2 && (off & 1) != 0) return false;
        isStore = isSt;
        return isLd || isSt;
    }
}

static bool instrPreservesHoist(bool thumb, bool arm7, uint32_t op, bool emitFlags, uint8_t baseReg)
{
    if (thumb) {
        uint16_t o = (uint16_t)op;
        uint8_t top3 = (uint8_t)(o >> 13);
        if (top3 == 0) { // Shift imm / ADD/SUB reg/imm3
            return ((uint8_t)(o & 7u)) != baseReg;
        }
        if (top3 == 1) { // MOV/CMP/ADD/SUB imm8
            uint8_t sub = (uint8_t)((o >> 11) & 3u);
            uint8_t rd = (uint8_t)((o >> 8) & 7u);
            return (sub == 1) || (rd != baseReg);
        }
        if ((o & 0xFC00u) == 0x4000u) { // Thumb ALU
            uint8_t alu = (uint8_t)((o >> 6) & 0xFu);
            // Thumb reg-shifts (LSL=2, LSR=3, ASR=4, ROR=7) clobber R10 when emitFlags is true
            if (emitFlags && (alu == 2 || alu == 3 || alu == 4 || alu == 7)) return false;
            uint8_t rd = (uint8_t)(o & 7u);
            return (alu == 8 || alu == 10 || alu == 11) || (rd != baseReg);
        }
        if ((o & 0xFC00u) == 0x4400u) { // Hi-reg ADD/CMP/MOV
            uint8_t sub = (uint8_t)((o >> 8) & 3u);
            if (sub == 3) return false; // BX
            uint8_t rd = (uint8_t)((o & 7u) | ((o & 0x80u) >> 4));
            return (sub == 1) || (rd != baseReg);
        }
        if ((o & 0xF800u) == 0x4800u) { // PC-rel LDR
            return ((uint8_t)((o >> 8) & 7u)) != baseReg;
        }
        if ((o & 0xF000u) == 0x5000u) { // Reg-offset LDR/STR
            bool isLoad = (o & 0x0800u) != 0;
            return !isLoad || ((uint8_t)(o & 7u)) != baseReg;
        }
        if ((o & 0xE000u) == 0x6000u || (o & 0xF000u) == 0x8000u) { // Imm-offset LDR/STR
            bool isLoad = (o & 0x0800u) != 0;
            return !isLoad || ((uint8_t)(o & 7u)) != baseReg;
        }
        if ((o & 0xF000u) == 0x9000u) { // SP-rel LDR/STR
            bool isLoad = (o & 0x0800u) != 0;
            return !isLoad || ((uint8_t)((o >> 8) & 7u)) != baseReg;
        }
        if ((o & 0xF000u) == 0xA000u) { // ADD Rd, PC/SP, #imm8
            return ((uint8_t)((o >> 8) & 7u)) != baseReg;
        }
        if ((o & 0xFF00u) == 0xB000u) { // ADD/SUB SP, #imm7
            return baseReg != 13;
        }
        return false; // PUSH/POP/LDM/STM/etc.
    } else {
        if ((op >> 28) != 0xEu) return false;
        uint32_t bits27_25 = (op >> 25) & 7u;
        if (bits27_25 == 0 || bits27_25 == 1) {
            if (bits27_25 == 0 && (op & 0x0FC000F0u) == 0x00000090u) { // MUL/MLA
                return ((uint8_t)((op >> 16) & 0xFu)) != baseReg;
            }
            if (bits27_25 == 0 && (op & 0x0F8000F0u) == 0x00800090u) { // UMULL/UMLAL/SMULL/SMLAL
                return ((uint8_t)((op >> 16) & 0xFu)) != baseReg && ((uint8_t)((op >> 12) & 0xFu)) != baseReg;
            }
            if (bits27_25 == 0 && (op & 0x0FB00FF0u) == 0x01000090u) return false; // SWP
            if (bits27_25 == 0 && (op & 0x0E000090u) == 0x00000090u) {             // Halfword/signed LDR/STR
                uint8_t rn = (uint8_t)((op >> 16) & 0xFu), rd = (uint8_t)((op >> 12) & 0xFu);
                bool wb = ((op & (1u << 21)) != 0) || ((op & (1u << 24)) == 0);
                if (wb && rn == baseReg) return false;
                if ((op & (1u << 20)) && rd == baseReg) return false;
                return true;
            }
            if (bits27_25 == 0 && (op & 0x0FB00FF0u) == 0x01000000u) return false; // MRS
            if ((op & 0x0DB0F000u) == 0x0120F000u) return false;                   // MSR
            if (!arm7 && bits27_25 == 0 && (op & 0x0F900090u) == 0x01000080u) {    // DSP mul
                return ((uint8_t)((op >> 16) & 0xFu)) != baseReg;
            }
            if (!arm7 && (op & 0x0FFF0FF0u) == 0x016F0F10u) { // CLZ
                return ((uint8_t)((op >> 12) & 0xFu)) != baseReg;
            }
            // Standard ARM ALU
            uint8_t alu = (uint8_t)((op >> 21) & 0xFu);
            bool setFlags = ((op & (1u << 20)) != 0) && emitFlags;
            bool logicalOp =
                (alu == 0 || alu == 1 || alu == 8 || alu == 9 || alu == 12 || alu == 13 || alu == 14 || alu == 15);
            if (bits27_25 == 0 && setFlags && logicalOp) {
                bool regShift = (op & (1u << 4)) != 0;
                uint8_t shType = (uint8_t)((op >> 5) & 3u);
                uint8_t shImm = (uint8_t)((op >> 7) & 0x1Fu);
                if (regShift || !(shType == 0 && shImm == 0)) return false; // clobbers R10
            }
            uint8_t rd = (uint8_t)((op >> 12) & 0xFu);
            if ((alu < 8 || alu >= 12) && rd == baseReg) return false;
            return true;
        }
        if (bits27_25 == 2 || bits27_25 == 3) { // LDR/STR word/byte
            uint8_t rn = (uint8_t)((op >> 16) & 0xFu), rd = (uint8_t)((op >> 12) & 0xFu);
            bool wb = ((op & (1u << 21)) != 0) || ((op & (1u << 24)) == 0);
            if (wb && rn == baseReg) return false;
            if ((op & (1u << 20)) && rd == baseReg) return false;
            return true;
        }
        return false; // LDM/STM/etc.
    }
}
// Match candidate history to the compiled table: ARM9 dual, ARM7, ARM9 solo.
// A rejection/hotness record from one ARM9 execution context is not evidence
// about eligibility in the other table (store/loop policy can differ there).
static constexpr unsigned CAND_CONTEXTS = NOODS_JIT_CONTEXT_CANDIDATES ? 3 : 2;
static uint32_t (*s_candPc)[ArmPpcJit::BLOCK_TABLE_SIZE] = nullptr;
static uint8_t (*s_candHits)[ArmPpcJit::BLOCK_TABLE_SIZE] = nullptr;

static void *jitAllocMem2(size_t bytes)
{
    bytes = (bytes + 31u) & ~(size_t)31u;
#ifdef GEKKO
    PPCIrqState st = PPCIrqLockByMsr();
    uintptr_t lo = ((uintptr_t)SYS_GetArena2Lo() + 31u) & ~(uintptr_t)31u;
    uintptr_t hi = (uintptr_t)SYS_GetArena2Hi();
    void *ptr = nullptr;
    if (lo + bytes <= hi) {
        ptr = (void *)lo;
        SYS_SetArena2Lo((void *)(lo + bytes));
    }
    PPCIrqUnlockByMsr(st);
    if (ptr) {
        std::memset(ptr, 0, bytes);
        return ptr;
    }
    void *fb = Noods_MEM2_Alloc(bytes);
    if (fb) std::memset(fb, 0, bytes);
    return fb;
#else
    return std::calloc(1, bytes);
#endif
}

#if NOODS_JIT_LINK_STATS
static uint32_t g_linkStubCalls[4] = {};
static uint32_t g_linkStubHits[4] = {};
static uint32_t g_directChainHits[2] = {};
static uint32_t g_dynStubCalls[2] = {};
static uint32_t g_directPatched = 0;
static uint32_t g_directUnpatched = 0;
static uint32_t g_directTramps = 0;
static uint32_t g_directReused = 0;
static uint32_t g_directEvicted = 0;
#endif

#if NOODS_DIRECT_CHAIN
static constexpr uint32_t MAX_LINK_EDGES = 24576u;
static constexpr uint32_t SLOT_EDGE_BUCKETS = 16384u;
static constexpr uint32_t PAGE_EDGE_BUCKETS = 8192u;
static constexpr uint32_t TRAMP_CACHE_SIZE = 4096u;
static constexpr uint16_t EDGE_NONE = 0xFFFFu;
struct DirectLinkEdge {
    uint32_t *patchSite; // nullptr once unpatched / on free list
    uint16_t nextSlot;   // next edge in slot bucket (or next free edge when unpatched)
    uint16_t nextPage;   // next edge in page bucket (EDGE_NONE when unpatched)
    uint16_t slot;       // target blockTable slot (0..65535)
    uint16_t meta;       // bits 0..2: stubIdx (0..7), bits 3..15: pageBucket (0..8191)
};
static_assert(sizeof(DirectLinkEdge) == 12, "DirectLinkEdge must stay 12 bytes");
static inline uint8_t edgeStubIdx(const DirectLinkEdge &ed)
{
    return (uint8_t)(ed.meta & 7u);
}
static inline int edgeTblIdx(const DirectLinkEdge &ed)
{
    return (edgeStubIdx(ed) >= 4u) ? 1 : 0;
}
static inline size_t edgePageBucket(const DirectLinkEdge &ed)
{
    return (size_t)(ed.meta >> 3);
}
struct DirectTrampEntry {
    uint32_t *tramp;
    uint16_t slot;
    uint8_t tblIdx;
    uint8_t pad;
};
static DirectLinkEdge *s_linkEdges = nullptr;
static uint16_t (*s_slotEdgeHead)[SLOT_EDGE_BUCKETS] = nullptr;
static DirectTrampEntry *s_trampCache = nullptr;
static uint16_t (*s_pageEdgeHead)[PAGE_EDGE_BUCKETS] = nullptr;
static bool s_directTablesReady = false;
static uint32_t s_linkEdgeCount = 0;
static uint32_t s_liveEdgeCount = 0;
static uint32_t s_freeEdgeCount = 0;
static uint16_t s_freeEdgeHead = EDGE_NONE;
static uint32_t s_evictCursor = 0;
static uint32_t *s_linkStubPatch[8] = {};

static inline size_t trampCacheIndex(int tblIdx, size_t slot)
{
    return (slot ^ ((size_t)tblIdx << 11)) & (TRAMP_CACHE_SIZE - 1u);
}

static inline void clearTrampCacheEntry(int tblIdx, size_t slot)
{
    DirectTrampEntry &te = s_trampCache[trampCacheIndex(tblIdx, slot)];
    if (te.tramp && te.slot == (uint16_t)slot && te.tblIdx == (uint8_t)tblIdx) te.tramp = nullptr;
}

static inline void flushPatchedWord(uint32_t *addr)
{
#if defined(GEKKO) || defined(__powerpc__)
    asm volatile("dcbst 0, %0\n\tsync\n\ticbi 0, %0\n\tsync\n\tisync" ::"r"(addr) : "memory");
#else
    (void)addr;
#endif
}

static void ensureDirectChainTables()
{
    if (s_linkEdges) return;
    s_linkEdges = static_cast<DirectLinkEdge *>(jitAllocMem2(sizeof(DirectLinkEdge) * MAX_LINK_EDGES));
    s_slotEdgeHead =
        static_cast<uint16_t (*)[SLOT_EDGE_BUCKETS]>(jitAllocMem2(sizeof(uint16_t) * 2u * SLOT_EDGE_BUCKETS));
    s_trampCache = static_cast<DirectTrampEntry *>(jitAllocMem2(sizeof(DirectTrampEntry) * TRAMP_CACHE_SIZE));
    s_pageEdgeHead =
        static_cast<uint16_t (*)[PAGE_EDGE_BUCKETS]>(jitAllocMem2(sizeof(uint16_t) * 2u * PAGE_EDGE_BUCKETS));
    s_directTablesReady = (s_linkEdges && s_slotEdgeHead && s_trampCache && s_pageEdgeHead);
}

static void resetDirectLinks()
{
    s_linkEdgeCount = 0;
    s_liveEdgeCount = 0;
    s_freeEdgeCount = 0;
    s_freeEdgeHead = EDGE_NONE;
    s_evictCursor = 0;
    std::memset(s_linkStubPatch, 0, sizeof(s_linkStubPatch));
    if (!s_directTablesReady) return;
    std::memset(s_slotEdgeHead, 0xFF, sizeof(uint16_t) * 2u * SLOT_EDGE_BUCKETS);
    std::memset(s_trampCache, 0, sizeof(DirectTrampEntry) * TRAMP_CACHE_SIZE);
    std::memset(s_pageEdgeHead, 0xFF, sizeof(uint16_t) * 2u * PAGE_EDGE_BUCKETS);
}

static inline void unpatchDirectEdge(DirectLinkEdge &ed)
{
    if (!ed.patchSite) return;
    uint32_t *const pStub = s_linkStubPatch[edgeStubIdx(ed)];
    if (pStub) {
        *ed.patchSite = JitPpc::bl((int32_t)((pStub - ed.patchSite) * 4));
        flushPatchedWord(ed.patchSite);
    }
    ed.patchSite = nullptr;
#if NOODS_JIT_LINK_STATS
    g_directUnpatched++;
#endif
}

static inline void unlinkEdgeFromSlotBucket(int tblIdx, size_t sb, uint16_t targetIdx)
{
    uint16_t *pp = &s_slotEdgeHead[tblIdx][sb];
    while (*pp != EDGE_NONE) {
        if (*pp == targetIdx) {
            *pp = s_linkEdges[targetIdx].nextSlot;
            return;
        }
        pp = &s_linkEdges[*pp].nextSlot;
    }
}

static inline void unlinkEdgeFromPageBucket(int tblIdx, size_t pb, uint16_t targetIdx)
{
    uint16_t *pp = &s_pageEdgeHead[tblIdx][pb];
    while (*pp != EDGE_NONE) {
        if (*pp == targetIdx) {
            *pp = s_linkEdges[targetIdx].nextPage;
            return;
        }
        pp = &s_linkEdges[*pp].nextPage;
    }
}

static inline void pushFreeEdge(uint16_t eIdx)
{
    DirectLinkEdge &ed = s_linkEdges[eIdx];
    ed.patchSite = nullptr;
    ed.nextPage = EDGE_NONE;
    ed.nextSlot = s_freeEdgeHead;
    s_freeEdgeHead = eIdx;
    s_freeEdgeCount++;
    if (s_liveEdgeCount > 0) s_liveEdgeCount--;
}

static inline void unpatchDirectSlot(int tblIdx, size_t slot)
{
    if (!s_directTablesReady) return;
    const size_t sb = slot & (SLOT_EDGE_BUCKETS - 1u);
    uint16_t e = s_slotEdgeHead[tblIdx][sb];
    if (e != EDGE_NONE) {
        s_slotEdgeHead[tblIdx][sb] = EDGE_NONE;
        while (e != EDGE_NONE) {
            DirectLinkEdge &ed = s_linkEdges[e];
            const uint16_t next = ed.nextSlot;
            const size_t pb = edgePageBucket(ed);
            unpatchDirectEdge(ed);
            clearTrampCacheEntry(tblIdx, ed.slot);
            unlinkEdgeFromPageBucket(tblIdx, pb, e);
            pushFreeEdge(e);
            e = next;
        }
    }
    clearTrampCacheEntry(tblIdx, slot);
}

static inline void unpatchDirectPage(int cpuIdx, size_t pageIdx)
{
    if (!s_directTablesReady) return;
    const size_t pb = pageIdx & (PAGE_EDGE_BUCKETS - 1u);
    uint16_t e = s_pageEdgeHead[cpuIdx][pb];
    if (e == EDGE_NONE) return;
    s_pageEdgeHead[cpuIdx][pb] = EDGE_NONE;
    while (e != EDGE_NONE) {
        DirectLinkEdge &ed = s_linkEdges[e];
        const uint16_t next = ed.nextPage;
        const int tblIdx = edgeTblIdx(ed);
        const size_t sb = ed.slot & (SLOT_EDGE_BUCKETS - 1u);
        unpatchDirectEdge(ed);
        clearTrampCacheEntry(tblIdx, ed.slot);
        unlinkEdgeFromSlotBucket(tblIdx, sb, e);
        pushFreeEdge(e);
        e = next;
    }
}

static void unpatchDirectCpu(int cpuIdx)
{
    if (!s_directTablesReady) return;
    for (size_t p = 0; p < PAGE_EDGE_BUCKETS; p++) {
        if (s_pageEdgeHead[cpuIdx][p] != EDGE_NONE) unpatchDirectPage(cpuIdx, p);
    }
    std::memset(s_slotEdgeHead[cpuIdx], 0xFF, sizeof(uint16_t) * SLOT_EDGE_BUCKETS);
    for (size_t i = 0; i < TRAMP_CACHE_SIZE; i++) {
        if (s_trampCache[i].tramp && s_trampCache[i].tblIdx == (uint8_t)cpuIdx) s_trampCache[i].tramp = nullptr;
    }
}
#endif

#ifndef NOODS_JIT_DYN_CACHE
#define NOODS_JIT_DYN_CACHE 1
#endif

#if NOODS_JIT_DYN_CACHE
static constexpr uint32_t DYN_CACHE_SIZE = 4096; // 4096 x 32B = 128 KiB/CPU in BSS (0 MEM2)
static constexpr uint32_t DYN_CACHE_MASK = DYN_CACHE_SIZE - 1u;
static constexpr uint32_t DYN_CACHE_INVALID = 2u; // unaligned ARM PC: never matches valid pc | thumbBit

struct alignas(32) DynCacheEntry {
    uint32_t armTarget;    // +0:  canonical pc | thumbBit (DYN_CACHE_INVALID when empty)
    uint32_t hostCode;     // +4:  compiled block host entry
    uint32_t scaledCycles; // +8:  target prefixCycles << (arm7 ? 1 : 0)
    uint32_t r15;          // +12: target pc + 2*step
    uint32_t pcData;       // +16: target readMap[page] + (pc & 0xFFF) + 2*step
    uint32_t pageEpoch;    // +20: ArmPpcJit::pageEpoch[cpuIdx][(pc >> 12) & 0x7FFF]
    uint32_t pad[2];
};

static DynCacheEntry s_dynCache[2][DYN_CACHE_SIZE];
static uint32_t *s_bxStub = nullptr;
static uint32_t *s_bxStub7 = nullptr;
// The bx stubs leave through a shared copy of the target page refill (see emitDynStub), so an
// indirect branch site is just "li r3, cycles; b stub". Cycles across the interpreter call.
static bool s_bxSharedTail = false;
static uint32_t s_bxTailCycles = 0;

#if NOODS_JIT_LINK_STATS
uint32_t g_dynCacheHits[2] = {};
uint32_t g_dynCacheMisses[2] = {};
#endif

static inline uint32_t dynCacheIdx(uint32_t armTarget)
{
    return ((armTarget >> 2) ^ (armTarget >> 14)) & DYN_CACHE_MASK;
}

static inline void dynCacheResetCpu(int cpuIdx)
{
    DynCacheEntry *const tbl = s_dynCache[cpuIdx];
    for (uint32_t i = 0; i < DYN_CACHE_SIZE; i++)
        tbl[i].armTarget = DYN_CACHE_INVALID;
}

static inline void dynCacheResetAll()
{
    dynCacheResetCpu(0);
    dynCacheResetCpu(1);
}

static inline void dynCacheInvalidateEntry(int cpuIdx, uint32_t pc, bool thumb)
{
    const uint32_t armTarget = pc | (thumb ? 1u : 0u);
    DynCacheEntry &e = s_dynCache[cpuIdx][dynCacheIdx(armTarget)];
    if (e.armTarget == armTarget) e.armTarget = DYN_CACHE_INVALID;
}

#endif

void ArmPpcJit::ensureTables()
{
    if (ArmPpcJit::blockTable[0]) return;
    const size_t blkBytes = sizeof(ArmPpcJit::BlockEntry) * ArmPpcJit::BLOCK_TABLE_SIZE;
    ArmPpcJit::BlockEntry *blkMem = static_cast<ArmPpcJit::BlockEntry *>(jitAllocMem2(blkBytes * 3u));
    if (!blkMem) Noods_FatalOom("jit_blockTable", blkBytes * 3u);
    ArmPpcJit::blockTable[0] = blkMem;
    ArmPpcJit::blockTable[1] = blkMem + ArmPpcJit::BLOCK_TABLE_SIZE;
    ArmPpcJit::blockTable[2] = blkMem + ArmPpcJit::BLOCK_TABLE_SIZE * 2u;
    ArmPpcJit::arm9Table = ArmPpcJit::blockTable[ArmPpcJit::soloBit ? 2 : 0];
    const size_t candPcBytes = sizeof(uint32_t) * CAND_CONTEXTS * ArmPpcJit::BLOCK_TABLE_SIZE;
    s_candPc = static_cast<uint32_t (*)[ArmPpcJit::BLOCK_TABLE_SIZE]>(jitAllocMem2(candPcBytes));
    if (!s_candPc) Noods_FatalOom("jit_candPc", candPcBytes);
    const size_t candHitsBytes = sizeof(uint8_t) * CAND_CONTEXTS * ArmPpcJit::BLOCK_TABLE_SIZE;
    s_candHits = static_cast<uint8_t (*)[ArmPpcJit::BLOCK_TABLE_SIZE]>(jitAllocMem2(candHitsBytes));
    if (!s_candHits) Noods_FatalOom("jit_candHits", candHitsBytes);
#if NOODS_DIRECT_CHAIN
    ensureDirectChainTables();
#endif
}
static inline unsigned candidateContext(unsigned cpuIdx)
{
    return (NOODS_JIT_CONTEXT_CANDIDATES && cpuIdx == 0 && ArmPpcJit::soloBit) ? 2u : cpuIdx;
}

// The slot a new block for pc goes in: the one that holds this pc already, else the first
// one, in probe order, with nothing compiled since the last pool wrap. With every slot taken,
// the block in the home slot is replaced, and *evicts says so.
// NOODS_JIT_WAY_STRESS (test builds) fills the last slot first, so the later probes get used.
#ifndef NOODS_JIT_WAY_STRESS
#define NOODS_JIT_WAY_STRESS 0
#endif
uint8_t ArmPpcJit::bucketSpilled[3][BLOCK_TABLE_SIZE / BLOCK_WAYS];

ArmPpcJit::BlockEntry *ArmPpcJit::blockSlotFor(BlockEntry *table, size_t home, uint32_t pc, bool *evicts)
{
    // A stale entry keeps its pc across a pool wrap, which clears the flags: set the flag here too.
    const auto use = [&](size_t way) {
        if (way >= 2) spillFlag(table, home) = 1;
        return &table[home ^ BLOCK_WAY_XOR[way]];
    };
    for (size_t way = 0; way < BLOCK_WAYS; way++)
        if (table[home ^ BLOCK_WAY_XOR[way]].pc == pc) return use(way);
    for (size_t i = 0; i < BLOCK_WAYS; i++) {
        const size_t way = NOODS_JIT_WAY_STRESS ? BLOCK_WAYS - 1 - i : i;
        const BlockEntry *e = &table[home ^ BLOCK_WAY_XOR[way]];
        if (!(e->epochAndFlags & 1u) || (e->epochAndFlags >> 2) != currentEpoch) return use(way);
    }
    if (evicts) *evicts = true;
    return &table[home];
}

#if NOODS_JIT_CHURN_STATS
// Diagnostic: does a new block start inside a block that already exists? One bit per guest
// halfword (addresses folded to 4 MiB), per block table: 0 ARM9 solo, 1 ARM7, 2 ARM9 dual.
static constexpr uint32_t CHURN_BITS = 1u << 21;
enum { CHURN_FRESH, CHURN_INSIDE, CHURN_AGAIN, CHURN_KINDS };
static uint8_t *s_churnStart[3], *s_churnInside[3];
static uint32_t s_churnBlocks[3][CHURN_KINDS];
static uint64_t s_churnBytes[3][CHURN_KINDS];

// Every compile, for sd:/jit_compiles.bin: frame, pc, and table | kind << 2 | instrs << 8 | bytes << 16.
struct ChurnLogEntry {
    uint32_t frame, pc, info;
};
static uint32_t s_churnWipes, s_churnWipeEpochBumps; // candidate-table wipes, and those that hit code
static constexpr uint32_t CHURN_LOG_MAX = 40000;
static ChurnLogEntry *s_churnLog;
static uint32_t s_churnLogCount;
uint32_t g_churnFrame;

void churnDumpLog(FILE *f)
{
    if (s_churnLog) fwrite(s_churnLog, sizeof(ChurnLogEntry), s_churnLogCount, f);
}

// The code pool and the ARM9 and ARM7 block tables, for looking at emitted code offline.
void ArmPpcJit::churnDumpPool(FILE *pool, FILE *tables)
{
    fwrite(codePool, sizeof(uint32_t), poolWordsUsed, pool);
    fwrite(blockTable[2], sizeof(BlockEntry), BLOCK_TABLE_SIZE, tables);
    fwrite(blockTable[1], sizeof(BlockEntry), BLOCK_TABLE_SIZE, tables);
}

static void churnClear()
{
    for (unsigned table = 0; table < 3; table++) {
        if (s_churnStart[table]) std::memset(s_churnStart[table], 0, CHURN_BITS / 8);
        if (s_churnInside[table]) std::memset(s_churnInside[table], 0, CHURN_BITS / 8);
    }
}

static void churnRecord(unsigned table, uint32_t pc, unsigned instrs, unsigned step, uint64_t bytes)
{
    if (!s_churnStart[table]) {
        s_churnStart[table] = static_cast<uint8_t *>(jitAllocMem2(CHURN_BITS / 8));
        s_churnInside[table] = static_cast<uint8_t *>(jitAllocMem2(CHURN_BITS / 8));
        if (!s_churnStart[table] || !s_churnInside[table]) Noods_FatalOom("jit_churn", CHURN_BITS / 8);
        std::memset(s_churnStart[table], 0, CHURN_BITS / 8);
        std::memset(s_churnInside[table], 0, CHURN_BITS / 8);
    }
    auto bit = [](uint32_t address) { return (address >> 1) & (CHURN_BITS - 1); };
    const uint32_t first = bit(pc);
    unsigned kind = CHURN_FRESH;
    if (s_churnInside[table][first >> 3] & (1u << (first & 7)))
        kind = CHURN_INSIDE;
    else if (s_churnStart[table][first >> 3] & (1u << (first & 7)))
        kind = CHURN_AGAIN;
    s_churnBlocks[table][kind]++;
    s_churnBytes[table][kind] += bytes;
    if (!s_churnLog) s_churnLog = static_cast<ChurnLogEntry *>(jitAllocMem2(sizeof(ChurnLogEntry) * CHURN_LOG_MAX));
    if (s_churnLog && s_churnLogCount < CHURN_LOG_MAX)
        s_churnLog[s_churnLogCount++] = {g_churnFrame, pc,
                                         table | (kind << 2) | (instrs << 8) | ((uint32_t)bytes << 16)};
    s_churnStart[table][first >> 3] |= (uint8_t)(1u << (first & 7));
    for (unsigned i = 1; i < instrs; i++) {
        const uint32_t b = bit(pc + i * step);
        s_churnInside[table][b >> 3] |= (uint8_t)(1u << (b & 7));
    }
}
#endif

// ---- Native guest load/store classification (ARM & Thumb) ----
static inline bool isRegShiftAluArm(bool arm7, uint32_t opcode);
// v1.113: ARM9 MUL/MLA and UMULL/UMLAL/SMULL/SMLAL without S and without PC operands
// (fixed 2 / 3 cycles on the ARM9; the ARM7 timing is data dependent and stays interpreted).
#ifndef NO_TMUL
#define NO_TMUL 0 // v1.117: on, as single-instruction blocks only (see headTMul)
#endif
#ifndef NO_AMUL
#define NO_AMUL 0
#endif
static inline bool isNativeMulArm(bool arm7, uint32_t op)
{
    if (NO_AMUL) return false;
    if (arm7) return false;
    if ((op & 0x0F0000F0u) != 0x00000090u) return false;
    if (op & 0x00100000u) return false;                  // S forms
    if ((op & 0x00C00000u) == 0x00400000u) return false; // undefined space
    if ((op & 0xFu) == 15u || ((op >> 8) & 0xFu) == 15u || ((op >> 16) & 0xFu) == 15u) return false;
    const bool lng = (op & 0x00800000u) != 0, acc = (op & 0x00200000u) != 0;
    if ((lng || acc) && ((op >> 12) & 0xFu) == 15u) return false;
    return true;
}
static inline bool isNativeArm7Mul(uint32_t op)
{
    if (NO_AMUL) return false;
    if ((op >> 28) == 0xFu) return false;
    if ((op & 0x0F0000F0u) != 0x00000090u) return false;
    if (op & 0x00100000u) return false;                  // S forms
    if ((op & 0x00C00000u) == 0x00400000u) return false; // undefined space
    if ((op & 0xFu) == 15u || ((op >> 8) & 0xFu) == 15u || ((op >> 16) & 0xFu) == 15u) return false;
    const bool lng = (op & 0x00800000u) != 0, acc = (op & 0x00200000u) != 0;
    if ((lng || acc) && ((op >> 12) & 0xFu) == 15u) return false;
    return true;
}
static inline bool isNativeDspMulArm(bool arm7, uint32_t op)
{
    if (NO_AMUL) return false;
    if (arm7) return false;
    if ((op & 0x0E000010u) != 0x00000000u) return false;
    const uint8_t rd = (uint8_t)((op >> 16) & 0xFu);
    const uint8_t rn = (uint8_t)((op >> 12) & 0xFu);
    const uint8_t rs = (uint8_t)((op >> 8) & 0xFu);
    const uint8_t rm = (uint8_t)(op & 0xFu);
    if (rd == 15u || rs == 15u || rm == 15u) return false;
    if ((op & 0x0FF00090u) == 0x01000080u) return rn != 15u; // SMLAxy
    if ((op & 0x0FF00090u) == 0x01600080u) return true;      // SMULxy
    if ((op & 0x0FF000B0u) == 0x012000A0u) return true;      // SMULWy
    if ((op & 0x0FF000B0u) == 0x01200080u) return rn != 15u; // SMLAWy
    if ((op & 0x0FF00090u) == 0x01400080u) return rn != 15u; // SMLALxy
    return false;
}
static inline bool isNativePushPopArm(uint32_t op)
{
    if ((op >> 28) == 0xFu) return false;
    if ((op & 0x0E000000u) != 0x08000000u) return false; // LDM/STM
    if ((op & (1u << 22)) != 0u) {                       // S=1 user-bank LDM^/STM^ (no PC, no writeback, AL)
        if ((op >> 28) != 0xEu || (op & (1u << 21)) != 0u) return false;
    }
    const uint16_t mask = (uint16_t)(op & 0xFFFFu);
    if (mask == 0u || (mask & (1u << 15)) != 0u) return false;
    const uint8_t rn = (uint8_t)((op >> 16) & 0xFu);
    if (rn == 15u) return false;
    if ((op & (1u << 21)) != 0u && (mask & (1u << rn)) != 0u) return false; // writeback with Rn in list
    return true;
}
static inline bool isNativeSwpArm(uint32_t op)
{
    if ((op >> 28) != 0xEu) return false;
    if ((op & 0x0FB00FF0u) != 0x01000090u) return false; // SWP (B=0) / SWPB (B=1)
    if (((op >> 16) & 0xFu) == 15u || ((op >> 12) & 0xFu) == 15u || (op & 0xFu) == 15u) return false;
    return true;
}
static inline bool isMemClassArm(uint32_t op)
{
    if ((op & 0x0C000000u) == 0x04000000u) return true;
    if ((op & 0x0E000090u) == 0x00000090u && (op & 0x60u) != 0) return true;
    if (isNativePushPopArm(op) || isNativeSwpArm(op)) return true;
    return false;
}

#ifndef NOODS_JIT_DISPSTAT_FAST
#define NOODS_JIT_DISPSTAT_FAST 1
#endif
#ifndef NOODS_JIT_KEYINPUT_FAST
#define NOODS_JIT_KEYINPUT_FAST 1
#endif
#ifndef NOODS_JIT_IPCSYNC_FAST
#define NOODS_JIT_IPCSYNC_FAST 1
#endif

// Native LDR / LDRB / LDRH / LDRSB / LDRSH (pre- or post-indexed, immediate or register offsets)
static inline bool isNativeLoadArm(bool arm7, uint32_t op)
{
    (void)arm7;
    if ((op >> 28) == 0xFu) return false;
    if (((op >> 12) & 0xFu) == 15u) return false; // Rd != PC
    if ((op & (1u << 20)) == 0) return false;     // L = 1
    const bool pre = (op & (1u << 24)) != 0;
    const bool wb = ((op & (1u << 21)) != 0) || !pre;
    const uint8_t rn = (uint8_t)((op >> 16) & 0xFu);
    const uint8_t rd = (uint8_t)((op >> 12) & 0xFu);
    if (rn == 15 && (!pre || wb)) return false;
    if (!pre && (op & (1u << 21)) != 0) return false; // LDRT / LDRBT (unprivileged user-mode loads)
    if (wb && rn == rd) return false;
    if ((op & 0x0C000000u) == 0x04000000u) { // LDR / LDRB
        if ((op & (1u << 25)) != 0) {
            if (rn == 15) return false;
            if ((op & (1u << 4)) != 0) return false;
            if ((op & 0xFu) == 15u) return false;
            if (((op >> 5) & 3u) == 3u && ((op >> 7) & 0x1Fu) == 0u) return false; // exclude RRX
        }
        return true;
    }
    if ((op & 0x0E000090u) == 0x00000090u && (op & 0x60u) != 0u) { // LDRH / LDRSB / LDRSH
        if ((op & (1u << 22)) == 0) {                              // register offset
            if (rn == 15) return false;
            if ((op & 0xF00u) != 0) return false;
            if ((op & 0xFu) == 15u) return false;
        }
        return true;
    }
    return false;
}

// Native STR / STRB / STRH, pre- or post-indexed, immediate or LSL register offsets, unconditional, Rn/Rd != PC.
// Excludes P=0, W=1 (unprivileged STRT/STRBT) so privilege-override instructions stay in the interpreter.
static inline bool isNativeStoreArm(bool arm7, uint32_t op)
{
    (void)arm7;
    if ((op >> 28) == 0xFu) return false;
    if ((op & (1u << 20)) != 0) return false; // L = 0 (store)
    if (((op >> 16) & 0xFu) == 15u) return false;
    if (((op >> 12) & 0xFu) == 15u) return false;
    const bool pre = (op & (1u << 24)) != 0;
    const bool wb = (op & (1u << 21)) != 0;
    if ((op & 0x0C000000u) == 0x04000000u) { // STR / STRB
        if (!pre && wb) return false;        // STRT / STRBT
        if ((op & (1u << 25)) != 0) {
            if ((op & (1u << 4)) != 0) return false;
            if ((op & 0xFu) == 15u) return false;
            if (((op >> 5) & 3u) == 3u && ((op >> 7) & 0x1Fu) == 0u) return false; // exclude RRX
        }
        return true;
    }
    if ((op & 0x0E000090u) != 0x00000090u || (op & 0xF0u) != 0xB0u) return false; // STRH
    if ((op & (1u << 22)) == 0) {                                                 // register offset (unshifted)
        if ((op & 0xF00u) != 0) return false;
        if ((op & 0xFu) == 15u) return false;
    }
    return true;
}

static inline bool isNativeMrcArm(bool arm7, uint32_t op)
{
    if (arm7) return false;
    if ((op >> 28) != 0xEu) return false;
    if ((op & 0x0F100F10u) != 0x0E100F10u) return false;
    uint8_t rd = (uint8_t)((op >> 12) & 0xFu);
    if (rd == 15u) return false;
    return true;
}

// ARM9 CP15 c7 cache/write-buffer maintenance MCRs are pure 1-cycle no-ops in Cp15::write,
// except wait-for-interrupt (cm=0,cp=4 and cm=8,cp=2) which halt the CPU.
static inline bool isNativeMcrNopArm(bool arm7, uint32_t op)
{
    if (arm7) return false;
    if ((op >> 28) != 0xEu) return false;
    if ((op & 0x0F100F10u) != 0x0E000F10u) return false;
    if (((op >> 16) & 0xFu) != 7u) return false;
    const uint8_t cm = (uint8_t)(op & 0xFu);
    const uint8_t cp = (uint8_t)((op >> 5) & 0x7u);
    if ((cm == 0u && cp == 4u) || (cm == 8u && cp == 2u)) return false;
    return true;
}

// Unconditional MRS Rd, CPSR (R=0) or MRS Rd, SPSR (R=1), Rd != PC (ARM9 & ARM7).
static inline bool isNativeMrsAllArm(uint32_t op)
{
    if ((op >> 28) != 0xEu) return false;
    if ((op & 0x0FBF0FFFu) != 0x010F0000u) return false;
    return ((op >> 12) & 0xFu) != 15u;
}

// Unconditional MSR CPSR_{c|f}, Rm (R=0), Rm != PC (ARM9 & ARM7), runtime-guarded for mode/T/IRQ.
static inline bool isNativeMsrCpsrRegArm(uint32_t op)
{
    if ((op >> 28) != 0xEu) return false;
    if ((op & 0x0FB0FFF0u) != 0x0120F000u) return false;
    if ((op & 0xFu) == 15u) return false;
    return (op & ((1u << 16) | (1u << 19))) != 0u;
}

static inline bool isNativeLoadThumb(uint16_t op)
{
    if ((op & 0xF800u) == 0x4800u) return true;                              // LDR Rd, [PC, #imm8]
    if ((op & 0xF000u) == 0x5000u && (op & 0x0E00u) >= 0x0600u) return true; // LDSB/LDR/LDRH/LDRB/LDSH Rd, [Rb, Ro]
    if ((op & 0xF800u) == 0x6800u) return true;                              // LDR Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x7800u) return true;                              // LDRB Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x8800u) return true;                              // LDRH Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x9800u) return true;                              // LDR Rd, [SP, #imm8]
    return false;
}

static inline bool isNativeStoreThumb(uint16_t op)
{
    if ((op & 0xF000u) == 0x5000u && (op & 0x0E00u) < 0x0600u) return true; // STR/STRH/STRB Rd, [Rb, Ro]
    if ((op & 0xF800u) == 0x6000u) return true;                             // STR Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x7000u) return true;                             // STRB Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x8000u) return true;                             // STRH Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x9000u) return true;                             // STR Rd, [SP, #imm8]
    return false;
}

static inline bool isNativePushPopThumb(uint16_t op)
{
    if ((op & 0xFE00u) == 0xB400u && (op & 0x01FFu) != 0u) return true; // PUSH {rlist[, lr]}
    if ((op & 0xFF00u) == 0xBC00u && (op & 0x00FFu) != 0u) return true; // POP {rlist}
    if ((op & 0xF800u) == 0xC800u && (op & 0x00FFu) != 0u) return true; // LDMIA Rb!, {rlist}
    if ((op & 0xF800u) == 0xC000u && (op & 0x00FFu) != 0u && (op & (1u << ((op >> 8) & 7u))) == 0u)
        return true; // STMIA Rb!, {rlist} (base not in list)
    return false;
}
static inline bool isPcDestLoadTerminatorThumb(uint16_t op)
{
    return (op & 0xFF00u) == 0xBD00u; // POP {rlist, pc}
}

// ARM LDR/LDRB/LDRH with Rd == 15: a computed branch. Only pre-indexed forms are compiled natively;
// post-indexed / unprivileged forms keep their old interpreter fallback. Non-PC loads are untouched.
static inline bool isPcDestLoadTerminatorArm(bool arm7, uint32_t op)
{
    if ((op >> 28) == 0xFu) return false;
    // ADD{cond} pc, pc, Rm, LSL #imm (S=0, Rn=15, Rd=15, Rm!=15) jump table
    if ((op & 0x0FF0F070u) == 0x008FF000u && (op & 0xFu) != 15u) return true;
    // ARM9 IRQ return: SUBS pc, lr, #4
    if (!arm7 && op == 0xE25EF004u) return true;
    // LDM ... PC (S=0, L=1, R15 in mask) OR conditional LDM/STM (S=0, cond != AL, no R15)
    if ((op & 0x0E400000u) == 0x08000000u) {
        const uint16_t mask = (uint16_t)(op & 0xFFFFu);
        if (mask == 0u) return false;
        const uint8_t rn = (uint8_t)((op >> 16) & 0xFu);
        if (rn == 15u) return false;
        if ((op & (1u << 21)) != 0u && (mask & (1u << rn)) != 0u) return false;
        const bool isLoad = (op & (1u << 20)) != 0u;
        if (isLoad && (mask & (1u << 15)) != 0u) return true;             // LDM ... PC
        if ((op >> 28) != 0xEu && (mask & (1u << 15)) == 0u) return true; // conditional LDM/STM (no PC)
        return false;
    }
    if (((op >> 12) & 0xFu) != 15u) return false;
    if ((op & (1u << 20)) == 0) return false; // L (load)
    const bool pre = (op & (1u << 24)) != 0;
    const bool wb = (op & (1u << 21)) != 0;
    const uint8_t rn = (uint8_t)((op >> 16) & 0xFu);
    if (!pre && wb) return false;                // LDRT / LDRBT
    if (rn == 15u && (!pre || wb)) return false; // PC base with post-index or writeback
    if ((op & 0x0C000000u) == 0x04000000u) {     // LDR / LDRB
        if ((op & (1u << 25)) != 0) {            // register offset
            if (rn == 15u) return false;
            if ((op & (1u << 4)) != 0) return false;
            if ((op & 0xFu) == 15u) return false;
            if (((op >> 5) & 3u) == 3u && ((op >> 7) & 0x1Fu) == 0u)
                return false; // exclude RRX      // only LSL-scaled register offsets
        }
        return true;
    }
    if ((op & 0x0E000090u) == 0x00000090u && (op & 0xF0u) == 0xB0u) { // LDRH only
        if ((op & (1u << 22)) == 0) {                                 // register offset (unshifted)
            if (rn == 15u) return false;
            if ((op & 0xF00u) != 0) return false;
            if ((op & 0xFu) == 15u) return false;
        }
        return true;
    }
    return false;
}


// Fallback pool in MEM1 for GBA (whose large ROMs need the shared arena) and
// systems with insufficient arena space. NDS can use a larger shared-arena pool.
// Aligned executable code pool directly in fast Wii MEM1 1T-SRAM (0x80xxxxxx):
// 1. Real Wii hardware: 4x lower I-cache refill latency than DDR2 MEM2 (0x90xxxxxx).
// 2. Dolphin JIT64/JITArm64: FastBlockMap ONLY covers MEM1 (0x80000000..0x81FFFFFF)!
//    Putting JIT code in MEM2 forced every single `bctr` block entry to miss FastBlockMap
//    and trap out of native x86_64/ARM64 JIT into C++ slow lookup!
// Test only: reducing fallback frees MEM1 for the shared NDS arena.
// A tiny GBA/low-memory fallback is deliberately NOT release-safe.
// Small static emergency fallback (64 KiB) so NDS mode donates ~960 KiB more MEM1
// to the shared JIT arena; standalone GBA allocates a 1 MiB fallback on demand.
#ifndef NOODS_TEST_FALLBACK_POOL_WORDS
#define NOODS_TEST_FALLBACK_POOL_WORDS 16384
#endif
alignas(32) static uint32_t s_mem1CodePool[NOODS_TEST_FALLBACK_POOL_WORDS];
static size_t s_codeCapacityWords = sizeof(s_mem1CodePool) / sizeof(uint32_t);
static uint32_t *s_dynFallbackPool = nullptr;
static uint32_t *selectFallbackPool(size_t &capacityWords)
{
    if (!s_dynFallbackPool) s_dynFallbackPool = static_cast<uint32_t *>(jitAllocMem2(1024u * 1024u));
    if (s_dynFallbackPool) {
        capacityWords = 262144u;
        return s_dynFallbackPool;
    }
    capacityWords = sizeof(s_mem1CodePool) / sizeof(uint32_t);
    return s_mem1CodePool;
}
static size_t s_requestedPoolWords = 0;

uint32_t *ArmPpcJit::codePool = nullptr;
size_t ArmPpcJit::poolWordsUsed = 0;
size_t ArmPpcJit::poolLimitWords = ArmPpcJit::DEFAULT_POOL_WORDS;
uint32_t ArmPpcJit::currentEpoch = 1;
uint32_t ArmPpcJit::soloBit = 0;
void ArmPpcJit::setSolo(bool solo)
{
    ensureTables();
    soloBit = (NOODS_STORE_EXIT && solo) ? 1u : 0u;
    arm9Table = blockTable[soloBit ? 2 : 0];
}
bool ArmPpcJit::initialized = false;

#if !NOODS_JIT_BLOCKS
ArmPpcJit::StubEntry ArmPpcJit::stubTable[2][ArmPpcJit::STUB_TABLE_SIZE];
#endif
ArmPpcJit::BlockEntry *ArmPpcJit::blockTable[3] = {nullptr, nullptr, nullptr};
ArmPpcJit::BlockEntry *ArmPpcJit::arm9Table = nullptr;
uint32_t ArmPpcJit::pageEpoch[2][ArmPpcJit::PAGE_EPOCH_SIZE];
uint32_t ArmPpcJit::pageHasBlockBits[2][ArmPpcJit::PAGE_EPOCH_SIZE / 32];
uint32_t ArmPpcJit::codeLineBits[ArmPpcJit::CODE_LINE_WORDS];
ArmPpcJit::Stats ArmPpcJit::stats = {};

#if NOODS_JIT_STATS
// Diagnostics: interpreter fallbacks per CPU by opcode class (ARM bits 27-20, Thumb bits 15-8).
static uint32_t s_fbHist[2][2][256], s_fbHistLast[2][2][256];
#endif
// Predecoded non-virtual handler tables: same interpreter bodies and timing.
// Only the C++ member-pointer dispatch mechanics are removed. Exotic member
// pointers retain the original checked member call via fallbackArm/Thumb.
#if NOODS_DIRECT_HANDLERS
using ArmDirectHandler = int (*)(Interpreter *, uint32_t);
using ThumbDirectHandler = int (*)(Interpreter *, uint16_t);
static ArmDirectHandler s_armDirect[4096];
static ThumbDirectHandler s_thumbDirect[1024];
#endif
int ArmPpcJit::dispatchArm(Interpreter *cpu, uint32_t opcode)
{
#if NOODS_DIRECT_HANDLERS
#if NOODS_JIT_STATS
    s_fbHist[cpu->arm7 ? 1 : 0][0][(opcode >> 20) & 0xFF]++;
    s_fbHistLast[cpu->arm7 ? 1 : 0][0][(opcode >> 20) & 0xFF] = opcode;
#endif
    return s_armDirect[((opcode >> 16) & 0xFF0u) | ((opcode >> 4) & 15u)](cpu, opcode);
#else
    return fallbackArm(cpu, opcode);
#endif
}
int ArmPpcJit::dispatchThumb(Interpreter *cpu, uint32_t opcode)
{
#if NOODS_DIRECT_HANDLERS
#if NOODS_JIT_STATS
    s_fbHist[cpu->arm7 ? 1 : 0][1][(opcode >> 8) & 0xFF]++;
    s_fbHistLast[cpu->arm7 ? 1 : 0][1][(opcode >> 8) & 0xFF] = opcode;
#endif
    return s_thumbDirect[(opcode >> 6) & 0x3FFu](cpu, (uint16_t)opcode);
#else
    return fallbackThumb(cpu, opcode);
#endif
}

int ArmPpcJit::fallbackArm(Interpreter *cpu, uint32_t opcode)
{
#if NOODS_ACWW_SAMPLE
    acwwMaybeSample(cpu->arm7 ? 3u : 2u, cpu->registersUsr[15] - 8u, opcode, false);
#endif
#if NOODS_JIT_STATS
    s_fbHist[cpu->arm7 ? 1 : 0][0][(opcode >> 20) & 0xFF]++;
    s_fbHistLast[cpu->arm7 ? 1 : 0][0][(opcode >> 20) & 0xFF] = opcode;
#endif
    return (cpu->*Interpreter::armInstrs[((opcode >> 16) & 0xFF0) | ((opcode >> 4) & 0xF)])(opcode);
}

// v1.117: body of a "step block" (see tryExecuteBlock). Entered from fastDispatch, which has
// advanced R15/pcData by one instruction but has not shifted the pipeline; this does the rest
// of what Interpreter::runOpcode + executeThumb do before the handler runs.
int ArmPpcJit::stepThumb(Interpreter *cpu, uint32_t opcode)
{
#if NOODS_JIT_POLL_SKIP
    pollEpoch++;
#endif
    cpu->pipeline[0] = cpu->pipeline[1];
    cpu->pipeline[1] = U8TO16(cpu->pcData, 0);
    return dispatchThumb(cpu, opcode);
}

static inline void emitLoadImm32(uint32_t *&p, uint8_t rd, uint32_t val);
// v1.121: the same for ARM code. The dispatcher has already found the condition true.
int ArmPpcJit::stepArm(Interpreter *cpu, uint32_t opcode)
{
    cpu->pipeline[0] = cpu->pipeline[1];
    cpu->pipeline[1] = U8TO32(cpu->pcData, 0);
    return dispatchArm(cpu, opcode);
}

// A depleted emission allowance cannot produce a new native block this VI.
// On a block miss, avoid walking the slow JIT lookup/warm-up/rejection path
// again for every interpreted instruction. The dispatcher has already checked
// the ARM condition and same-page fetch. MPU permission is still mandatory.
int ArmPpcJit::tryBudgetStep(Interpreter *cpu, uint32_t opcode, bool thumb, bool lookupMiss)
{
#if NOODS_BUDGET_DISPATCH && NOODS_JIT_CODEGEN_KIB > 0
    const bool budgetBlocked =
        s_codegenBytes >= NOODS_JIT_CODEGEN_KIB * 1024u && s_codegenVi == Wii_VideoRetraceCount();
    // A miss inside a block that is being stepped up to an event: the slow path would miss
    // the same lookup and interpret this one instruction (the no-fit test in tryExecuteBlock).
    const unsigned stepIdx = cpu->arm7 ? 1u : 0u;
    const bool stepping =
        NOODS_NOFIT_STEP_DIRECT && lookupMiss && noFitLen[stepIdx] &&
        (uint32_t)(cpu->registersUsr[15] - (thumb ? 2u : 4u) - noFitStart[stepIdx]) < noFitLen[stepIdx];
#if NOODS_REJECT_DISPATCH && !NOODS_JIT_ENTRY_ONLY && !NOODS_JIT_POLL_SKIP
    bool rejected = false;
    if (!budgetBlocked && lookupMiss && !stepping) {
        const unsigned cpuIdx = cpu->arm7 ? 1u : 0u;
        const uint32_t pc = cpu->registersUsr[15] - (thumb ? 2u : 4u);
        const unsigned bIdx = ((pc >> (thumb ? 1 : 2)) ^ (pc >> 17)) & (BLOCK_TABLE_SIZE - 1);
        const unsigned ci = candidateContext(cpuIdx);
        // The unchanged slow path refuses to emit at this exact rejected site.
        // Both live block homes were checked before lookupMiss was set. A stale
        // block hit must still reach tail-hash validation through the old path.
        rejected = s_candPc[ci][bIdx] == pc && s_candHits[ci][bIdx] == 0xFFu;
    }
    if (!budgetBlocked && !rejected && !stepping) return 0;
#else
    if (!budgetBlocked && !stepping) return 0;
#endif
    Core *core = cpu->core;
    if (core->gbaMode || core->dsiMode || !cpu->pcData) return 0;
    if (!cpu->arm7 && core->cp15.mpuRestricted) {
        if ((cpu->cpsr & 0x1Fu) == 0x10u) return 0;
        const uint32_t page = (cpu->registersUsr[15] - (thumb ? 2u : 4u)) >> 12;
        if (page != core->cp15.execOkPrivPage) {
            if (!core->cp15.mpuFastPriv || !(core->cp15.getPagePerm(page) & 0x04)) return 0;
            core->cp15.execOkPage = page;
            core->cp15.execOkPriv = 1;
            core->cp15.execOkPrivPage = page;
        }
    }
#if NOODS_REJECT_DISPATCH && !NOODS_JIT_ENTRY_ONLY && !NOODS_JIT_POLL_SKIP
    if (rejected) {
        const unsigned idx = cpu->arm7 ? 1u : 0u;
        const uint32_t pc = cpu->registersUsr[15] - (thumb ? 2u : 4u);
        const uint32_t noFitLimit = (!core->gbaMode && linkLimit) ? linkLimit : core->events.frontCycles;
        if (NOODS_NOFIT_CHAIN && pc == noFitNext[idx] && noFitLimit == noFitEv[idx])
            noFitNext[idx] = pc + (thumb ? 2u : 4u);
    }
#endif
    cpu->registersUsr[15] += thumb ? 2u : 4u;
    cpu->pcData += thumb ? 2u : 4u;
    if (thumb) return stepThumb(cpu, opcode);
#if NOODS_JIT_POLL_SKIP
    ++pollEpoch;
#endif
    return stepArm(cpu, opcode);
#else
    (void)cpu;
    (void)opcode;
    (void)thumb;
    (void)lookupMiss;
    return 0;
#endif
}

// v1.121: writes the step block of one instruction (see tryExecuteBlock) into the table.
// False if this instruction cannot have one; the caller then marks it "never".
bool ArmPpcJit::makeStepBlock(Interpreter *cpu, uint32_t instrPC, uint32_t opcode, uint32_t opcode1, bool thumb)
{
#if NOODS_STEP_BLOCK
    const uint32_t r15s = cpu->registersUsr[15];
    // v1p191 permits step blocks closer to a page end. R15 is pipelined
    // and is not necessarily instrPC + step at this call site. The inline
    // dispatcher has its own prefetch-boundary checks.
    //
    //
    //
    //
    //
    const uint32_t step = thumb ? 2u : 4u;
    if (cpu->core->gbaMode) return false;
    if ((instrPC & 0xFFFu) < 8u || (instrPC & 0xFFFu) > (0x1000u - step)) return false;
    if (thumb ? cpu->arm7 : !NOODS_STEP_ARM) return false;
    const int cpuIdx = cpu->arm7 ? 1 : 0;
    const size_t bIdx = ((instrPC >> (thumb ? 1 : 2)) ^ (instrPC >> 17)) & (BLOCK_TABLE_SIZE - 1);
    BlockEntry *const bTbl = cpuIdx ? blockTable[1] : arm9Table;
    BlockEntry *bp = blockSlotFor(bTbl, bIdx, instrPC);
    ensureSpace(32);
    alignCodePool();
    uint32_t *start = codePool + poolWordsUsed;
    uint32_t *p = start;
#if NOODS_JIT_PINNED
    {
        const int16_t offUsr = (int16_t)offsetof(Interpreter, registersUsr);
        const int16_t offCp = (int16_t)offsetof(Interpreter, cpsr);
        for (int i = 0; i < NOODS_JIT_PIN_GPRS; i++)
            *p++ = JitPpc::stw((uint8_t)(JitPpc::R20 + i), JitPpc::R31, (int16_t)(offUsr + i * 4));
        *p++ = JitPpc::stw((uint8_t)(JitPpc::R20 + NOODS_JIT_PIN_GPRS), JitPpc::R31, offCp);
    }
#endif
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, thumb ? (uint32_t)(uint16_t)opcode : opcode);
    emitLoadImm32(p, JitPpc::R12,
                  thumb ? (uint32_t)(uintptr_t)&ArmPpcJit::stepThumb : (uint32_t)(uintptr_t)&ArmPpcJit::stepArm);
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctrl();
    emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&jit_exit);
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctr();
    const size_t words = (size_t)(p - start);
    poolWordsUsed += words;
    flushCodeRange(start, words * sizeof(uint32_t));
#if NOODS_JIT_DYN_CACHE
    if (bp->code) {
        if (bTbl == blockTable[2])
            dynCacheInvalidateEntry(0, bp->pc, (bp->epochAndFlags & 2u) != 0);
        else if (bTbl == blockTable[1])
            dynCacheInvalidateEntry(1, bp->pc, (bp->epochAndFlags & 2u) != 0);
    }
#endif
#if NOODS_DIRECT_CHAIN
    if (bTbl == blockTable[2])
        unpatchDirectSlot(0, (size_t)(bp - blockTable[2]));
    else if (bTbl == blockTable[1])
        unpatchDirectSlot(1, (size_t)(bp - blockTable[1]));
#endif
    bp->pc = instrPC;
    bp->opcode0 = opcode;
    bp->opcode1 = opcode1;
    bp->tailHash = 0;
    bp->epochAndFlags = (currentEpoch << 2) | (thumb ? 3u : 1u);
    bp->pageEpoch = pageEpoch[cpuIdx][(instrPC >> 12) & (PAGE_EPOCH_SIZE - 1)];
    bp->instrCount = (uint16_t)(1u | 0x8000u);
    bp->prefixCycles = 0;
    bp->code = start;
    s_candHits[candidateContext(cpuIdx)][bIdx] = NOODS_JIT_HOT_VISITS;
    return true;
#else
    (void)cpu;
    (void)instrPC;
    (void)opcode;
    (void)opcode1;
    (void)thumb;
    return false;
#endif
}

// v1.121: ARM instructions that executeArmCore hands to the interpreter without a block
// lookup (LDM/STM, coprocessor, SWI, results written to R15) get their step block here, on
// the third visit like any block.
void ArmPpcJit::stepCandArm(Interpreter *cpu, uint32_t opcode)
{
#if NOODS_STEP_BLOCK && NOODS_STEP_ARM
    if (cpu->core->gbaMode) return;
    const uint32_t instrPC = cpu->registersUsr[15] - 8u;
    const int cpuIdx = cpu->arm7 ? 1 : 0;
    const size_t bIdx = ((instrPC >> 2) ^ (instrPC >> 17)) & (BLOCK_TABLE_SIZE - 1);
    BlockEntry *const bTbl = cpuIdx ? blockTable[1] : arm9Table;
    const uint32_t opcode1 = cpu->pipeline[0];
    const uint32_t flags = (currentEpoch << 2) | 1u;
    BlockEntry *bp = &bTbl[bIdx];
    for (size_t way = 1, ways = spillFlag(bTbl, bIdx) ? BLOCK_WAYS : 2;
         way < ways &&
         !(bp->pc == instrPC && bp->opcode0 == opcode && bp->opcode1 == opcode1 && bp->epochAndFlags == flags);
         way++)
        bp = &bTbl[bIdx ^ BLOCK_WAY_XOR[way]];
    if (bp->pc == instrPC && bp->opcode0 == opcode && bp->opcode1 == opcode1 && bp->epochAndFlags == flags) {
        bp->pageEpoch =
            pageEpoch[cpuIdx][(instrPC >> 12) & (PAGE_EPOCH_SIZE - 1)]; // one instruction, checked by opcode
        return;
    }
    if (s_candPc[candidateContext(cpuIdx)][bIdx] != instrPC) {
        s_candPc[candidateContext(cpuIdx)][bIdx] = instrPC;
        s_candHits[candidateContext(cpuIdx)][bIdx] = 1;
        return;
    }
    uint8_t ch = s_candHits[candidateContext(cpuIdx)][bIdx];
    if (ch == 0xFFu) return;
    if (++ch < NOODS_JIT_HOT_VISITS) {
        s_candHits[candidateContext(cpuIdx)][bIdx] = ch;
        return;
    }
    if (!codegenAllowed()) return;
    if (!makeStepBlock(cpu, instrPC, opcode, opcode1, false)) s_candHits[candidateContext(cpuIdx)][bIdx] = 0xFFu;
#else
    (void)cpu;
    (void)opcode;
#endif
}

// v1.117: slow path of a plain 32-bit store on the ARM9 (address not backed by a page, or on a
// line that holds compiled code). Does what the interpreter handler does - one
// Memory::write<uint32_t> - without decoding the opcode again, and hands a write to a
// geometry command port straight to the command FIFO, which is where it would end up.
int ArmPpcJit::storeWord9(Interpreter *cpu, uint32_t addr, uint32_t value)
{
    Core *core = cpu->core;
    uint32_t cmd;
    if (Gpu3D::commandPort(addr, cmd) && !core->memory.writeMap9A[addr >> 12] && !core->memory.mpuDataCheckActive) {
        core->gpu3D.writeCommandPort(cmd, value);
        return 1;
    }
    core->memory.write<uint32_t>(false, addr, value);
    return 1;
}

int ArmPpcJit::fallbackThumb(Interpreter *cpu, uint32_t opcode)
{
#if NOODS_ACWW_SAMPLE
    acwwMaybeSample(cpu->arm7 ? 3u : 2u, cpu->registersUsr[15] - 4u, opcode & 0xffffu, true);
#endif
#if NOODS_JIT_STATS
    s_fbHist[cpu->arm7 ? 1 : 0][1][(opcode >> 8) & 0xFF]++;
    s_fbHistLast[cpu->arm7 ? 1 : 0][1][(opcode >> 8) & 0xFF] = opcode;
#endif
    return (cpu->*Interpreter::thumbInstrs[(opcode >> 6) & 0x3FF])((uint16_t)opcode);
}

uintptr_t ArmPpcJit::resolveArmHandler(uint32_t opcode)
{
    struct Pmf {
        uintptr_t fn;
        ptrdiff_t adj;
    };
    Pmf pmf;
    auto m = Interpreter::armInstrs[((opcode >> 16) & 0xFF0u) | ((opcode >> 4) & 0xFu)];
    std::memcpy(&pmf, &m, sizeof(pmf));
    return ((pmf.fn & 1u) == 0 && pmf.adj == 0) ? pmf.fn : (uintptr_t)&ArmPpcJit::fallbackArm;
}

uintptr_t ArmPpcJit::resolveThumbHandler(uint16_t opcode)
{
    struct Pmf {
        uintptr_t fn;
        ptrdiff_t adj;
    };
    Pmf pmf;
    auto m = Interpreter::thumbInstrs[(opcode >> 6) & 0x3FFu];
    std::memcpy(&pmf, &m, sizeof(pmf));
    return ((pmf.fn & 1u) == 0 && pmf.adj == 0) ? pmf.fn : (uintptr_t)&ArmPpcJit::fallbackThumb;
}

int ArmPpcJit::condBranchArm(Interpreter *cpu, uint32_t opcode)
{
    switch (Interpreter::condition[((opcode >> 24) & 0xF0) | (cpu->cpsr >> 28)]) {
    case 0:
        return 1;
    case 2:
        return cpu->handleReserved(opcode);
    default:
        return (cpu->*Interpreter::armInstrs[((opcode >> 16) & 0xFF0) | ((opcode >> 4) & 0xF)])(opcode);
    }
}

int ArmPpcJit::execBranchArm(Interpreter *cpu, uint32_t opcode, int32_t remDelta, int32_t totalDelta,
                             int32_t prefixCycles)
{
    uint32_t oldR15 = cpu->registersUsr[15];
    uint8_t cond = (uint8_t)(opcode >> 28);
    if (cond != 0xEu) {
        uint8_t c = Interpreter::condition[((opcode >> 24) & 0xF0u) | (cpu->cpsr >> 28)];
        if (c == 0) {
            cpu->registersUsr[15] = oldR15 + (uint32_t)remDelta;
            uint8_t *pd = cpu->pcData + totalDelta;
            cpu->pcData = pd;
            cpu->pipeline[0] = U8TO32(pd - 4, 0);
            cpu->pipeline[1] = U8TO32(pd, 0);
            return prefixCycles + 1;
        }
        if (c == 2) {
            cpu->registersUsr[15] = oldR15 + (uint32_t)remDelta;
            uint8_t *pd = cpu->pcData + totalDelta;
            cpu->pcData = pd;
            cpu->pipeline[0] = U8TO32(pd - 4, 0);
            cpu->pipeline[1] = U8TO32(pd, 0);
            return prefixCycles + cpu->handleReserved(opcode);
        }
    }
    if ((opcode & 0x0E000000u) == 0x0A000000u) {
        int32_t offset = (int32_t)(opcode << 8) >> 6;
        uint32_t r15 = oldR15 + (uint32_t)remDelta;
        if (opcode & (1u << 24)) // BL
            *cpu->registers[14] = r15 - 4;
        uint32_t target = (r15 + (uint32_t)offset) & ~3u;
        uint32_t newR15 = target + 4u;
        if ((((target ^ oldR15) | (newR15 ^ oldR15)) >> 12) == 0) {
            uint8_t *pd = cpu->pcData + (int32_t)(newR15 - oldR15) + (totalDelta - remDelta);
            cpu->registersUsr[15] = newR15;
            cpu->pcData = pd;
            cpu->pipeline[0] = U8TO32(pd - 4, 0);
            cpu->pipeline[1] = U8TO32(pd, 0);
            return prefixCycles + 3;
        }
        cpu->registersUsr[15] = target;
        cpu->flushPipeline();
        return prefixCycles + 3;
    }
    // BX Rm / ARM9 BLX Rm. Read Rm before writing LR (Rm may be R14).
    cpu->registersUsr[15] = oldR15 + (uint32_t)remDelta;
    uint32_t target = *cpu->registers[opcode & 0xFu];
    if (!cpu->arm7 && (opcode & (1u << 5))) *cpu->registers[14] = cpu->registersUsr[15] - 4u;
    cpu->cpsr |= (target & 1u) << 5;
    cpu->registersUsr[15] = target;
    cpu->flushPipeline();
    return prefixCycles + 3;
}

int ArmPpcJit::execBranchThumb(Interpreter *cpu, uint32_t opcode, int32_t remDelta, int32_t totalDelta,
                               int32_t prefixCycles)
{
    uint32_t oldR15 = cpu->registersUsr[15];
    if ((opcode & 0xF000u) == 0xD000u) { // Bcc label
        if (!Interpreter::condition[((opcode >> 4) & 0xF0u) | (cpu->cpsr >> 28)]) {
            cpu->registersUsr[15] = oldR15 + (uint32_t)remDelta;
            uint8_t *pd = cpu->pcData + totalDelta;
            cpu->pcData = pd;
            cpu->pipeline[0] = U8TO16(pd - 2, 0);
            cpu->pipeline[1] = U8TO16(pd, 0);
            return prefixCycles + 1;
        }
        int32_t offset = (int32_t)(int8_t)(opcode & 0xFFu) << 1;
        uint32_t target = (oldR15 + (uint32_t)(remDelta + offset)) & ~1u;
        uint32_t newR15 = target + 2u;
        if ((((target ^ oldR15) | (newR15 ^ oldR15)) >> 12) == 0) {
            uint8_t *pd = cpu->pcData + (int32_t)(newR15 - oldR15) + (totalDelta - remDelta);
            cpu->registersUsr[15] = newR15;
            cpu->pcData = pd;
            cpu->pipeline[0] = U8TO16(pd - 2, 0);
            cpu->pipeline[1] = U8TO16(pd, 0);
            return prefixCycles + 3;
        }
        cpu->registersUsr[15] = target;
        cpu->flushPipeline();
        return prefixCycles + 3;
    }
    if ((opcode & 0xF800u) == 0xE000u) { // B label
        int32_t offset = ((int32_t)(int16_t)(opcode << 5)) >> 4;
        uint32_t target = (oldR15 + (uint32_t)(remDelta + offset)) & ~1u;
        uint32_t newR15 = target + 2u;
        if ((((target ^ oldR15) | (newR15 ^ oldR15)) >> 12) == 0) {
            uint8_t *pd = cpu->pcData + (int32_t)(newR15 - oldR15) + (totalDelta - remDelta);
            cpu->registersUsr[15] = newR15;
            cpu->pcData = pd;
            cpu->pipeline[0] = U8TO16(pd - 2, 0);
            cpu->pipeline[1] = U8TO16(pd, 0);
            return prefixCycles + 3;
        }
        cpu->registersUsr[15] = target;
        cpu->flushPipeline();
        return prefixCycles + 3;
    }
    if ((opcode & 0xFF00u) == 0x4700u) { // BX Rs or BLX Rs
        cpu->registersUsr[15] = oldR15 + (uint32_t)remDelta;
        uint32_t target = *cpu->registers[(opcode >> 3) & 0xFu];
        if (opcode & 0x0080u) { // BLX Rs (ARM9 only)
            *cpu->registers[14] = cpu->registersUsr[15] - 1;
        }
        cpu->cpsr &= ~((~target & 1u) << 5);
        cpu->registersUsr[15] = target;
        cpu->flushPipeline();
        return prefixCycles + 3;
    }
    // BL / BLX suffix (0xF800..0xFFFF or 0xE800..0xEFFF)
    uint32_t r15 = oldR15 + (uint32_t)remDelta;
    uint32_t offset = (opcode & 0x7FFu) << 1;
    if ((opcode & 0x1000u) == 0) { // BLX suffix (0xE800..0xEFFF, ARM9 only)
        cpu->cpsr &= ~(1u << 5);
    }
    uint32_t ret = r15 - 1;
    cpu->registersUsr[15] = *cpu->registers[14] + offset;
    *cpu->registers[14] = ret;
    cpu->flushPipeline();
    return prefixCycles + 3;
}

// v1.103: fast-forward for count-down delay loops ("SUBS Rd, Rd, #k ; BNE/BCS self").
//
// Called once on entry to such a self-loop block. It applies j iterations that are known
// to take the branch (Rd -= j * k) and returns j; the generated loop then runs the remaining
// iterations normally, always at least one, so the final SUBS still computes the flags and
// the real branch test decides the exit. Register, flags, exit and cycle count (the loop
// multiplies its per-iteration cost by the iteration counter) are the same as running every
// iteration.
// The Nitro SDK reads the cartridge with the CPU in this loop (registers vary):
//   L: LDR   Rv, [Rc]              ; ROMCTRL (Rc = 0x040001A4)
//      ANDS  Rt, Rv, #0x00800000   ; word ready?
//      BEQ   S
//      LDR   Rd, [Rp]              ; data port (Rp = 0x04100010)
//      CMP   Ri, #imm
//      STRCC Rd, [Rb, Ri, LSL #2]
//      ADDCC Ri, Ri, #1
//   S: ANDS  Rt2, Rv, #0x80000000  ; still busy?
//      BNE   L
// Run as instructions, every poll before the next word is ready is a trip through the I/O
// read path, and every word an interpreted load: Animal Crossing: Wild World spends about a
// tenth of its title screen here. matchCardPollLoop recognises the loop when its head block
// is compiled; execCardPollLoop then runs it with the same reads (the cartridge calls that
// Memory::readFallback makes for these two words) and stores, but skips the polls that would find
// no word ready in one step, up to the cycle the word is due. Cycles are charged as the
// interpreter charges these instructions (1 per instruction, 3 per taken branch), and the
// loop stops at the next scheduler event, leaving the CPU at its head.
bool ArmPpcJit::matchCardPollLoop(const uint8_t *code, uint32_t &packedRegs, uint32_t &cmpImm)
{
    uint32_t op[9];
    for (int i = 0; i < 9; i++) {
        uint32_t w;
        memcpy(&w, code + i * 4, 4);
#ifdef ENDIAN_BIG
        w = __builtin_bswap32(w);
#endif
        op[i] = w;
    }
    if ((op[0] & 0xFFF00FFFu) != 0xE5900000u) return false;
    const uint32_t rc = (op[0] >> 16) & 0xFu, rv = (op[0] >> 12) & 0xFu;
    if ((op[1] & 0xFFF00FFFu) != 0xE2100502u || ((op[1] >> 16) & 0xFu) != rv) return false;
    const uint32_t rt = (op[1] >> 12) & 0xFu;
    if (op[2] != 0x0A000003u) return false;
    if ((op[3] & 0xFFF00FFFu) != 0xE5900000u) return false;
    const uint32_t rp = (op[3] >> 16) & 0xFu, rd = (op[3] >> 12) & 0xFu;
    if ((op[4] & 0xFFF0F000u) != 0xE3500000u) return false;
    const uint32_t ri = (op[4] >> 16) & 0xFu;
    const uint32_t rot = ((op[4] >> 8) & 0xFu) * 2u, imm8 = op[4] & 0xFFu;
    const uint32_t imm = rot ? ((imm8 >> rot) | (imm8 << (32u - rot))) : imm8;
    if ((op[5] & 0xFFF00FF0u) != 0x37800100u || ((op[5] >> 12) & 0xFu) != rd || (op[5] & 0xFu) != ri) return false;
    const uint32_t rb = (op[5] >> 16) & 0xFu;
    if (op[6] != (0x32800001u | (ri << 16) | (ri << 12))) return false;
    if ((op[7] & 0xFFF00FFFu) != 0xE2100102u || ((op[7] >> 16) & 0xFu) != rv) return false;
    const uint32_t rt2 = (op[7] >> 12) & 0xFu;
    if (op[8] != 0x1AFFFFF6u) return false;
    // Rt, Rd and Rt2 may be the same register; everything else must be distinct
    const uint32_t fixed[5] = {rc, rv, rp, ri, rb};
    for (int a = 0; a < 5; a++) {
        if (fixed[a] >= 15u) return false;
        for (int b = a + 1; b < 5; b++)
            if (fixed[a] == fixed[b]) return false;
    }
    for (uint32_t r : {rt, rd, rt2}) {
        if (r >= 15u) return false;
        for (int a = 0; a < 5; a++)
            if (r == fixed[a]) return false;
    }
    packedRegs = rc | (rv << 4) | (rt << 8) | (rp << 12) | (rd << 16) | (ri << 20) | (rb << 24) | (rt2 << 28);
    cmpImm = imm;
    return true;
}

int ArmPpcJit::execCardPollLoop(Interpreter *cpu, uint32_t packedRegs, uint32_t instrPC, uint32_t cmpImm)
{
    // Entered at the block head: R15 and pcData are one instruction past the pipelined PC (see stepArm)
    Core *const core = cpu->core;
    if (cpu->registersUsr[15] - 8u != instrPC || cpu->halted || core->gbaMode || core->dsiMode ||
        core->memory.mpuDataCheckActive)
        return 0;
    uint32_t *const rc = cpu->registers[packedRegs & 0xFu];
    uint32_t *const rv = cpu->registers[(packedRegs >> 4) & 0xFu];
    uint32_t *const rt = cpu->registers[(packedRegs >> 8) & 0xFu];
    uint32_t *const rp = cpu->registers[(packedRegs >> 12) & 0xFu];
    uint32_t *const rd = cpu->registers[(packedRegs >> 16) & 0xFu];
    uint32_t *const ri = cpu->registers[(packedRegs >> 20) & 0xFu];
    uint32_t *const rb = cpu->registers[(packedRegs >> 24) & 0xFu];
    uint32_t *const rt2 = cpu->registers[(packedRegs >> 28) & 0xFu];
    if (*rc != 0x040001A4u || *rp != 0x04100010u) return 0;

    const uint32_t kSpin = 9u, kWord = 11u, kWordExit = 9u, kExit = 7u;
    CartridgeNds &cart = core->cartridgeNds;
    Interpreter &arm7 = core->interpreter[1];
    const uint32_t t0 = core->globalCycles;
    uint32_t t = t0, last = 0;
    bool exited = false;
    uint32_t vflag = cpu->cpsr & (1u << 28);
    auto limitNow = [&]() -> uint32_t {
        const uint32_t ev = core->events.frontCycles;
        uint32_t lim =
            (!core->gbaMode && linkLimit) ? linkLimit : (arm7.halted ? ev : (arm7.cycles < ev ? arm7.cycles : ev));
        return (int32_t)(ev - lim) < 0 ? ev : lim;
    };

    for (;;) {
        const uint32_t lim = limitNow();
        if ((int32_t)(lim - t) <= (int32_t)kWord || cpu->halted) break;
        core->globalCycles = t;
        const uint32_t v = cart.readRomCtrl(false); // what Memory::readFallback does for this word
        if (v & BIT(23)) {
            core->globalCycles = t + 3u;
            const uint32_t data = cart.readRomDataIn(false);
            *rv = v;
            *rt = v & 0x00800000u;
            *rd = data;
            const uint32_t idx = *ri, res = idx - cmpImm;
            vflag = (((idx ^ cmpImm) & (idx ^ res)) & 0x80000000u) >> 3;
            if (idx < cmpImm) {
                core->globalCycles = t + 5u;
                core->memory.write<uint32_t>(false, *rb + (idx << 2), data);
                *ri = idx + 1u;
            }
            *rt2 = v & 0x80000000u;
            last = (v & BIT(31)) ? kWord : kWordExit;
            t += last;
            if (!(v & BIT(31))) {
                exited = true;
                break;
            }
        } else if (v & BIT(31)) {
            // No word yet: skip every poll that would still find none
            uint32_t spins = 1u, at;
            if (cart.pendingWordAt(false, at) && (int32_t)(at - t) > 0) spins = (at - t + kSpin - 1u) / kSpin;
            const uint32_t room = (lim - t - 1u) / kSpin;
            if (spins > room) spins = room;
            if (!spins) break;
            *rv = v;
            *rt = 0u;
            *rt2 = 0x80000000u;
            last = kSpin;
            t += spins * kSpin;
        } else {
            *rv = v;
            *rt = 0u;
            *rt2 = 0u;
            last = kExit;
            t += kExit;
            exited = true;
            break;
        }
    }
    core->globalCycles = t0;
    if (t == t0) return 0;

    // Flags of the final ANDS (its rotated immediate has bit 31 set, so C = 1); V comes from the last CMP
    const uint32_t res = *rt2;
    cpu->cpsr = (cpu->cpsr & 0x0FFFFFFFu) | (res & 0x80000000u) | (res ? 0u : (1u << 30)) | (1u << 29) | vflag;
    const uint32_t target = exited ? instrPC + 36u : instrPC;
    cpu->pcData += (int32_t)(target + 4u - cpu->registersUsr[15]);
    cpu->registersUsr[15] = target + 4u;
    uint32_t p0, p1;
    memcpy(&p0, cpu->pcData - 4, 4);
    memcpy(&p1, cpu->pcData, 4);
#ifdef ENDIAN_BIG
    p0 = __builtin_bswap32(p0);
    p1 = __builtin_bswap32(p1);
#endif
    cpu->pipeline[0] = p0;
    cpu->pipeline[1] = p1;
    core->globalCycles = t - last;
    cpu->cycles = t - last;
    return (int)last;
}

// A three-instruction ARM wait on an I/O status bit, as the SDK uses for the geometry engine
// (GXSTAT) and for DMA channels (MI_WaitDma polls DMAxCNT):
//   L: LDR       Rv, [Rc]          ; Rc = 0x04000600, or 0x040000B8 + 12 * channel
//      ANDS/TST  (Rd,) Rv, #mask
//      BNE/BEQ   L
// Run as instructions every pass ends its block at the I/O load and goes through the
// dispatcher. Those registers are only changed by scheduled events (geometry commands, DMA
// transfers) and by the ARM9's own writes, so until the next event every pass reads the same
// value: when the branch would be taken, execIoWaitLoop applies all the passes that complete
// before the next event (or the ARM7's current time) in one step and leaves the CPU at the
// head with the registers and flags they leave. The last pass before the event runs for real.
bool ArmPpcJit::matchIoWaitLoop(const uint8_t *code, uint32_t &packed, uint32_t &mask)
{
    uint32_t op[3];
    for (int i = 0; i < 3; i++) {
        uint32_t w;
        memcpy(&w, code + i * 4, 4);
#ifdef ENDIAN_BIG
        w = __builtin_bswap32(w);
#endif
        op[i] = w;
    }
    if ((op[0] & 0xFFF00FFFu) != 0xE5900000u) return false;
    const uint32_t rc = (op[0] >> 16) & 0xFu, rv = (op[0] >> 12) & 0xFu;
    uint32_t rd;
    if ((op[1] & 0xFFF00000u) == 0xE2100000u)
        rd = (op[1] >> 12) & 0xFu; // ANDS
    else if ((op[1] & 0xFFF0F000u) == 0xE3100000u)
        rd = 0xFu; // TST: no destination
    else
        return false;
    if (((op[1] >> 16) & 0xFu) != rv) return false;
    bool loopWhileSet;
    if (op[2] == 0x1AFFFFFCu)
        loopWhileSet = true; // BNE
    else if (op[2] == 0x0AFFFFFCu)
        loopWhileSet = false; // BEQ
    else
        return false;
    if (rc >= 15u || rv >= 15u || rc == rv || rd == rc || (rd == 15u && (op[1] & 0xFFF00000u) == 0xE2100000u))
        return false;
    const uint32_t rot = ((op[1] >> 8) & 0xFu) * 2u, imm8 = op[1] & 0xFFu;
    mask = rot ? ((imm8 >> rot) | (imm8 << (32u - rot))) : imm8;
    packed = rc | (rv << 4) | (rd << 8) | ((loopWhileSet ? 1u : 0u) << 12) | ((rot ? 1u : 0u) << 13);
    return true;
}

int ArmPpcJit::execIoWaitLoop(Interpreter *cpu, uint32_t packed, uint32_t instrPC, uint32_t mask)
{
    Core *const core = cpu->core;
    // Entered at the block head: R15 and pcData are one instruction past the pipelined PC
    if (cpu->registersUsr[15] - 8u != instrPC || cpu->halted || core->gbaMode || core->memory.mpuDataCheckActive)
        return 0;
    const uint32_t addr = *cpu->registers[packed & 0xFu];
    uint32_t v;
    if (addr == 0x04000600u) {
        v = core->gpu3D.readGxStat(); // what Memory::readFallback returns for this word
    } else if (addr >= 0x040000B8u && addr <= 0x040000DCu && (addr - 0x040000B8u) % 12u == 0u) {
        v = core->dma[0].readDmaCnt((int)((addr - 0x040000B8u) / 12u)); // DMAxCNT, as ioRead9 reads it
    } else {
        return 0;
    }
    const uint32_t r = v & mask;
    if ((r != 0u) != (((packed >> 12) & 1u) != 0u)) return 0; // the loop exits on this pass

    const uint32_t kPass = 5u; // LDR 1, ANDS 1, taken branch 3
    Interpreter &arm7 = core->interpreter[1];
    const uint32_t t0 = core->globalCycles;
    const uint32_t ev = core->events.frontCycles;
    uint32_t lim =
        (!core->gbaMode && linkLimit) ? linkLimit : (arm7.halted ? ev : (arm7.cycles < ev ? arm7.cycles : ev));
    if ((int32_t)(ev - lim) < 0) lim = ev;
    if ((int32_t)(lim - t0) <= (int32_t)kPass) return 0;
    const uint32_t passes = (lim - t0 - 1u) / kPass;
    if (!passes) return 0;

    *cpu->registers[(packed >> 4) & 0xFu] = v;
    const uint32_t rd = (packed >> 8) & 0xFu;
    if (rd != 15u) *cpu->registers[rd] = r;
    uint32_t cpsr = (cpu->cpsr & 0x3FFFFFFFu) | (r & 0x80000000u) | (r ? 0u : (1u << 30));
    if ((packed >> 13) & 1u) cpsr = (cpsr & ~(1u << 29)) | ((mask >> 2) & (1u << 29));
    cpu->cpsr = cpsr;
    // Resume at the loop head: R15 = head + 4, pcData at it, pipeline = [op(head), op(head + 4)]
    uint8_t *const pCode = cpu->pcData - 4;
    cpu->registersUsr[15] = instrPC + 4u;
    cpu->pcData = pCode;
    uint32_t p0, p1;
    memcpy(&p0, pCode - 4, 4);
    memcpy(&p1, pCode, 4);
#ifdef ENDIAN_BIG
    p0 = __builtin_bswap32(p0);
    p1 = __builtin_bswap32(p1);
#endif
    cpu->pipeline[0] = p0;
    cpu->pipeline[1] = p1;
    const uint32_t t = t0 + passes * kPass;
    core->globalCycles = t - kPass;
    cpu->cycles = t - kPass;
    return (int)kPass;
}

int ArmPpcJit::execGxfifoCopyLoop(Interpreter *cpu, uint32_t packedRegs, uint32_t instrPC, uint32_t packedCycles)
{
    const uint32_t rn = packedRegs & 0xFu;
    const uint32_t rm = (packedRegs >> 4) & 0xFu;
    const uint32_t rt = (packedRegs >> 8) & 0xFu;
    const uint32_t rd = (packedRegs >> 12) & 0xFu;
    const uint32_t cond = (packedRegs >> 16) & 0xFu;

    const uint32_t dst = *cpu->registers[rd];
    if (__builtin_expect(((dst & ~0x3Cu) != 0x04000400u) || ((dst & 3u) != 0u), 0)) return 0;

    uint32_t src = *cpu->registers[rn];
    const uint32_t end = *cpu->registers[rm];
    auto condTrue = [&](uint32_t a, uint32_t b) -> bool {
        if (cond == 0xBu) return (int32_t)a < (int32_t)b;
        if (cond == 0x3u) return a < b;
        return a != b;
    };
    if (!condTrue(src, end) || (src & 3u) != 0u) return 0;

    Core *core = cpu->core;
    uint8_t *page = core->memory.readMap9A[src >> 12];
    if (__builtin_expect(!page, 0)) return 0;

    const uint32_t iterCycles = packedCycles & 0x1Fu;
    const uint32_t notTakenCycles = (packedCycles >> 5) & 0x1Fu;
    const uint32_t basePref = (packedCycles >> 10) & 0x1Fu;

    Interpreter &arm7 = core->interpreter[1];
    Gpu3D &g3d = core->gpu3D;
    uint32_t lastA = src;
    uint32_t word = 0u;

    auto setCmpFlags = [&](uint32_t a, uint32_t b) {
        const uint32_t res = a - b;
        uint32_t nzcv = 0u;
        if (res & 0x80000000u) nzcv |= (1u << 31);
        if (res == 0u) nzcv |= (1u << 30);
        if (a >= b) nzcv |= (1u << 29);
        if (((a ^ b) & (a ^ res)) & 0x80000000u) nzcv |= (1u << 28);
        cpu->cpsr = (cpu->cpsr & 0x0FFFFFFFu) | nzcv;
    };

    auto finishTaken = [&]() -> int {
        *cpu->registers[rn] = src;
        *cpu->registers[rt] = word;
        setCmpFlags(lastA, end);
        uint8_t *pCode = cpu->pcData - 4;
        cpu->registersUsr[15] = instrPC + 4u;
        cpu->pcData = pCode;
        uint32_t p0, p1;
        memcpy(&p0, pCode - 4, 4);
        memcpy(&p1, pCode, 4);
#ifdef ENDIAN_BIG
        p0 = __builtin_bswap32(p0);
        p1 = __builtin_bswap32(p1);
#endif
        cpu->pipeline[0] = p0;
        cpu->pipeline[1] = p1;
        return (int)iterCycles;
    };

    for (;;) {
        uint32_t raw;
        memcpy(&raw, page + (src & 0xFFFu), 4);
#ifdef ENDIAN_BIG
        word = __builtin_bswap32(raw);
#else
        word = raw;
#endif
        lastA = src;
        src += 4u;
        g3d.writeGxFifo(0xFFFFFFFFu, word);

        const uint32_t nextCyc = core->globalCycles + iterCycles;
        const uint32_t evTarget = core->events.frontCycles;
        const uint32_t limit = (!core->gbaMode && linkLimit)
                                   ? linkLimit
                                   : (arm7.halted ? evTarget : (arm7.cycles < evTarget ? arm7.cycles : evTarget));
        if (__builtin_expect(cpu->halted != 0 || nextCyc + basePref >= limit, 0)) {
            return finishTaken();
        }

        if (!condTrue(src, end)) {
            core->globalCycles = nextCyc;
            cpu->cycles = nextCyc;
            *cpu->registers[rn] = src;
            *cpu->registers[rt] = word;
            setCmpFlags(src, end);
            uint8_t *pCode = cpu->pcData + 12;
            cpu->registersUsr[15] = instrPC + 20u;
            cpu->pcData = pCode;
            uint32_t p0, p1;
            memcpy(&p0, pCode - 4, 4);
            memcpy(&p1, pCode, 4);
#ifdef ENDIAN_BIG
            p0 = __builtin_bswap32(p0);
            p1 = __builtin_bswap32(p1);
#endif
            cpu->pipeline[0] = p0;
            cpu->pipeline[1] = p1;
            return (int)notTakenCycles;
        }

        if (__builtin_expect((src & 0xFFFu) == 0u, 0)) {
            page = core->memory.readMap9A[src >> 12];
            if (!page) return finishTaken();
        }

        core->globalCycles = nextCyc;
        cpu->cycles = nextCyc;
    }
}

uint32_t ArmPpcJit::spinFastForward(Interpreter *cpu, uint32_t maxIters, uint32_t rd, uint32_t k, uint32_t cond)
{
    if (maxIters < 2u) return 0u;
    uint32_t *reg = cpu->registers[rd];
    const uint32_t v = *reg;
    uint32_t taken;   // iterations guaranteed to take the branch
    if (cond == 1u) { // BNE: taken until the result is zero
        // k <= 0xFFFF and maxIters <= 4096, so j * k never wraps: zero is only reached when v
        // is an exact positive multiple of k, on iteration v / k.
        taken = (v != 0u && v % k == 0u) ? (v / k - 1u) : 0xFFFFFFFFu;
    } else { // BCS: taken while the value before the subtraction is >= k (no borrow)
        taken = v / k;
    }
    const uint32_t j = (taken < maxIters - 1u) ? taken : (maxIters - 1u);
    *reg = v - j * k;
    return j;
}

// v1.105: wait loops that poll VCOUNT and/or count a stack variable down.
//
// Code such as
//     for (volatile timeout = N; timeout; timeout--) { now = REG_VCOUNT; if (now < last) break; last = now; }
// compiles to one short Thumb block that branches back to its own head. VCOUNT only changes in
// a scheduled event, so between two events every pass through the loop does the same thing
// except for moving the counter. NOODS_POLL_LOOP recognises such a block when it is compiled
// (analysePollLoop runs it symbolically) and, on entry, applies all the passes that are
// certain to complete before the next event in one step: counter, registers, flags and
// cycles end up exactly as if the passes had run. At least the last pass before the event
// always runs for real. ARM9-alone (solo) blocks only.
#ifndef NOODS_POLL_LOOP
#define NOODS_POLL_LOOP NOODS_STORE_EXIT
#endif
struct ArmPpcJit::PollLoop {
    uint32_t iterCycles;     // cycles of one pass that takes the closing branch
    uint32_t prefix;         // the block's dispatch budget (BlockEntry::prefixCycles & 0xFF)
    int32_t regCntK[8];      // registers that end a pass holding counter + k
    int32_t consK[4];        // counter + k must be non-zero in every pass
    int32_t flagK;           // FL_CNT0: k; FL_VIMM: immediate
    uint16_t cntOff;         // counter cell = [SP + cntOff]
    uint8_t ioBase;          // register holding the I/O address, 0xFF = none
    uint8_t hasCnt, cntStep; // cntStep 1: the cell goes down by one per pass; 0: read only
    uint8_t mustEqV;         // registers that must already hold the current VCOUNT value
    uint8_t regV;            // registers that end a pass holding the VCOUNT value
    uint8_t regCnt;          // registers that end a pass holding counter + regCntK[r]
    uint8_t nCons, nRt;
    uint8_t flagKind;
    struct {
        uint8_t imm, cond, taken;
    } rt[4]; // CMP VCOUNT, #imm ; Bcond - outcome it must have
};
enum { FL_BAD = 0, FL_CNT0, FL_VV, FL_VIMM };

static inline uint32_t cmpFlags(uint32_t a, uint32_t b)
{ // NZCV of CMP a, b
    const uint32_t r = a - b;
    return ((r >> 31) << 3) | ((r == 0u) << 2) | ((a >= b) << 1) | ((((a ^ b) & (a ^ r)) >> 31) << 0);
}
static inline bool condHolds(uint32_t cond, uint32_t f)
{
    const bool n = f & 8u, z = f & 4u, c = f & 2u, v = f & 1u;
    switch (cond) {
    case 0x0:
        return z;
    case 0x1:
        return !z;
    case 0x2:
        return c;
    case 0x3:
        return !c;
    case 0x4:
        return n;
    case 0x5:
        return !n;
    case 0x6:
        return v;
    case 0x7:
        return !v;
    case 0x8:
        return c && !z;
    case 0x9:
        return !c || z;
    case 0xA:
        return n == v;
    case 0xB:
        return n != v;
    case 0xC:
        return !z && n == v;
    default:
        return z || n != v; // 0xD
    }
}

bool ArmPpcJit::analysePollLoop(const uint32_t *ops, int count, uint32_t instrPC, PollLoop &d)
{
    enum { K_INIT, K_V, K_CNT };
    struct Val {
        uint8_t kind, r;
        int32_t k;
    };
    Val reg[8];
    for (int i = 0; i < 8; i++)
        reg[i] = Val{K_INIT, (uint8_t)i, 0};
    std::memset(&d, 0, sizeof(d));
    d.ioBase = 0xFF;
    bool cellKnown = false, stored = false;
    int32_t cellK = 0;
    uint8_t fl = FL_BAD;
    int32_t flK = 0;
    auto vish = [&](const Val &v) -> bool { // the VCOUNT value, or a register assumed to hold it
        if (v.kind == K_V) return true;
        if (v.kind != K_INIT) return false;
        d.mustEqV |= (uint8_t)(1u << v.r);
        return true;
    };
    if (count < 2) return false;
    for (int m = 0; m < count; m++) {
        const uint16_t op = (uint16_t)ops[m];
        const bool last = (m == count - 1);
        if ((op & 0xF000u) == 0xD000u && (op & 0x0F00u) < 0x0E00u) {
            const uint32_t cond = (op >> 8) & 0xFu;
            bool taken;
            if (fl == FL_CNT0) {
                if (cond > 1u || d.nCons >= 4) return false;
                d.consK[d.nCons++] = flK; // counter + k != 0
                taken = (cond == 1u);
            } else if (fl == FL_VV) {
                taken = condHolds(cond, 6u); // CMP x, x: Z and C set
            } else if (fl == FL_VIMM) {
                if (d.nRt >= 4) return false;
                taken = last;
                d.rt[d.nRt].imm = (uint8_t)flK;
                d.rt[d.nRt].cond = (uint8_t)cond;
                d.rt[d.nRt].taken = taken;
                d.nRt++;
            } else {
                return false;
            }
            if (taken != last) return false;
            if (last) {
                const uint32_t brAddr = instrPC + (uint32_t)m * 2u;
                const uint32_t target = (brAddr + 4u + (uint32_t)((int32_t)(int8_t)(op & 0xFFu) << 1)) & ~1u;
                if (target != instrPC) return false;
            }
            continue;
        }
        if (last) return false;
        if ((op & 0xF800u) == 0x9800u) { // LDR Rd, [SP, #imm]
            const uint32_t off = (op & 0xFFu) * 4u;
            if (!cellKnown) {
                cellKnown = true;
                d.cntOff = (uint16_t)off;
                cellK = 0;
                d.hasCnt = 1;
            } else if (off != d.cntOff)
                return false;
            reg[(op >> 8) & 7u] = Val{K_CNT, 0, cellK};
        } else if ((op & 0xF800u) == 0x9000u) { // STR Rd, [SP, #imm]
            const Val v = reg[(op >> 8) & 7u];
            if (!cellKnown || (op & 0xFFu) * 4u != d.cntOff || v.kind != K_CNT) return false;
            cellK = v.k;
            stored = true;
        } else if ((op & 0xF000u) == 0x3000u) { // ADD / SUB Rd, #imm8
            Val &v = reg[(op >> 8) & 7u];
            if (v.kind != K_CNT) return false;
            v.k += (op & 0x0800u) ? -(int32_t)(op & 0xFFu) : (int32_t)(op & 0xFFu);
            fl = FL_BAD;
        } else if ((op & 0xF800u) == 0x2800u) { // CMP Rd, #imm8
            const Val v = reg[(op >> 8) & 7u];
            const uint32_t imm = op & 0xFFu;
            if (v.kind == K_CNT) {
                if (imm != 0u) return false;
                fl = FL_CNT0;
                flK = v.k;
            } else if (vish(v)) {
                fl = FL_VIMM;
                flK = (int32_t)imm;
            } else
                return false;
        } else if ((op & 0xFFC0u) == 0x0000u) { // MOVS Rd, Rs (LSL #0): N and Z only
            reg[op & 7u] = reg[(op >> 3) & 7u];
            fl = FL_BAD;
        } else if ((op & 0xFFC0u) == 0x4280u) { // CMP Rn, Rm
            const Val a = reg[op & 7u], b = reg[(op >> 3) & 7u];
            if (!vish(a) || !vish(b)) return false;
            fl = FL_VV;
        } else if ((op & 0xFFC0u) == 0x8800u) { // LDRH Rd, [Rb]
            const uint32_t rb = (op >> 3) & 7u;
            if (reg[rb].kind != K_INIT || reg[rb].r != rb) return false;
            if (d.ioBase != 0xFF && d.ioBase != rb) return false;
            d.ioBase = (uint8_t)rb;
            reg[op & 7u] = Val{K_V, 0, 0};
        } else {
            return false;
        }
    }
    if (fl == FL_BAD) return false;
    d.flagKind = fl;
    d.flagK = flK;
    if (d.hasCnt) {
        if (stored) {
            if (cellK != -1) return false;
            d.cntStep = 1;
        } else
            d.cntStep = 0;
    }
    if (d.ioBase == 0xFF && !d.cntStep) return false; // nothing would ever end the loop
    // Registers at the end of a pass. A copy of another register is the VCOUNT value if the
    // source is required to hold it.
    for (int i = 0; i < 8; i++) {
        Val &v = reg[i];
        if (v.kind == K_INIT && v.r != i) {
            d.mustEqV |= (uint8_t)(1u << v.r);
            v.kind = K_V;
        }
        if (v.kind == K_V)
            d.regV |= (uint8_t)(1u << i);
        else if (v.kind == K_CNT) {
            d.regCnt |= (uint8_t)(1u << i);
            d.regCntK[i] = v.k;
        }
    }
    if (d.mustEqV && d.ioBase == 0xFF) return false;
    if (d.ioBase != 0xFF && ((d.regV | d.regCnt | d.mustEqV) & (1u << d.ioBase))) return false;
    // What a pass requires at its head must still hold at its end.
    if (d.mustEqV & d.regCnt) return false;
    return true;
}

uint32_t ArmPpcJit::pollFastForward(Interpreter *cpu, const PollLoop *d)
{
    Core *const core = cpu->core;
    uint32_t v = 0;
    if (d->ioBase != 0xFF) {
        if (*cpu->registers[d->ioBase] != 0x04000006u) return 0; // VCOUNT only
        v = core->gpu.readVCount();
        for (uint32_t r = 0; r < 8; r++)
            if ((d->mustEqV & (1u << r)) && *cpu->registers[r] != v) return 0;
        for (uint32_t i = 0; i < d->nRt; i++)
            if (condHolds(d->rt[i].cond, cmpFlags(v, d->rt[i].imm)) != (d->rt[i].taken != 0)) return 0;
    }
    // Pass j (0 = the one being entered now) is dispatched as a whole block when
    // globalCycles + j * iterCycles + prefix < frontCycles. Skip passes 0 .. n-1 and run pass n.
    const uint32_t g = core->globalCycles, front = (!core->gbaMode && linkLimit) ? linkLimit : core->events.frontCycles;
    if (front <= g || front - g <= d->prefix + d->iterCycles) return 0;
    uint32_t n = (front - g - d->prefix - 1u) / d->iterCycles;
    uint32_t addr = 0, c0 = 0;
    if (d->hasCnt) {
        addr = *cpu->registers[13] + d->cntOff;
        if ((addr & 3u) || (addr >> 24) != 0x02u || hasCodeAtAddr(addr)) return 0;
        c0 = core->memory.read<uint32_t>(false, addr);
        for (uint32_t i = 0; i < d->nCons; i++) {
            const uint32_t u = c0 + (uint32_t)d->consK[i];
            if (d->cntStep) {
                if (u < n) n = u;
            } // counter + k - j != 0 for j < n
            else if (u == 0u)
                return 0;
        }
    }
    if (n == 0u) return 0;
    const uint32_t cHead = d->cntStep ? (c0 - (n - 1u)) : c0; // cell at the head of the last skipped pass
    if (d->cntStep) core->memory.write<uint32_t>(false, addr, c0 - n);
    for (uint32_t r = 0; r < 8; r++) {
        if (d->regV & (1u << r))
            *cpu->registers[r] = v;
        else if (d->regCnt & (1u << r))
            *cpu->registers[r] = cHead + (uint32_t)d->regCntK[r];
    }
    uint32_t f;
    if (d->flagKind == FL_VV)
        f = 6u;
    else if (d->flagKind == FL_VIMM)
        f = cmpFlags(v, (uint32_t)d->flagK);
    else
        f = cmpFlags(cHead + (uint32_t)d->flagK, 0u);
    cpu->cpsr = (cpu->cpsr & 0x0FFFFFFFu) | (f << 28);
    core->globalCycles = g + n * d->iterCycles;
    cpu->cycles = core->globalCycles;
    return n;
}

extern "C" int jit_fallback_arm(Interpreter *cpu, uint32_t opcode)
{
    return ArmPpcJit::fallbackArm(cpu, opcode);
}

extern "C" int jit_fallback_thumb(Interpreter *cpu, uint32_t opcode)
{
    return ArmPpcJit::fallbackThumb(cpu, opcode);
}

void ArmPpcJit::flushCodeRange(void *start, size_t byteCount)
{
    if (!start || byteCount == 0) return;
    s_codegenBytes += (uint32_t)byteCount;
    s_codegenTotal += byteCount;
    uintptr_t addr = (uintptr_t)start & ~(uintptr_t)31;
    uintptr_t end = ((uintptr_t)start + byteCount + 31) & ~(uintptr_t)31;
#if defined(GEKKO) || defined(__powerpc__)
    for (uintptr_t p = addr; p < end; p += 32) {
        asm volatile("dcbst 0, %0" ::"r"(p) : "memory");
    }
    asm volatile("sync" ::: "memory");
    for (uintptr_t p = addr; p < end; p += 32) {
        asm volatile("icbi 0, %0" ::"r"(p) : "memory");
    }
    asm volatile("sync; isync" ::: "memory");
#else
    (void)addr;
    (void)end;
#endif
}

static uint32_t *s_dynStub = nullptr; // v1.119: shared dynamic-link routine of the current pool
static uint32_t *s_dynStub7 = nullptr;
static uint32_t *s_linkStub[8];
// Shared tests of a direct link, set together with s_linkStub: [0] plain, [1] with prefix cycles in R9.
static uint32_t *s_linkCheck[8][2];
static uint32_t *s_slowTramp = nullptr; // v1.121
static uint32_t *s_jitExit = nullptr;
// The exit after an interpreted instruction that may leave the block (emitSlowCall), shared:
// [0] ARM, [1] Thumb. In: R5 = new R15, R9 = pcData delta, R10 = cycles to add to R3.
static uint32_t *s_slowExit[2] = {nullptr, nullptr};
static Core *s_activeCore = nullptr;
static uint32_t *s_smcCheck = nullptr;
static uint32_t *s_pollHalf[2] = {};       // generation-local MMIO leaf routines
static uint32_t *s_ioReadWord9 = nullptr;  // ARM9 32-bit aligned MMIO fast-read leaf
static uint32_t *s_ioWriteWord9 = nullptr; // ARM9 32-bit aligned MMIO fast-write leaf
static uint32_t *s_ioWriteHalf9 = nullptr; // ARM9 16-bit aligned MMIO fast-write leaf
static uint32_t *s_ioReadWord7 = nullptr;  // ARM7 32-bit aligned MMIO fast-read leaf
static uint32_t *s_ioWriteWord7 = nullptr; // ARM7 32-bit aligned MMIO fast-write leaf
void ArmPpcJit::configureCodePool(void *memory, size_t bytes)
{
    if (memory && bytes >= MAX_BLOCK_WORDS * 2 * sizeof(uint32_t) && ((uintptr_t)memory & 31u) == 0) {
        codePool = static_cast<uint32_t *>(memory);
        s_codeCapacityWords = bytes / sizeof(uint32_t);
    } else {
        codePool = selectFallbackPool(s_codeCapacityWords);
    }
    poolLimitWords = s_requestedPoolWords && s_requestedPoolWords <= s_codeCapacityWords ? s_requestedPoolWords
                                                                                         : s_codeCapacityWords;
    initialized = false; // reset clears all references to code in the old pool
}
void ArmPpcJit::init()
{
#if NOODS_DIRECT_HANDLERS
    for (unsigned i = 0; i < 4096; ++i) {
        uint32_t op = ((i & 0xFF0u) << 16) | ((i & 15u) << 4);
        s_armDirect[i] = reinterpret_cast<ArmDirectHandler>(resolveArmHandler(op));
    }
    for (unsigned i = 0; i < 1024; ++i)
        s_thumbDirect[i] = reinterpret_cast<ThumbDirectHandler>(resolveThumbHandler((uint16_t)(i << 6)));
#endif
    if (!codePool) {
        codePool = s_mem1CodePool;
        s_codeCapacityWords = sizeof(s_mem1CodePool) / sizeof(uint32_t);
        poolLimitWords = s_codeCapacityWords;
    }
    poolWordsUsed = 0;
    s_codegenVi = Wii_VideoRetraceCount();
    s_codegenBytes = s_codegenDeferred = 0;
    s_codegenTotal = 0;
    s_forwardBlocks = s_forwardLoads = 0;
    s_sequentialPC[0] = s_sequentialPC[1] = 0;
    s_sequentialSuppressed = 0;
    s_activeCore = nullptr;
    s_dynStub = nullptr;
    s_dynStub7 = nullptr;
#if NOODS_JIT_DYN_CACHE
    s_bxStub = nullptr;
    s_bxStub7 = nullptr;
#endif
    s_slowTramp = nullptr;
    s_jitExit = nullptr;
    s_slowExit[0] = s_slowExit[1] = nullptr;
    s_smcCheck = nullptr;
    s_ioReadWord9 = nullptr;
    s_ioWriteWord9 = nullptr;
    s_ioWriteHalf9 = nullptr;
    s_ioReadWord7 = nullptr;
    s_ioWriteWord7 = nullptr;
    std::memset(s_pollHalf, 0, sizeof(s_pollHalf));
    std::memset(s_linkStub, 0, sizeof(s_linkStub)); // v1.121: routines live in the pool
    if (poolLimitWords == 0 || poolLimitWords > s_codeCapacityWords) poolLimitWords = s_codeCapacityWords;
    ensureTables();
    currentEpoch = 1;
#if !NOODS_JIT_BLOCKS
    std::memset(stubTable, 0, sizeof(stubTable));
#endif
    std::memset(blockTable[0], 0, sizeof(BlockEntry) * BLOCK_TABLE_SIZE * 3u);
    std::memset(s_candPc, 0, sizeof(uint32_t) * CAND_CONTEXTS * BLOCK_TABLE_SIZE);
    std::memset(s_candHits, 0, sizeof(uint8_t) * CAND_CONTEXTS * BLOCK_TABLE_SIZE);
    std::memset(pageHasBlockBits, 0, sizeof(pageHasBlockBits));
    std::memset(codeLineBits, 0, sizeof(codeLineBits));
#if NOODS_DIRECT_CHAIN
    resetDirectLinks();
#endif
#if NOODS_JIT_DYN_CACHE
    dynCacheResetAll();
#endif
#if NOODS_JIT_LINK_STATS
    std::memset(g_linkStubCalls, 0, sizeof(g_linkStubCalls));
#if NOODS_JIT_DYN_CACHE
    std::memset(g_dynCacheHits, 0, sizeof(g_dynCacheHits));
    std::memset(g_dynCacheMisses, 0, sizeof(g_dynCacheMisses));
#endif
    std::memset(g_linkStubHits, 0, sizeof(g_linkStubHits));
    std::memset(g_directChainHits, 0, sizeof(g_directChainHits));
    std::memset(g_dynStubCalls, 0, sizeof(g_dynStubCalls));
    g_directPatched = g_directUnpatched = g_directTramps = g_directReused = g_directEvicted = 0;
#endif
    for (int c = 0; c < 2; c++) {
        for (size_t i = 0; i < PAGE_EPOCH_SIZE; i++)
            pageEpoch[c][i] = 1;
    }
    JIT_STAT(std::memset(&stats, 0, sizeof(stats)));
    JIT_STAT(stats.poolLimitWords = poolLimitWords);
    initialized = true;
#ifdef GEKKO
    SYS_Report("[JIT] init codePool=%p poolLimitWords=%zu\n", (void *)codePool, poolLimitWords);
#endif
}

static bool s_ramFastCompiled = false;

void ArmPpcJit::reset()
{
    s_ramFastCompiled = false;
#if NOODS_JIT_POLL_SKIP
    pollEpoch++;
#endif
    if (!initialized) {
        init();
        return;
    }
    size_t savedLimit = poolLimitWords;
    init();
    poolLimitWords = savedLimit;
    JIT_STAT(stats.poolLimitWords = savedLimit);
}

void ArmPpcJit::setPoolLimitWords(size_t maxWords)
{
    if (!initialized) init();
    if (maxWords >= MAX_BLOCK_WORDS * 2 && maxWords <= DEFAULT_POOL_WORDS) {
        s_requestedPoolWords = maxWords;
        poolLimitWords = maxWords <= s_codeCapacityWords ? maxWords : s_codeCapacityWords;
        JIT_STAT(stats.poolLimitWords = poolLimitWords);
    }
}

static bool s_linkOn = false;
static bool s_dynLinkOn = false;
static bool s_dynLinkArm7 = false;
void ArmPpcJit::wrapPool()
{
    poolWordsUsed = 0;
    s_dynStub = nullptr;
    s_dynStub7 = nullptr;
#if NOODS_JIT_DYN_CACHE
    s_bxStub = nullptr;
    s_bxStub7 = nullptr;
#endif
    std::memset(s_linkStub, 0, sizeof(s_linkStub));
#if NOODS_DIRECT_CHAIN
    resetDirectLinks();
#endif
#if NOODS_JIT_DYN_CACHE
    dynCacheResetAll();
#endif
    s_slowTramp = nullptr;
    s_jitExit = nullptr;
    s_slowExit[0] = s_slowExit[1] = nullptr;
    s_smcCheck = nullptr;
    s_ioReadWord9 = nullptr;
    s_ioWriteWord9 = nullptr;
    s_ioWriteHalf9 = nullptr;
    s_ioReadWord7 = nullptr;
    s_ioWriteWord7 = nullptr;
    std::memset(s_pollHalf, 0, sizeof(s_pollHalf));
    currentEpoch++;
    g_evCnt[6]++;
    if (currentEpoch == 0 || currentEpoch >= 0x3FFFFFFFu) {
        currentEpoch = 1;
#if !NOODS_JIT_BLOCKS
        std::memset(stubTable, 0, sizeof(stubTable));
#endif
        std::memset(blockTable[0], 0, sizeof(BlockEntry) * BLOCK_TABLE_SIZE * 3u);
    }
    if (s_activeCore) {
        Memory &mem = s_activeCore->memory;
        for (uint32_t page = 0; page < 0x8000u; page++) {
            if (codeLineBits[page * 2u] | codeLineBits[page * 2u + 1u]) {
                if (mem.writeMap9A[page])
                    mem.writeMap9A[page] = (uint8_t *)((uintptr_t)mem.writeMap9A[page] & ~(uintptr_t)1u);
                if (mem.writeMap7[page])
                    mem.writeMap7[page] = (uint8_t *)((uintptr_t)mem.writeMap7[page] & ~(uintptr_t)1u);
            }
        }
    }
    std::memset(pageHasBlockBits, 0, sizeof(pageHasBlockBits));
    std::memset(codeLineBits, 0, sizeof(codeLineBits));
    std::memset(bucketSpilled, 0, sizeof(bucketSpilled));
#if NOODS_JIT_CHURN_STATS
    churnClear();
#endif
    JIT_STAT(stats.poolWraps++);
    JIT_STAT(stats.poolWordsUsed = 0);
}

void ArmPpcJit::alignCodePool()
{
#if NOODS_JIT_LINE_ALIGN
    // Do not write padding in the previous function's last I-cache line. A
    // flush of a newly emitted function must never invalidate its neighbour.
    poolWordsUsed = (poolWordsUsed + 7u) & ~(size_t)7u;
#endif
}

void ArmPpcJit::ensureSpace(size_t wordsNeeded)
{
    // A compilation can emit the trampoline, two MMIO leaves, a link stub and
    // the block. Reserve alignment slack even in the smallest allocation path.
    if (poolWordsUsed + wordsNeeded + (NOODS_JIT_LINE_ALIGN ? 40u : 0u) > poolLimitWords) {
        wrapPool();
    }
}

static inline void emitLoadImm32(uint32_t *&p, uint8_t rd, uint32_t val)
{
    if ((int32_t)val >= -32768 && (int32_t)val <= 32767) {
        *p++ = JitPpc::li(rd, (int16_t)val);
    } else if ((val & 0xFFFFu) == 0) {
        *p++ = JitPpc::lis(rd, (int16_t)(val >> 16));
    } else {
        *p++ = JitPpc::lis(rd, (int16_t)(val >> 16));
        *p++ = JitPpc::ori(rd, rd, (uint16_t)(val & 0xFFFFu));
    }
}

// Insert standard bit srcBitStd (0=LSB..31=MSB) of srcReg into standard bit dstBitStd of dstReg
static inline void emitInsertBit(uint32_t *&p, uint8_t dstReg, uint8_t srcReg, uint8_t dstBitStd, uint8_t srcBitStd)
{
    uint8_t sh = (uint8_t)((dstBitStd - srcBitStd) & 31u);
    uint8_t ppcBit = (uint8_t)(31u - dstBitStd);
    *p++ = JitPpc::rlwimi(dstReg, srcReg, sh, ppcBit, ppcBit);
}

// Phase 1 JIT Register Cache: maps up to 8 hot guest registers (r0..r14, plus
// CPSR as virtual index 15) into callee-saved PPC registers R20..R27 for the
// duration of a compiled block (and across all iterations of a self-loop).
static inline bool emitCondTest(uint32_t *&p, uint8_t cond, uint32_t *&slot, uint8_t &bi, bool &trueWhenSet);

#if NOODS_JIT_PINNED
static constexpr int16_t JIT_PIN_OFF_USR = 164;
static constexpr int16_t JIT_PIN_OFF_CPSR = 288;
static constexpr uint8_t PINNED_FIRST_PPC = JitPpc::R20;
static constexpr int PINNED_GPR_COUNT = NOODS_JIT_PIN_GPRS; // R0..R(N-1) in R20..
static constexpr int PINNED_COUNT = NOODS_JIT_PIN_GPRS + 1; // + CPSR
static constexpr uint8_t PINNED_CPSR_PPC = (uint8_t)(JitPpc::R20 + NOODS_JIT_PIN_GPRS);
static constexpr int DYN_MAX_SLOTS = 8 - PINNED_COUNT;
static constexpr uint8_t DYN_FIRST_PPC = (uint8_t)(JitPpc::R20 + PINNED_COUNT);
static inline constexpr int8_t pinnedPpcForGuest(uint8_t g)
{
    if (g < (uint8_t)PINNED_GPR_COUNT) return (int8_t)(PINNED_FIRST_PPC + g);
    if (g == 15u) return (int8_t)PINNED_CPSR_PPC;
    return -1;
}
static inline void emitFlushPinned(uint32_t *&p)
{
    const int16_t offUsr = JIT_PIN_OFF_USR;
    const int16_t offCp = JIT_PIN_OFF_CPSR;
    for (int i = 0; i < PINNED_GPR_COUNT; i++)
        *p++ = JitPpc::stw((uint8_t)(PINNED_FIRST_PPC + i), JitPpc::R31, (int16_t)(offUsr + i * 4));
    *p++ = JitPpc::stw(PINNED_CPSR_PPC, JitPpc::R31, offCp);
}
static inline void emitReloadPinned(uint32_t *&p)
{
    const int16_t offUsr = JIT_PIN_OFF_USR;
    const int16_t offCp = JIT_PIN_OFF_CPSR;
    for (int i = 0; i < PINNED_GPR_COUNT; i++)
        *p++ = JitPpc::lwz((uint8_t)(PINNED_FIRST_PPC + i), JitPpc::R31, (int16_t)(offUsr + i * 4));
    *p++ = JitPpc::lwz(PINNED_CPSR_PPC, JitPpc::R31, offCp);
}
#else
static constexpr int PINNED_COUNT = 0;
static constexpr int DYN_MAX_SLOTS = 8;
static constexpr uint8_t DYN_FIRST_PPC = JitPpc::R20;
static inline constexpr int8_t pinnedPpcForGuest(uint8_t)
{
    return -1;
}
static inline void emitFlushPinned(uint32_t *&) {}
static inline void emitReloadPinned(uint32_t *&) {}
#endif

static inline void emitExitReturn(uint32_t *&p, bool restoreLr)
{
#if NOODS_JIT_PINNED
    (void)restoreLr;
    *p = JitPpc::b((int32_t)((s_jitExit - p) * 4));
    ++p;
#else
    if (restoreLr) {
        *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF);
        *p++ = JitPpc::mtlr(JitPpc::R0);
    }
    *p++ = JitPpc::lmw(JIT_SAVE_FIRST_REG, JitPpc::R1, JIT_SAVE_OFF);
    *p++ = JitPpc::addi(JitPpc::R1, JitPpc::R1, JIT_FRAME_SIZE);
    *p++ = JitPpc::blr();
#endif
}

struct BlockRegCache {
    static constexpr int MAX_SLOTS = DYN_MAX_SLOTS; // dynamic PPC slots after pinned regs
    static constexpr uint8_t FIRST_PPC = DYN_FIRST_PPC;
    static constexpr uint8_t CPSR_IDX = 15; // virtual index 15 = Interpreter::cpsr

    bool active = false;
    int8_t guestToPpc[16]; // 0..14 = r0..r14, 15 = cpsr; -1 = uncached
    uint8_t slotGuest[MAX_SLOTS];
    uint8_t slotCount = 0;
    uint16_t dirtyMask = 0; // bit g set iff cached guest g has been written
    int16_t offRegUsr = 0;
    int16_t offRegs = 0;
    int16_t offCpsr = 0;

    void reset()
    {
        active = false;
        slotCount = 0;
        dirtyMask = 0;
        for (int i = 0; i < 16; i++)
            guestToPpc[i] = -1;
    }

    void emitRawLoad(uint32_t *&p, uint8_t dstPpc, uint8_t idx) const
    {
        if (idx == CPSR_IDX) {
            *p++ = JitPpc::lwz(dstPpc, JitPpc::R31, offCpsr);
        } else if (idx < 8) {
            *p++ = JitPpc::lwz(dstPpc, JitPpc::R31, (int16_t)(offRegUsr + idx * 4));
        } else {
            *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R31, (int16_t)(offRegs + idx * 4));
            *p++ = JitPpc::lwz(dstPpc, JitPpc::R11, 0);
        }
    }

    void emitRawStore(uint32_t *&p, uint8_t srcPpc, uint8_t idx) const
    {
        if (idx == CPSR_IDX) {
            *p++ = JitPpc::stw(srcPpc, JitPpc::R31, offCpsr);
        } else if (idx < 8) {
            *p++ = JitPpc::stw(srcPpc, JitPpc::R31, (int16_t)(offRegUsr + idx * 4));
        } else {
            *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R31, (int16_t)(offRegs + idx * 4));
            *p++ = JitPpc::stw(srcPpc, JitPpc::R11, 0);
        }
    }

    void analyzeAndSelect(const uint32_t *opList, uint16_t nativeStart, uint16_t nativeCount, const bool *emitFlagsList,
                          const bool *sideExit, bool thumb, bool arm7, bool hasBranchTerm, bool isInlineSamePageBr,
                          uint32_t branchOpcode, bool isSelfLoop)
    {
        reset();
#if !NOODS_JIT_REGCACHE
        (void)opList;
        (void)nativeStart;
        (void)nativeCount;
        (void)emitFlagsList;
        (void)sideExit;
        (void)thumb;
        (void)arm7;
        (void)hasBranchTerm;
        (void)isInlineSamePageBr;
        (void)branchOpcode;
        (void)isSelfLoop;
        return;
#else
        uint16_t reads[16] = {};
        uint16_t writes[16] = {};
        auto addR = [&](uint8_t r) {
            if (r < 15) reads[r]++;
        };
        auto addW = [&](uint8_t r) {
            if (r < 15) writes[r]++;
        };

        for (uint16_t m = nativeStart; m < nativeCount; m++) {
            uint32_t op = opList[m];
            if (sideExit[m]) {
                reads[CPSR_IDX]++;
                continue;
            }
            if ((!thumb && (op & 0xFF000000u) == 0xEA000000u) || (thumb && (op & 0xF800u) == 0xE000u)) {
                continue;
            }
            if (thumb) {
                uint16_t o = (uint16_t)op;
                uint8_t top3 = (uint8_t)(o >> 13);
                if (top3 == 0) { // Shift imm / ADD/SUB reg/imm3
                    uint8_t sub = (uint8_t)((o >> 11) & 3u);
                    addW((uint8_t)(o & 7u));
                    addR((uint8_t)((o >> 3) & 7u));
                    if (sub == 3 && !((o >> 10) & 1u)) addR((uint8_t)((o >> 6) & 7u));
                } else if (top3 == 1) { // MOV/CMP/ADD/SUB imm8
                    uint8_t sub = (uint8_t)((o >> 11) & 3u);
                    uint8_t rd = (uint8_t)((o >> 8) & 7u);
                    if (sub != 0) addR(rd);
                    if (sub != 1) addW(rd);
                } else if ((o & 0xFC00u) == 0x4000u) { // Thumb ALU
                    uint8_t alu = (uint8_t)((o >> 6) & 0xFu);
                    uint8_t rd = (uint8_t)(o & 7u), rs = (uint8_t)((o >> 3) & 7u);
                    addR(rs);
                    if (alu != 9 && alu != 15) addR(rd);
                    if (alu != 8 && alu != 10 && alu != 11) addW(rd);
                    if (alu == 5 || alu == 6) reads[CPSR_IDX]++;
                } else if ((o & 0xFC00u) == 0x4400u) { // Hi-reg ADD/CMP/MOV
                    uint8_t sub = (uint8_t)((o >> 8) & 3u);
                    uint8_t rd = (uint8_t)((o & 7u) | ((o & 0x80u) >> 4));
                    uint8_t rs = (uint8_t)(((o >> 3) & 7u) | ((o & 0x40u) >> 3));
                    addR(rs);
                    if (sub != 2) addR(rd);
                    if (sub != 1) addW(rd);
                } else if ((o & 0xF800u) == 0x4800u) { // PC-rel LDR
                    addW((uint8_t)((o >> 8) & 7u));
                } else if ((o & 0xF000u) == 0x5000u) { // Reg-offset LDR/STR
                    addR((uint8_t)((o >> 3) & 7u));
                    addR((uint8_t)((o >> 6) & 7u));
                    if (o & 0x0800u)
                        addW((uint8_t)(o & 7u));
                    else
                        addR((uint8_t)(o & 7u));
                } else if ((o & 0xE000u) == 0x6000u || (o & 0xF000u) == 0x8000u) { // Imm-offset LDR/STR
                    addR((uint8_t)((o >> 3) & 7u));
                    if (o & 0x0800u)
                        addW((uint8_t)(o & 7u));
                    else
                        addR((uint8_t)(o & 7u));
                } else if ((o & 0xF000u) == 0x9000u) { // SP-rel LDR/STR
                    addR(13);
                    if (o & 0x0800u)
                        addW((uint8_t)((o >> 8) & 7u));
                    else
                        addR((uint8_t)((o >> 8) & 7u));
                } else if ((o & 0xF000u) == 0xA000u) { // ADD Rd, PC/SP, #imm8
                    if (o & 0x0800u) addR(13);
                    addW((uint8_t)((o >> 8) & 7u));
                } else if ((o & 0xFF00u) == 0xB000u) { // ADD/SUB SP, #imm7
                    addR(13);
                    addW(13);
                } else if ((o & 0xF600u) == 0xB400u) { // PUSH / POP
                    addR(13);
                    addW(13);
                    bool isPop = (o & 0x0800u) != 0;
                    for (uint8_t r = 0; r < 8; r++) {
                        if (o & (1u << r)) {
                            if (isPop)
                                addW(r);
                            else
                                addR(r);
                        }
                    }
                    if (!isPop && (o & 0x0100u)) addR(14);
                } else if ((o & 0xF000u) == 0xC000u) { // LDMIA / STMIA
                    uint8_t rn = (uint8_t)((o >> 8) & 7u);
                    addR(rn);
                    addW(rn);
                    bool isLoad = (o & 0x0800u) != 0;
                    for (uint8_t r = 0; r < 8; r++) {
                        if (o & (1u << r)) {
                            if (isLoad)
                                addW(r);
                            else
                                addR(r);
                        }
                    }
                }
            } else {
                if ((op >> 28) != 0xEu) reads[CPSR_IDX]++;
                uint32_t bits27_25 = (op >> 25) & 7u;
                if (bits27_25 == 0 || bits27_25 == 1) {
                    if (bits27_25 == 0 && (op & 0x0FC000F0u) == 0x00000090u) { // MUL/MLA
                        addR((uint8_t)(op & 0xFu));
                        addR((uint8_t)((op >> 8) & 0xFu));
                        if (op & (1u << 21)) addR((uint8_t)((op >> 12) & 0xFu));
                        addW((uint8_t)((op >> 16) & 0xFu));
                    } else if (bits27_25 == 0 && (op & 0x0F8000F0u) == 0x00800090u) { // UMULL/SMULL/UMLAL/SMLAL
                        addR((uint8_t)(op & 0xFu));
                        addR((uint8_t)((op >> 8) & 0xFu));
                        if (op & (1u << 21)) {
                            addR((uint8_t)((op >> 12) & 0xFu));
                            addR((uint8_t)((op >> 16) & 0xFu));
                        }
                        addW((uint8_t)((op >> 12) & 0xFu));
                        addW((uint8_t)((op >> 16) & 0xFu));
                    } else if (bits27_25 == 0 && (op & 0x0FB00FF0u) == 0x01000090u) { // SWP/SWPB
                        addR((uint8_t)((op >> 16) & 0xFu));
                        addR((uint8_t)(op & 0xFu));
                        addW((uint8_t)((op >> 12) & 0xFu));
                    } else if (bits27_25 == 0 && (op & 0x0E000090u) == 0x00000090u) { // Halfword/signed LDR/STR
                        uint8_t rn = (uint8_t)((op >> 16) & 0xFu), rd = (uint8_t)((op >> 12) & 0xFu);
                        addR(rn);
                        if (!(op & (1u << 22))) addR((uint8_t)(op & 0xFu));
                        if ((op & (1u << 21)) || !(op & (1u << 24))) addW(rn);
                        if (op & (1u << 20))
                            addW(rd);
                        else
                            addR(rd);
                    } else if (bits27_25 == 0 && (op & 0x0FB00FF0u) == 0x01000000u) { // MRS
                        reads[CPSR_IDX]++;
                        addW((uint8_t)((op >> 12) & 0xFu));
                    } else if ((op & 0x0DB0F000u) == 0x0120F000u) { // MSR
                        if (bits27_25 == 0) addR((uint8_t)(op & 0xFu));
                        reads[CPSR_IDX]++;
                        writes[CPSR_IDX]++;
                    } else if (!arm7 && bits27_25 == 0 && (op & 0x0F900090u) == 0x01000080u) { // DSP mul
                        addR((uint8_t)(op & 0xFu));
                        addR((uint8_t)((op >> 8) & 0xFu));
                        addR((uint8_t)((op >> 12) & 0xFu));
                        addW((uint8_t)((op >> 16) & 0xFu));
                    } else if (!arm7 && (op & 0x0FFF0FF0u) == 0x016F0F10u) { // CLZ
                        addR((uint8_t)(op & 0xFu));
                        addW((uint8_t)((op >> 12) & 0xFu));
                    } else { // Standard ARM ALU
                        uint8_t alu = (uint8_t)((op >> 21) & 0xFu);
                        uint8_t rn = (uint8_t)((op >> 16) & 0xFu), rd = (uint8_t)((op >> 12) & 0xFu);
                        if (alu != 0xD && alu != 0xF) addR(rn);
                        if (bits27_25 == 0) {
                            addR((uint8_t)(op & 0xFu));
                            if (op & (1u << 4)) addR((uint8_t)((op >> 8) & 0xFu));
                        }
                        if (alu < 8 || alu >= 12) addW(rd);
                        if (alu == 5 || alu == 6 || alu == 7) reads[CPSR_IDX]++;
                    }
                } else if (bits27_25 == 2 || bits27_25 == 3) { // LDR/STR word/byte
                    uint8_t rn = (uint8_t)((op >> 16) & 0xFu), rd = (uint8_t)((op >> 12) & 0xFu);
                    addR(rn);
                    if (bits27_25 == 3) addR((uint8_t)(op & 0xFu));
                    if ((op & (1u << 21)) || !(op & (1u << 24))) addW(rn);
                    if (op & (1u << 20))
                        addW(rd);
                    else
                        addR(rd);
                } else if (bits27_25 == 4) { // LDM/STM
                    uint8_t rn = (uint8_t)((op >> 16) & 0xFu);
                    addR(rn);
                    if (op & (1u << 21)) addW(rn);
                    bool isLoad = (op & (1u << 20)) != 0;
                    for (uint8_t r = 0; r < 15; r++) {
                        if (op & (1u << r)) {
                            if (isLoad)
                                addW(r);
                            else
                                addR(r);
                        }
                    }
                }
            }
            if (emitFlagsList[m]) {
                reads[CPSR_IDX]++;
                writes[CPSR_IDX]++;
            }
        }

        if (hasBranchTerm && isInlineSamePageBr) {
            if (thumb) {
                if ((branchOpcode & 0xF000u) == 0xD000u) reads[CPSR_IDX]++;
            } else {
                if ((branchOpcode >> 28) != 0xEu) reads[CPSR_IDX]++;
                if (branchOpcode & (1u << 24)) addW(14);
            }
        }

        // Count exit points for accurate straight-line flush cost estimation.
        int numExits = 1;
        for (uint16_t m = nativeStart; m < nativeCount; m++) {
            if (sideExit[m]) numExits++;
        }
        if (hasBranchTerm && isInlineSamePageBr) {
            bool isCondBr = thumb ? ((branchOpcode & 0xF000u) == 0xD000u) : ((branchOpcode >> 28) != 0xEu);
            if (isCondBr) numExits++;
        }

        // Score each guest register by estimated PPC instructions saved.
        int score[16] = {};
        for (int g = 0; g < 16; g++) {
            if (pinnedPpcForGuest((uint8_t)g) >= 0) continue;
            uint16_t r = reads[g], w = writes[g];
            uint16_t tot = (uint16_t)(r + w);
            if (tot == 0) continue;
            int costPerAccess = (g >= 8 && g < 15) ? 2 : 1;
            if (isSelfLoop) {
                // Inside a self-loop, every access is saved on every iteration!
                score[g] = (int)tot * costPerAccess * 4 + (w ? 1 : 0);
            } else {
                // Straight-line block: preload costs costPerAccess; dirty flush costs costPerAccess * numExits.
                int overhead = costPerAccess * (1 + (w ? numExits : 0));
                int saved = (int)tot * costPerAccess;
                if (saved > overhead) score[g] = saved - overhead;
            }
        }

        // Greedily pick up to MAX_SLOTS (8) highest-scoring registers.
        for (int s = 0; s < MAX_SLOTS; s++) {
            int bestG = -1, bestScore = 0;
            for (int g = 0; g < 16; g++) {
                if (guestToPpc[g] >= 0) continue;
                if (score[g] > bestScore) {
                    bestScore = score[g];
                    bestG = g;
                }
            }
            if (bestG < 0) break;
            guestToPpc[bestG] = (int8_t)(FIRST_PPC + s);
            slotGuest[s] = (uint8_t)bestG;
            slotCount = (uint8_t)(s + 1);
        }
        active = (slotCount > 0);
#endif
    }

    void emitPreload(uint32_t *&p) const
    {
        if (!active) return;
        for (uint8_t s = 0; s < slotCount; s++) {
            emitRawLoad(p, (uint8_t)(FIRST_PPC + s), slotGuest[s]);
        }
    }

    // Flush all dirty cached registers back to Interpreter state.
    // Clobbers ONLY R11 (preserving R3, R4, R5, R12, R0, CR, XER).
    void emitFlushDirty(uint32_t *&p) const
    {
        if (!active || dirtyMask == 0) return;
        for (uint8_t s = 0; s < slotCount; s++) {
            uint8_t g = slotGuest[s];
            if (dirtyMask & (1u << g)) {
                emitRawStore(p, (uint8_t)(FIRST_PPC + s), g);
            }
        }
    }

    // Reload all cached registers from Interpreter state (after a slow-path helper call).
    // Clobbers ONLY R11 and cached R20..R27 (preserving R3).
    void emitReloadAll(uint32_t *&p) const
    {
        if (!active) return;
        for (uint8_t s = 0; s < slotCount; s++) {
            emitRawLoad(p, (uint8_t)(FIRST_PPC + s), slotGuest[s]);
        }
    }
};

static BlockRegCache s_regCache;

struct RegCacheScope {
    RegCacheScope()
    {
        s_regCache.reset();
    }
    ~RegCacheScope()
    {
        s_regCache.reset();
    }
};

void ArmPpcJit::emitLoadCpsr(uint32_t *&p, uint8_t dstPpc)
{
    int8_t pin = pinnedPpcForGuest(BlockRegCache::CPSR_IDX);
    if (pin >= 0) {
        if (dstPpc != (uint8_t)pin) *p++ = JitPpc::mr(dstPpc, (uint8_t)pin);
        return;
    }
    if (s_regCache.active && s_regCache.guestToPpc[BlockRegCache::CPSR_IDX] >= 0) {
        uint8_t ppc = (uint8_t)s_regCache.guestToPpc[BlockRegCache::CPSR_IDX];
        if (dstPpc != ppc) *p++ = JitPpc::mr(dstPpc, ppc);
        return;
    }
    *p++ = JitPpc::lwz(dstPpc, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
}

void ArmPpcJit::emitStoreCpsr(uint32_t *&p, uint8_t srcPpc)
{
    int8_t pin = pinnedPpcForGuest(BlockRegCache::CPSR_IDX);
    if (pin >= 0) {
        if (srcPpc != (uint8_t)pin) *p++ = JitPpc::mr((uint8_t)pin, srcPpc);
        return;
    }
    if (s_regCache.active && s_regCache.guestToPpc[BlockRegCache::CPSR_IDX] >= 0) {
        uint8_t ppc = (uint8_t)s_regCache.guestToPpc[BlockRegCache::CPSR_IDX];
        if (srcPpc != ppc) *p++ = JitPpc::mr(ppc, srcPpc);
        s_regCache.dirtyMask |= (uint16_t)(1u << BlockRegCache::CPSR_IDX);
        return;
    }
    *p++ = JitPpc::stw(srcPpc, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
}

void ArmPpcJit::emitLoadGuestReg(uint32_t *&p, uint8_t dstPpc, uint8_t guestReg)
{
    if (guestReg < 15) {
        int8_t pin = pinnedPpcForGuest(guestReg);
        if (pin >= 0) {
            if (dstPpc != (uint8_t)pin) *p++ = JitPpc::mr(dstPpc, (uint8_t)pin);
            return;
        }
        if (s_regCache.active && s_regCache.guestToPpc[guestReg] >= 0) {
            uint8_t ppc = (uint8_t)s_regCache.guestToPpc[guestReg];
            if (dstPpc != ppc) *p++ = JitPpc::mr(dstPpc, ppc);
            return;
        }
    }
    const int16_t offRegUsr = (int16_t)offsetof(Interpreter, registersUsr);
    const int16_t offRegs = (int16_t)offsetof(Interpreter, registers);
    if (guestReg < 8 || guestReg == 15) {
        *p++ = JitPpc::lwz(dstPpc, JitPpc::R31, (int16_t)(offRegUsr + guestReg * 4));
    } else {
        *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R31, (int16_t)(offRegs + guestReg * 4));
        *p++ = JitPpc::lwz(dstPpc, JitPpc::R11, 0);
    }
}

void ArmPpcJit::emitStoreGuestReg(uint32_t *&p, uint8_t srcPpc, uint8_t guestReg)
{
    if (guestReg < 15) {
        int8_t pin = pinnedPpcForGuest(guestReg);
        if (pin >= 0) {
            if (srcPpc != (uint8_t)pin) *p++ = JitPpc::mr((uint8_t)pin, srcPpc);
            return;
        }
        if (s_regCache.active && s_regCache.guestToPpc[guestReg] >= 0) {
            uint8_t ppc = (uint8_t)s_regCache.guestToPpc[guestReg];
            if (srcPpc != ppc) *p++ = JitPpc::mr(ppc, srcPpc);
            s_regCache.dirtyMask |= (uint16_t)(1u << guestReg);
            return;
        }
    }
    const int16_t offRegUsr = (int16_t)offsetof(Interpreter, registersUsr);
    const int16_t offRegs = (int16_t)offsetof(Interpreter, registers);
    if (guestReg < 8 || guestReg == 15) {
        *p++ = JitPpc::stw(srcPpc, JitPpc::R31, (int16_t)(offRegUsr + guestReg * 4));
    } else {
        *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R31, (int16_t)(offRegs + guestReg * 4));
        *p++ = JitPpc::stw(srcPpc, JitPpc::R11, 0);
    }
}

uint8_t ArmPpcJit::regOrLoad(uint32_t *&p, uint8_t guestReg, uint8_t scratchPpc)
{
    if (guestReg < 15) {
        int8_t pin = pinnedPpcForGuest(guestReg);
        if (pin >= 0) return (uint8_t)pin;
        if (s_regCache.active && s_regCache.guestToPpc[guestReg] >= 0) {
            return (uint8_t)s_regCache.guestToPpc[guestReg];
        }
    }
    emitLoadGuestReg(p, scratchPpc, guestReg);
    return scratchPpc;
}

uint8_t ArmPpcJit::regOrScratch(uint8_t guestReg, uint8_t scratchPpc)
{
    if (guestReg < 15) {
        int8_t pin = pinnedPpcForGuest(guestReg);
        if (pin >= 0) return (uint8_t)pin;
        if (s_regCache.active && s_regCache.guestToPpc[guestReg] >= 0) {
            return (uint8_t)s_regCache.guestToPpc[guestReg];
        }
    }
    return scratchPpc;
}

void ArmPpcJit::commitGuestReg(uint32_t *&p, uint8_t guestReg, uint8_t writtenPpc)
{
    if (guestReg < 15) {
        int8_t pin = pinnedPpcForGuest(guestReg);
        if (pin >= 0) {
            if (writtenPpc != (uint8_t)pin) *p++ = JitPpc::mr((uint8_t)pin, writtenPpc);
            return;
        }
        if (s_regCache.active && s_regCache.guestToPpc[guestReg] >= 0) {
            uint8_t ppc = (uint8_t)s_regCache.guestToPpc[guestReg];
            if (writtenPpc != ppc) *p++ = JitPpc::mr(ppc, writtenPpc);
            s_regCache.dirtyMask |= (uint16_t)(1u << guestReg);
            return;
        }
    }
    emitStoreGuestReg(p, writtenPpc, guestReg);
}

uint8_t ArmPpcJit::cpsrOrLoad(uint32_t *&p, uint8_t scratchPpc)
{
    int8_t pin = pinnedPpcForGuest(BlockRegCache::CPSR_IDX);
    if (pin >= 0) return (uint8_t)pin;
    if (s_regCache.active && s_regCache.guestToPpc[BlockRegCache::CPSR_IDX] >= 0) {
        return (uint8_t)s_regCache.guestToPpc[BlockRegCache::CPSR_IDX];
    }
    *p++ = JitPpc::lwz(scratchPpc, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
    return scratchPpc;
}

void ArmPpcJit::commitCpsr(uint32_t *&p, uint8_t writtenPpc)
{
    int8_t pin = pinnedPpcForGuest(BlockRegCache::CPSR_IDX);
    if (pin >= 0) {
        if (writtenPpc != (uint8_t)pin) *p++ = JitPpc::mr((uint8_t)pin, writtenPpc);
        return;
    }
    if (s_regCache.active && s_regCache.guestToPpc[BlockRegCache::CPSR_IDX] >= 0) {
        uint8_t ppc = (uint8_t)s_regCache.guestToPpc[BlockRegCache::CPSR_IDX];
        if (writtenPpc != ppc) *p++ = JitPpc::mr(ppc, writtenPpc);
        s_regCache.dirtyMask |= (uint16_t)(1u << BlockRegCache::CPSR_IDX);
        return;
    }
    *p++ = JitPpc::stw(writtenPpc, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
}

enum Cr6FuseMode : uint8_t {
    CR6_NONE = 0,
    CR6_ZERO,
    CR6_SUB_SIGNED,
    CR6_SUB_UNSIGN,
};
static Cr6FuseMode s_cr6Req = CR6_NONE;
static bool s_cr6Ready = false;
static Cr6FuseMode s_cr6ReadyMode = CR6_NONE;
enum DeferFlagKind : uint8_t { DEFER_NONE = 0, DEFER_CMP_ZERO, DEFER_NZ, DEFER_SUB_NZCV, DEFER_ADD_NZCV };
static bool s_deferCr6Flags = false;
static DeferFlagKind s_deferFlagKind = DEFER_NONE;
static uint8_t s_deferResReg = 0, s_deferOp1Reg = 0, s_deferOp2Reg = 0;

static inline void resetDeferredFlags()
{
    s_deferCr6Flags = false;
    s_deferFlagKind = DEFER_NONE;
}

static uint8_t s_purePollRegs[2] = {0, 0};
static int s_purePollRegCount = 0;

static inline void emitPurePollFastForward(uint32_t *&p, uint32_t *loopTop)
{
    uint32_t *bNorm[2] = {nullptr, nullptr};
    uint32_t *bFastDone = nullptr;
    if (s_purePollRegCount > 0) {
        for (int k = 0; k < s_purePollRegCount; k++) {
            *p++ = JitPpc::cmpwi(0, s_purePollRegs[k], 0);
            bNorm[k] = p++;
        }
        *p++ = JitPpc::add(JitPpc::R29, JitPpc::R29, JitPpc::R30);
        bFastDone = p++;
        for (int k = 0; k < s_purePollRegCount; k++) {
            *bNorm[k] = JitPpc::beq((int16_t)((p - bNorm[k]) * 4));
        }
    }
    *p++ = JitPpc::addi(JitPpc::R29, JitPpc::R29, 1);
    *p++ = JitPpc::addic_rc(JitPpc::R30, JitPpc::R30, -1);
    int32_t backBytes = (int32_t)(loopTop - p) * 4;
    assert(backBytes >= -32768 && backBytes <= 32764);
    *p++ = JitPpc::bne((int16_t)backBytes);
    if (bFastDone) {
        *bFastDone = JitPpc::b((int32_t)((p - bFastDone) * 4));
    }
}


static inline bool emitCr6CondTest(uint32_t *&p, uint8_t cond, Cr6FuseMode mode, uint32_t *&slot, uint8_t &bi,
                                   bool &trueWhenSet)
{
    switch (mode) {
    case CR6_ZERO:
        switch (cond) {
        case 0x0:
            bi = 26;
            trueWhenSet = true;
            break;
        case 0x1:
            bi = 26;
            trueWhenSet = false;
            break;
        case 0x4:
            bi = 24;
            trueWhenSet = true;
            break;
        case 0x5:
            bi = 24;
            trueWhenSet = false;
            break;
        default:
            return false;
        }
        break;
    case CR6_SUB_SIGNED:
        switch (cond) {
        case 0x0:
            bi = 26;
            trueWhenSet = true;
            break;
        case 0x1:
            bi = 26;
            trueWhenSet = false;
            break;
        case 0xA:
            bi = 24;
            trueWhenSet = false;
            break;
        case 0xB:
            bi = 24;
            trueWhenSet = true;
            break;
        case 0xC:
            bi = 25;
            trueWhenSet = true;
            break;
        case 0xD:
            bi = 25;
            trueWhenSet = false;
            break;
        default:
            return false;
        }
        break;
    case CR6_SUB_UNSIGN:
        switch (cond) {
        case 0x2:
            bi = 24;
            trueWhenSet = false;
            break;
        case 0x3:
            bi = 24;
            trueWhenSet = true;
            break;
        case 0x8:
            bi = 25;
            trueWhenSet = true;
            break;
        case 0x9:
            bi = 25;
            trueWhenSet = false;
            break;
        default:
            return false;
        }
        break;
    default:
        return false;
    }
    slot = p;
    *p++ = JitPpc::bc(trueWhenSet ? 4u : 12u, bi, 0);
    return true;
}

void ArmPpcJit::emitUpdateCmpZero(uint32_t *&p, uint8_t op1Reg)
{
    if (s_cr6Req == CR6_ZERO || s_cr6Req == CR6_SUB_SIGNED) {
        *p++ = JitPpc::cmpwi(6, op1Reg, 0);
        s_cr6Ready = true;
        s_cr6ReadyMode = s_cr6Req;
    } else if (s_cr6Req == CR6_SUB_UNSIGN) {
        *p++ = JitPpc::cmplwi(6, op1Reg, 0);
        s_cr6Ready = true;
        s_cr6ReadyMode = CR6_SUB_UNSIGN;
    }
    if (s_deferCr6Flags && s_cr6Ready) {
        s_deferFlagKind = DEFER_CMP_ZERO;
        s_deferOp1Reg = op1Reg;
        return;
    }
    uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
    *p++ = JitPpc::rlwinm(cr, cr, 0, 4, 31); // clear N,Z,C,V
    *p++ = JitPpc::oris(cr, cr, 0x2000u);    // C = 1, V = 0
    emitInsertBit(p, cr, op1Reg, 31, 31);    // N = op1[31]
    *p++ = JitPpc::cntlzw(JitPpc::R7, op1Reg);
    emitInsertBit(p, cr, JitPpc::R7, 30, 5); // Z = (op1 == 0)
    commitCpsr(p, cr);
}

void ArmPpcJit::emitUpdateNZ(uint32_t *&p, uint8_t resReg)
{
    if (s_cr6Req == CR6_ZERO) {
        *p++ = JitPpc::cmpwi(6, resReg, 0);
        s_cr6Ready = true;
        s_cr6ReadyMode = CR6_ZERO;
    }
    if (s_deferCr6Flags && s_cr6Ready) {
        s_deferFlagKind = DEFER_NZ;
        s_deferResReg = resReg;
        return;
    }
    uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
    emitInsertBit(p, cr, resReg, 31, 31);      // N = res[31]
    *p++ = JitPpc::cntlzw(JitPpc::R7, resReg); // R7 = 32 (bit 5) iff res == 0
    emitInsertBit(p, cr, JitPpc::R7, 30, 5);   // Z = R7[5]
    commitCpsr(p, cr);
}

// Requires: resReg = op1Reg + op2Reg (from addc), XER.CA holds carry out
void ArmPpcJit::emitUpdateAddNZCV(uint32_t *&p, uint8_t resReg, uint8_t op1Reg, uint8_t op2Reg)
{
    if (s_cr6Req == CR6_ZERO) {
        *p++ = JitPpc::cmpwi(6, resReg, 0);
        s_cr6Ready = true;
        s_cr6ReadyMode = CR6_ZERO;
    }
    if (s_deferCr6Flags && s_cr6Ready && resReg != op1Reg && resReg != op2Reg) {
        s_deferFlagKind = DEFER_ADD_NZCV;
        s_deferResReg = resReg;
        s_deferOp1Reg = op1Reg;
        s_deferOp2Reg = op2Reg;
        return;
    }
    uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
    emitInsertBit(p, cr, resReg, 31, 31); // N = res[31]
    *p++ = JitPpc::cntlzw(JitPpc::R7, resReg);
    emitInsertBit(p, cr, JitPpc::R7, 30, 5); // Z = (res == 0)
    *p++ = JitPpc::li(JitPpc::R7, 0);
    *p++ = JitPpc::addze(JitPpc::R7, JitPpc::R7);            // R7 = XER.CA (0/1, avoids serializing mfxer)
    emitInsertBit(p, cr, JitPpc::R7, 29, 0);                 // C = R7[0]
    *p++ = JitPpc::xor_(JitPpc::R8, resReg, op2Reg);         // R8 = res ^ op2
    *p++ = JitPpc::eqv(JitPpc::R9, op1Reg, op2Reg);          // R9 = ~(op1 ^ op2)
    *p++ = JitPpc::and_(JitPpc::R8, JitPpc::R8, JitPpc::R9); // R8 = ~(op1 ^ op2) & (res ^ op2)
    emitInsertBit(p, cr, JitPpc::R8, 28, 31);                // V = R8[31]
    commitCpsr(p, cr);
}

// Requires: resReg = op1Reg - op2Reg (from subfc resReg, op2Reg, op1Reg), XER.CA holds !borrow
void ArmPpcJit::emitUpdateSubNZCV(uint32_t *&p, uint8_t resReg, uint8_t op1Reg, uint8_t op2Reg)
{
    if (s_cr6Req == CR6_ZERO) {
        *p++ = JitPpc::cmpwi(6, resReg, 0);
        s_cr6Ready = true;
        s_cr6ReadyMode = CR6_ZERO;
    } else if (s_cr6Req == CR6_SUB_SIGNED) {
        *p++ = JitPpc::cmpw(6, op1Reg, op2Reg);
        s_cr6Ready = true;
        s_cr6ReadyMode = CR6_SUB_SIGNED;
    } else if (s_cr6Req == CR6_SUB_UNSIGN) {
        *p++ = JitPpc::cmplw(6, op1Reg, op2Reg);
        s_cr6Ready = true;
        s_cr6ReadyMode = CR6_SUB_UNSIGN;
    }
    if (s_deferCr6Flags && s_cr6Ready && resReg != op1Reg && resReg != op2Reg) {
        s_deferFlagKind = DEFER_SUB_NZCV;
        s_deferResReg = resReg;
        s_deferOp1Reg = op1Reg;
        s_deferOp2Reg = op2Reg;
        return;
    }
    uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
    emitInsertBit(p, cr, resReg, 31, 31); // N = res[31]
    *p++ = JitPpc::cntlzw(JitPpc::R7, resReg);
    emitInsertBit(p, cr, JitPpc::R7, 30, 5); // Z = (res == 0)
    *p++ = JitPpc::li(JitPpc::R7, 0);
    *p++ = JitPpc::addze(JitPpc::R7, JitPpc::R7);            // R7 = XER.CA (0/1, avoids serializing mfxer)
    emitInsertBit(p, cr, JitPpc::R7, 29, 0);                 // C = R7[0]
    *p++ = JitPpc::xor_(JitPpc::R8, op1Reg, op2Reg);         // R8 = op1 ^ op2
    *p++ = JitPpc::eqv(JitPpc::R9, resReg, op2Reg);          // R9 = ~(res ^ op2)
    *p++ = JitPpc::and_(JitPpc::R8, JitPpc::R8, JitPpc::R9); // R8 = (op1 ^ op2) & ~(res ^ op2)
    emitInsertBit(p, cr, JitPpc::R8, 28, 31);                // V = R8[31]
    commitCpsr(p, cr);
}

void ArmPpcJit::emitDeferredFlags(uint32_t *&p, bool recomputeXer)
{
    if (s_deferFlagKind == DEFER_NONE) return;
    const DeferFlagKind k = s_deferFlagKind;
    const bool savedDefer = s_deferCr6Flags;
    const Cr6FuseMode savedReq = s_cr6Req;
    s_deferCr6Flags = false;
    s_cr6Req = CR6_NONE;
    if (k == DEFER_CMP_ZERO) {
        ArmPpcJit::emitUpdateCmpZero(p, s_deferOp1Reg);
    } else if (k == DEFER_NZ) {
        ArmPpcJit::emitUpdateNZ(p, s_deferResReg);
    } else if (k == DEFER_SUB_NZCV) {
        if (recomputeXer) *p++ = JitPpc::subfc(s_deferResReg, s_deferOp2Reg, s_deferOp1Reg);
        ArmPpcJit::emitUpdateSubNZCV(p, s_deferResReg, s_deferOp1Reg, s_deferOp2Reg);
    } else if (k == DEFER_ADD_NZCV) {
        if (recomputeXer) *p++ = JitPpc::addc(s_deferResReg, s_deferOp1Reg, s_deferOp2Reg);
        ArmPpcJit::emitUpdateAddNZCV(p, s_deferResReg, s_deferOp1Reg, s_deferOp2Reg);
    }
    s_deferCr6Flags = savedDefer;
    s_cr6Req = savedReq;
}

bool ArmPpcJit::emitNativeThumb(uint32_t *&p, Interpreter *cpu, uint16_t opcode, int &outCycles, bool emitFlags)
{
    if (isNativeLoadThumb(opcode)) return emitNativeLoadThumb(p, cpu, opcode, outCycles);
    if (isNativeStoreThumb(opcode)) return emitNativeStoreThumb(p, cpu, opcode, outCycles);
    if (isNativePushPopThumb(opcode)) {
        if ((opcode & 0xFE00u) == 0xB400u) {
            uint16_t mask = (uint16_t)((opcode & 0xFFu) | ((opcode & 0x100u) ? (1u << 14) : 0u));
            return emitNativePushPop(p, cpu, mask, false, opcode, true, outCycles, 13, true, false, true);
        }
        if ((opcode & 0xFF00u) == 0xBC00u) {
            return emitNativePushPop(p, cpu, (uint16_t)(opcode & 0xFFu), true, opcode, true, outCycles, 13, false, true,
                                     true);
        }
        uint8_t rn = (uint8_t)((opcode >> 8) & 7u);
        uint16_t mask = (uint16_t)(opcode & 0xFFu);
        bool isLoad = (opcode & 0x0800u) != 0;
        bool wb = !(isLoad && (mask & (1u << rn)));
        return emitNativePushPop(p, cpu, mask, isLoad, opcode, true, outCycles, rn, false, true, wb);
    }
    uint8_t top3 = (uint8_t)(opcode >> 13);

    switch (top3) {
    case 0: { // 000xx: Shift by immediate or add/sub reg/imm3
        uint8_t subOp = (uint8_t)((opcode >> 11) & 0x3);
        uint8_t rd = (uint8_t)(opcode & 0x7);
        uint8_t rs = (uint8_t)((opcode >> 3) & 0x7);
        uint8_t imm5 = (uint8_t)((opcode >> 6) & 0x1F);

        if (subOp == 0) { // LSL Rd, Rs, #imm5
            uint8_t op1 = regOrLoad(p, rs, JitPpc::R4);
            if (imm5 == 0) {
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                if (dst != op1) *p++ = JitPpc::mr(dst, op1);
                commitGuestReg(p, rd, dst);
                if (emitFlags) emitUpdateNZ(p, dst);
            } else {
                uint8_t dst = (emitFlags && rd == rs) ? (uint8_t)JitPpc::R3 : regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::slwi(dst, op1, imm5);
                if (emitFlags) {
                    uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
                    emitInsertBit(p, cr, dst, 31, 31);
                    *p++ = JitPpc::cntlzw(JitPpc::R7, dst);
                    emitInsertBit(p, cr, JitPpc::R7, 30, 5);
                    emitInsertBit(p, cr, op1, 29, (uint8_t)(32 - imm5));
                    commitCpsr(p, cr);
                }
                commitGuestReg(p, rd, dst);
            }
            outCycles = 1;
            return true;
        }
        if (subOp == 1) { // LSR Rd, Rs, #imm5
            uint8_t op1 = regOrLoad(p, rs, JitPpc::R4);
            uint8_t dst = (emitFlags && rd == rs) ? (uint8_t)JitPpc::R3 : regOrScratch(rd, JitPpc::R3);
            if (imm5 == 0) {
                *p++ = JitPpc::li(dst, 0);
            } else {
                *p++ = JitPpc::srwi(dst, op1, imm5);
            }
            if (emitFlags) {
                uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
                emitInsertBit(p, cr, dst, 31, 31);
                *p++ = JitPpc::cntlzw(JitPpc::R7, dst);
                emitInsertBit(p, cr, JitPpc::R7, 30, 5);
                emitInsertBit(p, cr, op1, 29, (uint8_t)(imm5 ? (imm5 - 1) : 31));
                commitCpsr(p, cr);
            }
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if (subOp == 2) { // ASR Rd, Rs, #imm5
            uint8_t op1 = regOrLoad(p, rs, JitPpc::R4);
            uint8_t dst = (emitFlags && rd == rs) ? (uint8_t)JitPpc::R3 : regOrScratch(rd, JitPpc::R3);
            *p++ = JitPpc::srawi(dst, op1, (uint8_t)(imm5 ? imm5 : 31));
            if (emitFlags) {
                uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
                emitInsertBit(p, cr, dst, 31, 31);
                *p++ = JitPpc::cntlzw(JitPpc::R7, dst);
                emitInsertBit(p, cr, JitPpc::R7, 30, 5);
                emitInsertBit(p, cr, op1, 29, (uint8_t)(imm5 ? (imm5 - 1) : 31));
                commitCpsr(p, cr);
            }
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        // subOp == 3: ADD/SUB reg or imm3
        uint8_t kind = (uint8_t)((opcode >> 9) & 0x3);
        uint8_t rn_or_imm = (uint8_t)((opcode >> 6) & 0x7);
        uint8_t op1 = regOrLoad(p, rs, JitPpc::R4);
        if (!emitFlags && (kind & 2)) {
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            int16_t simm = (kind & 1) ? (int16_t)(-(int16_t)rn_or_imm) : (int16_t)rn_or_imm;
            if (simm != 0 || dst != op1) *p++ = JitPpc::addi(dst, op1, simm);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if (emitFlags && kind == 2 && rn_or_imm == 0) {
            // ADDS Rd, Rs, #0 is how Thumb spells a low-register move: the result is the source,
            // N and Z follow it, and C and V come out 0 (no carry, no overflow adding zero).
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            if (dst != op1) *p++ = JitPpc::mr(dst, op1);
            commitGuestReg(p, rd, dst);
            uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
            *p++ = JitPpc::li(JitPpc::R7, 0);
            *p++ = JitPpc::rlwimi(cr, JitPpc::R7, 0, 2, 3); // clear C,V
            commitCpsr(p, cr);
            emitUpdateNZ(p, dst);
            outCycles = 1;
            return true;
        }
        uint8_t op2;
        if (kind & 2) {
            *p++ = JitPpc::li(JitPpc::R5, (int16_t)rn_or_imm);
            op2 = JitPpc::R5;
        } else {
            op2 = regOrLoad(p, rn_or_imm, JitPpc::R5);
        }
        uint8_t dst = regOrScratch(rd, JitPpc::R3);
        if (emitFlags && (dst == op1 || dst == op2)) dst = JitPpc::R3;
        if (kind & 1) { // SUB
            if (emitFlags) {
                *p++ = JitPpc::subfc(dst, op2, op1);
                emitUpdateSubNZCV(p, dst, op1, op2);
                commitGuestReg(p, rd, dst);
            } else {
                *p++ = JitPpc::subf(dst, op2, op1);
                commitGuestReg(p, rd, dst);
            }
        } else { // ADD
            if (emitFlags) {
                *p++ = JitPpc::addc(dst, op1, op2);
                emitUpdateAddNZCV(p, dst, op1, op2);
                commitGuestReg(p, rd, dst);
            } else {
                *p++ = JitPpc::add(dst, op1, op2);
                commitGuestReg(p, rd, dst);
            }
        }
        outCycles = 1;
        return true;
    }

    case 1: { // 001xx: MOV/CMP/ADD/SUB Rd, #imm8
        uint8_t op = (uint8_t)((opcode >> 11) & 0x3);
        uint8_t rd = (uint8_t)((opcode >> 8) & 0x7);
        uint8_t imm8 = (uint8_t)(opcode & 0xFF);
        if (op == 0) { // MOV Rd, #imm8
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            *p++ = JitPpc::li(dst, (int16_t)imm8);
            commitGuestReg(p, rd, dst);
            if (emitFlags) emitUpdateNZ(p, dst);
            outCycles = 1;
            return true;
        }
        if (op == 1) { // CMP Rd, #imm8
            if (emitFlags) {
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                if (imm8 == 0) {
                    emitUpdateCmpZero(p, op1);
                } else {
                    *p++ = JitPpc::li(JitPpc::R5, (int16_t)imm8);
                    *p++ = JitPpc::subfc(JitPpc::R3, JitPpc::R5, op1);
                    emitUpdateSubNZCV(p, JitPpc::R3, op1, JitPpc::R5);
                }
            }
            outCycles = 1;
            return true;
        }
        uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
        if (!emitFlags) {
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            int16_t simm = (op == 2) ? (int16_t)imm8 : (int16_t)(-(int16_t)imm8);
            if (simm != 0 || dst != op1) *p++ = JitPpc::addi(dst, op1, simm);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        *p++ = JitPpc::li(JitPpc::R5, (int16_t)imm8);
        if (op == 2) { // ADD Rd, #imm8
            *p++ = JitPpc::addc(JitPpc::R3, op1, JitPpc::R5);
            emitUpdateAddNZCV(p, JitPpc::R3, op1, JitPpc::R5);
            commitGuestReg(p, rd, JitPpc::R3);
        } else { // SUB Rd, #imm8
            *p++ = JitPpc::subfc(JitPpc::R3, JitPpc::R5, op1);
            emitUpdateSubNZCV(p, JitPpc::R3, op1, JitPpc::R5);
            commitGuestReg(p, rd, JitPpc::R3);
        }
        outCycles = 1;
        return true;
    }

    case 2: {
        if ((opcode & 0xFC00u) == 0x4000u) { // 010000: Data-processing register
            uint8_t aluOp = (uint8_t)((opcode >> 6) & 0xF);
            uint8_t rd = (uint8_t)(opcode & 0x7);
            uint8_t rs = (uint8_t)((opcode >> 3) & 0x7);
            switch (aluOp) {
            case 0x0: { // AND Rd, Rs
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::and_(dst, op1, op2);
                commitGuestReg(p, rd, dst);
                if (emitFlags) emitUpdateNZ(p, dst);
                outCycles = 1;
                return true;
            }
            case 0x1: { // EOR Rd, Rs
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::xor_(dst, op1, op2);
                commitGuestReg(p, rd, dst);
                if (emitFlags) emitUpdateNZ(p, dst);
                outCycles = 1;
                return true;
            }
            case 0x2:   // LSL Rd, Rs
            case 0x3:   // LSR Rd, Rs
            case 0x4:   // ASR Rd, Rs
            case 0x7: { // ROR Rd, Rs
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                *p++ = JitPpc::rlwinm(JitPpc::R6, op2, 0, 24, 31); // R6 = Rs & 0xFF
                if (emitFlags) {
                    uint8_t cr = cpsrOrLoad(p, JitPpc::R10);
                    *p++ = JitPpc::rlwinm(JitPpc::R10, cr, 3, 31, 31); // R10 = old CPSR.C
                }
                if (aluOp == 0x7) { // ROR
                    *p++ = JitPpc::neg(JitPpc::R7, JitPpc::R6);
                    *p++ = JitPpc::rlwnm(JitPpc::R3, op1, JitPpc::R7, 0, 31);
                    if (emitFlags) {
                        *p++ = JitPpc::cmpwi(1, JitPpc::R6, 0);
                        uint32_t *bZero = p++;
                        *p++ = JitPpc::srwi(JitPpc::R10, JitPpc::R3, 31);
                        *bZero = JitPpc::beq((int16_t)((p - bZero) * 4), 1);
                    }
                } else {
                    if (emitFlags) {
                        *p++ = JitPpc::cmpwi(1, JitPpc::R6, 0);
                        uint32_t *bZero = p++;
                        if (aluOp == 0x2) { // LSL
                            *p++ = JitPpc::cmplwi(1, JitPpc::R6, 32);
                            uint32_t *bGt = p++;
                            *p++ = JitPpc::subfic(JitPpc::R7, JitPpc::R6, 32);
                            *p++ = JitPpc::srw(JitPpc::R10, op1, JitPpc::R7);
                            uint32_t *bDone = p++;
                            *bGt = JitPpc::bgt((int16_t)((p - bGt) * 4), 1);
                            *p++ = JitPpc::li(JitPpc::R10, 0);
                            *bDone = JitPpc::b((int32_t)((p - bDone) * 4));
                        } else if (aluOp == 0x3) { // LSR
                            *p++ = JitPpc::cmplwi(1, JitPpc::R6, 32);
                            uint32_t *bGt = p++;
                            *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R6, -1);
                            *p++ = JitPpc::srw(JitPpc::R10, op1, JitPpc::R7);
                            uint32_t *bDone = p++;
                            *bGt = JitPpc::bgt((int16_t)((p - bGt) * 4), 1);
                            *p++ = JitPpc::li(JitPpc::R10, 0);
                            *bDone = JitPpc::b((int32_t)((p - bDone) * 4));
                        } else { // ASR
                            *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R6, -1);
                            *p++ = JitPpc::cmplwi(1, JitPpc::R7, 31);
                            uint32_t *bLe = p++;
                            *p++ = JitPpc::li(JitPpc::R7, 31);
                            *bLe = JitPpc::ble((int16_t)((p - bLe) * 4), 1);
                            *p++ = JitPpc::srw(JitPpc::R10, op1, JitPpc::R7);
                        }
                        *bZero = JitPpc::beq((int16_t)((p - bZero) * 4), 1);
                    }
                    *p++ = JitPpc::cmplwi(1, JitPpc::R6, 32);
                    uint32_t *bLt = p++;
                    *p++ = JitPpc::li(JitPpc::R6, 32);
                    *bLt = JitPpc::blt((int16_t)((p - bLt) * 4), 1);
                    if (aluOp == 0x2)
                        *p++ = JitPpc::slw(JitPpc::R3, op1, JitPpc::R6);
                    else if (aluOp == 0x3)
                        *p++ = JitPpc::srw(JitPpc::R3, op1, JitPpc::R6);
                    else
                        *p++ = JitPpc::sraw(JitPpc::R3, op1, JitPpc::R6);
                }
                commitGuestReg(p, rd, JitPpc::R3);
                if (emitFlags) {
                    emitUpdateNZ(p, JitPpc::R3);
                    uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
                    emitInsertBit(p, cr, JitPpc::R10, 29, 0);
                    commitCpsr(p, cr);
                }
                outCycles = 1;
                return true;
            }
            case 0x5: { // ADC Rd, Rs
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
                *p++ = JitPpc::rlwinm(JitPpc::R6, cr, 3, 31, 31);
                *p++ = JitPpc::addic(JitPpc::R6, JitPpc::R6, -1); // XER.CA = CPSR.C
                *p++ = JitPpc::adde(JitPpc::R3, op1, op2);
                if (emitFlags) emitUpdateAddNZCV(p, JitPpc::R3, op1, op2);
                commitGuestReg(p, rd, JitPpc::R3);
                outCycles = 1;
                return true;
            }
            case 0x6: { // SBC Rd, Rs
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
                *p++ = JitPpc::rlwinm(JitPpc::R6, cr, 3, 31, 31);
                *p++ = JitPpc::addic(JitPpc::R6, JitPpc::R6, -1); // XER.CA = CPSR.C
                *p++ = JitPpc::subfe(JitPpc::R3, op2, op1);
                if (emitFlags) emitUpdateSubNZCV(p, JitPpc::R3, op1, op2);
                commitGuestReg(p, rd, JitPpc::R3);
                outCycles = 1;
                return true;
            }
            case 0x8: // TST Rd, Rs
                if (emitFlags) {
                    uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                    uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                    *p++ = JitPpc::and_(JitPpc::R3, op1, op2);
                    emitUpdateNZ(p, JitPpc::R3);
                }
                outCycles = 1;
                return true;
            case 0x9: { // NEG Rd, Rs (Rd = 0 - Rs)
                *p++ = JitPpc::li(JitPpc::R4, 0);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = (emitFlags && rd == rs) ? (uint8_t)JitPpc::R3 : regOrScratch(rd, JitPpc::R3);
                if (emitFlags) {
                    *p++ = JitPpc::subfc(dst, op2, JitPpc::R4);
                    emitUpdateSubNZCV(p, dst, JitPpc::R4, op2);
                    commitGuestReg(p, rd, dst);
                } else {
                    *p++ = JitPpc::subf(dst, op2, JitPpc::R4);
                    commitGuestReg(p, rd, dst);
                }
                outCycles = 1;
                return true;
            }
            case 0xA: // CMP Rd, Rs
                if (emitFlags) {
                    uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                    uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                    *p++ = JitPpc::subfc(JitPpc::R3, op2, op1);
                    emitUpdateSubNZCV(p, JitPpc::R3, op1, op2);
                }
                outCycles = 1;
                return true;
            case 0xB: // CMN Rd, Rs
                if (emitFlags) {
                    uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                    uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                    *p++ = JitPpc::addc(JitPpc::R3, op1, op2);
                    emitUpdateAddNZCV(p, JitPpc::R3, op1, op2);
                }
                outCycles = 1;
                return true;
            case 0xC: { // ORR Rd, Rs
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::or_(dst, op1, op2);
                commitGuestReg(p, rd, dst);
                if (emitFlags) emitUpdateNZ(p, dst);
                outCycles = 1;
                return true;
            }
            case 0xE: { // BIC Rd, Rs
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::andc(dst, op1, op2);
                commitGuestReg(p, rd, dst);
                if (emitFlags) emitUpdateNZ(p, dst);
                outCycles = 1;
                return true;
            }
            case 0xD: { // MUL Rd, Rs (ARM9 only)
                if (cpu->arm7) return false;
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::mullw(dst, op1, op2);
                commitGuestReg(p, rd, dst);
                if (emitFlags) emitUpdateNZ(p, dst);
                outCycles = 4;
                return true;
            }
            case 0xF: { // MVN Rd, Rs
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::not_(dst, op2);
                commitGuestReg(p, rd, dst);
                if (emitFlags) emitUpdateNZ(p, dst);
                outCycles = 1;
                return true;
            }
            default:
                return false;
            }
        }
        if ((opcode & 0xFC00u) == 0x4400u) { // 010001: Special data processing (high regs)
            uint8_t op = (uint8_t)((opcode >> 8) & 0x3);
            uint8_t rd = (uint8_t)(((opcode >> 4) & 0x8) | (opcode & 0x7));
            uint8_t rs = (uint8_t)((opcode >> 3) & 0xF);
            if (op == 0 && rd != 15) { // ADD Rd, Rs (no flags)
                uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                uint8_t dst = regOrScratch(rd, JitPpc::R3);
                *p++ = JitPpc::add(dst, op1, op2);
                commitGuestReg(p, rd, dst);
                outCycles = 1;
                return true;
            }
            if (op == 1) { // CMP Rd, Rs
                if (emitFlags) {
                    uint8_t op1 = regOrLoad(p, rd, JitPpc::R4);
                    uint8_t op2 = regOrLoad(p, rs, JitPpc::R5);
                    *p++ = JitPpc::subfc(JitPpc::R3, op2, op1);
                    emitUpdateSubNZCV(p, JitPpc::R3, op1, op2);
                }
                outCycles = 1;
                return true;
            }
            if (op == 2 && rd != 15) { // MOV Rd, Rs (no flags)
                uint8_t op2 = regOrLoad(p, rs, JitPpc::R3);
                commitGuestReg(p, rd, op2);
                outCycles = 1;
                return true;
            }
        }
        return false;
    }

    case 5: {                                // 101xx: ADD Rd, PC/SP, #imm8 or ADD SP, #simm7
        if ((opcode & 0xF800u) == 0xA000u) { // ADD Rd, PC, #imm8
            uint8_t rd = (uint8_t)((opcode >> 8) & 0x7);
            uint16_t imm = (uint16_t)((opcode & 0xFFu) << 2);
            emitLoadGuestReg(p, JitPpc::R4, 15);
            *p++ = JitPpc::rlwinm(JitPpc::R4, JitPpc::R4, 0, 0, 29); // & ~3
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            *p++ = JitPpc::addi(dst, JitPpc::R4, (int16_t)imm);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if ((opcode & 0xF800u) == 0xA800u) { // ADD Rd, SP, #imm8
            uint8_t rd = (uint8_t)((opcode >> 8) & 0x7);
            uint16_t imm = (uint16_t)((opcode & 0xFFu) << 2);
            uint8_t sp = regOrLoad(p, 13, JitPpc::R4);
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            *p++ = JitPpc::addi(dst, sp, (int16_t)imm);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if ((opcode & 0xFF00u) == 0xB000u) { // ADD SP, #simm7
            int16_t simm = (int16_t)(((opcode & 0x80u) ? -(int32_t)(opcode & 0x7Fu) : (int32_t)(opcode & 0x7Fu)) << 2);
            uint8_t sp = regOrLoad(p, 13, JitPpc::R4);
            uint8_t dst = regOrScratch(13, JitPpc::R3);
            *p++ = JitPpc::addi(dst, sp, simm);
            commitGuestReg(p, 13, dst);
            outCycles = 1;
            return true;
        }
        return false;
    }

    case 7: {
        if ((opcode & 0xF800u) == 0xF000u) { // BL setup: LR = PC + (sign_ext11 << 12)
            int32_t off = ((int32_t)(int16_t)(opcode << 5) >> 4) << 11;
            emitLoadGuestReg(p, JitPpc::R4, 15);
            emitLoadImm32(p, JitPpc::R5, (uint32_t)off);
            *p++ = JitPpc::add(JitPpc::R3, JitPpc::R4, JitPpc::R5);
            emitStoreGuestReg(p, JitPpc::R3, 14);
            outCycles = 1;
            return true;
        }
        return false;
    }

    default:
        return false;
    }
}

// Native LDR/LDRB/LDRH (pre-indexed, no writeback). Fast path reads guest memory directly through the
// CPU read page map (same semantics as Memory::read<T>); on a missing page map entry it calls the
// interpreter handler for this opcode, which performs the exact original access. The handler's cycle
// return is (arm7 << 1) + 1 for every non-PC destination, so the static cycle count is unchanged.
// Guest registers and flags live in memory between instructions, so the helper call needs no state
// transfer; the block epilogue restores LR (clobbered by bctrl).
// Helper slow paths read R15 (open bus / BIOS reads depend on it). Blocks only sync R15 lazily, so set the
// exact value of the current instruction around the helper call. Save: R28 = synced R15 (restored after).
// NOODS_STORE_EXIT: while a slow-path helper runs, Core::globalCycles is moved forward to the
// value it had when the pre-v1.104 block holding this instruction was entered (timers, the
// divider's busy flag and newly scheduled events are all measured from it).
static int s_emitTimeShift = 0;
static bool s_emitInSelfLoop = false;
static uint32_t *s_selfLoopShiftPatches[16];
static int s_selfLoopShiftPatchCnt = 0;
static uint32_t *s_selfLoopCycPatches[16];
static int s_selfLoopCycPatchCnt = 0;
static inline void emitLoadTimeShift(uint32_t *&p)
{
    *p++ = JitPpc::li(JitPpc::R11, (int16_t)s_emitTimeShift);
    if (s_emitInSelfLoop && s_selfLoopShiftPatchCnt < 16) {
        s_selfLoopShiftPatches[s_selfLoopShiftPatchCnt++] = p;
        *p++ = JitPpc::mulli(JitPpc::R10, JitPpc::R29, 0);
        *p++ = JitPpc::add(JitPpc::R11, JitPpc::R11, JitPpc::R10);
    }
}
static int s_emitCheckedExitIdx = -1;
static uint32_t s_emitExitNextPC = 0;
static uint32_t s_emitExitInstrPC = 0;
static uint16_t s_emitExitPrefixCycles = 0;
static uint8_t s_emitExitStep = 4;
static bool s_emitExitThumb = false;
static int16_t s_emitOffR15 = 0, s_emitOffPcDat = 0, s_emitOffPipe0 = 0, s_emitOffPipe1 = 0;
static uint32_t s_emitGlobalCyclesAddr = 0;
// v1.121: the slow path of a native load/store used to be emitted inline at every access
// (22-30 instructions: time shift, R15/pcData save, call, restore). It is now one routine per
// code pool; an access only loads its arguments and does "li R11, shift; lis/ori R0, R15; bl".
//   in : R12 = helper, R3-R5 = its arguments, R0 = R15 of the instruction, R11 = time shift
//   out: R3 = helper result; R30 = 1 (finish this iteration, then return to the scheduler)
// The return address and the shift are kept in s_slowSave (helpers never re-enter compiled
// code, and only the emulation thread runs it); 4(R1) cannot be used, the helper owns it.
static uint32_t s_slowSave[5];
void ArmPpcJit::ensureSlowTramp(Interpreter *cpu)
{
#if NOODS_JIT_PINNED
    static_assert(offsetof(Interpreter, registersUsr) == JIT_PIN_OFF_USR, "jit_bridge.S registersUsr offset mismatch");
    static_assert(offsetof(Interpreter, cpsr) == JIT_PIN_OFF_CPSR, "jit_bridge.S cpsr offset mismatch");
#endif
    s_activeCore = cpu->core;
    if (s_slowTramp) return;
    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const uint32_t g = (uint32_t)(uintptr_t)&cpu->core->globalCycles;
    const int16_t gLo = (int16_t)(g & 0xFFFFu);
    const int16_t gHi = (int16_t)((g - (uint32_t)(int32_t)gLo) >> 16);
    const uint32_t s = (uint32_t)(uintptr_t)&s_slowSave[0];
    const int16_t sLo = (int16_t)(s & 0xFFFFu);
    const int16_t sHi = (int16_t)((s - (uint32_t)(int32_t)sLo) >> 16);
    const uint32_t fc = (uint32_t)(uintptr_t)&cpu->core->events.frontCycles;
    const int16_t fcLo = (int16_t)(fc & 0xFFFFu);
    const int16_t fcHi = (int16_t)((fc - (uint32_t)(int32_t)fcLo) >> 16);
    const uint32_t epAddr = (uint32_t)(uintptr_t)&ArmPpcJit::currentEpoch;
    const int16_t epLo = (int16_t)(epAddr & 0xFFFFu);
    const int16_t epHi = (int16_t)((epAddr - (uint32_t)(int32_t)epLo) >> 16);
    alignCodePool();
    uint32_t *start = codePool + poolWordsUsed;
    uint32_t *p = start;
    *p++ = JitPpc::mflr(JitPpc::R10);
    *p++ = JitPpc::lis(JitPpc::R9, sHi);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R9, sLo);
    *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R9, (int16_t)(sLo + 4));
    *p++ = JitPpc::lis(JitPpc::R10, fcHi);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R10, fcLo);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R9, (int16_t)(sLo + 8));
    *p++ = JitPpc::lis(JitPpc::R10, epHi);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R10, epLo);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R9, (int16_t)(sLo + 12));
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
    *p++ = JitPpc::andi_rc(JitPpc::R10, JitPpc::R10, 0x3Fu);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R9, (int16_t)(sLo + 16));
    *p++ = JitPpc::lis(JitPpc::R9, gHi);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R9, gLo);
    *p++ = JitPpc::add(JitPpc::R10, JitPpc::R10, JitPpc::R11);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R9, gLo);
    *p++ = JitPpc::li(JitPpc::R30, 1);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R31, offR15);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R1, 8);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R31, offPcDat);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R1, 12);
    *p++ = JitPpc::stw(JitPpc::R0, JitPpc::R31, offR15);
    emitFlushPinned(p);
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctrl();
    emitReloadPinned(p);
    *p++ = JitPpc::lis(JitPpc::R9, sHi);
    *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R9, (int16_t)(sLo + 4));
    *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R9, sLo);
    *p++ = JitPpc::mtlr(JitPpc::R0);
    *p++ = JitPpc::lis(JitPpc::R9, gHi);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R9, gLo);
    *p++ = JitPpc::subf(JitPpc::R10, JitPpc::R11, JitPpc::R10);
    *p++ = JitPpc::stw(JitPpc::R10, JitPpc::R9, gLo);
    *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, 8);
    *p++ = JitPpc::stw(JitPpc::R0, JitPpc::R31, offR15);
    *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, 12);
    *p++ = JitPpc::stw(JitPpc::R0, JitPpc::R31, offPcDat);
    // Compute R0 = needExit: frontCycles changed || currentEpoch changed || halted || pending IRQ
    *p++ = JitPpc::lis(JitPpc::R9, sHi);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R9, (int16_t)(sLo + 8));
    *p++ = JitPpc::lis(JitPpc::R11, fcHi);
    *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R11, fcLo);
    *p++ = JitPpc::xor_(JitPpc::R0, JitPpc::R10, JitPpc::R11);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R9, (int16_t)(sLo + 12));
    *p++ = JitPpc::lis(JitPpc::R11, epHi);
    *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R11, epLo);
    *p++ = JitPpc::xor_(JitPpc::R10, JitPpc::R10, JitPpc::R11);
    *p++ = JitPpc::or_(JitPpc::R0, JitPpc::R0, JitPpc::R10);
    *p++ = JitPpc::lbz(JitPpc::R10, JitPpc::R31, (int16_t)offsetof(Interpreter, halted));
    *p++ = JitPpc::or_(JitPpc::R0, JitPpc::R0, JitPpc::R10);
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R9, (int16_t)(sLo + 16));
    *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
    *p++ = JitPpc::andi_rc(JitPpc::R11, JitPpc::R11, 0x3Fu);
    *p++ = JitPpc::xor_(JitPpc::R10, JitPpc::R10, JitPpc::R11);
    *p++ = JitPpc::or_(JitPpc::R0, JitPpc::R0, JitPpc::R10);
    // Check pending IRQ: ime && !(cpsr & 0x80) && (ie & irf)
    *p++ = JitPpc::lbz(JitPpc::R10, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
    *p++ = JitPpc::cmpwi(0, JitPpc::R10, 0);
    uint32_t *bNoIrq1 = p++;
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
    *p++ = JitPpc::andi_rc(JitPpc::R10, JitPpc::R10, 0x80u);
    uint32_t *bNoIrq2 = p++;
    *p++ = JitPpc::lwz(JitPpc::R10, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
    *p++ = JitPpc::lwz(JitPpc::R11, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
    *p++ = JitPpc::and_(JitPpc::R10, JitPpc::R10, JitPpc::R11);
    *p++ = JitPpc::or_(JitPpc::R0, JitPpc::R0, JitPpc::R10);
    *bNoIrq1 = JitPpc::beq((int16_t)((p - bNoIrq1) * 4));
    *bNoIrq2 = JitPpc::bne((int16_t)((p - bNoIrq2) * 4));
    *p++ = JitPpc::blr();
    size_t words = (size_t)(p - start);
    poolWordsUsed += words;
    flushCodeRange(start, words * sizeof(uint32_t));
    s_slowTramp = start;
#if NOODS_JIT_PINNED
    alignCodePool();
    uint32_t *exitStart = codePool + poolWordsUsed;
    uint32_t *ep = exitStart;
    emitFlushPinned(ep);
    *ep++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF);
    *ep++ = JitPpc::mtlr(JitPpc::R0);
    *ep++ = JitPpc::lmw(JIT_SAVE_FIRST_REG, JitPpc::R1, JIT_SAVE_OFF);
    *ep++ = JitPpc::addi(JitPpc::R1, JitPpc::R1, JIT_FRAME_SIZE);
    *ep++ = JitPpc::blr();
    size_t exitWords = (size_t)(ep - exitStart);
    poolWordsUsed += exitWords;
    flushCodeRange(exitStart, exitWords * sizeof(uint32_t));
    s_jitExit = exitStart;
#if NOODS_SLOW_EXIT_SHARED
    for (int t = 0; t < 2; t++) {
        const int16_t step = t ? 2 : 4;
        uint32_t *const xs = codePool + poolWordsUsed;
        uint32_t *xp = xs;
        *xp++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4));
        *xp++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, pcData));
        *xp++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R9);
        *xp++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, pcData));
        *xp++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, (int16_t)-step);
        *xp++ = t ? JitPpc::lhbrx(JitPpc::R6, 0, JitPpc::R5) : JitPpc::lwbrx(JitPpc::R6, 0, JitPpc::R5);
        *xp++ = t ? JitPpc::lhbrx(JitPpc::R7, 0, JitPpc::R4) : JitPpc::lwbrx(JitPpc::R7, 0, JitPpc::R4);
        *xp++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, pipeline));
        *xp++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, (int16_t)(offsetof(Interpreter, pipeline) + 4));
        *xp++ = JitPpc::add(JitPpc::R3, JitPpc::R3, JitPpc::R10);
        *xp = JitPpc::b((int32_t)((s_jitExit - xp) * 4));
        xp++;
        poolWordsUsed += (size_t)(xp - xs);
        flushCodeRange(xs, (size_t)(xp - xs) * sizeof(uint32_t));
        s_slowExit[t] = xs;
    }
#endif
#endif
#if NOODS_JIT_SHARED_SMC
    alignCodePool();
    start = codePool + poolWordsUsed;
    p = start;
    *p++ = JitPpc::srwi(JitPpc::R5, JitPpc::R3, 27);
    *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
    uint32_t *noCode = p++;
    *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 26, 27, 31);
    *p++ = JitPpc::rlwinm(JitPpc::R12, JitPpc::R3, 23, 14, 29);
    emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)&codeLineBits[0]);
    *p++ = JitPpc::lwzx(JitPpc::R11, JitPpc::R4, JitPpc::R12);
    *p++ = JitPpc::srw(JitPpc::R9, JitPpc::R11, JitPpc::R9);
    *p++ = JitPpc::andi_rc(JitPpc::R9, JitPpc::R9, 1);
    *p++ = JitPpc::blr();
    *noCode = JitPpc::bne((int16_t)((p - noCode) * 4));
    *p++ = JitPpc::li(JitPpc::R9, 0);
    *p++ = JitPpc::cmpwi(0, JitPpc::R9, 0);
    *p++ = JitPpc::blr();
    words = (size_t)(p - start);
    poolWordsUsed += words;
    flushCodeRange(start, words * sizeof(uint32_t));
    s_smcCheck = start;
#endif

#if NOODS_V130_JIT
    // Both CPU variants must exist before a block reserves its emission pointer.
    // No C++ calls: R3/R28-R31 and guest state are preserved; R8=value, R0=hit.
    for (int c = 0; c < 2; ++c) {
        alignCodePool();
        start = codePool + poolWordsUsed;
        p = start;
        uint32_t *hits[8];
        int count = 0;
        emitPollHalfBody(p, &cpu->core->interpreter[c], 0, [](uint32_t *&, uint8_t, uint8_t) {}, hits, count);
        *p++ = JitPpc::li(JitPpc::R0, 0);
        *p++ = JitPpc::blr();
        uint32_t *hit = p;
        *p++ = JitPpc::li(JitPpc::R0, 1);
        *p++ = JitPpc::blr();
        for (int i = 0; i < count; ++i)
            *hits[i] = JitPpc::b((int32_t)((hit - hits[i]) * 4));
        words = (size_t)(p - start);
        poolWordsUsed += words;
        flushCodeRange(start, words * sizeof(uint32_t));
        s_pollHalf[c] = start;
    }

    // ARM9 32-bit aligned MMIO fast-read leaf: preserves R3, R20..R31; out R0=hit, R8=val.
#ifndef NOODS_LAZY_CART_LEAF
#define NOODS_LAZY_CART_LEAF 1
#endif
    {
        const uint32_t gAddrL = (uint32_t)(uintptr_t)&cpu->core->globalCycles;
        const int16_t gLoL = (int16_t)(gAddrL & 0xFFFFu);
        const int16_t gHiL = (int16_t)((gAddrL - (uint32_t)(int32_t)gLoL) >> 16);
        alignCodePool();
        start = codePool + poolWordsUsed;
        p = start;
        uint32_t *hits[24];
        int hcnt = 0;
        uint32_t *misses[8];
        int mcnt = 0;

        emitLoadImm32(p, JitPpc::R5, 0x04000000u);
        *p++ = JitPpc::subf(JitPpc::R5, JitPpc::R5, JitPpc::R3); // R5 = addr - 0x04000000
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0300u);
        misses[mcnt++] = p++; // bge miss
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R5, 3u);
        uint32_t *mUnalign = p++; // bne miss

        // Interrupt regs directly on Interpreter* (R31): IME (0x208), IE (0x210), IF (0x214)
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0208u);
        uint32_t *nIme = p++;
        *p++ = JitPpc::lbz(JitPpc::R8, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
        hits[hcnt++] = p++;
        *nIme = JitPpc::bne((int16_t)((p - nIme) * 4));

        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0210u);
        uint32_t *nIe = p++;
        *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
        hits[hcnt++] = p++;
        *nIe = JitPpc::bne((int16_t)((p - nIe) * 4));

        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0214u);
        uint32_t *nIf = p++;
        *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        hits[hcnt++] = p++;
        *nIf = JitPpc::bne((int16_t)((p - nIf) * 4));

        // Load Core* into R4
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));

        // DivSqrt range: 0x0280..0x02BC (branch out-of-line to DMA0-3CNT / DMA3FILL if < 0x0280)
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0280u);
        uint32_t *mLow = p++; // blt lowIoLbl
        emitLoadImm32(p, JitPpc::R6, (uint32_t)offsetof(Core, divSqrt));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6); // R4 = &core->divSqrt

        // DIVCNT (0x280) - always hit! Compute exact BIT(14) from 64-bit divDenom.
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0280u);
        uint32_t *nDivCnt = p++;
        *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(DivSqrt, divCnt));
        *p++ = JitPpc::rlwinm(JitPpc::R8, JitPpc::R8, 0, 18, 16); // clear BIT(14)
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, (int16_t)(offsetof(DivSqrt, divDenom) + 0));
        *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, (int16_t)(offsetof(DivSqrt, divDenom) + 4));
        *p++ = JitPpc::or_(JitPpc::R6, JitPpc::R6, JitPpc::R7, true);
        uint32_t *bDenomNz = p++;
        *p++ = JitPpc::ori(JitPpc::R8, JitPpc::R8, 0x4000u);
        *bDenomNz = JitPpc::bne((int16_t)((p - bDenomNz) * 4));
        hits[hcnt++] = p++;
        *nDivCnt = JitPpc::bne((int16_t)((p - nDivCnt) * 4));

        // SQRTCNT (0x2B0) - always hit! Check (globalCycles + R11 - sqrtReadyCycle) >= 0.
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x02B0u);
        uint32_t *nSqrtCnt = p++;
        *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R8, 0x8000u);
        uint32_t *bSqrtIdle = p++;
        *p++ = JitPpc::lis(JitPpc::R6, gHi);
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R6, gLo);
        *p++ = JitPpc::add(JitPpc::R6, JitPpc::R6, JitPpc::R11);
        *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtReadyCycle));
        *p++ = JitPpc::subf(JitPpc::R6, JitPpc::R7, JitPpc::R6);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *bSqrtStillBusy = p++;
        *p++ = JitPpc::andi_rc(JitPpc::R8, JitPpc::R8, 0x7FFFu);
        *p++ = JitPpc::sth(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *bSqrtIdle = JitPpc::beq((int16_t)((p - bSqrtIdle) * 4));
        *bSqrtStillBusy = JitPpc::blt((int16_t)((p - bSqrtStillBusy) * 4));
        hits[hcnt++] = p++;
        *nSqrtCnt = JitPpc::bne((int16_t)((p - nSqrtCnt) * 4));

        // SQRTRESULT (0x2B4) - only if !(sqrtCnt & 0x8000) && !sqrtDirty
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x02B4u);
        uint32_t *nSqrtRes = p++;
        *p++ = JitPpc::lhz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R6, 0x8000u);
        uint32_t *mSqrtBusy2 = p++; // bne miss
        *p++ = JitPpc::lbz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtDirty));
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *mSqrtDirty2 = p++; // bne miss
        *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtResult));
        hits[hcnt++] = p++;
        *nSqrtRes = JitPpc::bne((int16_t)((p - nSqrtRes) * 4));

        // Big-endian PowerPC: 64-bit low word is at +4, high word is at +0!
        auto emitRead32Off = [&](uint16_t ioOff, int16_t fieldOff) {
            *p++ = JitPpc::cmplwi(0, JitPpc::R5, ioOff);
            uint32_t *nx = p++;
            *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R4, fieldOff);
            hits[hcnt++] = p++;
            *nx = JitPpc::bne((int16_t)((p - nx) * 4));
        };
        emitRead32Off(0x0290u, (int16_t)(offsetof(DivSqrt, divNumer) + 4));
        emitRead32Off(0x0294u, (int16_t)(offsetof(DivSqrt, divNumer) + 0));
        emitRead32Off(0x0298u, (int16_t)(offsetof(DivSqrt, divDenom) + 4));
        emitRead32Off(0x029Cu, (int16_t)(offsetof(DivSqrt, divDenom) + 0));
        emitRead32Off(0x02B8u, (int16_t)(offsetof(DivSqrt, sqrtParam) + 4));
        emitRead32Off(0x02BCu, (int16_t)(offsetof(DivSqrt, sqrtParam) + 0));

        // DIVRESULT/DIVREM (0x2A0..0x2AC) - only if !divDirty
        *p++ = JitPpc::lbz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, divDirty));
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *mDivDirty2 = p++; // bne miss
        emitRead32Off(0x02A0u, (int16_t)(offsetof(DivSqrt, divResult) + 4));
        emitRead32Off(0x02A4u, (int16_t)(offsetof(DivSqrt, divResult) + 0));
        emitRead32Off(0x02A8u, (int16_t)(offsetof(DivSqrt, divRemResult) + 4));
        emitRead32Off(0x02ACu, (int16_t)(offsetof(DivSqrt, divRemResult) + 0));
        uint32_t *bDivMiss = p++; // b missLbl

        // Out-of-line low IO reads (< 0x0280): DMA0-3CNT & DMA3FILL (R4 = Core*, R5 = ioOff)
        uint32_t *lowIoLbl = p;
#if NOODS_LAZY_CART_LEAF
        // ROMCTRL (0x1A4): the cartridge's ready bit is derived from the time it is read at (R11 = time shift).
        {
            static_assert(offsetof(CartridgeNds, romCtrl) < 32000 && offsetof(CartridgeNds, lazyAt) < 32000,
                          "cartridge field offsets");
            *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x01A4u);
            uint32_t *nRomCtrl = p++;
            emitLoadImm32(p, JitPpc::R6, (uint32_t)offsetof(Core, cartridgeNds));
            *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6); // R4 = &core->cartridgeNds
            *p++ = JitPpc::lbz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(CartridgeNds, lazyPending));
            *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
            uint32_t *bNoLazy = p++; // beq noLazy
            *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, (int16_t)offsetof(CartridgeNds, lazyAt));
            *p++ = JitPpc::lis(JitPpc::R9, gHiL);
            *p++ = JitPpc::lwz(JitPpc::R9, JitPpc::R9, gLoL);
            *p++ = JitPpc::add(JitPpc::R9, JitPpc::R9, JitPpc::R11);
            *p++ = JitPpc::subf(JitPpc::R9, JitPpc::R7, JitPpc::R9); // now - lazyAt
            *p++ = JitPpc::cmpwi(0, JitPpc::R9, 0);
            uint32_t *bNotYet = p++; // blt noLazy
            *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, (int16_t)offsetof(CartridgeNds, romCtrl));
            *p++ = JitPpc::oris(JitPpc::R7, JitPpc::R7, 0x0080u);
            *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R4, (int16_t)offsetof(CartridgeNds, romCtrl));
            *p++ = JitPpc::li(JitPpc::R6, 0);
            *p++ = JitPpc::stb(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(CartridgeNds, lazyPending));
            *bNoLazy = JitPpc::beq((int16_t)((p - bNoLazy) * 4));
            *bNotYet = JitPpc::blt((int16_t)((p - bNotYet) * 4));
            *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(CartridgeNds, romCtrl));
            hits[hcnt++] = p++;
            *nRomCtrl = JitPpc::bne((int16_t)((p - nRomCtrl) * 4));
            // R4 was advanced only on the taken path; restore Core* for the DMA checks below
            *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        }
#endif
        static const uint16_t kDmaCntOff[4] = {0x00B8u, 0x00C4u, 0x00D0u, 0x00DCu};
        for (int ch = 3; ch >= 0; --ch) {
            *p++ = JitPpc::cmplwi(0, JitPpc::R5, kDmaCntOff[ch]);
            uint32_t *nDc = p++;
            emitLoadImm32(p, JitPpc::R6,
                          (uint32_t)(offsetof(Core, dma) + offsetof(Dma, dmaCnt) + (size_t)ch * sizeof(uint32_t)));
            *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
            *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R4, 0);
            hits[hcnt++] = p++;
            *nDc = JitPpc::bne((int16_t)((p - nDc) * 4));
        }
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x00ECu);
        uint32_t *nDma3 = p++;
        emitLoadImm32(p, JitPpc::R6,
                      (uint32_t)(offsetof(Core, memory) + offsetof(Memory, dmaFill) + 3 * sizeof(uint32_t)));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
        *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R4, 0);
        hits[hcnt++] = p++;
        *nDma3 = JitPpc::bne((int16_t)((p - nDma3) * 4));

        uint32_t *missLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 0);
        *p++ = JitPpc::blr();
        uint32_t *hitLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 1);
        *p++ = JitPpc::blr();

        *misses[0] = JitPpc::bge((int16_t)((missLbl - misses[0]) * 4));
        *mUnalign = JitPpc::bne((int16_t)((missLbl - mUnalign) * 4));
        *mLow = JitPpc::blt((int16_t)((lowIoLbl - mLow) * 4));
        *bDivMiss = JitPpc::b((int32_t)((missLbl - bDivMiss) * 4));
        *mSqrtBusy2 = JitPpc::bne((int16_t)((missLbl - mSqrtBusy2) * 4));
        *mSqrtDirty2 = JitPpc::bne((int16_t)((missLbl - mSqrtDirty2) * 4));
        *mDivDirty2 = JitPpc::bne((int16_t)((missLbl - mDivDirty2) * 4));
        for (int i = 0; i < hcnt; ++i)
            *hits[i] = JitPpc::b((int32_t)((hitLbl - hits[i]) * 4));
        words = (size_t)(p - start);
        poolWordsUsed += words;
        flushCodeRange(start, words * sizeof(uint32_t));
        s_ioReadWord9 = start;
    }

    // ARM9 32-bit aligned MMIO fast-write leaf (IME, IF, DivSqrt inputs/cnt):
    // in: R3=addr, R8=val, R11=timeShift; preserves R3, R8, R20..R31; out R0=hit.
    {
        alignCodePool();
        start = codePool + poolWordsUsed;
        p = start;
        uint32_t *divHits[8];
        int dhcnt = 0;
        uint32_t *sqrtHits[4];
        int shcnt = 0;
        uint32_t *plainHits[8];
        int phcnt = 0;
        uint32_t *gxMisses[12];
        int gmcnt = 0;
        uint32_t *gxRawMiss[2] = {nullptr, nullptr};

        static_assert(sizeof(Entry) == 8, "Entry size mismatch");
        static_assert(offsetof(Entry, command) == 0 && offsetof(Entry, param) == 4, "Entry layout mismatch");
        static_assert(sizeof(Gpu3D::state) == 4, "GXState size mismatch");

        emitLoadImm32(p, JitPpc::R5, 0x04000000u);
        *p++ = JitPpc::subf(JitPpc::R5, JitPpc::R5, JitPpc::R3);
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R5, 3u);
        uint32_t *mUnalign = p++; // bne miss

        // GXFIFO (0x04000400..0x0400043C): native PPC fast-write leaf (zero s_slowTramp / regcache flush!)
        *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R5, 0, 0, 25); // clear low 6 bits (& ~0x3F)
#ifndef NOODS_JIT_GXFIFO_LEAF
#define NOODS_JIT_GXFIFO_LEAF 1
#endif
        *p++ = JitPpc::cmplwi(0, JitPpc::R6, (NOODS_JIT_GXFIFO_LEAF != 0) ? 0x0400u : 0x7FC0u);
        uint32_t *nGxFifo = p++; // bne notGxFifo
        {
            const uint32_t offGpu3d = (uint32_t)offsetof(Core, gpu3D);
            const uint32_t offGxFifo = (uint32_t)offsetof(Gpu3D, gxFifo);
            const int16_t dGxStat = (int16_t)((ptrdiff_t)offsetof(Gpu3D, gxStat) - (ptrdiff_t)offGxFifo);
            const int16_t dGxCnt = (int16_t)((ptrdiff_t)offsetof(Gpu3D, gxFifoCount) - (ptrdiff_t)offGxFifo);
            const int16_t offState = (int16_t)offsetof(Gpu3D, state);
            const int16_t offPipe = (int16_t)offsetof(Gpu3D, pipeSize);
            const int16_t offFBuf = (int16_t)(offsetof(Gpu3D, fifo) + offsetof(Gpu3D::EntryFifo, buf));
            const int16_t offFCap = (int16_t)(offsetof(Gpu3D, fifo) + offsetof(Gpu3D::EntryFifo, cap));
            const int16_t offFHead = (int16_t)(offsetof(Gpu3D, fifo) + offsetof(Gpu3D::EntryFifo, head));
            const int16_t offFCnt = (int16_t)(offsetof(Gpu3D, fifo) + offsetof(Gpu3D::EntryFifo, count));

            static_assert(offsetof(Gpu3D, state) < 32000 && offsetof(Gpu3D, pipeSize) < 32000 &&
                              offsetof(Gpu3D, fifo) + sizeof(Gpu3D::EntryFifo) < 32000,
                          "gpu3D fields used by the GXFIFO leaf need 16-bit displacements");
            static_assert((ptrdiff_t)offsetof(Gpu3D, gxStat) - (ptrdiff_t)offsetof(Gpu3D, gxFifo) < 32000 &&
                              (ptrdiff_t)offsetof(Gpu3D, gxStat) - (ptrdiff_t)offsetof(Gpu3D, gxFifo) > -32000 &&
                              (ptrdiff_t)offsetof(Gpu3D, gxFifoCount) - (ptrdiff_t)offsetof(Gpu3D, gxFifo) > -32000 &&
                              (ptrdiff_t)offsetof(Gpu3D, gxFifoCount) - (ptrdiff_t)offsetof(Gpu3D, gxFifo) < 32000,
                          "gxStat/gxFifoCount displacement");
            *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
            emitLoadImm32(p, JitPpc::R6, offGpu3d);
            *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6); // R4 = &core->gpu3D
            emitLoadImm32(p, JitPpc::R6, offGxFifo);
            *p++ = JitPpc::add(JitPpc::R9, JitPpc::R4, JitPpc::R6); // R9 = &gpu3D.gxFifo
            // Gpu3D::writeGxFifo flushes the raw (bulk) FIFO into the entry FIFO before touching
            // either; pushing entries behind a non-empty raw FIFO would reorder commands.
            {
                static_assert(offsetof(Gpu3D, rawFifo) + offsetof(Gpu3D::RawFifo, decCmds) < 32000,
                              "rawFifo offset must fit a 16-bit displacement");
                const int16_t offRawWC = (int16_t)(offsetof(Gpu3D, rawFifo) + offsetof(Gpu3D::RawFifo, wordCount));
                const int16_t offRawDec = (int16_t)(offsetof(Gpu3D, rawFifo) + offsetof(Gpu3D::RawFifo, decCmds));
                *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, offRawWC);
                *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
                gxRawMiss[0] = p++; // bne miss
                *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, offRawDec);
                *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
                gxRawMiss[1] = p++; // bne miss
            }
            *p++ = JitPpc::lwz(JitPpc::R5, JitPpc::R9, 0); // R5 = gxFifo
            emitLoadImm32(p, JitPpc::R10, (uint32_t)(uintptr_t)&Gpu3D::paramCounts[0]);

            *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
            uint32_t *bHasFifo = p++; // bne hasFifo

            // Case A: gxFifo == 0 -> load new packed command word if paramCounts[val & 0xFF] != 0
            *p++ = JitPpc::cmpwi(0, JitPpc::R8, 0);
            uint32_t *bZeroNoop = p++; // beq hitPlain
            *p++ = JitPpc::andi_rc(JitPpc::R6, JitPpc::R8, 0xFFu);
            *p++ = JitPpc::lbzx(JitPpc::R7, JitPpc::R10, JitPpc::R6);
            *p++ = JitPpc::cmpwi(0, JitPpc::R7, 0);
            gxMisses[gmcnt++] = p++; // beq miss (0-param packed cmd)
            *p++ = JitPpc::stw(JitPpc::R8, JitPpc::R9, 0);
            plainHits[phcnt++] = p++; // b hitPlain

            // Case B: gxFifo != 0 -> push parameter into FIFO ring if non-idle, non-pipe, non-halt, non-mtx/test
            *bHasFifo = JitPpc::bne((int16_t)((p - bHasFifo) * 4));
            *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, offState);
            *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0); // GX_IDLE == 0
            gxMisses[gmcnt++] = p++;                // beq miss

            *p++ = JitPpc::rlwinm(JitPpc::R12, JitPpc::R5, 0, 24, 31); // R12 = cmd = gxFifo & 0xFF
            *p++ = JitPpc::cmplwi(0, JitPpc::R12, 0x70u);
            gxMisses[gmcnt++] = p++; // bge miss (BOX/POS/VEC_TEST)
            *p++ = JitPpc::cmplwi(0, JitPpc::R12, 0x11u);
            gxMisses[gmcnt++] = p++; // beq miss (MTX_PUSH)
            *p++ = JitPpc::cmplwi(0, JitPpc::R12, 0x12u);
            gxMisses[gmcnt++] = p++; // beq miss (MTX_POP)

            *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, offFCnt); // R6 = fifo.count
            *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, offFCap); // R7 = fifo.cap
            *p++ = JitPpc::cmplw(0, JitPpc::R6, JitPpc::R7);
            gxMisses[gmcnt++] = p++;                             // bge miss (needs grow)
            *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R4, offPipe); // R0 = pipeSize
            *p++ = JitPpc::cmplwi(0, JitPpc::R0, 4u);
            gxMisses[gmcnt++] = p++;                                 // blt miss (pipeSize < 4 -> might go to pipe)
            *p++ = JitPpc::subf(JitPpc::R0, JitPpc::R0, JitPpc::R6); // R0 = fifo.count - pipeSize
            *p++ = JitPpc::cmplwi(0, JitPpc::R0, 256u);
            gxMisses[gmcnt++] = p++; // bge miss (FIFO full -> halt CPU)

            // Pre-validate next gxFifo state before mutating anything
            *p++ = JitPpc::lbz(JitPpc::R7, JitPpc::R9, dGxCnt);        // R7 = gxFifoCount
            *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 1);            // R7 = newCnt
            *p++ = JitPpc::lbzx(JitPpc::R0, JitPpc::R10, JitPpc::R12); // R0 = paramCounts[cmd]
            *p++ = JitPpc::cmplw(0, JitPpc::R7, JitPpc::R0);
            uint32_t *bSameCmd = p++;                       // bne storeCnt
            *p++ = JitPpc::srwi(JitPpc::R5, JitPpc::R5, 8); // nextFifo = gxFifo >> 8
            *p++ = JitPpc::li(JitPpc::R7, 0);
            *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
            uint32_t *bNextZero = p++; // beq commitFifo
            *p++ = JitPpc::rlwinm(JitPpc::R0, JitPpc::R5, 0, 24, 31);
            *p++ = JitPpc::lbzx(JitPpc::R0, JitPpc::R10, JitPpc::R0);
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            gxMisses[gmcnt++] = p++; // beq miss (next packed cmd has 0 params)
            *bNextZero = JitPpc::beq((int16_t)((p - bNextZero) * 4));
            *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R9, 0); // gxFifo = nextFifo
            *bSameCmd = JitPpc::bne((int16_t)((p - bSameCmd) * 4));
            *p++ = JitPpc::stb(JitPpc::R7, JitPpc::R9, dGxCnt); // gxFifoCount = newCnt

            // Push Entry(R12, R8) to fifo.buf[(head + count) & (cap - 1)]
            *p++ = JitPpc::lwz(JitPpc::R5, JitPpc::R4, offFHead);
            *p++ = JitPpc::add(JitPpc::R5, JitPpc::R5, JitPpc::R6);
            *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, offFCap);
            *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, -1);
            *p++ = JitPpc::and_(JitPpc::R5, JitPpc::R5, JitPpc::R7);
            *p++ = JitPpc::slwi(JitPpc::R5, JitPpc::R5, 3);
            *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, offFBuf);
            *p++ = JitPpc::add(JitPpc::R7, JitPpc::R7, JitPpc::R5);
            *p++ = JitPpc::stb(JitPpc::R12, JitPpc::R7, 0);
            *p++ = JitPpc::stw(JitPpc::R8, JitPpc::R7, 4);
            *p++ = JitPpc::addi(JitPpc::R6, JitPpc::R6, 1);
            *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R4, offFCnt);

            // Update gxStat: clear 0x05FF0000 (entries + empty), set (count-pipeSize)<<16, clear BIT(25) if >= 128
            *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R4, offPipe);
            *p++ = JitPpc::subf(JitPpc::R6, JitPpc::R0, JitPpc::R6); // R6 = newEntries
            *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R9, dGxStat);
            emitLoadImm32(p, JitPpc::R5, ~0x05FF0000u);
            *p++ = JitPpc::and_(JitPpc::R7, JitPpc::R7, JitPpc::R5);
            *p++ = JitPpc::slwi(JitPpc::R5, JitPpc::R6, 16);
            *p++ = JitPpc::or_(JitPpc::R7, JitPpc::R7, JitPpc::R5);
            *p++ = JitPpc::cmplwi(0, JitPpc::R6, 128u);
            uint32_t *bLt128 = p++;
            *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R7, 0, 7, 5); // clear BIT(25)
            *bLt128 = JitPpc::blt((int16_t)((p - bLt128) * 4));
            *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R9, dGxStat);
            plainHits[phcnt++] = p++; // b hitPlain

            // Patch bZeroNoop to hitPlain via a small trampoline or plainHits
            *bZeroNoop = JitPpc::beq((int16_t)((p - bZeroNoop) * 4));
            plainHits[phcnt++] = p++; // b hitPlain
        }
        *nGxFifo = JitPpc::bne((int16_t)((p - nGxFifo) * 4));

        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x02C0u);
        uint32_t *mHigh = p++; // bge miss

        // IF (0x214): irf &= ~val (miss if BIT(21) GXFIFO IRQ ack so checkGxFifoIrq runs)
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0214u);
        uint32_t *nIf = p++;
        *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R8, 11, 31, 31);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *mIfGx = p++; // bne miss
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        *p++ = JitPpc::andc(JitPpc::R6, JitPpc::R6, JitPpc::R8);
        *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        plainHits[phcnt++] = p++;
        *nIf = JitPpc::bne((int16_t)((p - nIf) * 4));

        // IE (0x210): mask 0x003F3F7F, fast when !(ime && (newIe & irf) && !(cpsr & BIT(7)))
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0210u);
        uint32_t *nIe = p++;
        emitLoadImm32(p, JitPpc::R6, 0x003F3F7Fu);
        *p++ = JitPpc::and_(JitPpc::R7, JitPpc::R8, JitPpc::R6); // R7 = newIe
        *p++ = JitPpc::lbz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *bIeSafe1 = p++; // beq storeIe
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        *p++ = JitPpc::and_(JitPpc::R6, JitPpc::R6, JitPpc::R7, true);
        uint32_t *bIeSafe2 = p++; // beq storeIe
#if NOODS_JIT_PINNED
        *p++ = JitPpc::andi_rc(JitPpc::R0, PINNED_CPSR_PPC, 0x80u);
#else
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, cpsr));
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R6, 0x80u);
#endif
        uint32_t *mIePend = p++; // beq miss (IRQ enabled and pending)
        *bIeSafe1 = JitPpc::beq((int16_t)((p - bIeSafe1) * 4));
        *bIeSafe2 = JitPpc::beq((int16_t)((p - bIeSafe2) * 4));
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
        plainHits[phcnt++] = p++;
        *nIe = JitPpc::bne((int16_t)((p - nIe) * 4));

        // IME (0x208): fast when disabling (val&1)==0 or no pending (ie&irf)==0
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0208u);
        uint32_t *nIme = p++;
        *p++ = JitPpc::andi_rc(JitPpc::R7, JitPpc::R8, 1u);
        uint32_t *bImeZero = p++;
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
        *p++ = JitPpc::lwz(JitPpc::R9, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        *p++ = JitPpc::and_(JitPpc::R6, JitPpc::R6, JitPpc::R9, true);
        uint32_t *mImePend = p++; // bne miss (let writeIme schedule IRQ)
        *bImeZero = JitPpc::beq((int16_t)((p - bImeZero) * 4));
        *p++ = JitPpc::stb(JitPpc::R7, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
        plainHits[phcnt++] = p++;
        *nIme = JitPpc::bne((int16_t)((p - nIme) * 4));

        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0280u);
        uint32_t *mLow = p++; // blt miss
        emitLoadImm32(p, JitPpc::R6, (uint32_t)offsetof(Core, divSqrt));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);

        // DIVCNT (0x280): mask 0x0003, divDirty = 1
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0280u);
        uint32_t *nDivCnt = p++;
        *p++ = JitPpc::lhz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, divCnt));
        *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R6, 0, 0, 29);
        *p++ = JitPpc::andi_rc(JitPpc::R7, JitPpc::R8, 3u);
        *p++ = JitPpc::or_(JitPpc::R6, JitPpc::R6, JitPpc::R7);
        *p++ = JitPpc::sth(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, divCnt));
        divHits[dhcnt++] = p++;
        *nDivCnt = JitPpc::bne((int16_t)((p - nDivCnt) * 4));

        // Big-endian PowerPC: low word at +4, high word at +0
        auto emitWriteDiv32 = [&](uint16_t ioOff, int16_t fieldOff) {
            *p++ = JitPpc::cmplwi(0, JitPpc::R5, ioOff);
            uint32_t *nx = p++;
            *p++ = JitPpc::stw(JitPpc::R8, JitPpc::R4, fieldOff);
            divHits[dhcnt++] = p++;
            *nx = JitPpc::bne((int16_t)((p - nx) * 4));
        };
        emitWriteDiv32(0x0290u, (int16_t)(offsetof(DivSqrt, divNumer) + 4));
        emitWriteDiv32(0x0294u, (int16_t)(offsetof(DivSqrt, divNumer) + 0));
        emitWriteDiv32(0x0298u, (int16_t)(offsetof(DivSqrt, divDenom) + 4));
        emitWriteDiv32(0x029Cu, (int16_t)(offsetof(DivSqrt, divDenom) + 0));

        // SQRTCNT (0x2B0): mask 0x0001, schedule lazy sqrt
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x02B0u);
        uint32_t *nSqrtCnt = p++;
        *p++ = JitPpc::lhz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R6, 0, 0, 30);
        *p++ = JitPpc::andi_rc(JitPpc::R7, JitPpc::R8, 1u);
        *p++ = JitPpc::or_(JitPpc::R6, JitPpc::R6, JitPpc::R7);
        *p++ = JitPpc::sth(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        sqrtHits[shcnt++] = p++;
        *nSqrtCnt = JitPpc::bne((int16_t)((p - nSqrtCnt) * 4));

        // SQRTPARAM_L (0x2B8) / SQRTPARAM_H (0x2BC)
        auto emitWriteSqrt32 = [&](uint16_t ioOff, int16_t fieldOff) {
            *p++ = JitPpc::cmplwi(0, JitPpc::R5, ioOff);
            uint32_t *nx = p++;
            *p++ = JitPpc::stw(JitPpc::R8, JitPpc::R4, fieldOff);
            sqrtHits[shcnt++] = p++;
            *nx = JitPpc::bne((int16_t)((p - nx) * 4));
        };
        emitWriteSqrt32(0x02B8u, (int16_t)(offsetof(DivSqrt, sqrtParam) + 4));
        emitWriteSqrt32(0x02BCu, (int16_t)(offsetof(DivSqrt, sqrtParam) + 0));

        uint32_t *missLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 0);
        *p++ = JitPpc::blr();
        uint32_t *hitDivLbl = p;
        *p++ = JitPpc::li(JitPpc::R6, 1);
        *p++ = JitPpc::stb(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, divDirty));
        *p++ = JitPpc::li(JitPpc::R0, 1);
        *p++ = JitPpc::blr();
        uint32_t *hitSqrtLbl = p;
        *p++ = JitPpc::lhz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::ori(JitPpc::R6, JitPpc::R6, 0x8000u);
        *p++ = JitPpc::sth(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::li(JitPpc::R6, 1);
        *p++ = JitPpc::stb(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtDirty));
        *p++ = JitPpc::lis(JitPpc::R6, gHi);
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R6, gLo);
        *p++ = JitPpc::add(JitPpc::R6, JitPpc::R6, JitPpc::R11);
        *p++ = JitPpc::addi(JitPpc::R6, JitPpc::R6, 26);
        *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtReadyCycle));
        uint32_t *hitPlainLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 1);
        *p++ = JitPpc::blr();

        *mHigh = JitPpc::bge((int16_t)((missLbl - mHigh) * 4));
        *mUnalign = JitPpc::bne((int16_t)((missLbl - mUnalign) * 4));
        // gxMisses indices: 0=beq, 1=beq, 2=bge, 3=beq, 4=beq, 5=bge, 6=blt, 7=bge, 8=beq
        for (int i = 0; i < gmcnt; ++i) {
            int16_t disp = (int16_t)((missLbl - gxMisses[i]) * 4);
            *gxMisses[i] =
                (i == 6) ? JitPpc::blt(disp) : ((i == 2 || i == 5 || i == 7) ? JitPpc::bge(disp) : JitPpc::beq(disp));
        }
        for (int i = 0; i < 2; ++i)
            if (gxRawMiss[i]) *gxRawMiss[i] = JitPpc::bne((int16_t)((missLbl - gxRawMiss[i]) * 4));
        *mIfGx = JitPpc::bne((int16_t)((missLbl - mIfGx) * 4));
        *mIePend = JitPpc::beq((int16_t)((missLbl - mIePend) * 4));
        *mImePend = JitPpc::bne((int16_t)((missLbl - mImePend) * 4));
        *mLow = JitPpc::blt((int16_t)((missLbl - mLow) * 4));
        for (int i = 0; i < dhcnt; ++i)
            *divHits[i] = JitPpc::b((int32_t)((hitDivLbl - divHits[i]) * 4));
        for (int i = 0; i < shcnt; ++i)
            *sqrtHits[i] = JitPpc::b((int32_t)((hitSqrtLbl - sqrtHits[i]) * 4));
        for (int i = 0; i < phcnt; ++i)
            *plainHits[i] = JitPpc::b((int32_t)((hitPlainLbl - plainHits[i]) * 4));
        words = (size_t)(p - start);
        poolWordsUsed += words;
        flushCodeRange(start, words * sizeof(uint32_t));
        s_ioWriteWord9 = start;
    }

    // ARM9 16-bit aligned MMIO fast-write leaf (DIVCNT, SQRTCNT, IME):
    // in: R3=addr, R8=val, R11=timeShift; preserves R3, R8, R20..R31; out R0=hit.
    {
        alignCodePool();
        start = codePool + poolWordsUsed;
        p = start;

        emitLoadImm32(p, JitPpc::R5, 0x04000000u);
        *p++ = JitPpc::subf(JitPpc::R5, JitPpc::R5, JitPpc::R3);
        *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R5, 0, 0, 30); // clear bit 0 (16-bit aligned)

        // DIVCNT (0x280)
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0280u);
        uint32_t *nDiv = p++;
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        emitLoadImm32(p, JitPpc::R6, (uint32_t)offsetof(Core, divSqrt));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
        *p++ = JitPpc::lhz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, divCnt));
        *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R6, 0, 0, 29);
        *p++ = JitPpc::andi_rc(JitPpc::R7, JitPpc::R8, 3u);
        *p++ = JitPpc::or_(JitPpc::R6, JitPpc::R6, JitPpc::R7);
        *p++ = JitPpc::sth(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, divCnt));
        *p++ = JitPpc::li(JitPpc::R6, 1);
        *p++ = JitPpc::stb(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, divDirty));
        uint32_t *hDiv = p++;
        *nDiv = JitPpc::bne((int16_t)((p - nDiv) * 4));

        // SQRTCNT (0x2B0)
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x02B0u);
        uint32_t *nSqrt = p++;
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        emitLoadImm32(p, JitPpc::R6, (uint32_t)offsetof(Core, divSqrt));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
        *p++ = JitPpc::lhz(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R6, 0, 0, 30);
        *p++ = JitPpc::andi_rc(JitPpc::R7, JitPpc::R8, 1u);
        *p++ = JitPpc::or_(JitPpc::R6, JitPpc::R6, JitPpc::R7);
        *p++ = JitPpc::ori(JitPpc::R6, JitPpc::R6, 0x8000u);
        *p++ = JitPpc::sth(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::li(JitPpc::R6, 1);
        *p++ = JitPpc::stb(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtDirty));
        *p++ = JitPpc::lis(JitPpc::R6, gHi);
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R6, gLo);
        *p++ = JitPpc::add(JitPpc::R6, JitPpc::R6, JitPpc::R11);
        *p++ = JitPpc::addi(JitPpc::R6, JitPpc::R6, 26);
        *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtReadyCycle));
        uint32_t *hSqrt = p++;
        *nSqrt = JitPpc::bne((int16_t)((p - nSqrt) * 4));

        // IME (0x208)
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0208u);
        uint32_t *nIme = p++;
        *p++ = JitPpc::andi_rc(JitPpc::R7, JitPpc::R8, 1u);
        uint32_t *bImeZ = p++;
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
        *p++ = JitPpc::lwz(JitPpc::R9, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        *p++ = JitPpc::and_(JitPpc::R6, JitPpc::R6, JitPpc::R9, true);
        uint32_t *mIme = p++;
        *bImeZ = JitPpc::beq((int16_t)((p - bImeZ) * 4));
        *p++ = JitPpc::stb(JitPpc::R7, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
        uint32_t *hIme = p++;
        *nIme = JitPpc::bne((int16_t)((p - nIme) * 4));

        uint32_t *missLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 0);
        *p++ = JitPpc::blr();
        uint32_t *hitLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 1);
        *p++ = JitPpc::blr();

        *mIme = JitPpc::bne((int16_t)((missLbl - mIme) * 4));
        *hDiv = JitPpc::b((int32_t)((hitLbl - hDiv) * 4));
        *hSqrt = JitPpc::b((int32_t)((hitLbl - hSqrt) * 4));
        *hIme = JitPpc::b((int32_t)((hitLbl - hIme) * 4));
        words = (size_t)(p - start);
        poolWordsUsed += words;
        flushCodeRange(start, words * sizeof(uint32_t));
        s_ioWriteHalf9 = start;
    }

    // ARM7 32-bit aligned MMIO fast-read leaf (IME, IE, IF):
    // preserves R3, R20..R31; out R0=hit, R8=val.
    {
        alignCodePool();
        start = codePool + poolWordsUsed;
        p = start;
        emitLoadImm32(p, JitPpc::R5, 0x04000000u);
        *p++ = JitPpc::subf(JitPpc::R5, JitPpc::R5, JitPpc::R3);
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0208u);
        uint32_t *nIme = p++;
        *p++ = JitPpc::lbz(JitPpc::R8, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
        uint32_t *hIme = p++;
        *nIme = JitPpc::bne((int16_t)((p - nIme) * 4));
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0210u);
        uint32_t *nIe = p++;
        *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
        uint32_t *hIe = p++;
        *nIe = JitPpc::bne((int16_t)((p - nIe) * 4));
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0214u);
        uint32_t *nIf = p++;
        *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        uint32_t *hIf = p++;
        *nIf = JitPpc::bne((int16_t)((p - nIf) * 4));
        *p++ = JitPpc::li(JitPpc::R0, 0);
        *p++ = JitPpc::blr();
        uint32_t *hitLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 1);
        *p++ = JitPpc::blr();
        *hIme = JitPpc::b((int32_t)((hitLbl - hIme) * 4));
        *hIe = JitPpc::b((int32_t)((hitLbl - hIe) * 4));
        *hIf = JitPpc::b((int32_t)((hitLbl - hIf) * 4));
        words = (size_t)(p - start);
        poolWordsUsed += words;
        flushCodeRange(start, words * sizeof(uint32_t));
        s_ioReadWord7 = start;
    }

    // ARM7 32-bit aligned MMIO fast-write leaf (IME, IF):
    // preserves R3, R8, R20..R31; out R0=hit.
    {
        alignCodePool();
        start = codePool + poolWordsUsed;
        p = start;
        emitLoadImm32(p, JitPpc::R5, 0x04000000u);
        *p++ = JitPpc::subf(JitPpc::R5, JitPpc::R5, JitPpc::R3);
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0214u);
        uint32_t *nIf = p++;
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        *p++ = JitPpc::andc(JitPpc::R6, JitPpc::R6, JitPpc::R8);
        *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        uint32_t *hIf = p++;
        *nIf = JitPpc::bne((int16_t)((p - nIf) * 4));
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0208u);
        uint32_t *nIme = p++;
        *p++ = JitPpc::andi_rc(JitPpc::R7, JitPpc::R8, 1u);
        uint32_t *bImeZ = p++;
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
        *p++ = JitPpc::lwz(JitPpc::R9, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
        *p++ = JitPpc::and_(JitPpc::R6, JitPpc::R6, JitPpc::R9, true);
        uint32_t *mIme = p++;
        *bImeZ = JitPpc::beq((int16_t)((p - bImeZ) * 4));
        *p++ = JitPpc::stb(JitPpc::R7, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
        uint32_t *hIme = p++;
        *nIme = JitPpc::bne((int16_t)((p - nIme) * 4));
        uint32_t *missLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 0);
        *p++ = JitPpc::blr();
        uint32_t *hitLbl = p;
        *p++ = JitPpc::li(JitPpc::R0, 1);
        *p++ = JitPpc::blr();
        *mIme = JitPpc::bne((int16_t)((missLbl - mIme) * 4));
        *hIf = JitPpc::b((int32_t)((hitLbl - hIf) * 4));
        *hIme = JitPpc::b((int32_t)((hitLbl - hIme) * 4));
        words = (size_t)(p - start);
        poolWordsUsed += words;
        flushCodeRange(start, words * sizeof(uint32_t));
        s_ioWriteWord7 = start;
    }
#endif
}

// Out-of-line cold slow-path buffer appended to the end of each compiled block
static constexpr int MAX_COLD_WORDS = 4096;
static constexpr int MAX_COLD_BRANCHES = 256;
static constexpr int MAX_COLD_CALLS = 256;
static uint32_t s_coldBuf[MAX_COLD_WORDS];
static uint32_t *s_coldP = s_coldBuf;
struct ColdBranchFixup {
    uint32_t *hotSlot;
    uint32_t coldOff;
    uint8_t kind; // 0=beq, 1=bne, 2=b
};
struct ColdReturnFixup {
    uint32_t coldOff;
    uint32_t *hotTarget;
};
struct ColdCallFixup {
    uint32_t coldOff;
    uint32_t *target;
};
static ColdBranchFixup s_coldBranches[MAX_COLD_BRANCHES];
static int s_coldBranchCnt = 0;
static ColdReturnFixup s_coldReturns[MAX_COLD_BRANCHES];
static int s_coldReturnCnt = 0;
static ColdCallFixup s_coldCalls[MAX_COLD_CALLS];
static int s_coldCallCnt = 0;
static bool s_coldEnabled = false;

static inline bool isInColdBuf(uint32_t *p)
{
    return p >= s_coldBuf && p < s_coldBuf + MAX_COLD_WORDS;
}
static inline void resetColdBuf()
{
    s_coldP = s_coldBuf;
    s_coldBranchCnt = 0;
    s_coldReturnCnt = 0;
    s_coldCallCnt = 0;
}
static inline bool canUseColdBuf(size_t needWords = 128)
{
    return s_coldEnabled && (size_t)(s_coldP - s_coldBuf) + needWords <= (size_t)MAX_COLD_WORDS &&
           s_coldBranchCnt + 4 <= MAX_COLD_BRANCHES && s_coldReturnCnt + 8 <= MAX_COLD_BRANCHES &&
           s_coldCallCnt + 4 <= MAX_COLD_CALLS;
}
static inline void emitBlTracked(uint32_t *&p, uint32_t *target)
{
    if (isInColdBuf(p)) {
        s_coldCalls[s_coldCallCnt++] = {(uint32_t)(p - s_coldBuf), target};
        *p++ = JitPpc::nop();
    } else {
        *p = JitPpc::bl((int32_t)((target - p) * 4));
        ++p;
    }
}
static inline void emitColdJumpBack(uint32_t *&cp, uint32_t *hotTarget)
{
    s_coldReturns[s_coldReturnCnt++] = {(uint32_t)(cp - s_coldBuf), hotTarget};
    *cp++ = JitPpc::nop();
}

static void emitSlowCall(uint32_t *&p)
{
    s_regCache.emitFlushDirty(p);
    emitLoadTimeShift(p);
    emitLoadImm32(p, JitPpc::R0, s_emitInstrR15);
    emitBlTracked(p, s_slowTramp);
    if (s_emitCheckedExitIdx >= 0) {
        *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
        uint32_t *bStay = p++;
        const int32_t exitDelta = (int32_t)s_emitExitNextPC - (int32_t)s_emitExitInstrPC - (int32_t)s_emitExitStep;
#if NOODS_JIT_PINNED && NOODS_SLOW_EXIT_SHARED
        uint32_t *const shared = s_slowExit[s_emitExitThumb ? 1 : 0];
        if (shared && !s_emitInSelfLoop && exitDelta == (int16_t)exitDelta &&
            s_emitExitPrefixCycles == (int16_t)s_emitExitPrefixCycles) {
            emitLoadImm32(p, JitPpc::R5, s_emitExitNextPC + (uint32_t)s_emitExitStep);
            *p++ = JitPpc::li(JitPpc::R9, (int16_t)exitDelta);
            *p++ = JitPpc::li(JitPpc::R10, (int16_t)s_emitExitPrefixCycles);
            if (isInColdBuf(p)) {
                emitColdJumpBack(p, shared);
            } else {
                *p = JitPpc::b((int32_t)((shared - p) * 4));
                ++p;
            }
            *bStay = JitPpc::beq((int16_t)((p - bStay) * 4));
            s_regCache.emitReloadAll(p);
            return;
        }
#endif
        const int16_t offR15 = s_emitOffR15;
        const int16_t offPcDat = s_emitOffPcDat;
        const int16_t offPipe0 = s_emitOffPipe0;
        const int16_t offPipe1 = s_emitOffPipe1;
        emitLoadImm32(p, JitPpc::R5, s_emitExitNextPC + (uint32_t)s_emitExitStep);
        *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, offR15);
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offPcDat);
        *p++ =
            JitPpc::addi(JitPpc::R4, JitPpc::R4,
                         (int16_t)((int32_t)s_emitExitNextPC - (int32_t)s_emitExitInstrPC - (int32_t)s_emitExitStep));
        *p++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, (int16_t)(-(int32_t)s_emitExitStep));
        if (s_emitExitThumb) {
            *p++ = JitPpc::lhbrx(JitPpc::R6, 0, JitPpc::R5);
            *p++ = JitPpc::lhbrx(JitPpc::R7, 0, JitPpc::R4);
        } else {
            *p++ = JitPpc::lwbrx(JitPpc::R6, 0, JitPpc::R5);
            *p++ = JitPpc::lwbrx(JitPpc::R7, 0, JitPpc::R4);
        }
        *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPipe1);
        *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)s_emitExitPrefixCycles);
        if (s_emitInSelfLoop && s_selfLoopCycPatchCnt < 16) {
            s_selfLoopCycPatches[s_selfLoopCycPatchCnt++] = p;
            *p++ = JitPpc::mulli(JitPpc::R10, JitPpc::R29, 0);
            *p++ = JitPpc::add(JitPpc::R3, JitPpc::R3, JitPpc::R10);
        }
#if NOODS_JIT_PINNED
        if (isInColdBuf(p))
            emitColdJumpBack(p, s_jitExit);
        else
            emitExitReturn(p, true);
#else
        emitExitReturn(p, true);
#endif
        *bStay = JitPpc::beq((int16_t)((p - bStay) * 4));
    }
    s_regCache.emitReloadAll(p);
}

// Inline guarded fast-reads for hot read-only / poll MMIO halfword registers (DISPSTAT, VCOUNT, KEYINPUT, IPCSYNC)
// used by BOTH ARM and Thumb native halfword loads with zero C++ helper overhead!
void ArmPpcJit::emitPollHalfBody(uint32_t *&p, Interpreter *cpu, uint8_t rd,
                                 void (*storeFn)(uint32_t *&, uint8_t, uint8_t), uint32_t **outJumpSlots,
                                 int &jumpCount)
{
    // Compute ioOff = (addr - 0x04000000) & ~1 once; fast-reject >= 0x0300.
    emitLoadImm32(p, JitPpc::R5, 0x04000000u);
    *p++ = JitPpc::subf(JitPpc::R5, JitPpc::R5, JitPpc::R3);
    *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0300u);
    uint32_t *bOutOfRange = p++;                             // bge missEnd
    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R5, 0, 0, 30); // align halfword offset

    // 1. Combined (ioOff & ~2) == 0x0004 covers BOTH REG_DISPSTAT (0x04000004) and REG_VCOUNT (0x04000006)!
    *p++ = JitPpc::rlwinm(JitPpc::R4, JitPpc::R5, 0, 0, 29);
    *p++ = JitPpc::cmplwi(0, JitPpc::R4, 0x0004u);
    uint32_t *bNotGpu = p++;
    *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
    *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R3, 2u);
    uint32_t *bIsDisp = p++;
    const uint32_t offVcount = (uint32_t)(offsetof(Core, gpu) + offsetof(Gpu, vCount));
    emitLoadImm32(p, JitPpc::R6, offVcount);
    uint32_t *bGpuLoad = p++;
    *bIsDisp = JitPpc::beq((int16_t)((p - bIsDisp) * 4));
    const uint32_t offDispstat =
        (uint32_t)(offsetof(Core, gpu) + offsetof(Gpu, dispStat) + (cpu->arm7 ? sizeof(uint16_t) : 0u));
    emitLoadImm32(p, JitPpc::R6, offDispstat);
    *bGpuLoad = JitPpc::b((int32_t)((p - bGpuLoad) * 4));
    *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
    *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, 0);
    if (cpu->arm7) {
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
        *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
        *p++ = JitPpc::rlwnm(JitPpc::R8, JitPpc::R8, JitPpc::R9, 0, 31);
    }
    storeFn(p, JitPpc::R8, rd);
    outJumpSlots[jumpCount++] = p++;
    *bNotGpu = JitPpc::bne((int16_t)((p - bNotGpu) * 4));

    // 2. REG_IPCSYNC (0x04000180) on BOTH ARM9 and ARM7
    *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0180u);
    uint32_t *bNotIpc = p++;
    *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
    const uint32_t offIpcSync =
        (uint32_t)(offsetof(Core, ipc) + offsetof(Ipc, ipcSync) + (cpu->arm7 ? sizeof(uint16_t) : 0u));
    emitLoadImm32(p, JitPpc::R6, offIpcSync);
    *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
    *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, 0);
    if (cpu->arm7) {
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
        *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
        *p++ = JitPpc::rlwnm(JitPpc::R8, JitPpc::R8, JitPpc::R9, 0, 31);
    }
    storeFn(p, JitPpc::R8, rd);
    outJumpSlots[jumpCount++] = p++;
    *bNotIpc = JitPpc::bne((int16_t)((p - bNotIpc) * 4));

    // 3. REG_KEYINPUT (0x04000130)
    *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0130u);
    uint32_t *bNotKey = p++;
    *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
    const uint32_t offKeyinput = (uint32_t)(offsetof(Core, input) + offsetof(Input, keyInput));
    emitLoadImm32(p, JitPpc::R6, offKeyinput);
    *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
    *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, 0);
    if (cpu->arm7) {
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
        *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
        *p++ = JitPpc::rlwnm(JitPpc::R8, JitPpc::R8, JitPpc::R9, 0, 31);
    }
    storeFn(p, JitPpc::R8, rd);
    outJumpSlots[jumpCount++] = p++;
    *bNotKey = JitPpc::bne((int16_t)((p - bNotKey) * 4));

    if (!cpu->arm7) {
        const uint32_t g = (uint32_t)(uintptr_t)&cpu->core->globalCycles;
        const int16_t gLo = (int16_t)(g & 0xFFFFu);
        const int16_t gHi = (int16_t)((g - (uint32_t)(int32_t)gLo) >> 16);

        // 4. REG_DIVCNT (0x04000280) - always hit! Compute exact BIT(14) from 64-bit divDenom.
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0280u);
        uint32_t *bNotDiv = p++;
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        emitLoadImm32(p, JitPpc::R6, (uint32_t)offsetof(Core, divSqrt));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
        *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(DivSqrt, divCnt));
        *p++ = JitPpc::rlwinm(JitPpc::R8, JitPpc::R8, 0, 18, 16);
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, (int16_t)(offsetof(DivSqrt, divDenom) + 0));
        *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, (int16_t)(offsetof(DivSqrt, divDenom) + 4));
        *p++ = JitPpc::or_(JitPpc::R6, JitPpc::R6, JitPpc::R7, true);
        uint32_t *bDenomNz = p++;
        *p++ = JitPpc::ori(JitPpc::R8, JitPpc::R8, 0x4000u);
        *bDenomNz = JitPpc::bne((int16_t)((p - bDenomNz) * 4));
        storeFn(p, JitPpc::R8, rd);
        outJumpSlots[jumpCount++] = p++;
        *bNotDiv = JitPpc::bne((int16_t)((p - bNotDiv) * 4));

        // 5. REG_SQRTCNT (0x040002B0) - always hit! Check (globalCycles + R11 - sqrtReadyCycle) >= 0.
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x02B0u);
        uint32_t *bNotSqrt = p++;
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        emitLoadImm32(p, JitPpc::R6, (uint32_t)offsetof(Core, divSqrt));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
        *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R8, 0x8000u);
        uint32_t *bSqrtIdle = p++;
        *p++ = JitPpc::lis(JitPpc::R6, gHi);
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R6, gLo);
        *p++ = JitPpc::add(JitPpc::R6, JitPpc::R6, JitPpc::R11);
        *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtReadyCycle));
        *p++ = JitPpc::subf(JitPpc::R6, JitPpc::R7, JitPpc::R6);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *bSqrtStillBusy = p++;
        *p++ = JitPpc::andi_rc(JitPpc::R8, JitPpc::R8, 0x7FFFu);
        *p++ = JitPpc::sth(JitPpc::R8, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
        *bSqrtIdle = JitPpc::beq((int16_t)((p - bSqrtIdle) * 4));
        *bSqrtStillBusy = JitPpc::blt((int16_t)((p - bSqrtStillBusy) * 4));
        storeFn(p, JitPpc::R8, rd);
        outJumpSlots[jumpCount++] = p++;
        *bNotSqrt = JitPpc::bne((int16_t)((p - bNotSqrt) * 4));

        // 6. REG_IME (0x04000208) on ARM9
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0208u);
        uint32_t *bNotIme = p++;
        *p++ = JitPpc::lbz(JitPpc::R8, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
        storeFn(p, JitPpc::R8, rd);
        outJumpSlots[jumpCount++] = p++;
        *bNotIme = JitPpc::bne((int16_t)((p - bNotIme) * 4));

        // 7. REG_IPCFIFOCNT (0x04000184) on ARM9
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x0184u);
        uint32_t *bNotIpcFifo = p++;
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        emitLoadImm32(p, JitPpc::R6, (uint32_t)(offsetof(Core, ipc) + offsetof(Ipc, ipcFifoCnt)));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
        *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, 0);
        storeFn(p, JitPpc::R8, rd);
        outJumpSlots[jumpCount++] = p++;
        *bNotIpcFifo = JitPpc::bne((int16_t)((p - bNotIpcFifo) * 4));
    } else {
        // 4. REG_AUXSPICNT (0x040001A0) on ARM7
        *p++ = JitPpc::cmplwi(0, JitPpc::R5, 0x01A0u);
        uint32_t *bNotAux = p++;
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        emitLoadImm32(p, JitPpc::R6,
                      (uint32_t)(offsetof(Core, cartridgeNds) + offsetof(CartridgeNds, auxSpiCnt) + sizeof(uint16_t)));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R6);
        *p++ = JitPpc::lhz(JitPpc::R8, JitPpc::R4, 0);
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
        *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
        *p++ = JitPpc::rlwnm(JitPpc::R8, JitPpc::R8, JitPpc::R9, 0, 31);
        storeFn(p, JitPpc::R8, rd);
        outJumpSlots[jumpCount++] = p++;
        *bNotAux = JitPpc::bne((int16_t)((p - bNotAux) * 4));
    }
    *bOutOfRange = JitPpc::bge((int16_t)((p - bOutOfRange) * 4));
}

// v1.130: one MMIO decoder per CPU/cache generation instead of one per LDRH.
void ArmPpcJit::emitGuardedPollHalfLoad(uint32_t *&p, Interpreter *cpu, uint8_t rd,
                                        void (*storeFn)(uint32_t *&, uint8_t, uint8_t), uint32_t **outJumpSlots,
                                        int &jumpCount)
{
#if NOODS_V130_JIT
    uint32_t *stub = s_pollHalf[cpu->arm7 ? 1 : 0];
    if (!cpu->arm7) emitLoadTimeShift(p);
    emitBlTracked(p, stub);
    *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
    uint32_t *miss = p++;
    storeFn(p, JitPpc::R8, rd);
    outJumpSlots[jumpCount++] = p++;
    *miss = JitPpc::beq((int16_t)((p - miss) * 4));
#else
    emitPollHalfBody(p, cpu, rd, storeFn, outJumpSlots, jumpCount);
#endif
}

// v1.119: block linking. Where a block of the "ARM9 alone" table ends at a branch whose target
// is fixed, the exit first tries to enter the target block directly instead of returning to
// the dispatcher. It applies the dispatcher's own tests to the target's table entry (same
// address, same two opcodes, current pool epoch, current page epoch, MPU execute page, not a
// loop block, CPU not halted) and its two time tests (the next event is still ahead, and the
// whole target block ends before it). Only if every test passes does it book the finished
// block's cycles the way the run loop would (globalCycles and the CPU's cycle count),
// advance R15/pcData by one instruction as the dispatcher does before entering a block, and
// jump. If any test fails nothing has been changed and the normal exit follows, so the
// dispatcher decides exactly as before. In: R4 = pcData, R6/R7 = pipeline, all stored already.
#ifndef NOODS_BLOCK_LINK
#define NOODS_BLOCK_LINK 1
#endif
#ifndef NOODS_LINK_BUDGET
#define NOODS_LINK_BUDGET 4 // linked exits per block
#endif
#ifndef NOODS_LINK_DUAL
#define NOODS_LINK_DUAL 1
#endif
#ifndef NOODS_LINK_GBA
#define NOODS_LINK_GBA 1
#endif
#ifndef NOODS_LINK_FALL
#define NOODS_LINK_FALL 1
#endif
// Linking of run-time targets (BX, POP pc, ...) through a shared lookup routine. Measured
// slower than the dispatcher on the Wolveslayer scene (half the lookups miss), so it is off;
// it has only been tested for identical frames on two workloads.
// v1.120: with this version's changes, turning it on changes the Wolveslayer frames. Do not
// enable it without finding out why.
#ifndef NOODS_LINK_DYN
#define NOODS_LINK_DYN 1
#endif
static int s_linkBudget = 0;
static uint32_t s_linkBlockPC = 0;
// v1.120: which run loop is active (set by the loops themselves): 0 none, 1 ARM9 alone,
// 2 both DS CPUs, 3 DS ARM7 alone, 4 GBA. A link is only taken in the loop whose rules it
// was written for. linkEvTarget is the event time runCoreNds captured for this round.
uint32_t ArmPpcJit::linkMode = 0;
uint32_t ArmPpcJit::noFitNext[2] = {1u, 1u}, ArmPpcJit::noFitEv[2] = {0u, 0u}, ArmPpcJit::noFitStart[2] = {0u, 0u},
         ArmPpcJit::noFitLen[2] = {0u, 0u};
uint32_t ArmPpcJit::linkEvTarget = 0;
uint32_t ArmPpcJit::linkLimit = 0;

// v1.119: direct block link. Repeats, for one fixed target, every test the dispatcher makes
// before it enters a block, and the run loop's own test for "this CPU goes again"; when all
// hold, books the cycles of the block that just ended and jumps into the target. Any failure
// falls through to the normal exit with nothing changed.
// v1.120: also for the two-CPU loop (either CPU), the DS ARM7 alone and GBA code.
// v1.121: the tests live in one shared routine per kind of block (emitLinkStub); a linked
// exit only loads three values and calls it. Inline, each linked exit took about 45
// instructions and blocks grew by almost half, which a large game pays for in code-pool
// wraps (everything recompiled) long before it gains anything from the links.
//
// Link routine, entered by "bl" from a block exit with
//   R8 = target's block table entry, R10 = target address, R11 = cycles of the finished
//   block in scheduler units, R6/R7 = the two opcodes just put in the pipeline, R4 = pcData.
// Success: jumps into the target block. Failure: returns to the caller with LR restored
// from jit_enter's save slot (36(R1) always holds it) and nothing changed.
//
// Tests the dispatcher makes that are not repeated, and why:
//  - pool generation: the routine is emitted again after every pool wrap, so the generation
//    it was written in is the current one; the target's is compared with that constant.
//  - a CPU halt or a change of run loop always schedules UPDATE_RUN at the current time,
//    which makes the first time test fail.
// s_linkStub[kind * 2 + thumb] (declared above wrapPool, which clears it)
int ArmPpcJit::linkKind(Interpreter *cpu)
{
    if (cpu->arm7) return cpu->core->gbaMode ? 3 : 2;
    return ArmPpcJit::soloBit != 0u ? 0 : 1;
}
bool ArmPpcJit::linkKindOn(Interpreter *cpu)
{
    if (!NOODS_BLOCK_LINK) return false;
    const int k = linkKind(cpu);
    if (k == 3) return Settings::gbaFastTiming && NOODS_LINK_GBA;
    if (k != 0) return NOODS_LINK_DUAL != 0;
    return true;
}

struct JitLoopRecipTable {
    uint32_t v[256] = {};
    constexpr JitLoopRecipTable()
    {
        for (unsigned d = 2; d < 256; d++)
            v[d] = (uint32_t)(((1ULL << 32) + d - 1) / d);
    }
};
static constexpr JitLoopRecipTable s_jitLoopRecip;

void ArmPpcJit::emitLinkStub(Interpreter *cpu, bool thumb)
{
    if (!linkKindOn(cpu)) return;
    const int kind = linkKind(cpu);
    if (s_linkStub[kind * 2 + (thumb ? 1 : 0)]) return;
    Core *core = cpu->core;
    const bool arm7 = cpu->arm7, gba = kind == 3;
    const int cpuIdx = arm7 ? 1 : 0;
    const uint32_t step = thumb ? 2u : 4u;
    const uint32_t shift = kind == 2 ? 1u : 0u;
    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const int16_t offPipe0 = (int16_t)offsetof(Interpreter, pipeline);
    const int16_t offPipe1 = (int16_t)(offsetof(Interpreter, pipeline) + 4);
    using namespace JitPpc;
    alignCodePool();
    uint32_t *const start = codePool + poolWordsUsed;
    uint32_t *p = start;
    uint32_t *fails[24];
    int failKind[24];
    int nf = 0;
    auto fail = [&](int k) {
        failKind[nf] = k;
        fails[nf++] = p++;
    }; // 0 bne, 1 beq, 2 bgt, 3 bge
    // address split for "lis r, hi; lwz r, lo(r)"
    auto hi = [](const void *a) { return (int16_t)(((uint32_t)(uintptr_t)a + 0x8000u) >> 16); };
    auto lo = [](const void *a) { return (int16_t)((uint32_t)(uintptr_t)a & 0xFFFFu); };
#if NOODS_DIRECT_CHAIN
    const bool directEligible = (kind == 0 || kind == 2);
    uint32_t *patchEntry = nullptr;
    uint32_t *normalEntry = p;
    if (directEligible) {
        patchEntry = p;
        *p++ = mflr(R29);
        *p++ = b(8); // skip li R29, 0
        normalEntry = p;
        *p++ = li(R29, 0);
    }
#else
    uint32_t *normalEntry = p;
#endif
#if NOODS_JIT_LINK_STATS
    *p++ = lis(R5, hi(&g_linkStubCalls[kind]));
    *p++ = lwz(R9, R5, lo(&g_linkStubCalls[kind]));
    *p++ = addi(R9, R9, 1);
    *p++ = stw(R9, R5, lo(&g_linkStubCalls[kind]));
#endif
    // Tail-call entry: preserve baseCycles in R3 (NDS derives it from R11 >> shift) and prefetch pipeline.
    if (kind != 3) {
        if (shift)
            *p++ = srwi(R3, R11, shift);
        else
            *p++ = mr(R3, R11);
    }
    *p++ = addi(R5, R4, -(int16_t)step);
    *p++ = thumb ? lhbrx(R6, 0, R5) : lwbrx(R6, 0, R5);
    *p++ = thumb ? lhbrx(R7, 0, R4) : lwbrx(R7, 0, R4);
    *p++ = stw(R6, R31, offPipe0);
    *p++ = stw(R7, R31, offPipe1);
    // The time tests come first: they are cheap and fail most often.
    // R12 = time after the finished block, R5 = next event time (both kept to the end).
    *p++ = lis(R12, hi(&core->globalCycles));
    *p++ = lwz(R12, R12, lo(&core->globalCycles));
    *p++ = add(R12, R12, R11);
    if (kind == 0 || kind == 2) {
        // Single-word linkLimit = min(frontCycles, sliceEnd), cleared to 0 on updateRun().
        *p++ = lis(R5, hi(&ArmPpcJit::linkLimit));
        *p++ = lwz(R5, R5, lo(&ArmPpcJit::linkLimit));
        *p++ = cmplw(0, R12, R5);
        fail(3);
    } else if (kind == 3) {
        *p++ = lis(R5, hi(&core->events.frontCycles));
        *p++ = lwz(R5, R5, lo(&core->events.frontCycles));
        *p++ = cmplw(0, R12, R5);
        fail(3);
    } else if (kind == 1) {
        *p++ = lis(R5, hi(&core->events.frontCycles));
        *p++ = lwz(R5, R5, lo(&core->events.frontCycles));
        *p++ = cmplw(0, R12, R5);
        fail(3);
        // Two-CPU loop:
        // linkMode == 3: ARM7 alone (no second CPU, cap at R5 = frontCycles).
        // linkMode == 5: dual-CPU timeslice (cap at min(frontCycles, linkEvTarget), no other.cycles check!).
        // linkMode == 2: strict lockstep (cap at other.cycles and frontCycles == linkEvTarget).
        *p++ = lis(R11, hi(&ArmPpcJit::linkMode));
        *p++ = lwz(R9, R11, lo(&ArmPpcJit::linkMode));
        uint32_t *bAlone = nullptr;
        if (arm7) {
            *p++ = cmpwi(0, R9, 3);
            bAlone = p++;
        }
        *p++ = cmpwi(0, R9, 5);
        uint32_t *bSlice = p++;
        if (arm7) {
            *p++ = cmpwi(0, R9, 2);
            fail(0);
        }
        *p++ = lis(R11, hi(&ArmPpcJit::linkEvTarget));
        *p++ = lwz(R9, R11, lo(&ArmPpcJit::linkEvTarget));
        *p++ = cmpw(0, R9, R5);
        fail(0);
        *p++ = lis(R9, hi(&core->interpreter[arm7 ? 0 : 1].cycles));
        *p++ = lwz(R9, R9, lo(&core->interpreter[arm7 ? 0 : 1].cycles));
        *p++ = cmplw(0, R12, R9);
        fail(arm7 ? 3 : 2); // ARM9 goes first on a tie
        uint32_t *bDoneMode = p++;
        // linkMode == 4: cap R5 = min(R5, linkEvTarget) and require R12 < R5
        *bSlice = beq((int16_t)((p - bSlice) * 4));
        *p++ = lis(R11, hi(&ArmPpcJit::linkEvTarget));
        *p++ = lwz(R9, R11, lo(&ArmPpcJit::linkEvTarget));
        *p++ = cmplw(0, R9, R5);
        uint32_t *bKeepFront = p++;
        *p++ = mr(R5, R9);
        *bKeepFront = bge((int16_t)((p - bKeepFront) * 4));
        *p++ = cmplw(0, R12, R5);
        fail(3);
        *bDoneMode = b((int32_t)((p - bDoneMode) * 4));
        if (bAlone) *bAlone = beq((int16_t)((p - bAlone) * 4));
    }
    *p++ = lwz(R9, R8, 0);
    *p++ = cmpw(0, R9, R10);
    uint32_t *const bWay1 = p++; // bne way1Slow (out of line)
    uint32_t *const way1Ok = p;
    *p++ = lwz(R9, R8, 4);
    *p++ = cmpw(0, R9, R6);
    fail(0);
    *p++ = lwz(R9, R8, 8);
    *p++ = cmpw(0, R9, R7);
    fail(0);
    if (!thumb) {
        // same table the dispatcher uses: condition[(cond << 4) | flags] must be 1 ("run
        // it"); "always" is 1 for every flag state and skips the lookup
        *p++ = srwi(R9, R6, 28);
        *p++ = cmpwi(0, R9, 14);
        uint32_t *const bAl = p++;
#if NOODS_JIT_PINNED
        *p++ = slwi(R9, R9, 4);
        *p++ = rlwimi(R9, PINNED_CPSR_PPC, 4, 28, 31);
#else
        *p++ = lwz(R11, R31, (int16_t)offsetof(Interpreter, cpsr));
        *p++ = slwi(R9, R9, 4);
        *p++ = rlwimi(R9, R11, 4, 28, 31);
#endif
        *p++ = addis(R9, R9, hi(&Interpreter::condition[0]));
        *p++ = lbz(R9, R9, lo(&Interpreter::condition[0]));
        *p++ = cmpwi(0, R9, 1);
        fail(0);
        *bAl = beq((int16_t)((p - bAl) * 4));
    }
    emitLoadImm32(p, R11, (currentEpoch << 2) | (thumb ? 3u : 1u));
    *p++ = lwz(R9, R8, 16);
    *p++ = cmpw(0, R9, R11);
    fail(0);
    *p++ = rlwinm(R9, R10, 22, 15, 29); // ((target >> 12) & 0x7FFF) * 4
    *p++ = addis(R9, R9, hi(&ArmPpcJit::pageEpoch[cpuIdx][0]));
    *p++ = lwz(R11, R9, lo(&ArmPpcJit::pageEpoch[cpuIdx][0]));
    *p++ = lwz(R9, R8, 20);
    *p++ = cmpw(0, R9, R11);
    fail(0);
    *p++ = lhz(R11, R8, 26); // prefixCycles | loopCycles << 8
    uint32_t *bLoopSlow = nullptr;
    if (kind == 0 || kind == 2) {
        *p++ = cmplwi(0, R11, 255);
        bLoopSlow = p++; // bgt loopSlow (out of line, loopCycles != 0)
        if (shift) *p++ = slwi(R11, R11, shift);
        *p++ = add(R9, R12, R11);
        *p++ = cmplw(0, R9, R5);
        fail(3); // prefix must fit before linkLimit
        *p++ = li(R30, 1);
    } else {
        *p++ = cmplwi(0, R11, 255);
        fail(2); // GBA/lockstep: loop blocks use dispatcher
        if (shift) *p++ = slwi(R11, R11, shift);
        *p++ = add(R9, R12, R11);
        *p++ = cmplw(0, R9, R5);
        fail(3);
        *p++ = li(R30, 1);
    }
    uint32_t *loopOkTarget = p;

    // Every test passed: commit and enter the target block.
    *p++ = lis(R9, hi(&core->globalCycles));
    *p++ = stw(R12, R9, lo(&core->globalCycles));
    *p++ = stw(R12, R31, (int16_t)offsetof(Interpreter, cycles));
    *p++ = addi(R9, R10, (int16_t)(2u * step));
    *p++ = stw(R9, R31, offR15);
    *p++ = addi(R4, R4, (int16_t)step);
    *p++ = stw(R4, R31, offPcDat);
#if NOODS_JIT_LINK_STATS
    *p++ = lis(R5, hi(&g_linkStubHits[kind]));
    *p++ = lwz(R9, R5, lo(&g_linkStubHits[kind]));
    *p++ = addi(R9, R9, 1);
    *p++ = stw(R9, R5, lo(&g_linkStubHits[kind]));
#endif
#if NOODS_DIRECT_CHAIN
    if (directEligible) {
        *p++ = cmpwi(0, R29, 0);
        uint32_t *bSkipPatch = p++;
        *p++ = mr(R3, R29);
        *p++ = mr(R4, R8);
        *p++ = li(R5, (int16_t)kind);
        *p++ = li(R6, thumb ? 1 : 0);
        *p++ = mr(R7, R31);
        emitLoadImm32(p, R12, (uint32_t)(uintptr_t)&ArmPpcJit::patchDirectLink);
        *p++ = mtctr(R12);
        *p++ = bctrl();
        *p++ = lwz(R0, R1, JIT_LR_SAVE_OFF);
        *p++ = mtlr(R0);
        *p++ = mtctr(R3);
        *p++ = bctr();
        *bSkipPatch = beq((int16_t)((p - bSkipPatch) * 4));
    }
#endif
    *p++ = lwz(R0, R1, JIT_LR_SAVE_OFF);
    *p++ = mtlr(R0);
    *p++ = lwz(R12, R8, 28);
    *p++ = mtctr(R12);
    *p++ = bctr();
    if (bLoopSlow) {
        *bLoopSlow = bgt((int16_t)((p - bLoopSlow) * 4));
        *p++ = andi_rc(R0, R11, 0xFF);
        if (shift) *p++ = slwi(R0, R0, shift);
        *p++ = add(R9, R12, R0);
        *p++ = cmplw(0, R9, R5);
        fail(3);
        *p++ = srwi(R11, R11, 8);
        *p++ = li(R30, 1);
        *p++ = cmplwi(0, R11, 2);
        uint32_t *bSmallLoop = p++; // blt fail (loopCyc < 2 -> dispatcher)
        fails[nf] = bSmallLoop;
        failKind[nf++] = 4;      // 4 = blt
        *p++ = subf(R9, R9, R5); // R9 = linkLimit - (newGlobalCycles + basePref<<shift)
        if (shift) {
            *p++ = addi(R9, R9, 1);
            *p++ = srwi(R9, R9, 1);
        }
        *p++ = cmplwi(0, R9, 1);
        *p++ = ble((int16_t)((loopOkTarget - p) * 4));
        *p++ = addi(R9, R9, -1); // n = rem - 1
        *p++ = mulli(R0, R11, 4095);
        *p++ = cmplw(0, R9, R0);
        uint32_t *bCap = p++;
        *p++ = slwi(R11, R11, 2);
        *p++ = addis(R11, R11, hi(&s_jitLoopRecip.v[0]));
        *p++ = lwz(R0, R11, lo(&s_jitLoopRecip.v[0]));
        *p++ = mulhwu(R30, R9, R0);
        *p++ = addi(R30, R30, 1);
        *p++ = b((int32_t)((loopOkTarget - p) * 4));
        *bCap = bge((int16_t)((p - bCap) * 4));
        *p++ = li(R30, 4096);
        *p++ = b((int32_t)((loopOkTarget - p) * 4));
    }

    {
        *bWay1 = bne((int16_t)((p - bWay1) * 4));
        const uint32_t tblBase =
            (uint32_t)(uintptr_t)(arm7 ? blockTable[1] : (kind == 0 ? blockTable[2] : blockTable[0]));
        emitLoadImm32(p, R9, tblBase);
        *p++ = subf(R0, R9, R8);
        *p++ = xoris(R0, R0, 0x0010); // (bIdx ^ BLOCK_ALT_XOR) * 32
        *p++ = add(R8, R0, R9);
        *p++ = lwz(R9, R8, 0);
        *p++ = cmpw(0, R9, R10);
        *p++ = beq((int16_t)((way1Ok - p) * 4));
        // Only a spilled bucket has blocks in the last two slots (spillFlag).
        const uint8_t *const spilled = &spillFlag((const BlockEntry *)(uintptr_t)tblBase, 0);
        emitLoadImm32(p, R9, tblBase);
        *p++ = subf(R0, R9, R8);
        *p++ = rlwinm(R9, R0, 27, 18, 31); // slot offset / 32, within the bucket count
        *p++ = addis(R9, R9, hi(spilled));
        *p++ = lbz(R9, R9, lo(spilled));
        *p++ = cmpwi(0, R9, 0);
        fail(1);
        // The last two slots of BLOCK_WAY_XOR: 0x8000 -> 0x4000 -> 0xC000, as byte offsets.
        static_assert(BLOCK_WAYS == 4 && BLOCK_WAY_XOR[2] == 0x4000 && BLOCK_WAY_XOR[3] == 0xC000);
        for (const uint16_t flip : {0x0018, 0x0010}) {
            emitLoadImm32(p, R9, tblBase);
            *p++ = subf(R0, R9, R8);
            *p++ = xoris(R0, R0, flip);
            *p++ = add(R8, R0, R9);
            *p++ = lwz(R9, R8, 0);
            *p++ = cmpw(0, R9, R10);
            *p++ = beq((int16_t)((way1Ok - p) * 4));
        }
        // fall through to fail path
    }
    for (int i = 0; i < nf; i++) {
        const int16_t d = (int16_t)((p - fails[i]) * 4);
        *fails[i] = failKind[i] == 0   ? bne(d)
                    : failKind[i] == 1 ? beq(d)
                    : failKind[i] == 2 ? bgt(d)
                    : failKind[i] == 3 ? bge(d)
                                       : blt(d);
    }
    *p++ = addi(R5, R10, (int16_t)step);
    *p++ = stw(R5, R31, offR15);
    *p++ = stw(R4, R31, offPcDat);
    emitExitReturn(p, true);
    (void)gba;
    uint32_t *check[2] = {nullptr, nullptr};
#if NOODS_LINK_SHARED_CHECK
    if (directEligible) {
        // What a trampoline does before it enters its target (patchDirectLink): called with
        // "bl", returns when the link may be taken, else leaves through the routine above.
        uint32_t *slow[3];
        int ns = 0;
        const auto timeTest = [&](bool compare) {
            *p++ = lis(R6, hi(&core->globalCycles));
            *p++ = lwz(R12, R6, lo(&core->globalCycles));
            *p++ = add(R12, R12, R11);
            *p++ = lis(R5, hi(&ArmPpcJit::linkLimit));
            *p++ = lwz(R5, R5, lo(&ArmPpcJit::linkLimit));
            if (!compare) return;
            *p++ = cmplw(0, R12, R5);
            slow[ns++] = p++;
        };
        // With the target's prefix cycles (R9 > 0): the time after the target's prefix is below
        // the limit only if the time before it is, so that one test covers both (the cycle
        // counters are rebased long before they could wrap).
        check[1] = p;
        timeTest(false);
        *p++ = add(R9, R12, R9);
        *p++ = cmplw(0, R9, R5);
        slow[ns++] = p++;
        uint32_t *const toCommon = p++;
        check[0] = p;
        timeTest(true);
        *toCommon = b((int32_t)((p - toCommon) * 4));
        *p++ = stw(R12, R6, lo(&core->globalCycles));
        *p++ = stw(R12, R31, (int16_t)offsetof(Interpreter, cycles));
        *p++ = addi(R9, R10, (int16_t)(2u * step));
        *p++ = stw(R9, R31, offR15);
        *p++ = addi(R4, R4, (int16_t)step);
        *p++ = stw(R4, R31, offPcDat);
        *p++ = li(R30, 1);
        *p++ = blr();
        for (int i = 0; i < ns; i++)
            *slow[i] = bge((int16_t)((p - slow[i]) * 4));
        *p = b((int32_t)((normalEntry - p) * 4));
        p++;
    }
#endif
    const size_t words = (size_t)(p - start);
    poolWordsUsed += words;
    flushCodeRange(start, words * sizeof(uint32_t));
    s_linkStub[kind * 2 + (thumb ? 1 : 0)] = normalEntry;
    s_linkCheck[kind * 2 + (thumb ? 1 : 0)][0] = check[0];
    s_linkCheck[kind * 2 + (thumb ? 1 : 0)][1] = check[1];
#if NOODS_DIRECT_CHAIN
    s_linkStubPatch[kind * 2 + (thumb ? 1 : 0)] = patchEntry;
#endif
}

#if NOODS_DIRECT_CHAIN
void *ArmPpcJit::patchDirectLink(uint32_t *patchSitePlus4, BlockEntry *targetEntry, int kind, int thumb,
                                 Interpreter *cpu)
{
    void *const code = targetEntry->code;
    uint32_t *const patchSite = patchSitePlus4 - 1;
    if (!s_directTablesReady || !code || patchSite < codePool || patchSite >= codePool + poolWordsUsed) return code;
    const int tblIdx = (kind == 2) ? 1 : 0;
    BlockEntry *const bTbl = tblIdx ? blockTable[1] : blockTable[2];
    const size_t slot = (size_t)(targetEntry - bTbl);
    if (slot >= BLOCK_TABLE_SIZE) return code;
    uint32_t *const stub = s_linkStub[kind * 2 + (thumb ? 1 : 0)];
    if (!stub) return code;

    // Step blocks and loop blocks stay on s_linkStub (patch bl -> b s_linkStub so we don't re-enter patchDirectLink).
    if ((targetEntry->instrCount & 0x8000u) != 0u || ((targetEntry->prefixCycles >> 8) & 0xFFu) != 0u) {
        *patchSite = JitPpc::b((int32_t)((stub - patchSite) * 4));
        flushPatchedWord(patchSite);
        return code;
    }


    const size_t ti = trampCacheIndex(tblIdx, slot);
    DirectTrampEntry &te = s_trampCache[ti];
    uint32_t *tramp = (te.tramp && te.slot == (uint16_t)slot && te.tblIdx == (uint8_t)tblIdx) ? te.tramp : nullptr;
    if (!tramp) {
        // Never trigger wrapPool() from inside a live block transition.
        if (poolWordsUsed + 44u > poolLimitWords) {
            *patchSite = JitPpc::b((int32_t)((stub - patchSite) * 4));
            flushPatchedWord(patchSite);
            return code;
        }
        using namespace JitPpc;
        Core *const core = cpu->core;
        const uint32_t step = thumb ? 2u : 4u;
        const uint32_t shift = (kind == 2) ? 1u : 0u;
        const int32_t targetPref = (int32_t)((uint32_t)(targetEntry->prefixCycles & 0xFFu) << shift);
        const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
        const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
        auto hi = [](const void *a) { return (int16_t)(((uint32_t)(uintptr_t)a + 0x8000u) >> 16); };
        auto lo = [](const void *a) { return (int16_t)((uint32_t)(uintptr_t)a & 0xFFFFu); };

        tramp = codePool + poolWordsUsed;
        uint32_t *p = tramp;
        uint32_t *const *const check = s_linkCheck[kind * 2 + (thumb ? 1 : 0)];
        // A target that starts with a conditional instruction has a test of its own between
        // the time tests and the bookkeeping, so it keeps the inline form.
        if (check[0] && (thumb || (targetEntry->opcode0 >> 28) == 0xEu)) {
            if (targetPref > 0) *p++ = li(R9, (int16_t)targetPref);
            uint32_t *const routine = check[targetPref > 0 ? 1 : 0];
            *p = bl((int32_t)((routine - p) * 4));
            p++;
            *p = b((int32_t)((static_cast<uint32_t *>(code) - p) * 4));
            p++;
        } else {
            uint32_t *slowBranches[4];
            int slowKinds[4]; // 0 = bge, 1 = bne
            int nSlow = 0;

            *p++ = lis(R6, hi(&core->globalCycles));
            *p++ = lwz(R12, R6, lo(&core->globalCycles));
            *p++ = add(R12, R12, R11);
            *p++ = lis(R5, hi(&ArmPpcJit::linkLimit));
            *p++ = lwz(R5, R5, lo(&ArmPpcJit::linkLimit));
            *p++ = cmplw(0, R12, R5);
            slowKinds[nSlow] = 0;
            slowBranches[nSlow++] = p++;
            if (targetPref > 0) {
                *p++ = addi(R9, R12, (int16_t)targetPref);
                *p++ = cmplw(0, R9, R5);
                slowKinds[nSlow] = 0;
                slowBranches[nSlow++] = p++;
            }
            if (!thumb && (targetEntry->opcode0 >> 28) != 0xEu) {
                const uint32_t cond = targetEntry->opcode0 >> 28;
                *p++ = li(R9, (int16_t)(cond << 4));
#if NOODS_JIT_PINNED
                *p++ = rlwimi(R9, PINNED_CPSR_PPC, 4, 28, 31);
#else
                *p++ = lwz(R0, R31, (int16_t)offsetof(Interpreter, cpsr));
                *p++ = rlwimi(R9, R0, 4, 28, 31);
#endif
                *p++ = addis(R9, R9, hi(&Interpreter::condition[0]));
                *p++ = lbz(R9, R9, lo(&Interpreter::condition[0]));
                *p++ = cmpwi(0, R9, 1);
                slowKinds[nSlow] = 1;
                slowBranches[nSlow++] = p++;
            }
            *p++ = stw(R12, R6, lo(&core->globalCycles));
            *p++ = stw(R12, R31, (int16_t)offsetof(Interpreter, cycles));
            *p++ = addi(R9, R10, (int16_t)(2u * step));
            *p++ = stw(R9, R31, offR15);
            *p++ = addi(R4, R4, (int16_t)step);
            *p++ = stw(R4, R31, offPcDat);
#if !NOODS_JIT_PINNED
            *p++ = lwz(R0, R1, JIT_LR_SAVE_OFF);
            *p++ = mtlr(R0);
#endif
#if NOODS_JIT_LINK_STATS
            *p++ = lis(R5, hi(&g_directChainHits[tblIdx]));
            *p++ = lwz(R9, R5, lo(&g_directChainHits[tblIdx]));
            *p++ = addi(R9, R9, 1);
            *p++ = stw(R9, R5, lo(&g_directChainHits[tblIdx]));
#endif
            *p++ = li(R30, 1);
            uint32_t *const targetCode = static_cast<uint32_t *>(code);
            *p = b((int32_t)((targetCode - p) * 4));
            p++;

            uint32_t *const slowLabel = p;
            for (int i = 0; i < nSlow; i++) {
                const int16_t disp = (int16_t)((slowLabel - slowBranches[i]) * 4);
                *slowBranches[i] = (slowKinds[i] == 0) ? bge(disp) : bne(disp);
            }
            *p = b((int32_t)((stub - p) * 4));
            p++;
        }

        const size_t words = (size_t)(p - tramp);
        poolWordsUsed += words;
        flushCodeRange(tramp, words * sizeof(uint32_t));
        te.tramp = tramp;
        te.slot = (uint16_t)slot;
        te.tblIdx = (uint8_t)tblIdx;
        te.pad = 0;
#if NOODS_JIT_LINK_STATS
        g_directTramps++;
#endif
    }

    uint16_t eIdx;
    if (s_freeEdgeHead != EDGE_NONE) {
        eIdx = s_freeEdgeHead;
        s_freeEdgeHead = s_linkEdges[eIdx].nextSlot;
        s_freeEdgeCount--;
        s_liveEdgeCount++;
#if NOODS_JIT_LINK_STATS
        g_directReused++;
#endif
    } else if (s_linkEdgeCount < MAX_LINK_EDGES) {
        eIdx = (uint16_t)s_linkEdgeCount++;
        s_liveEdgeCount++;
    } else {
        // Table is 100% full with live edges: clock-evict one live edge (unpatching
        // it back to bl s_linkStubPatch so it can re-chain if hot again) rather than
        // permanently disabling chaining for all new exits.
        eIdx = (uint16_t)(s_evictCursor % MAX_LINK_EDGES);
        s_evictCursor = (s_evictCursor + 1u) % MAX_LINK_EDGES;
        DirectLinkEdge &oldEd = s_linkEdges[eIdx];
        if (oldEd.patchSite) {
            const int oldTbl = edgeTblIdx(oldEd);
            unlinkEdgeFromSlotBucket(oldTbl, oldEd.slot & (SLOT_EDGE_BUCKETS - 1u), eIdx);
            unlinkEdgeFromPageBucket(oldTbl, edgePageBucket(oldEd), eIdx);
            unpatchDirectEdge(oldEd);
#if NOODS_JIT_LINK_STATS
            g_directEvicted++;
#endif
        }
    }
    const size_t pageIdx = (targetEntry->pc >> 12) & (PAGE_EPOCH_SIZE - 1);
    DirectLinkEdge &ed = s_linkEdges[eIdx];
    ed.patchSite = patchSite;
    const size_t sb = slot & (SLOT_EDGE_BUCKETS - 1u);
    const size_t pb = pageIdx & (PAGE_EDGE_BUCKETS - 1u);
    ed.nextSlot = s_slotEdgeHead[tblIdx][sb];
    s_slotEdgeHead[tblIdx][sb] = eIdx;
    ed.nextPage = s_pageEdgeHead[tblIdx][pb];
    s_pageEdgeHead[tblIdx][pb] = eIdx;
    ed.slot = (uint16_t)slot;
    ed.meta = (uint16_t)(((pb & (PAGE_EDGE_BUCKETS - 1u)) << 3) | ((uint32_t)(kind * 2 + (thumb ? 1 : 0)) & 7u));

    *patchSite = JitPpc::b((int32_t)((tramp - patchSite) * 4));
    flushPatchedWord(patchSite);
#if NOODS_JIT_LINK_STATS
    g_directPatched++;
#endif
    return code;
}
#endif

bool ArmPpcJit::emitLinkTry(uint32_t *&p, Interpreter *cpu, uint32_t targetPC, bool thumb, int32_t baseCycles,
                            bool helperInBlock)
{
    (void)helperInBlock;
    if (!NOODS_BLOCK_LINK || s_linkBudget <= 0 || !linkKindOn(cpu)) return false;
    const int kind = linkKind(cpu);
    uint32_t *const stub = s_linkStub[kind * 2 + (thumb ? 1 : 0)];
    if (!stub) return false;
    const bool arm7 = cpu->arm7;
    const uint32_t step = thumb ? 2u : 4u;
    const uint32_t r15 = targetPC + step;
    if (((r15 + step) & (thumb ? 0xFFEu : 0xFFCu)) == 0u) return false;
    if (baseCycles <= 0) return false;
    // Time the finished block costs, in scheduler units, as the run loop would add it.
    int32_t scaled = baseCycles;
    if (kind == 3) {
        // The GBA loop scales a block's cycles by the region and state it started in; the
        // loop only sees the first block of a chain, so a chain must stay within one class.
        const uint32_t regA = (s_linkBlockPC + step) >> 24, regB = (targetPC + step) >> 24;
        const int clsA = regA >= 8u ? 2 : (regA == 2u ? 1 : 0), clsB = regB >= 8u ? 2 : (regB == 2u ? 1 : 0);
        if (clsA != clsB) return false;
        if (clsA == 2)
            scaled += thumb ? scaled : (scaled << 1);
        else if (clsA == 1)
            scaled *= thumb ? 3 : 6;
    } else if (kind == 2) {
        scaled <<= 1;
    }
    if (scaled > 0x7FFF) return false;
    s_linkBudget--;
    const size_t bIdx = ((targetPC >> (thumb ? 1 : 2)) ^ (targetPC >> 17)) & (ArmPpcJit::BLOCK_TABLE_SIZE - 1);
    const ArmPpcJit::BlockEntry *e = &(arm7 ? blockTable[1] : blockTable[soloBit ? 2 : 0])[bIdx];
    using namespace JitPpc;
    emitLoadImm32(p, R8, (uint32_t)(uintptr_t)e);
    emitLoadImm32(p, R10, targetPC);
    *p++ = li(R11, (int16_t)scaled);
    if (kind == 3) *p++ = li(R3, (int16_t)baseCycles);
#if NOODS_DIRECT_CHAIN
    uint32_t *const pStub = s_linkStubPatch[kind * 2 + (thumb ? 1 : 0)];
    if (pStub) {
        *p = bl((int32_t)((pStub - p) * 4));
        p++;
    } else
#endif
    {
        *p = b((int32_t)((stub - p) * 4));
        p++;
    }
    return true;
}

// v1.119: the dynamic form of block linking, for exits whose target is only known at run time
// (BX, returns, far branches). One routine per code pool; a block of the "ARM9 alone" table
// jumps here instead of returning, with R3 = its cycle count and the guest state complete.
// The routine is the dispatcher's block lookup written out in PowerPC: same table slot, same
// tests, same time rules as fastDispatch (see emitLinkTry); anything it is not sure about
// returns to the dispatcher with nothing changed.
void ArmPpcJit::emitDynStub(Interpreter *cpu)
{
    if (s_dynStub) return;
    Core *const core = cpu->core;
    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const int16_t offPipe0 = (int16_t)offsetof(Interpreter, pipeline);
    using namespace JitPpc;
    ensureSpace(1100);
    alignCodePool();
    uint32_t *const start = codePool + poolWordsUsed;
    uint32_t *p = start;
    uint32_t *fails[32];
    int failKind[32];
    int nf = 0;
    auto fail = [&](int k) {
        failKind[nf] = k;
        fails[nf++] = p++;
    }; // 0 bne, 1 beq, 2 bgt, 3 bge
    auto hi = [](const void *a) { return (int16_t)(((uint32_t)(uintptr_t)a + 0x8000u) >> 16); };
    auto lo = [](const void *a) { return (int16_t)((uint32_t)(uintptr_t)a & 0xFFFFu); };

#if NOODS_JIT_LINK_STATS
    *p++ = lis(R10, hi(&g_dynStubCalls[0]));
    *p++ = lwz(R9, R10, lo(&g_dynStubCalls[0]));
    *p++ = addi(R9, R9, 1);
    *p++ = stw(R9, R10, lo(&g_dynStubCalls[0]));
#endif
    // 1. Cheap single-word time / timeslice check FIRST (R3 = finished block cycles, preserved on fail)
    *p++ = lis(R10, hi(&core->globalCycles));
    *p++ = lwz(R10, R10, lo(&core->globalCycles));
    *p++ = add(R28, R10, R3);
    *p++ = lis(R10, hi(&ArmPpcJit::linkLimit));
    *p++ = lwz(R29, R10, lo(&ArmPpcJit::linkLimit));
    *p++ = cmplw(0, R28, R29);
    fail(3);

    // 2. Check halted / pcData and decode ARM vs Thumb target PC
    *p++ = lbz(R9, R31, (int16_t)offsetof(Interpreter, halted));
    *p++ = cmpwi(0, R9, 0);
    fail(0);
    *p++ = lwz(R4, R31, offPcDat);
    *p++ = cmpwi(0, R4, 0);
    fail(1);
    *p++ = lwz(R5, R31, offR15);
    *p++ = lwz(R6, R31, offPipe0);
    *p++ = lwz(R7, R31, (int16_t)(offPipe0 + 4));
#if NOODS_JIT_PINNED
    *p++ = mr(R9, PINNED_CPSR_PPC);
#else
    *p++ = lwz(R9, R31, (int16_t)offsetof(Interpreter, cpsr));
#endif
    *p++ = andi_rc(R10, R9, 0x20);
    uint32_t *const bArm = p++;
    // Thumb
    *p++ = addi(R10, R5, 2);
    *p++ = andi_rc(R10, R10, 0xFFE);
    fail(1);
    *p++ = addi(R5, R5, -2);
    *p++ = srwi(R8, R5, 1);
    *p++ = li(R11, 3);
    *p++ = li(R12, 2);
    uint32_t *const bCommon = p++;
    // ARM
    *bArm = beq((int16_t)((p - bArm) * 4));
    *p++ = addi(R10, R5, 4);
    *p++ = andi_rc(R10, R10, 0xFFC);
    fail(1);
    *p++ = srwi(R10, R6, 28);
    *p++ = cmpwi(0, R10, 14);
    uint32_t *const bAl = p++;
    *p++ = slwi(R10, R10, 4);
    *p++ = rlwimi(R10, R9, 4, 28, 31);
    *p++ = addis(R10, R10, hi(&Interpreter::condition[0]));
    *p++ = lbz(R10, R10, lo(&Interpreter::condition[0]));
    *p++ = cmpwi(0, R10, 1);
    fail(0);
    *bAl = beq((int16_t)((p - bAl) * 4));
    *p++ = addi(R5, R5, -4);
    *p++ = srwi(R8, R5, 2);
    *p++ = li(R11, 1);
    *p++ = li(R12, 4);
    *bCommon = b((int32_t)((p - bCommon) * 4));

    // 3. 2-way hash lookup in blockTable[2] (unified ARM9 table)
    *p++ = srwi(R10, R5, 17);
    *p++ = xor_(R8, R8, R10);
    *p++ = rlwinm(R0, R8, 5, 11, 26); // (index & 0xFFFF) * 32
    emitLoadImm32(p, R10, (uint32_t)(uintptr_t)&blockTable[2][0]);
    *p++ = add(R8, R0, R10);
    *p++ = lwz(R0, R8, 0);
    *p++ = cmpw(0, R0, R5);
    uint32_t *const bHit0 = p++;
    *p++ = subf(R0, R10, R8);     // restore (index & 0xFFFF) * 32
    *p++ = xoris(R0, R0, 0x0010); // (index ^ BLOCK_ALT_XOR) * 32
    *p++ = add(R8, R0, R10);
    *p++ = lwz(R0, R8, 0);
    *p++ = cmpw(0, R0, R5);
    uint32_t *const bHit1 = p++;
    // Only a spilled bucket has blocks in the last two slots (spillFlag).
    const uint8_t *const spilled = &spillFlag(blockTable[2], 0);
    *p++ = subf(R0, R10, R8);
    *p++ = rlwinm(R8, R0, 27, 18, 31); // slot offset / 32, within the bucket count
    *p++ = addis(R8, R8, hi(spilled));
    *p++ = lbz(R8, R8, lo(spilled));
    *p++ = cmpwi(0, R8, 0);
    fail(1);
    *p++ = xoris(R0, R0, 0x0018); // 0x8000 -> 0x4000 (BLOCK_WAY_XOR[2])
    *p++ = add(R8, R0, R10);
    *p++ = lwz(R0, R8, 0);
    *p++ = cmpw(0, R0, R5);
    uint32_t *const bHit2 = p++;
    *p++ = subf(R0, R10, R8);
    *p++ = xoris(R0, R0, 0x0010); // 0x4000 -> 0xC000 (BLOCK_WAY_XOR[3])
    *p++ = add(R8, R0, R10);
    *p++ = lwz(R0, R8, 0);
    *p++ = cmpw(0, R0, R5);
    fail(0);
    *bHit0 = beq((int16_t)((p - bHit0) * 4));
    *bHit1 = beq((int16_t)((p - bHit1) * 4));
    *bHit2 = beq((int16_t)((p - bHit2) * 4));
    *p++ = lwz(R10, R8, 4);
    *p++ = cmpw(0, R10, R6);
    fail(0);
    *p++ = lwz(R10, R8, 8);
    *p++ = cmpw(0, R10, R7);
    fail(0);
    emitLoadImm32(p, R10, currentEpoch << 2);
    *p++ = or_(R10, R10, R11);
    *p++ = lwz(R0, R8, 16);
    *p++ = cmpw(0, R0, R10);
    fail(0);
    *p++ = rlwinm(R10, R5, 22, 15, 29); // ((target >> 12) & 0x7FFF) * 4
    *p++ = addis(R10, R10, hi(&ArmPpcJit::pageEpoch[0][0]));
    *p++ = lwz(R10, R10, lo(&ArmPpcJit::pageEpoch[0][0]));
    *p++ = lwz(R0, R8, 20);
    *p++ = cmpw(0, R0, R10);
    fail(0);
    *p++ = lhz(R11, R8, 26);
    *p++ = cmplwi(0, R11, 255);
    uint32_t *const bLoop9 = p++;
    *p++ = add(R10, R28, R11);
    *p++ = cmplw(0, R10, R29);
    fail(3);
#if NOODS_JIT_DYN_CACHE
    {
        *p++ = cmpwi(0, R11, 0);
        uint32_t *const bSkip0 = p++;
        *p++ = lhz(R0, R8, 24);
        *p++ = andi_rc(R0, R0, 0x8000);
        uint32_t *const bSkip1 = p++;
        *p++ = cmpwi(0, R12, 2);
        uint32_t *const bThumbOk = p++;
        *p++ = srwi(R0, R6, 28);
        *p++ = cmpwi(0, R0, 14);
        uint32_t *const bSkip2 = p++;
        *bThumbOk = beq((int16_t)((p - bThumbOk) * 4));
        *p++ = srwi(R0, R9, 5);
        *p++ = andi_rc(R0, R0, 1);
        *p++ = or_(R0, R5, R0);
        *p++ = srwi(R7, R0, 12);
        *p++ = xor_(R7, R7, R0);
        *p++ = rlwinm(R7, R7, 3, 15, 26);
        emitLoadImm32(p, R10, (uint32_t)(uintptr_t)&s_dynCache[0][0]);
        *p++ = add(R10, R10, R7);
        *p++ = stw(R0, R10, 0);
        *p++ = lwz(R7, R8, 28);
        *p++ = stw(R7, R10, 4);
        *p++ = stw(R11, R10, 8);
        *p++ = slwi(R7, R12, 1);
        *p++ = add(R7, R5, R7);
        *p++ = stw(R7, R10, 12);
        *p++ = add(R7, R4, R12);
        *p++ = stw(R7, R10, 16);
        *p++ = lwz(R7, R8, 20);
        *p++ = stw(R7, R10, 20);
        *bSkip0 = beq((int16_t)((p - bSkip0) * 4));
        *bSkip1 = bne((int16_t)((p - bSkip1) * 4));
        *bSkip2 = bne((int16_t)((p - bSkip2) * 4));
    }
#endif
    *p++ = li(R30, 1);
    uint32_t *const loopOk9 = p;


    // 5. Commit and jump directly to target block!
    *p++ = lis(R7, hi(&core->globalCycles));
    *p++ = stw(R28, R7, lo(&core->globalCycles));
    *p++ = stw(R28, R31, (int16_t)offsetof(Interpreter, cycles));
    *p++ = slwi(R0, R12, 1);
    *p++ = add(R5, R5, R0);
    *p++ = stw(R5, R31, offR15);
    *p++ = add(R4, R4, R12);
    *p++ = stw(R4, R31, offPcDat);
    *p++ = lwz(R0, R1, JIT_LR_SAVE_OFF);
    *p++ = mtlr(R0);
    *p++ = lwz(R12, R8, 28);
    *p++ = mtctr(R12);
    *p++ = bctr();

    *bLoop9 = bgt((int16_t)((p - bLoop9) * 4));
    *p++ = andi_rc(R0, R11, 0xFF);
    *p++ = add(R10, R28, R0);
    *p++ = cmplw(0, R10, R29);
    fail(3);
    *p++ = srwi(R11, R11, 8);
    *p++ = li(R30, 1);
    *p++ = cmplwi(0, R11, 2);
    fail(4);
    *p++ = subf(R10, R10, R29);
    *p++ = cmplwi(0, R10, 1);
    *p++ = ble((int16_t)((loopOk9 - p) * 4));
    *p++ = addi(R10, R10, -1);
    *p++ = mulli(R0, R11, 4095);
    *p++ = cmplw(0, R10, R0);
    uint32_t *const bCap9 = p++;
    *p++ = slwi(R11, R11, 2);
    *p++ = addis(R11, R11, hi(&s_jitLoopRecip.v[0]));
    *p++ = lwz(R0, R11, lo(&s_jitLoopRecip.v[0]));
    *p++ = mulhwu(R30, R10, R0);
    *p++ = addi(R30, R30, 1);
    *p++ = b((int32_t)((loopOk9 - p) * 4));
    *bCap9 = bge((int16_t)((p - bCap9) * 4));
    *p++ = li(R30, 4096);
    *p++ = b((int32_t)((loopOk9 - p) * 4));


    for (int i = 0; i < nf; i++) {
        const int16_t d = (int16_t)((p - fails[i]) * 4);
        *fails[i] = failKind[i] == 0   ? bne(d)
                    : failKind[i] == 1 ? beq(d)
                    : failKind[i] == 2 ? bgt(d)
                    : failKind[i] == 3 ? bge(d)
                                       : blt(d);
    }
    emitExitReturn(p, true);
    // ARM7 dynamic link routine (s_dynStub7, DS mode, half-speed shift=1, no MPU)
    uint32_t *const start7 = p;
    uint32_t *fails7[32];
    int failKind7[32];
    int nf7 = 0;
    auto fail7 = [&](int k) {
        failKind7[nf7] = k;
        fails7[nf7++] = p++;
    };
#if NOODS_JIT_LINK_STATS
    *p++ = lis(R10, hi(&g_dynStubCalls[1]));
    *p++ = lwz(R9, R10, lo(&g_dynStubCalls[1]));
    *p++ = addi(R9, R9, 1);
    *p++ = stw(R9, R10, lo(&g_dynStubCalls[1]));
#endif
    *p++ = lis(R10, hi(&core->globalCycles));
    *p++ = lwz(R10, R10, lo(&core->globalCycles));
    *p++ = slwi(R28, R3, 1);
    *p++ = add(R28, R10, R28);
    *p++ = lis(R10, hi(&ArmPpcJit::linkLimit));
    *p++ = lwz(R29, R10, lo(&ArmPpcJit::linkLimit));
    *p++ = cmplw(0, R28, R29);
    fail7(3);

    *p++ = lbz(R9, R31, (int16_t)offsetof(Interpreter, halted));
    *p++ = cmpwi(0, R9, 0);
    fail7(0);
    *p++ = lwz(R4, R31, offPcDat);
    *p++ = cmpwi(0, R4, 0);
    fail7(1);
    *p++ = lwz(R5, R31, offR15);
    *p++ = lwz(R6, R31, offPipe0);
    *p++ = lwz(R7, R31, (int16_t)(offPipe0 + 4));
#if NOODS_JIT_PINNED
    *p++ = mr(R9, PINNED_CPSR_PPC);
#else
    *p++ = lwz(R9, R31, (int16_t)offsetof(Interpreter, cpsr));
#endif
    *p++ = andi_rc(R10, R9, 0x20);
    uint32_t *const bArm7 = p++;
    *p++ = addi(R10, R5, 2);
    *p++ = andi_rc(R10, R10, 0xFFE);
    fail7(1);
    *p++ = addi(R5, R5, -2);
    *p++ = srwi(R8, R5, 1);
    *p++ = li(R11, 3);
    *p++ = li(R12, 2);
    uint32_t *const bCommon7 = p++;
    *bArm7 = beq((int16_t)((p - bArm7) * 4));
    *p++ = addi(R10, R5, 4);
    *p++ = andi_rc(R10, R10, 0xFFC);
    fail7(1);
    *p++ = srwi(R10, R6, 28);
    *p++ = cmpwi(0, R10, 14);
    uint32_t *const bAl7 = p++;
    *p++ = slwi(R10, R10, 4);
    *p++ = rlwimi(R10, R9, 4, 28, 31);
    *p++ = addis(R10, R10, hi(&Interpreter::condition[0]));
    *p++ = lbz(R10, R10, lo(&Interpreter::condition[0]));
    *p++ = cmpwi(0, R10, 1);
    fail7(0);
    *bAl7 = beq((int16_t)((p - bAl7) * 4));
    *p++ = addi(R5, R5, -4);
    *p++ = srwi(R8, R5, 2);
    *p++ = li(R11, 1);
    *p++ = li(R12, 4);
    *bCommon7 = b((int32_t)((p - bCommon7) * 4));

    *p++ = srwi(R10, R5, 17);
    *p++ = xor_(R8, R8, R10);
    *p++ = rlwinm(R0, R8, 5, 11, 26);
    // Two probes only: ARM7's table is sparse, and the C++ lookup finds a block in a later slot.
    emitLoadImm32(p, R10, (uint32_t)(uintptr_t)&blockTable[1][0]);
    *p++ = add(R8, R0, R10);
    *p++ = lwz(R10, R8, 0);
    *p++ = cmpw(0, R10, R5);
    uint32_t *const bHit7 = p++;
    *p++ = xoris(R0, R0, 0x0010);
    emitLoadImm32(p, R10, (uint32_t)(uintptr_t)&blockTable[1][0]);
    *p++ = add(R8, R0, R10);
    *p++ = lwz(R10, R8, 0);
    *p++ = cmpw(0, R10, R5);
    fail7(0);
    *bHit7 = beq((int16_t)((p - bHit7) * 4));
    *p++ = lwz(R10, R8, 4);
    *p++ = cmpw(0, R10, R6);
    fail7(0);
    *p++ = lwz(R10, R8, 8);
    *p++ = cmpw(0, R10, R7);
    fail7(0);
    emitLoadImm32(p, R10, currentEpoch << 2);
    *p++ = or_(R10, R10, R11);
    *p++ = lwz(R0, R8, 16);
    *p++ = cmpw(0, R0, R10);
    fail7(0);
    *p++ = rlwinm(R10, R5, 22, 15, 29);
    *p++ = addis(R10, R10, hi(&ArmPpcJit::pageEpoch[1][0]));
    *p++ = lwz(R10, R10, lo(&ArmPpcJit::pageEpoch[1][0]));
    *p++ = lwz(R0, R8, 20);
    *p++ = cmpw(0, R0, R10);
    fail7(0);
    *p++ = lhz(R11, R8, 26);
    *p++ = cmplwi(0, R11, 255);
    uint32_t *const bLoop7 = p++;
    *p++ = slwi(R0, R11, 1);
    *p++ = add(R10, R28, R0);
    *p++ = cmplw(0, R10, R29);
    fail7(3);
#if NOODS_JIT_DYN_CACHE
    {
        *p++ = cmpwi(0, R11, 0);
        uint32_t *const bSkip0 = p++;
        *p++ = lhz(R0, R8, 24);
        *p++ = andi_rc(R0, R0, 0x8000);
        uint32_t *const bSkip1 = p++;
        *p++ = cmpwi(0, R12, 2);
        uint32_t *const bThumbOk = p++;
        *p++ = srwi(R0, R6, 28);
        *p++ = cmpwi(0, R0, 14);
        uint32_t *const bSkip2 = p++;
        *bThumbOk = beq((int16_t)((p - bThumbOk) * 4));
        *p++ = srwi(R0, R9, 5);
        *p++ = andi_rc(R0, R0, 1);
        *p++ = or_(R0, R5, R0);
        *p++ = srwi(R7, R0, 12);
        *p++ = xor_(R7, R7, R0);
        *p++ = rlwinm(R7, R7, 3, 15, 26);
        emitLoadImm32(p, R10, (uint32_t)(uintptr_t)&s_dynCache[1][0]);
        *p++ = add(R10, R10, R7);
        *p++ = stw(R0, R10, 0);
        *p++ = lwz(R7, R8, 28);
        *p++ = stw(R7, R10, 4);
        *p++ = slwi(R7, R11, 1);
        *p++ = stw(R7, R10, 8);
        *p++ = slwi(R7, R12, 1);
        *p++ = add(R7, R5, R7);
        *p++ = stw(R7, R10, 12);
        *p++ = add(R7, R4, R12);
        *p++ = stw(R7, R10, 16);
        *p++ = lwz(R7, R8, 20);
        *p++ = stw(R7, R10, 20);
        *bSkip0 = beq((int16_t)((p - bSkip0) * 4));
        *bSkip1 = bne((int16_t)((p - bSkip1) * 4));
        *bSkip2 = bne((int16_t)((p - bSkip2) * 4));
    }
#endif
    *p++ = li(R30, 1);
    uint32_t *const loopOk7 = p;

    *p++ = lis(R7, hi(&core->globalCycles));
    *p++ = stw(R28, R7, lo(&core->globalCycles));
    *p++ = stw(R28, R31, (int16_t)offsetof(Interpreter, cycles));
    *p++ = slwi(R0, R12, 1);
    *p++ = add(R5, R5, R0);
    *p++ = stw(R5, R31, offR15);
    *p++ = add(R4, R4, R12);
    *p++ = stw(R4, R31, offPcDat);
    *p++ = lwz(R0, R1, JIT_LR_SAVE_OFF);
    *p++ = mtlr(R0);
    *p++ = lwz(R12, R8, 28);
    *p++ = mtctr(R12);
    *p++ = bctr();

    *bLoop7 = bgt((int16_t)((p - bLoop7) * 4));
    *p++ = andi_rc(R0, R11, 0xFF);
    *p++ = slwi(R0, R0, 1);
    *p++ = add(R10, R28, R0);
    *p++ = cmplw(0, R10, R29);
    fail7(3);
    *p++ = srwi(R11, R11, 8);
    *p++ = li(R30, 1);
    *p++ = cmplwi(0, R11, 2);
    fail7(4);
    *p++ = subf(R10, R10, R29);
    *p++ = addi(R10, R10, 1);
    *p++ = srwi(R10, R10, 1);
    *p++ = cmplwi(0, R10, 1);
    *p++ = ble((int16_t)((loopOk7 - p) * 4));
    *p++ = addi(R10, R10, -1);
    *p++ = mulli(R0, R11, 4095);
    *p++ = cmplw(0, R10, R0);
    uint32_t *const bCap7 = p++;
    *p++ = slwi(R11, R11, 2);
    *p++ = addis(R11, R11, hi(&s_jitLoopRecip.v[0]));
    *p++ = lwz(R0, R11, lo(&s_jitLoopRecip.v[0]));
    *p++ = mulhwu(R30, R10, R0);
    *p++ = addi(R30, R30, 1);
    *p++ = b((int32_t)((loopOk7 - p) * 4));
    *bCap7 = bge((int16_t)((p - bCap7) * 4));
    *p++ = li(R30, 4096);
    *p++ = b((int32_t)((loopOk7 - p) * 4));

    for (int i = 0; i < nf7; i++) {
        const int16_t d = (int16_t)((p - fails7[i]) * 4);
        *fails7[i] = failKind7[i] == 0   ? bne(d)
                     : failKind7[i] == 1 ? beq(d)
                     : failKind7[i] == 2 ? bgt(d)
                     : failKind7[i] == 3 ? bge(d)
                                         : blt(d);
    }
    emitExitReturn(p, true);

#if NOODS_JIT_DYN_CACHE
    // After a bx cache miss: what every inline BX/BLX used to emit after the cache probe. Entered
    // with R8 = target, R3 = cycles; refills the pipeline when the target page is mapped and away
    // from the page ends, else lets the interpreter's BX take it, then continues in the dynamic
    // link routine like the inline code did. Pinned registers make it the same for every block.
    auto emitBxTail = [&](int cpuIdx) -> uint32_t * {
        uint32_t *const tStart = p;
        const uint32_t offReadMap =
            (uint32_t)(offsetof(Core, memory) + (cpuIdx ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));
        uint32_t *const dyn = cpuIdx ? start7 : start;
        const int16_t offPipe1 = (int16_t)(offsetof(Interpreter, pipeline) + 4);
        auto toDyn = [&] {
            *p = b((int32_t)((dyn - p) * 4));
            p++;
        };
        uint32_t *slowFix[3];
        uint32_t slowOp[3] = {0, 0, 0};
        *p++ = rlwinm(R10, R8, 0, 20, 30); // target & 0xFFE
        *p++ = cmpwi(0, R10, 8);
        slowFix[0] = p++;
        *p++ = cmplwi(0, R10, 0xFA0);
        slowFix[1] = p++;
        *p++ = rlwinm(R5, R8, 22, 10, 29); // (address >> 12) * 4
        emitLoadImm32(p, R4, (uint32_t)(uintptr_t)core + offReadMap);
        *p++ = lwzx(R6, R4, R5);
        *p++ = cmpwi(0, R6, 0);
        slowFix[2] = p++;
        *p++ = rlwimi(PINNED_CPSR_PPC, R8, 5, 26, 26); // CPSR.T = target bit 0
        *p++ = andi_rc(R0, R8, 1u);
        uint32_t *const bThumb = p++;
        *p++ = rlwinm(R9, R8, 0, 0, 29);
        *p++ = rlwinm(R10, R9, 0, 20, 29);
        *p++ = add(R7, R6, R10);
        *p++ = lwbrx(R11, 0, R7);
        *p++ = addi(R7, R7, 4);
        *p++ = lwbrx(R12, 0, R7);
        *p++ = stw(R11, R31, offPipe0);
        *p++ = stw(R12, R31, offPipe1);
        *p++ = stw(R7, R31, offPcDat);
        *p++ = addi(R9, R9, 4);
        *p++ = stw(R9, R31, offR15);
        toDyn();
        *bThumb = bne((int16_t)((p - bThumb) * 4));
        *p++ = rlwinm(R9, R8, 0, 0, 30);
        *p++ = add(R7, R6, R10);
        *p++ = lhbrx(R11, 0, R7);
        *p++ = addi(R7, R7, 2);
        *p++ = lhbrx(R12, 0, R7);
        *p++ = stw(R11, R31, offPipe0);
        *p++ = stw(R12, R31, offPipe1);
        *p++ = stw(R7, R31, offPcDat);
        *p++ = addi(R9, R9, 2);
        *p++ = stw(R9, R31, offR15);
        toDyn();
        uint32_t *const slow = p;
        slowOp[0] = 0; // blt
        *slowFix[0] = blt((int16_t)((slow - slowFix[0]) * 4));
        *slowFix[1] = bgt((int16_t)((slow - slowFix[1]) * 4));
        *slowFix[2] = beq((int16_t)((slow - slowFix[2]) * 4));
        (void)slowOp;
        *p++ = rlwimi(PINNED_CPSR_PPC, R8, 5, 26, 26);
        *p++ = lis(R10, hi(&s_bxTailCycles));
        *p++ = stw(R3, R10, lo(&s_bxTailCycles));
        emitFlushPinned(p);
        *p++ = stw(R8, R31, offR15);
        *p++ = mr(R3, R31);
        *p++ = li(R4, 0x0F); // BX with Rm = R15, already written to registersUsr[15]
        emitLoadImm32(p, R12, (uint32_t)resolveArmHandler(0xE12FFF1Fu));
        *p++ = mtctr(R12);
        *p++ = bctrl();
        emitReloadPinned(p);
        *p++ = lwz(R0, R1, JIT_LR_SAVE_OFF);
        *p++ = mtlr(R0);
        *p++ = lis(R10, hi(&s_bxTailCycles));
        *p++ = lwz(R3, R10, lo(&s_bxTailCycles));
        toDyn();
        return tStart;
    };
#if NOODS_JIT_PINNED && NOODS_BX_SHARED_TAIL
    uint32_t *const bxTail = emitBxTail(0);
    uint32_t *const bxTail7 = emitBxTail(1);
#else
    uint32_t *const bxTail = nullptr;
    uint32_t *const bxTail7 = nullptr;
    (void)emitBxTail;
#endif
    auto emitOneBxStub = [&](int cpuIdx) -> uint32_t * {
        uint32_t *const bStart = p;
        uint32_t *misses[6];
        int missKinds[6]; // 0 = bne, 1 = bge
        int nMiss = 0;
        auto onMiss = [&](int k) {
            missKinds[nMiss] = k;
            misses[nMiss++] = p++;
        };

        *p++ = srwi(R6, R8, 12);
        *p++ = xor_(R6, R6, R8);
        *p++ = rlwinm(R6, R6, 3, 15, 26); // (((R8 >> 2) ^ (R8 >> 14)) & 0xFFF) * 32
        emitLoadImm32(p, R10, (uint32_t)(uintptr_t)&s_dynCache[cpuIdx][0]);
        *p++ = add(R9, R10, R6);
        *p++ = lwz(R6, R9, 0); // armTarget
        *p++ = cmpw(0, R6, R8);
        onMiss(0);                          // bne miss
        *p++ = rlwinm(R10, R8, 22, 15, 29); // ((pc >> 12) & 0x7FFF) * 4
        *p++ = addis(R10, R10, hi(&ArmPpcJit::pageEpoch[cpuIdx][0]));
        *p++ = lwz(R10, R10, lo(&ArmPpcJit::pageEpoch[cpuIdx][0]));
        *p++ = lwz(R6, R9, 20); // cached pageEpoch
        *p++ = cmpw(0, R6, R10);
        onMiss(0); // bne miss

        *p++ = lis(R10, hi(&core->globalCycles));
        *p++ = lwz(R7, R10, lo(&core->globalCycles));
        if (cpuIdx == 0) {
            *p++ = add(R28, R7, R3);
        } else {
            *p++ = slwi(R28, R3, 1);
            *p++ = add(R28, R7, R28);
        }
        *p++ = lis(R11, hi(&ArmPpcJit::linkLimit));
        *p++ = lwz(R29, R11, lo(&ArmPpcJit::linkLimit));
        *p++ = cmplw(0, R28, R29);
        onMiss(1);             // bge miss
        *p++ = lwz(R6, R9, 8); // scaledCycles
        *p++ = add(R11, R28, R6);
        *p++ = cmplw(0, R11, R29);
        onMiss(1); // bge miss
        *p++ = lbz(R6, R31, (int16_t)offsetof(Interpreter, halted));
        *p++ = cmpwi(0, R6, 0);
        onMiss(0); // bne miss

        *p++ = stw(R28, R10, lo(&core->globalCycles));
        *p++ = stw(R28, R31, (int16_t)offsetof(Interpreter, cycles));
        *p++ = lwz(R6, R9, 12); // r15
        *p++ = stw(R6, R31, offR15);
        *p++ = lwz(R6, R9, 16); // pcData
        *p++ = stw(R6, R31, offPcDat);
#if NOODS_JIT_PINNED
        *p++ = rlwimi(PINNED_CPSR_PPC, R8, 5, 26, 26); // CPSR.T = R8 bit 0
#else
        *p++ = lwz(R6, R31, (int16_t)offsetof(Interpreter, cpsr));
        *p++ = rlwimi(R6, R8, 5, 26, 26);
        *p++ = stw(R6, R31, (int16_t)offsetof(Interpreter, cpsr));
#endif
        *p++ = lwz(R0, R1, JIT_LR_SAVE_OFF);
        *p++ = mtlr(R0);
        *p++ = lwz(R12, R9, 4); // hostCode
#if NOODS_JIT_LINK_STATS
        *p++ = lis(R10, hi(&g_dynCacheHits[cpuIdx]));
        *p++ = lwz(R7, R10, lo(&g_dynCacheHits[cpuIdx]));
        *p++ = addi(R7, R7, 1);
        *p++ = stw(R7, R10, lo(&g_dynCacheHits[cpuIdx]));
#endif
        *p++ = li(R30, 1);
        *p++ = mtctr(R12);
        *p++ = bctr();

        for (int i = 0; i < nMiss; i++) {
            const int16_t d = (int16_t)((p - misses[i]) * 4);
            *misses[i] = (missKinds[i] == 0) ? bne(d) : bge(d);
        }
#if NOODS_JIT_LINK_STATS
        *p++ = lis(R10, hi(&g_dynCacheMisses[cpuIdx]));
        *p++ = lwz(R7, R10, lo(&g_dynCacheMisses[cpuIdx]));
        *p++ = addi(R7, R7, 1);
        *p++ = stw(R7, R10, lo(&g_dynCacheMisses[cpuIdx]));
#endif
        if (uint32_t *const tail = cpuIdx ? bxTail7 : bxTail) {
            *p = b((int32_t)((tail - p) * 4));
            p++;
        } else {
            *p++ = blr();
        }
        return bStart;
    };
    uint32_t *const bxStart = emitOneBxStub(0);
    uint32_t *const bxStart7 = emitOneBxStub(1);
#endif

    const size_t words = (size_t)(p - start);
    poolWordsUsed += words;
    flushCodeRange(start, words * sizeof(uint32_t));
    s_dynStub = start;
    s_dynStub7 = start7;
#if NOODS_JIT_DYN_CACHE
    s_bxStub = bxStart;
    s_bxStub7 = bxStart7;
    s_bxSharedTail = bxTail != nullptr;
#endif
}

int ArmPpcJit::linkMpuPage(Interpreter *cpu, uint32_t page)
{
    Cp15 &c = cpu->core->cp15;
    if (!c.mpuFastPriv || !(c.getPagePerm(page) & 0x04)) return 0;
    c.execOkPage = page;
    c.execOkPriv = 1;
    c.execOkPrivPage = page;
    return 1;
}

// Ends a block with a jump to the dynamic-link routine (R3 = cycles). False: not available
// for this block, emit the normal return.
bool ArmPpcJit::emitDynLink(uint32_t *&p)
{
    uint32_t *target = s_dynLinkArm7 ? s_dynStub7 : s_dynStub;
    if (!NOODS_BLOCK_LINK || !NOODS_LINK_DYN || !s_dynLinkOn || !target) return false;
    *p = JitPpc::b((int32_t)((target - p) * 4));
    p++;
    return true;
}

#if NOODS_JIT_DYN_CACHE
// True when the stub also finishes the branch (s_bxSharedTail): nothing more to emit.
static inline bool emitBxCacheTry(uint32_t *&p, int32_t cycles)
{
    if (!NOODS_BLOCK_LINK || !NOODS_LINK_DYN || !s_dynLinkOn) return false;
    uint32_t *const target = s_dynLinkArm7 ? s_bxStub7 : s_bxStub;
    if (!target) return false;
    *p++ = JitPpc::li(JitPpc::R3, (int16_t)cycles);
    if (s_bxSharedTail) {
        *p = JitPpc::b((int32_t)((target - p) * 4));
        p++;
        return true;
    }
    *p = JitPpc::bl((int32_t)((target - p) * 4));
    p++;
    return false;
}
#endif

static inline bool isSafeCrossPageTarget(Core *core, bool arm7, bool priv, uint32_t target, uint32_t newR15)
{
    if (core->gbaMode) return false;
    if (!arm7 && core->cp15.mpuRestricted && (!core->cp15.mpuFastPriv || !priv)) return false;
    if (((target ^ newR15) >> 12) != 0) return false;
    const uint32_t top8 = target >> 24;
    const bool safeRegion = (top8 == 0x02u) || (arm7 && target >= 0x037F8000u && target < 0x03810000u) ||
                            (!arm7 && target >= 0x01FF8000u && target < 0x02000000u);
    if (!safeRegion) return false;
    return (arm7 ? core->memory.readMap7 : core->memory.readMap9A)[target >> 12] != nullptr;
}

bool ArmPpcJit::emitInlineBranchArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, uint32_t instrPC,
                                    int32_t totalDelta, int32_t prefixCycles, bool helperInBlock, uint32_t *loopTop,
                                    uint32_t *fusedNotTaken, uint8_t fusedBi, bool fusedTrueWhenSet,
                                    int32_t fusedSkipCycles)
{
    const uint8_t cond = (uint8_t)(opcode >> 28);
    if (cond == 0xFu) return false;
    if ((opcode & 0x0E000000u) != 0x0A000000u) return false;
    const uint32_t brAddr = instrPC + (uint32_t)totalDelta;
    const uint32_t r15 = brAddr + 8u;
    const int32_t offset = (int32_t)(opcode << 8) >> 6;
    const uint32_t target = (r15 + (uint32_t)offset) & ~3u;
    const uint32_t newR15 = target + 4u;
    const bool samePage = ((((target ^ instrPC) | (newR15 ^ instrPC)) >> 12) == 0);
    const int32_t takenDelta = (int32_t)newR15 - (int32_t)(instrPC + 8u);
    const bool useFastSamePage = samePage && (takenDelta >= -0x800 && takenDelta <= 0x7FF);
    if (!useFastSamePage &&
        (loopTop != nullptr || !isSafeCrossPageTarget(cpu->core, cpu->arm7, cpu->isPrivileged(), target, newR15)))
        return false;
    const bool link = (opcode & (1u << 24)) != 0;

    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offRegs = (int16_t)(offsetof(Interpreter, registers) + 14 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const int16_t offPipe0 = (int16_t)offsetof(Interpreter, pipeline);
    const int16_t offPipe1 = (int16_t)(offsetof(Interpreter, pipeline) + 4);
    const int16_t offCpsr = (int16_t)offsetof(Interpreter, cpsr);
    const int16_t loopStep = (int16_t)(prefixCycles + 3);

    auto emitExit = [&](int32_t delta, uint32_t r15Abs, int32_t baseCycles, bool addLoopCount, bool crossPage = false) {
        s_regCache.emitFlushDirty(p);
        if (crossPage) {
            uint8_t **mapSlot = &(cpu->arm7 ? cpu->core->memory.readMap7 : cpu->core->memory.readMap9A)[r15Abs >> 12];
            const uint32_t slotAddr = (uint32_t)(uintptr_t)mapSlot;
            *p++ = JitPpc::lis(JitPpc::R4, (int16_t)((slotAddr + 0x8000u) >> 16));
            *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R4, (int16_t)(slotAddr & 0xFFFFu));
            const int16_t pageOff = (int16_t)(r15Abs & 0xFFFu);
            if (pageOff != 0) *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, pageOff);
        } else {
            *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offPcDat);
            if (delta != 0) *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, (int16_t)delta);
        }
        if (!addLoopCount && emitLinkTry(p, cpu, r15Abs - 4u, false, baseCycles, helperInBlock)) return;
        emitLoadImm32(p, JitPpc::R5, r15Abs);
        *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, offR15);
        *p++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, -4);
        *p++ = JitPpc::lwbrx(JitPpc::R6, 0, JitPpc::R5);
        *p++ = JitPpc::lwbrx(JitPpc::R7, 0, JitPpc::R4);
        *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPipe1);
        if (addLoopCount) {
            *p++ = JitPpc::mulli(JitPpc::R3, JitPpc::R29, loopStep);
            if (baseCycles != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)baseCycles);
        } else {
            *p++ = JitPpc::li(JitPpc::R3, (int16_t)baseCycles);
        }
        emitExitReturn(p, helperInBlock);
    };

    if (cond == 0xEu) {
        if (link) {
            emitLoadImm32(p, JitPpc::R5, brAddr + 4u);
            emitStoreGuestReg(p, JitPpc::R5, 14);
        }
        if (loopTop) {
            emitPurePollFastForward(p, loopTop);
            emitExit(takenDelta, newR15, 0, true);
            s_purePollRegCount = 0;
            return true;
        }
        emitExit(takenDelta, newR15, prefixCycles + 3, false, !useFastSamePage);
        return true;
    }

    (void)offRegs;
    uint32_t *bFalse = fusedNotTaken;
    uint8_t brBi = fusedBi;
    bool brTrueWhenSet = fusedTrueWhenSet;
    if (!bFalse) {
        if (s_cr6Ready && emitCr6CondTest(p, cond, s_cr6ReadyMode, bFalse, brBi, brTrueWhenSet)) {
            s_cr6Ready = false;
        } else {
            s_cr6Ready = false;
            (void)offCpsr;
            uint8_t cpsrReg = cpsrOrLoad(p, JitPpc::R6);
            *p++ = JitPpc::mtcrf(0x80u, cpsrReg);
            bool okCond = emitCondTest(p, cond, bFalse, brBi, brTrueWhenSet);
            assert(okCond);
            (void)okCond;
        }
    }
    const int32_t notTakenCycles = (fusedSkipCycles >= 0) ? fusedSkipCycles : (prefixCycles + 1);

    if (link) {
        emitLoadImm32(p, JitPpc::R5, brAddr + 4u);
        emitStoreGuestReg(p, JitPpc::R5, 14);
    }
    if (loopTop) {
        emitPurePollFastForward(p, loopTop);
        emitDeferredFlags(p, true);
        emitExit(takenDelta, newR15, 0, true);
        *bFalse = JitPpc::bc(brTrueWhenSet ? 4u : 12u, brBi, (int16_t)((p - bFalse) * 4));
        emitDeferredFlags(p, false);
        emitExit((int32_t)totalDelta, brAddr + 8u, notTakenCycles, true);
        resetDeferredFlags();
        return true;
    }

    emitExit(takenDelta, newR15, prefixCycles + 3, false, !useFastSamePage);
    *bFalse = JitPpc::bc(brTrueWhenSet ? 4u : 12u, brBi, (int16_t)((p - bFalse) * 4));
    emitDeferredFlags(p, false);
    emitExit((int32_t)totalDelta, brAddr + 8u, notTakenCycles, false, false);
    resetDeferredFlags();
    return true;
}

bool ArmPpcJit::emitInlineBranchThumb(uint32_t *&p, Interpreter *cpu, uint16_t opcode, uint32_t instrPC,
                                      int32_t totalDelta, int32_t prefixCycles, bool helperInBlock, uint32_t *loopTop,
                                      bool fallThrough)
{
    bool isCond = ((opcode & 0xF000u) == 0xD000u && (opcode & 0x0F00u) < 0x0E00u);
    bool isUncond = ((opcode & 0xF800u) == 0xE000u);
    if (!isCond && !isUncond) return false;

    const uint32_t brAddr = instrPC + (uint32_t)totalDelta;
    const uint32_t r15 = brAddr + 4u;
    const int32_t offset = isCond ? ((int32_t)(int8_t)(opcode & 0xFFu) << 1) : (((int32_t)(int16_t)(opcode << 5)) >> 4);
    const uint32_t target = (r15 + (uint32_t)offset) & ~1u;
    const uint32_t newR15 = target + 2u;
    const bool samePage = ((((target ^ instrPC) | (newR15 ^ instrPC)) >> 12) == 0);
    const int32_t takenDelta = (int32_t)newR15 - (int32_t)(instrPC + 4u);
    const bool useFastSamePage = samePage && (takenDelta >= -0x800 && takenDelta <= 0x7FF);
    if (!useFastSamePage &&
        (loopTop != nullptr || !isSafeCrossPageTarget(cpu->core, cpu->arm7, cpu->isPrivileged(), target, newR15)))
        return false;

    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const int16_t offPipe0 = (int16_t)offsetof(Interpreter, pipeline);
    const int16_t offPipe1 = (int16_t)(offsetof(Interpreter, pipeline) + 4);
    const int16_t offCpsr = (int16_t)offsetof(Interpreter, cpsr);
    const int16_t loopStep = (int16_t)(prefixCycles + 3);

    auto emitExit = [&](int32_t delta, uint32_t r15Abs, int32_t baseCycles, bool addLoopCount, bool crossPage = false) {
        s_regCache.emitFlushDirty(p);
        if (crossPage) {
            uint8_t **mapSlot = &(cpu->arm7 ? cpu->core->memory.readMap7 : cpu->core->memory.readMap9A)[r15Abs >> 12];
            const uint32_t slotAddr = (uint32_t)(uintptr_t)mapSlot;
            *p++ = JitPpc::lis(JitPpc::R4, (int16_t)((slotAddr + 0x8000u) >> 16));
            *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R4, (int16_t)(slotAddr & 0xFFFFu));
            const int16_t pageOff = (int16_t)(r15Abs & 0xFFFu);
            if (pageOff != 0) *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, pageOff);
        } else {
            *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offPcDat);
            if (delta != 0) *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, (int16_t)delta);
        }
        if (!addLoopCount && emitLinkTry(p, cpu, r15Abs - 2u, true, baseCycles, helperInBlock)) return;
        emitLoadImm32(p, JitPpc::R5, r15Abs);
        *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, offR15);
        *p++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, -2);
        *p++ = JitPpc::lhbrx(JitPpc::R6, 0, JitPpc::R5);
        *p++ = JitPpc::lhbrx(JitPpc::R7, 0, JitPpc::R4);
        *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPipe1);
        if (addLoopCount) {
            *p++ = JitPpc::mulli(JitPpc::R3, JitPpc::R29, loopStep);
            if (baseCycles != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)baseCycles);
        } else {
            *p++ = JitPpc::li(JitPpc::R3, (int16_t)baseCycles);
        }
        emitExitReturn(p, helperInBlock);
    };

    if (isUncond) {
        if (loopTop) {
            emitPurePollFastForward(p, loopTop);
            emitExit(takenDelta, newR15, 0, true);
            s_purePollRegCount = 0;
            return true;
        }
        emitExit(takenDelta, newR15, prefixCycles + 3, false, !useFastSamePage);
        return true;
    }

    uint8_t cond = (uint8_t)((opcode >> 8) & 0xF);
    uint32_t *bFalse = nullptr;
    uint8_t brBi = 0;
    bool brTrueWhenSet = true;
    if (!fallThrough && s_cr6Ready && emitCr6CondTest(p, cond, s_cr6ReadyMode, bFalse, brBi, brTrueWhenSet)) {
        s_cr6Ready = false;
    } else {
        if (!fallThrough) s_cr6Ready = false;
        (void)offCpsr;
        uint8_t cpsrReg = cpsrOrLoad(p, JitPpc::R6);
        *p++ = JitPpc::mtcrf(0x80u, cpsrReg);
        bool okCond = emitCondTest(p, cond, bFalse, brBi, brTrueWhenSet);
        assert(okCond);
        (void)okCond;
    }

    if (loopTop) {
        emitPurePollFastForward(p, loopTop);
        emitDeferredFlags(p, true);
        emitExit(takenDelta, newR15, 0, true);
        *bFalse = JitPpc::bc(brTrueWhenSet ? 4u : 12u, brBi, (int16_t)((p - bFalse) * 4));
        emitDeferredFlags(p, false);
        emitExit((int32_t)totalDelta, brAddr + 4u, prefixCycles + 1, true);
        resetDeferredFlags();
        return true;
    }

    emitExit(takenDelta, newR15, prefixCycles + 3, false, !useFastSamePage);
    *bFalse = JitPpc::bc(brTrueWhenSet ? 4u : 12u, brBi, (int16_t)((p - bFalse) * 4));
    if (fallThrough) return true; // side exit: the not-taken path continues in the block
    emitExit((int32_t)totalDelta, brAddr + 4u, prefixCycles + 1, false, false);
    return true;
}

bool ArmPpcJit::emitInlineBxArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, uint32_t instrPC, int32_t totalDelta,
                                int32_t prefixCycles, bool helperInBlock)
{
    const uint8_t cond = (uint8_t)(opcode >> 28);
    if (cond == 0xFu) return false;
    bool isBx = (opcode & 0x0FFFFFF0u) == 0x012FFF10u;
    bool isBlx = !cpu->arm7 && (opcode & 0x0FFFFFF0u) == 0x012FFF30u;
    if (!isBx && !isBlx) return false;

    const uint8_t rm = (uint8_t)(opcode & 0xFu);
    const uint32_t brAddr = instrPC + (uint32_t)totalDelta;
    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const int16_t offPipe0 = (int16_t)offsetof(Interpreter, pipeline);
    const int16_t offPipe1 = (int16_t)(offsetof(Interpreter, pipeline) + 4);
    const int16_t offCpsr = (int16_t)offsetof(Interpreter, cpsr);
    const uint32_t offReadMap =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));

    (void)offCpsr;
    auto emitRet = [&](int cycles) {
        *p++ = JitPpc::li(JitPpc::R3, (int16_t)cycles);
        if (emitDynLink(p)) return;
        emitExitReturn(p, helperInBlock);
    };

    uint32_t *bNotTaken = nullptr;
    uint8_t bxBi = 0;
    bool bxTrueWhenSet = true;
    if (cond != 0xEu) {
        uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
        *p++ = JitPpc::mtcrf(0x80u, cr);
        bool okCond = emitCondTest(p, cond, bNotTaken, bxBi, bxTrueWhenSet);
        assert(okCond);
        (void)okCond;
    }

    // Load target BEFORE writing LR (Rm may be R14!)
    if (rm == 15)
        emitLoadImm32(p, JitPpc::R8, brAddr + 8u);
    else
        emitLoadGuestReg(p, JitPpc::R8, rm);
    if (isBlx) {
        emitLoadImm32(p, JitPpc::R5, brAddr + 4u);
        emitStoreGuestReg(p, JitPpc::R5, 14);
    }
    bool sharedTail = false;
#if NOODS_JIT_DYN_CACHE
    sharedTail = emitBxCacheTry(p, prefixCycles + 3);
#endif
    if (!sharedTail) {
        // Check mapped page fast refill for both ARM (bit0==0) and Thumb (bit0==1) targets!
        uint32_t *slowFix[6];
        uint8_t slowKind[6];
        int slowCnt = 0;
        auto fixSlow = [&](uint8_t k) {
            slowFix[slowCnt] = p++;
            slowKind[slowCnt] = k;
            slowCnt++;
        };

        *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R8, 0, 20, 30); // target & 0xFFE
        *p++ = JitPpc::cmpwi(0, JitPpc::R10, 8);
        fixSlow(2); // blt slow
        *p++ = JitPpc::cmplwi(0, JitPpc::R10, 0xFA0);
        fixSlow(3); // bgt slow

        *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R8, 22, 10, 29); // (address >> 12) * 4
        // The Core and its inline page tables remain stable until JIT reset.
        emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)cpu->core + offReadMap);
        *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        fixSlow(0); // beq slow

        // Update CPSR.T bit from bit 0 of target
        {
            uint8_t cr = cpsrOrLoad(p, JitPpc::R9);
            emitInsertBit(p, cr, JitPpc::R8, 5, 0);
            commitCpsr(p, cr);
        }

        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R8, 1u);
        uint32_t *bThumbTarget = p++;

        // ARM return target
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 29);   // A = target & ~3
        *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R9, 0, 20, 29); // A & 0xFFC
        *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10);
        *p++ = JitPpc::lwbrx(JitPpc::R11, 0, JitPpc::R7);
        *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);
        *p++ = JitPpc::lwbrx(JitPpc::R12, 0, JitPpc::R7);
        *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 4);
        *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
        emitRet(prefixCycles + 3);

        // Thumb return target
        *bThumbTarget = JitPpc::bne((int16_t)((p - bThumbTarget) * 4));
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 30); // A = target & ~1
        *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10);
        *p++ = JitPpc::lhbrx(JitPpc::R11, 0, JitPpc::R7);
        *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 2);
        *p++ = JitPpc::lhbrx(JitPpc::R12, 0, JitPpc::R7);
        *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 2);
        *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
        emitRet(prefixCycles + 3);

        // Slow fallback: flushPipeline via C helper (note LR already set if isBlx; write target & call flushPipeline
        // via execBranchArm with safe non-link BX opcode!)
        uint32_t *slow = p;
        for (int i = 0; i < slowCnt; i++) {
            int16_t d = (int16_t)((slow - slowFix[i]) * 4);
            if (slowKind[i] == 0)
                *slowFix[i] = JitPpc::beq(d);
            else if (slowKind[i] == 2)
                *slowFix[i] = JitPpc::blt(d);
            else
                *slowFix[i] = JitPpc::bgt(d);
        }
        {
            uint8_t cr = cpsrOrLoad(p, JitPpc::R9);
            emitInsertBit(p, cr, JitPpc::R8, 5, 0);
            commitCpsr(p, cr);
        }
        emitFlushPinned(p);
        *p++ = JitPpc::stw(JitPpc::R8, JitPpc::R31, offR15);
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        *p++ = JitPpc::li(JitPpc::R4, 0x0F); // bxReg with Rm = R15 already written to registersUsr[15]!
        emitLoadImm32(p, JitPpc::R12, (uint32_t)resolveArmHandler(0xE12FFF1Fu));
        *p++ = JitPpc::mtctr(JitPpc::R12);
        *p++ = JitPpc::bctrl();
        emitReloadPinned(p);
        *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF);
        *p++ = JitPpc::mtlr(JitPpc::R0);
        emitRet(prefixCycles + 3);
    }

    if (bNotTaken) {
        *bNotTaken = JitPpc::bc(bxTrueWhenSet ? 4u : 12u, bxBi, (int16_t)((p - bNotTaken) * 4));
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offPcDat);
        if (totalDelta != 0) *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, (int16_t)totalDelta);
        if (!emitLinkTry(p, cpu, brAddr + 4u, false, prefixCycles + 1, helperInBlock)) {
            emitLoadImm32(p, JitPpc::R5, brAddr + 8u);
            *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, offR15);
            *p++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, offPcDat);
            *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, -4);
            *p++ = JitPpc::lwbrx(JitPpc::R6, 0, JitPpc::R5);
            *p++ = JitPpc::lwbrx(JitPpc::R7, 0, JitPpc::R4);
            *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, offPipe0);
            *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPipe1);
            emitRet(prefixCycles + 1);
        }
    }
    return true;
}

bool ArmPpcJit::emitInlineBxThumb(uint32_t *&p, Interpreter *cpu, uint16_t opcode, uint32_t instrPC, int32_t totalDelta,
                                  int32_t prefixCycles, bool helperInBlock)
{
#ifndef NOODS_INLINE_THUMB_BL
#define NOODS_INLINE_THUMB_BL 1
#endif
    // BL / BLX suffix (second halfword of a call): the target is LR + offset, LR becomes the return address.
    // Handled like BLX Rs with the target computed from LR, so it shares the page refill and block linking.
    const bool isBlSfx = NOODS_INLINE_THUMB_BL && (opcode & 0xF800u) == 0xF800u;
    const bool isBlxSfx = NOODS_INLINE_THUMB_BL && !cpu->arm7 && (opcode & 0xF800u) == 0xE800u;
    const bool isSfx = isBlSfx || isBlxSfx;
    if (!isSfx && (opcode & 0xFF00u) != 0x4700u) return false;
    bool isBlx = isSfx || (opcode & 0x0080u) != 0u;
    if (isBlx && cpu->arm7 && !isBlSfx) return false;

    const uint8_t rs = (uint8_t)((opcode >> 3) & 0xFu);
    const uint32_t brAddr = instrPC + (uint32_t)totalDelta;
    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const int16_t offPipe0 = (int16_t)offsetof(Interpreter, pipeline);
    const int16_t offPipe1 = (int16_t)(offsetof(Interpreter, pipeline) + 4);
    const int16_t offCpsr = (int16_t)offsetof(Interpreter, cpsr);
    const uint32_t offReadMap =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));

    (void)offCpsr;
    auto emitRet = [&](int cycles) {
        *p++ = JitPpc::li(JitPpc::R3, (int16_t)cycles);
        if (emitDynLink(p)) return;
        emitExitReturn(p, helperInBlock);
    };

    if (isSfx) {
        emitLoadGuestReg(p, JitPpc::R8, 14);
        *p++ = JitPpc::addi(JitPpc::R8, JitPpc::R8, (int16_t)((opcode & 0x7FFu) << 1));
        if (isBlSfx)
            *p++ = JitPpc::ori(JitPpc::R8, JitPpc::R8, 1u); // stay in Thumb
        else
            *p++ = JitPpc::rlwinm(JitPpc::R8, JitPpc::R8, 0, 0, 29); // BLX: ARM target, word aligned
    } else if (rs == 15)
        emitLoadImm32(p, JitPpc::R8, (brAddr + 4u) & ~3u); // Thumb BX PC reads aligned PC!
    else
        emitLoadGuestReg(p, JitPpc::R8, rs);
    if (isBlx) {
        emitLoadImm32(p, JitPpc::R5, (brAddr + 2u) | 1u);
        emitStoreGuestReg(p, JitPpc::R5, 14);
    }
#if NOODS_JIT_DYN_CACHE
    if (emitBxCacheTry(p, prefixCycles + 3)) return true;
#endif

    uint32_t *slowFix[6];
    uint8_t slowKind[6];
    int slowCnt = 0;
    auto fixSlow = [&](uint8_t k) {
        slowFix[slowCnt] = p++;
        slowKind[slowCnt] = k;
        slowCnt++;
    };

    *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R8, 0, 20, 30);
    *p++ = JitPpc::cmpwi(0, JitPpc::R10, 8);
    fixSlow(2);
    *p++ = JitPpc::cmplwi(0, JitPpc::R10, 0xFA0);
    fixSlow(3);

    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R8, 22, 10, 29); // (address >> 12) * 4
    // The Core and its inline page tables remain stable until JIT reset.
    emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)cpu->core + offReadMap);
    *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5);
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    fixSlow(0);

    {
        uint8_t cr = cpsrOrLoad(p, JitPpc::R9);
        emitInsertBit(p, cr, JitPpc::R8, 5, 0);
        commitCpsr(p, cr);
    }

    *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R8, 1u);
    uint32_t *bArmTarget = p++;

    // Thumb return target (most common case in Thumb!)
    *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 30);
    *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10);
    *p++ = JitPpc::lhbrx(JitPpc::R11, 0, JitPpc::R7);
    *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 2);
    *p++ = JitPpc::lhbrx(JitPpc::R12, 0, JitPpc::R7);
    *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
    *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
    *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
    *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 2);
    *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
    emitRet(prefixCycles + 3);

    // ARM return target
    *bArmTarget = JitPpc::beq((int16_t)((p - bArmTarget) * 4));
    *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 29);
    *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R9, 0, 20, 29);
    *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10);
    *p++ = JitPpc::lwbrx(JitPpc::R11, 0, JitPpc::R7);
    *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);
    *p++ = JitPpc::lwbrx(JitPpc::R12, 0, JitPpc::R7);
    *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
    *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
    *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
    *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 4);
    *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
    emitRet(prefixCycles + 3);

    uint32_t *slow = p;
    for (int i = 0; i < slowCnt; i++) {
        int16_t d = (int16_t)((slow - slowFix[i]) * 4);
        if (slowKind[i] == 0)
            *slowFix[i] = JitPpc::beq(d);
        else if (slowKind[i] == 2)
            *slowFix[i] = JitPpc::blt(d);
        else
            *slowFix[i] = JitPpc::bgt(d);
    }
    {
        uint8_t cr = cpsrOrLoad(p, JitPpc::R9);
        emitInsertBit(p, cr, JitPpc::R8, 5, 0);
        commitCpsr(p, cr);
    }
    emitFlushPinned(p);
    *p++ = JitPpc::stw(JitPpc::R8, JitPpc::R31, offR15);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    *p++ = JitPpc::li(JitPpc::R4, 0x0F); // bxReg with Rm = R15 already written to registersUsr[15]!
    emitLoadImm32(p, JitPpc::R12, (uint32_t)resolveArmHandler(0xE12FFF1Fu));
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctrl();
    emitReloadPinned(p);
    *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF);
    *p++ = JitPpc::mtlr(JitPpc::R0);
    emitRet(prefixCycles + 3);
    return true;
}

// Inline exit for an ARM LDR/LDRB/LDRH targeting PC (computed branch / dispatch table). Mirrors the
// interpreter's ldrOf / ldrbOf / ldrhOf: the load runs natively when its page is mapped, R15 receives the raw
// loaded word (after the word / ARM7-halfword misalign rotates), the THUMB bit is latched from bit 0 on ARM9,
// and the pipeline is refilled inline when the target page is mapped and stays clear of the page ends.
// Anything else (unmapped source page, THUMB target, guard zone) falls into the interpreter handler for the
// opcode, which performs the whole instruction. Cycles match the handlers: taken -> prefix + 5, not taken -> +1.
bool ArmPpcJit::emitPopPcTerminatorThumb(uint32_t *&p, Interpreter *cpu, uint16_t opcode, uint32_t instrPC,
                                         int32_t totalDelta, int32_t prefixCycles, bool helperInBlock)
{
    if (!isPcDestLoadTerminatorThumb(opcode)) return false;
    const uint16_t regMask = (uint16_t)(opcode & 0xFFu);
    int m = 1;
    for (int r = 0; r < 8; r++)
        if (regMask & (1u << r)) m++;

    const int16_t offR15 = (int16_t)((uintptr_t)&cpu->registersUsr[15] - (uintptr_t)cpu);
    const int16_t offPcDat = (int16_t)((uintptr_t)&cpu->pcData - (uintptr_t)cpu);
    const int16_t offPipe0 = (int16_t)((uintptr_t)&cpu->pipeline[0] - (uintptr_t)cpu);
    const int16_t offPipe1 = (int16_t)((uintptr_t)&cpu->pipeline[1] - (uintptr_t)cpu);
    const uint32_t offReadMap =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));
    const uint32_t r15Instr = instrPC + (uint32_t)totalDelta + 4u;

    uint32_t *slowFix[12];
    uint8_t slowKind[12];
    int slowCnt = 0;
    auto fixSlow = [&](uint8_t k) {
        slowKind[slowCnt] = k;
        slowFix[slowCnt++] = p++;
    };

    auto emitReturn = [&](int32_t cyc, bool skipDyn) {
        *p++ = JitPpc::li(JitPpc::R3, (int16_t)cyc);
        if (!skipDyn && emitDynLink(p)) return;
        emitExitReturn(p, helperInBlock);
    };

    // Load SP (R13) into R3, check word alignment & single 4 KB page
    emitLoadGuestReg(p, JitPpc::R3, 13);
    *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R3, 3u);
    fixSlow(1); // bne slow
    if (m > 1) {
        *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R3, (int16_t)(4 * (m - 1)));
        *p++ = JitPpc::xor_(JitPpc::R5, JitPpc::R3, JitPpc::R4);
        *p++ = JitPpc::srwi(JitPpc::R5, JitPpc::R5, 12);
        *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
        fixSlow(1); // bne slow
    }
    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R3, 22, 10, 29);
    emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)cpu->core + offReadMap);
    *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5);
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    fixSlow(0); // beq slow
    *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, 29);
    *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R7); // R7 = host ptr to word 0

    // Peek loaded PC (last word) BEFORE modifying any guest registers
    if (m > 1) {
        *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R7, (int16_t)(4 * (m - 1)));
        *p++ = JitPpc::lwbrx(JitPpc::R8, 0, JitPpc::R9);
    } else {
        *p++ = JitPpc::lwbrx(JitPpc::R8, 0, JitPpc::R7);
    }
    if (!cpu->arm7) {
        // ARM9: if bit 0 == 0, switching to ARM mode -> bail cleanly to interpreter
        *p++ = JitPpc::andi_rc(JitPpc::R10, JitPpc::R8, 1u);
        fixSlow(0); // beq slow
    }
    // Check Thumb target A = R8 & ~1 is mapped and clear of page ends
    *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 30);   // R9 = A
    *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R9, 0, 20, 30); // R10 = A & 0xFFE
    *p++ = JitPpc::cmpwi(0, JitPpc::R10, 4);
    fixSlow(2); // blt slow
    *p++ = JitPpc::cmplwi(0, JitPpc::R10, 0xFA0);
    fixSlow(3); // bgt slow
    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R9, 22, 10, 29);
    *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5); // R4 still holds readMap
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    fixSlow(0); // beq slow

    // Fast path committed: pop R0..R7, update SP, refill Thumb pipeline, dynLink!
    int slot = 0;
    for (int reg = 0; reg < 8; reg++) {
        if (!(regMask & (1u << reg))) continue;
        if (slot > 0) *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);
        *p++ = JitPpc::lwbrx(JitPpc::R8, 0, JitPpc::R7);
        emitStoreGuestReg(p, JitPpc::R8, (uint8_t)reg);
        slot++;
    }
    *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)(4 * m));
    emitStoreGuestReg(p, JitPpc::R3, 13);

    *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10);
    *p++ = JitPpc::lhbrx(JitPpc::R11, 0, JitPpc::R7);
    *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 2);
    *p++ = JitPpc::lhbrx(JitPpc::R12, 0, JitPpc::R7);
    *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
    *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
    *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
    *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 2);
    *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
    emitReturn(prefixCycles + m + 4, false);

    // Slow path: invoke interpreter popPcT handler cleanly
    uint32_t *slow = p;
    for (int i = 0; i < slowCnt; i++) {
        int16_t d = (int16_t)((slow - slowFix[i]) * 4);
        if (slowKind[i] == 0)
            *slowFix[i] = JitPpc::beq(d);
        else if (slowKind[i] == 1)
            *slowFix[i] = JitPpc::bne(d);
        else if (slowKind[i] == 2)
            *slowFix[i] = JitPpc::blt(d);
        else
            *slowFix[i] = JitPpc::bgt(d);
    }
    emitFlushPinned(p);
    emitLoadImm32(p, JitPpc::R5, r15Instr);
    *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, offR15);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, (uint32_t)opcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)resolveThumbHandler(opcode));
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctrl();
    if (prefixCycles != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)prefixCycles);
    *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF);
    *p++ = JitPpc::mtlr(JitPpc::R0);
    *p++ = JitPpc::lmw(JIT_SAVE_FIRST_REG, JitPpc::R1, JIT_SAVE_OFF);
    *p++ = JitPpc::addi(JitPpc::R1, JitPpc::R1, JIT_FRAME_SIZE);
    *p++ = JitPpc::blr();
    return true;
}

bool ArmPpcJit::emitPcDestLoadTerminatorArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, uint32_t instrPC,
                                            int32_t totalDelta, int32_t prefixCycles, bool helperInBlock)
{
    const uint8_t cond = (uint8_t)(opcode >> 28);
    if (cond == 0xFu) return false;
    if (!isPcDestLoadTerminatorArm(cpu->arm7, opcode)) return false;

    const bool isAddPcLsl = (opcode & 0x0FF0F070u) == 0x008FF000u && (opcode & 0xFu) != 15u;
    const bool isSubsPcLr4 = (!cpu->arm7 && opcode == 0xE25EF004u);
    const bool isBlockXfer = !isAddPcLsl && !isSubsPcLr4 && (opcode & 0x0E400000u) == 0x08000000u;
    const bool isLdmPc = isBlockXfer && (opcode & (1u << 20)) != 0u && (opcode & (1u << 15)) != 0u;
    const bool isCondPushPop = isBlockXfer && !isLdmPc;
    const uint32_t brAddr = instrPC + (uint32_t)totalDelta;
    const uint32_t r15Instr = brAddr + 8u;
    const int16_t offR15 = (int16_t)(offsetof(Interpreter, registersUsr) + 15 * 4);
    const int16_t offPcDat = (int16_t)offsetof(Interpreter, pcData);
    const int16_t offPipe0 = (int16_t)offsetof(Interpreter, pipeline);
    const int16_t offPipe1 = (int16_t)(offsetof(Interpreter, pipeline) + 4);
    const int16_t offCpsr = (int16_t)offsetof(Interpreter, cpsr);
    const uint32_t offReadMap =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));

    (void)offCpsr;
    auto emitReturn = [&](int cycles, bool addToR3) {
        if (addToR3) {
            if (cycles != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)cycles);
        } else {
            *p++ = JitPpc::li(JitPpc::R3, (int16_t)cycles);
        }
        if (emitDynLink(p)) return;
        emitExitReturn(p, helperInBlock);
    };

    // Forward branches into the interpreter-handler path (kind: 0 = beq, 1 = bne, 2 = blt, 3 = bgt)
    uint32_t *slowFix[10];
    uint8_t slowKind[10];
    int slowCount = 0;
    auto fixSlow = [&](uint8_t kind) {
        slowFix[slowCount] = p++;
        slowKind[slowCount] = kind;
        slowCount++;
    };

    uint32_t *bNotTaken = nullptr;
    uint8_t pcBi = 0;
    bool pcTrueWhenSet = true;
    if (cond != 0xEu) {
        uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
        *p++ = JitPpc::mtcrf(0x80u, cr);
        bool okCond = emitCondTest(p, cond, bNotTaken, pcBi, pcTrueWhenSet);
        assert(okCond);
        (void)okCond;
    }

    if (isSubsPcLr4) {
        emitFlushPinned(p);
        emitLoadImm32(p, JitPpc::R0, r15Instr);
        *p++ = JitPpc::stw(JitPpc::R0, JitPpc::R31, offR15);
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R4, opcode);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)resolveArmHandler(opcode));
        *p++ = JitPpc::mtctr(JitPpc::R12);
        *p++ = JitPpc::bctrl();
        emitReloadPinned(p);
        *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF);
        *p++ = JitPpc::mtlr(JitPpc::R0);
        // SUBS PC, LR, #4 restores CPSR from SPSR: exit to dispatcher if restored mode is
        // User (0x10) so MPU privilege checks apply; otherwise chain through s_dynStub.
        if (prefixCycles != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)prefixCycles);
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offCpsr);
        *p++ = JitPpc::rlwinm(JitPpc::R4, JitPpc::R4, 0, 27, 31);
        *p++ = JitPpc::cmpwi(0, JitPpc::R4, 0x10);
        uint32_t *bUserMode = p++;
        if (emitDynLink(p)) {
            *bUserMode = JitPpc::beq(0, (int16_t)((p - bUserMode) * 4));
            emitExitReturn(p, false);
        } else {
            *bUserMode = JitPpc::beq(0, (int16_t)((p - bUserMode) * 4));
            emitExitReturn(p, false);
        }
        return true;
    } else if (isAddPcLsl) {
        emitLoadGuestReg(p, JitPpc::R8, (uint8_t)(opcode & 0xFu));
        const uint8_t sh = (uint8_t)((opcode >> 7) & 0x1Fu);
        if (sh) *p++ = JitPpc::slwi(JitPpc::R8, JitPpc::R8, sh);
        emitLoadImm32(p, JitPpc::R9, r15Instr);
        *p++ = JitPpc::add(JitPpc::R8, JitPpc::R8, JitPpc::R9);
        // ARMv5 ADD pc does NOT interwork (no Thumb bit change); refill ARM pipeline
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 29);
        *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R9, 0, 20, 29);
        *p++ = JitPpc::cmpwi(0, JitPpc::R10, 8);
        fixSlow(2);
        *p++ = JitPpc::cmplwi(0, JitPpc::R10, 0xFA0);
        fixSlow(3);
        *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R9, 22, 10, 29);
        emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)cpu->core + offReadMap);
        *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        fixSlow(0);
        *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10);
        *p++ = JitPpc::lwbrx(JitPpc::R11, 0, JitPpc::R7);
        *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);
        *p++ = JitPpc::lwbrx(JitPpc::R12, 0, JitPpc::R7);
        *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 4);
        *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
        emitReturn(prefixCycles + 3, false);
    } else if (isCondPushPop) {
        // Set R15 to r15Instr before emitNativePushPop so slow path sees exact R15
        emitLoadImm32(p, JitPpc::R5, r15Instr);
        *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, offR15);
        int ppCycles = 0;
        if (!emitNativePushPop(p, cpu, (uint16_t)(opcode & 0xFFFFu), (opcode & (1u << 20)) != 0u, opcode, false,
                               ppCycles, (uint8_t)((opcode >> 16) & 0xFu), (opcode & (1u << 24)) != 0u,
                               (opcode & (1u << 23)) != 0u, (opcode & (1u << 21)) != 0u)) {
            return false;
        }
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offPcDat);
        if (totalDelta != 0) *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, (int16_t)totalDelta);
        if (!emitLinkTry(p, cpu, brAddr + 4u, false, prefixCycles + ppCycles, helperInBlock)) {
            *p++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, offPcDat);
            *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, -4);
            *p++ = JitPpc::lwbrx(JitPpc::R6, 0, JitPpc::R5);
            *p++ = JitPpc::lwbrx(JitPpc::R7, 0, JitPpc::R4);
            *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, offPipe0);
            *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPipe1);
            *p++ = JitPpc::li(JitPpc::R3, (int16_t)(prefixCycles + ppCycles));
            emitExitReturn(p, helperInBlock);
        }
    } else if (isLdmPc) {
        const uint16_t regMask = (uint16_t)(opcode & 0xFFFFu);
        const int m = __builtin_popcount((unsigned)regMask);
        const uint8_t rn = (uint8_t)((opcode >> 16) & 0xFu);
        const bool pre = (opcode & (1u << 24)) != 0;
        const bool up = (opcode & (1u << 23)) != 0;
        const bool wb = (opcode & (1u << 21)) != 0;
        int32_t startDelta, wbFromStart;
        if (up) {
            startDelta = pre ? 4 : 0;
            wbFromStart = pre ? (4 * (m - 1)) : (4 * m);
        } else {
            startDelta = pre ? (-4 * m) : (-4 * (m - 1));
            wbFromStart = pre ? 0 : -4;
        }
        emitLoadGuestReg(p, JitPpc::R3, rn);
        if (startDelta != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)startDelta);
        // Word-aligned and all m words within the same 4 KB page
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R3, 3u);
        fixSlow(1); // bne slow
        if (m > 1) {
            *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R3, (int16_t)(4 * (m - 1)));
            *p++ = JitPpc::xor_(JitPpc::R5, JitPpc::R3, JitPpc::R4);
            *p++ = JitPpc::srwi(JitPpc::R5, JitPpc::R5, 12);
            *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
            fixSlow(1); // bne slow
        }
        *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R3, 22, 10, 29);
        emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)cpu->core + offReadMap);
        *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        fixSlow(0); // beq slow
        *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, 29);
        *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R7); // R7 = host ptr to word 0
        // Peek loaded PC (last word) BEFORE modifying any guest registers!
        if (m > 1) {
            *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R7, (int16_t)(4 * (m - 1)));
            *p++ = JitPpc::lwbrx(JitPpc::R8, 0, JitPpc::R9);
        } else {
            *p++ = JitPpc::lwbrx(JitPpc::R8, 0, JitPpc::R7);
        }
        if (!cpu->arm7) {
            // If ARM9 target is THUMB (bit 0 == 1), bail cleanly to interpreter before dirtying regs
            *p++ = JitPpc::andi_rc(JitPpc::R10, JitPpc::R8, 1);
            fixSlow(1);
        }
        // Check ARM target A = R8 & ~3 is mapped and clear of page ends
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 29);   // R9 = A
        *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R9, 0, 20, 29); // R10 = A & 0xFFC
        *p++ = JitPpc::cmpwi(0, JitPpc::R10, 8);
        fixSlow(2);
        *p++ = JitPpc::cmplwi(0, JitPpc::R10, 0xFA0);
        fixSlow(3);
        *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R9, 22, 10, 29);
        *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5); // R4 still holds readMap!
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        fixSlow(0);

        // Fast path committed: pop R0..R14, writeback Rn, refill pipeline, and dynamically link!
        int slot = 0;
        for (int reg = 0; reg < 15; reg++) {
            if (!(regMask & (1u << reg))) continue;
            if (slot > 0) *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);
            *p++ = JitPpc::lwbrx(JitPpc::R8, 0, JitPpc::R7);
            emitStoreGuestReg(p, JitPpc::R8, (uint8_t)reg);
            slot++;
        }
        if (wb) {
            if (wbFromStart != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)wbFromStart);
            emitStoreGuestReg(p, JitPpc::R3, rn);
        }
        *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10);
        *p++ = JitPpc::lwbrx(JitPpc::R11, 0, JitPpc::R7);
        *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);
        *p++ = JitPpc::lwbrx(JitPpc::R12, 0, JitPpc::R7);
        *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 4);
        *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
        emitReturn(prefixCycles + m + 4, false);
    } else {
        const bool single = (opcode & 0x0C000000u) == 0x04000000u;
        const bool isByte = single && (opcode & (1u << 22)) != 0;
        const bool isHalf = !single;
        const bool pre = (opcode & (1u << 24)) != 0;
        const bool up = (opcode & (1u << 23)) != 0;
        const bool wb = ((opcode & (1u << 21)) != 0) || !pre;
        const bool immOff = single ? ((opcode & (1u << 25)) == 0) : ((opcode & (1u << 22)) != 0);
        const uint8_t rn = (uint8_t)((opcode >> 16) & 0xF);
        const uint8_t rm = (uint8_t)(opcode & 0xF);
        const uint8_t shift = single ? (uint8_t)((opcode >> 7) & 0x1F) : 0;
        const uint32_t imm = single ? (opcode & 0xFFFu) : (uint32_t)(((opcode >> 4) & 0xF0u) | (opcode & 0xFu));

        // Effective address in R3 (and writeback address in R28 if wb); PC-relative bases use compile-time PC
        if (rn == 15)
            emitLoadImm32(p, JitPpc::R3, r15Instr);
        else
            emitLoadGuestReg(p, JitPpc::R3, rn);
        if (pre) {
            if (immOff) {
                if (imm != 0) *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)(up ? (int32_t)imm : -(int32_t)imm));
            } else {
                emitLoadGuestReg(p, JitPpc::R4, rm);
                if (shift) *p++ = JitPpc::slwi(JitPpc::R4, JitPpc::R4, shift);
                if (up)
                    *p++ = JitPpc::add(JitPpc::R3, JitPpc::R3, JitPpc::R4);
                else
                    *p++ = JitPpc::subf(JitPpc::R3, JitPpc::R4, JitPpc::R3);
            }
            if (wb) *p++ = JitPpc::mr(JitPpc::R28, JitPpc::R3);
        } else {
            if (immOff) {
                *p++ = JitPpc::addi(JitPpc::R28, JitPpc::R3, (int16_t)(up ? (int32_t)imm : -(int32_t)imm));
            } else {
                emitLoadGuestReg(p, JitPpc::R4, rm);
                if (shift) *p++ = JitPpc::slwi(JitPpc::R4, JitPpc::R4, shift);
                if (up)
                    *p++ = JitPpc::add(JitPpc::R28, JitPpc::R3, JitPpc::R4);
                else
                    *p++ = JitPpc::subf(JitPpc::R28, JitPpc::R4, JitPpc::R3);
            }
        }

        // Mapped read of the loaded value into R8 (same page-map fast path as emitNativeLoadArm)
        *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R3, 22, 10, 29); // (address >> 12) * 4
        // The Core and its inline page tables remain stable until JIT reset.
        emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)cpu->core + offReadMap);
        *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        fixSlow(0);
        *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, (uint8_t)(isByte ? 31 : (isHalf ? 30 : 29)));
        if (isByte)
            *p++ = JitPpc::lbzx(JitPpc::R8, JitPpc::R6, JitPpc::R7);
        else if (isHalf)
            *p++ = JitPpc::lhbrx(JitPpc::R8, JitPpc::R6, JitPpc::R7);
        else
            *p++ = JitPpc::lwbrx(JitPpc::R8, JitPpc::R6, JitPpc::R7);
        if (!isByte) {
            // Misaligned rotates, exactly as the interpreter handlers apply them
            if (!isHalf)
                *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 27, 28); // (addr & 3) << 3
            else if (cpu->arm7)
                *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28); // (addr & 1) << 3
            if (!isHalf || cpu->arm7) {
                *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
                *p++ = JitPpc::rlwnm(JitPpc::R8, JitPpc::R8, JitPpc::R9, 0, 31);
            }
        }

        if (!cpu->arm7) {
            // Latch the THUMB bit from bit 0; a THUMB target needs the interpreter's 16-bit refill
            *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R8, 5, 5, 5);
            {
                uint8_t cr = cpsrOrLoad(p, JitPpc::R9);
                *p++ = JitPpc::rlwinm(cr, cr, 0, 27, 25); // clear T bit
                *p++ = JitPpc::or_(cr, cr, JitPpc::R10);
                commitCpsr(p, cr);
            }
            *p++ = JitPpc::andi_rc(JitPpc::R10, JitPpc::R8, 1);
            fixSlow(1);
        }

        // ARM target: A = value & ~3, refilled only while it stays clear of the mapped page ends
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R8, 0, 0, 29);   // A
        *p++ = JitPpc::rlwinm(JitPpc::R10, JitPpc::R9, 0, 20, 29); // A & 0xFFC
        *p++ = JitPpc::cmpwi(0, JitPpc::R10, 8);
        fixSlow(2);
        *p++ = JitPpc::cmplwi(0, JitPpc::R10, 0xFA0);
        fixSlow(3);
        *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R9, 22, 10, 29); // (address >> 12) * 4
        // The Core and its inline page tables remain stable until JIT reset.
        emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)cpu->core + offReadMap);
        *p++ = JitPpc::lwzx(JitPpc::R6, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        fixSlow(0);

        if (wb) emitStoreGuestReg(p, JitPpc::R28, rn); // pre/post-index writeback (fast path only)

        *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R10); // pointer to the word at A
        *p++ = JitPpc::lwbrx(JitPpc::R11, 0, JitPpc::R7);        // pipeline[0]
        *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);          // pcData
        *p++ = JitPpc::lwbrx(JitPpc::R12, 0, JitPpc::R7);        // pipeline[1]
        *p++ = JitPpc::stw(JitPpc::R11, JitPpc::R31, offPipe0);
        *p++ = JitPpc::stw(JitPpc::R12, JitPpc::R31, offPipe1);
        *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R9, JitPpc::R9, 4); // R15 = A + 4
        *p++ = JitPpc::stw(JitPpc::R9, JitPpc::R31, offR15);
        emitReturn(prefixCycles + 5, false);
    }

    // Slow path: the interpreter handler performs the whole instruction (load, R15, THUMB bit, refill)
    uint32_t *slow = p;
    emitFlushPinned(p);
    emitLoadImm32(p, JitPpc::R0, r15Instr);
    *p++ = JitPpc::stw(JitPpc::R0, JitPpc::R31, offR15);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, opcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)resolveArmHandler(opcode));
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctrl();
    emitReloadPinned(p);
    *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF); // bctrl clobbered LR
    *p++ = JitPpc::mtlr(JitPpc::R0);
    emitReturn(prefixCycles, true); // R3 = handler cycles (5)

    if (bNotTaken) {
        *bNotTaken = JitPpc::bc(pcTrueWhenSet ? 4u : 12u, pcBi, (int16_t)((p - bNotTaken) * 4));
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offPcDat);
        if (totalDelta != 0) *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, (int16_t)totalDelta);
        if (!emitLinkTry(p, cpu, brAddr + 4u, false, prefixCycles + 1, helperInBlock)) {
            emitLoadImm32(p, JitPpc::R5, r15Instr);
            *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R31, offR15);
            *p++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, offPcDat);
            *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, -4);
            *p++ = JitPpc::lwbrx(JitPpc::R6, 0, JitPpc::R5);
            *p++ = JitPpc::lwbrx(JitPpc::R7, 0, JitPpc::R4);
            *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, offPipe0);
            *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPipe1);
            emitReturn(prefixCycles + 1, false);
        }
    }

    for (int i = 0; i < slowCount; i++) {
        const int16_t d = (int16_t)((slow - slowFix[i]) * 4);
        switch (slowKind[i]) {
        case 0:
            *slowFix[i] = JitPpc::beq(d);
            break;
        case 1:
            *slowFix[i] = JitPpc::bne(d);
            break;
        case 2:
            *slowFix[i] = JitPpc::blt(d);
            break;
        default:
            *slowFix[i] = JitPpc::bgt(d);
            break;
        }
    }
    return true;
}

bool ArmPpcJit::canUseRamFastPath(Interpreter *cpu)
{
#if NOODS_RAM_FAST && NOODS_JIT_REGCACHE
    if (cpu->arm7) return false;
    Core *c = cpu->core;
    if (c->gbaMode || c->dsiMode || !c->memory.ram) return false;
    const Cp15 &cp = c->cp15;
    if (cp.mpuRestricted && (!cp.mpuFastPriv || !cpu->isPrivileged())) return false;
    if (cp.itcmSize > 0x02000000u) return false;
    if ((cp.dtcmCanRead || cp.dtcmCanWrite) && cp.dtcmSize > 0u) {
        const uint64_t lo = cp.dtcmAddr;
        const uint64_t hi = lo + cp.dtcmSize;
        if (lo < 0x02400000ull && hi > 0x02000000ull) return false;
    }
    return true;
#else
    (void)cpu;
    return false;
#endif
}

bool ArmPpcJit::emitNativeLoadThumb(uint32_t *&p, Interpreter *cpu, uint16_t opcode, int &outCycles)
{
    const uint32_t offTblOff =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));

    // Opt 2A: PC-relative literal pool LDR Rd, [PC, #imm8<<2] (compile-time constant page slot)
    if ((opcode & 0xF800u) == 0x4800u) {
        uint8_t rd = (uint8_t)((opcode >> 8) & 7u);
        uint32_t addr = (s_emitInstrR15 & ~3u) + ((opcode & 0xFFu) << 2);
        if (canUseRamFastPath(cpu) && (addr & 0xFFC00000u) == 0x02000000u) {
            s_ramFastCompiled = true;
            uint32_t hostAddr = (uint32_t)(uintptr_t)&cpu->core->memory.ram[addr & 0x3FFFFFu];
            uint8_t dst = regOrScratch(rd, JitPpc::R8);
            emitLoadImm32(p, JitPpc::R4, hostAddr);
            *p++ = JitPpc::lwbrx(dst, 0, JitPpc::R4);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        uint32_t slotAddr = (uint32_t)(uintptr_t)cpu->core + offTblOff + ((addr >> 12) << 2);
        int16_t sLo = (int16_t)(slotAddr & 0xFFFFu);
        uint16_t sHi = (uint16_t)((slotAddr - (uint32_t)(int32_t)sLo) >> 16);
        uint32_t pageOff = addr & 0xFFCu;

        *p++ = JitPpc::lis(JitPpc::R4, (int16_t)sHi);
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, sLo);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *bSlow = p++;

        uint8_t dst = regOrScratch(rd, JitPpc::R8);
        if (pageOff == 0) {
            *p++ = JitPpc::lwbrx(dst, 0, JitPpc::R6);
        } else {
            *p++ = JitPpc::li(JitPpc::R7, (int16_t)pageOff);
            *p++ = JitPpc::lwbrx(dst, JitPpc::R6, JitPpc::R7);
        }
        commitGuestReg(p, rd, dst);
        uint32_t *bOver = p++;

        uint32_t *slow = p;
        uint32_t *fastJumps[2];
        int fastJumpCnt = 0;
#if NOODS_V130_JIT
        emitLoadImm32(p, JitPpc::R3, addr);
        if (!cpu->arm7) emitLoadTimeShift(p);
        uint32_t *ioStub = cpu->arm7 ? s_ioReadWord7 : s_ioReadWord9;
        *p = JitPpc::bl((int32_t)((ioStub - p) * 4));
        ++p;
        *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
        uint32_t *miss = p++;
        emitStoreGuestReg(p, JitPpc::R8, rd);
        fastJumps[fastJumpCnt++] = p++;
        *miss = JitPpc::beq((int16_t)((p - miss) * 4));
#endif
        uintptr_t helper = resolveThumbHandler(opcode);
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R4, opcode);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
        emitSlowCall(p);
        uint32_t *invAll = p;
        emitInvalidateAllHoist(p);

        uint32_t *join = p;
        *bSlow = JitPpc::beq((int16_t)((slow - bSlow) * 4));
        *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
        for (int i = 0; i < fastJumpCnt; i++)
            *fastJumps[i] = JitPpc::b((int32_t)((invAll - fastJumps[i]) * 4));

        outCycles = cpu->arm7 ? 3 : 1;
        return true;
    }

    bool isByte = false, isHalf = false, isSigned = false;
    uint8_t rd = 0;
    uint32_t *bHoistDone = nullptr;

    uint32_t *hotJoinHoist = nullptr;
    uint32_t *savedHotP = nullptr;
    // Opt 2B: Multi-base hoisted fast path for Thumb SP/imm loads
    if ((opcode & 0xF000u) != 0x5000u) {
        uint8_t hBase = 0, hSz = 0, hRd = 0;
        int32_t hOff = 0;
        bool hSt = false;
        if (decodeHoistMemOp(true, cpu->arm7, opcode, hBase, hOff, hSz, hSt, hRd) && !hSt) {
            int hSlot = findHoistSlot(hBase, hOff, hSz, false);
            if (hSlot >= 0) {
                const uint8_t hReg = s_hoist[hSlot].ppcReg;
                *p++ = JitPpc::cmpwi(0, hReg, 0);
                uint32_t *bHoistMiss = p++;
                uint8_t dst = regOrScratch(hRd, JitPpc::R8);
                int32_t disp = hOff - s_hoist[hSlot].spanLo;
                if (hSz == 1) {
                    *p++ = JitPpc::lbz(dst, hReg, (int16_t)disp);
                } else if (hSz == 2) {
                    if (disp == 0)
                        *p++ = JitPpc::lhbrx(dst, 0, hReg);
                    else {
                        *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                        *p++ = JitPpc::lhbrx(dst, hReg, JitPpc::R7);
                    }
                } else {
                    if (disp == 0)
                        *p++ = JitPpc::lwbrx(dst, 0, hReg);
                    else {
                        *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                        *p++ = JitPpc::lwbrx(dst, hReg, JitPpc::R7);
                    }
                }
                commitGuestReg(p, hRd, dst);
                if (canUseColdBuf(160)) {
                    hotJoinHoist = p;
                    savedHotP = p;
                    s_coldBranches[s_coldBranchCnt++] = {bHoistMiss, (uint32_t)(s_coldP - s_coldBuf), 0};
                    p = s_coldP;
                } else {
                    bHoistDone = p++;
                    *bHoistMiss = JitPpc::beq((int16_t)((p - bHoistMiss) * 4));
                }
            }
        }
    }

    if ((opcode & 0xF800u) == 0x9800u) { // LDR Rd, [SP, #imm8<<2]
        rd = (uint8_t)((opcode >> 8) & 7u);
        uint32_t off = (opcode & 0xFFu) << 2;
        uint8_t spR = regOrLoad(p, 13, JitPpc::R3);
        if (off)
            *p++ = JitPpc::addi(JitPpc::R3, spR, (int16_t)off);
        else if (spR != JitPpc::R3)
            *p++ = JitPpc::mr(JitPpc::R3, spR);
    } else if ((opcode & 0xF000u) == 0x5000u) { // Reg offset
        rd = (uint8_t)(opcode & 7u);
        uint8_t rb = (uint8_t)((opcode >> 3) & 7u);
        uint8_t ro = (uint8_t)((opcode >> 6) & 7u);
        uint8_t sub = (uint8_t)((opcode >> 9) & 7u);
        if (sub == 3) {
            isByte = true;
            isSigned = true;
        } // LDSB
        else if (sub == 5) {
            isHalf = true;
        } // LDRH
        else if (sub == 6) {
            isByte = true;
        } // LDRB
        else if (sub == 7) {
            isHalf = true;
            isSigned = true;
        } // LDSH
        uint8_t bR = regOrLoad(p, rb, JitPpc::R3);
        uint8_t oR = regOrLoad(p, ro, JitPpc::R4);
        *p++ = JitPpc::add(JitPpc::R3, bR, oR);
    } else {
        rd = (uint8_t)(opcode & 7u);
        uint8_t rb = (uint8_t)((opcode >> 3) & 7u);
        uint32_t imm5 = (opcode >> 6) & 0x1Fu;
        if ((opcode & 0xF800u) == 0x7800u) {
            isByte = true;
        } else if ((opcode & 0xF800u) == 0x8800u) {
            isHalf = true;
            imm5 <<= 1;
        } else {
            imm5 <<= 2;
        }
        uint8_t bR = regOrLoad(p, rb, JitPpc::R3);
        if (imm5)
            *p++ = JitPpc::addi(JitPpc::R3, bR, (int16_t)imm5);
        else if (bR != JitPpc::R3)
            *p++ = JitPpc::mr(JitPpc::R3, bR);
    }

    uint32_t *fastJumps[6];
    int fastJumpCnt = 0;
#if !NOODS_V130_JIT
    if (isHalf && !isSigned) {
        emitGuardedPollHalfLoad(p, cpu, rd, &ArmPpcJit::emitStoreGuestReg, fastJumps, fastJumpCnt);
    }
#endif

    if (!savedHotP && !bHoistDone && canUseRamFastPath(cpu)) {
        s_ramFastCompiled = true;
        *p++ = JitPpc::xoris(JitPpc::R4, JitPpc::R3, 0x0200u);
        const uint8_t mb = isByte ? 0u : (isHalf ? 31u : 30u);
        *p++ = JitPpc::rlwinm(JitPpc::R0, JitPpc::R4, 0, mb, 9, true);
        uint32_t *bRamMiss = p++;
        uint8_t rDst = regOrScratch(rd, JitPpc::R8);
        if (isByte) {
            *p++ = JitPpc::lbzx(rDst, JitPpc::R19, JitPpc::R4);
            if (isSigned) *p++ = JitPpc::extsb(rDst, rDst);
        } else if (isHalf) {
            *p++ = JitPpc::lhbrx(rDst, JitPpc::R19, JitPpc::R4);
            if (isSigned) *p++ = JitPpc::extsh(rDst, rDst);
        } else {
            *p++ = JitPpc::lwbrx(rDst, JitPpc::R19, JitPpc::R4);
        }
        commitGuestReg(p, rd, rDst);
        if (canUseColdBuf(192)) {
            hotJoinHoist = p;
            savedHotP = p;
            s_coldBranches[s_coldBranchCnt++] = {bRamMiss, (uint32_t)(s_coldP - s_coldBuf), 1};
            p = s_coldP;
        } else {
            bHoistDone = p++;
            *bRamMiss = JitPpc::bne((int16_t)((p - bRamMiss) * 4));
        }
    }

    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R3, 22, 10, 29); // (address >> 12) * 4
    // The Core and its inline page tables remain stable until JIT reset.
    emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + offTblOff);
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    uint32_t *bSlow = p++;

    *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, (uint8_t)(isByte ? 31 : (isHalf ? 30 : 29)));
    uint8_t dst = regOrScratch(rd, JitPpc::R8);
    if (isByte) {
        *p++ = JitPpc::lbzx(dst, JitPpc::R6, JitPpc::R7);
        if (isSigned) *p++ = JitPpc::extsb(dst, dst);
    } else if (isHalf) {
        *p++ = JitPpc::lhbrx(dst, JitPpc::R6, JitPpc::R7);
        if (isSigned) {
            *p++ = JitPpc::extsh(dst, dst);
            if (cpu->arm7) {
                *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
                *p++ = JitPpc::sraw(dst, dst, JitPpc::R9);
            }
        } else if (cpu->arm7) {
            *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
            *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
            *p++ = JitPpc::rlwnm(dst, dst, JitPpc::R9, 0, 31);
        }
    } else {
        *p++ = JitPpc::lwbrx(dst, JitPpc::R6, JitPpc::R7);
        *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 27, 28);
        *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
        *p++ = JitPpc::rlwnm(dst, dst, JitPpc::R9, 0, 31);
    }
    commitGuestReg(p, rd, dst);
    const bool coldSlowOnly = (!savedHotP && canUseColdBuf(128));
    uint32_t *bOver = nullptr;
    uint32_t *hotJoinSlow = nullptr;
    if (coldSlowOnly) {
        hotJoinSlow = p;
        s_coldBranches[s_coldBranchCnt++] = {bSlow, (uint32_t)(s_coldP - s_coldBuf), 0};
        p = s_coldP;
    } else {
        bOver = p++;
    }

    uint32_t *slow = p;
#if NOODS_V130_JIT
    if (isHalf && !isSigned) {
        emitGuardedPollHalfLoad(p, cpu, rd, &ArmPpcJit::emitStoreGuestReg, fastJumps, fastJumpCnt);
    } else if (!isByte && !isHalf) {
        if (!cpu->arm7) emitLoadTimeShift(p);
        uint32_t *ioStub = cpu->arm7 ? s_ioReadWord7 : s_ioReadWord9;
        emitBlTracked(p, ioStub);
        *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
        uint32_t *miss = p++;
        emitStoreGuestReg(p, JitPpc::R8, rd);
        fastJumps[fastJumpCnt++] = p++;
        *miss = JitPpc::beq((int16_t)((p - miss) * 4));
    }
#endif
    uintptr_t helper = resolveThumbHandler(opcode);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, opcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
    emitSlowCall(p); // v1.121: shared trampoline (R12 = helper)
    uint32_t *invAll = p;
    emitInvalidateAllHoist(p);

    uint32_t *join = p;
    if (bHoistDone) *bHoistDone = JitPpc::b((int32_t)((join - bHoistDone) * 4));
    if (!coldSlowOnly) *bSlow = JitPpc::beq((int16_t)((slow - bSlow) * 4));
    if (bOver) *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
    for (int i = 0; i < fastJumpCnt; i++)
        *fastJumps[i] = JitPpc::b((int32_t)((invAll - fastJumps[i]) * 4));
    if (savedHotP) {
        emitColdJumpBack(p, hotJoinHoist);
        s_coldP = p;
        p = savedHotP;
    } else if (coldSlowOnly) {
        emitColdJumpBack(p, hotJoinSlow);
        s_coldP = p;
        p = hotJoinSlow;
    }

    outCycles = cpu->arm7 ? 3 : 1;
    return true;
}

bool ArmPpcJit::emitNativeStoreThumb(uint32_t *&p, Interpreter *cpu, uint16_t opcode, int &outCycles)
{
    bool isByte = false, isHalf = false;
    uint8_t rd = 0;
    uint32_t *bHoistDone = nullptr;

    uint32_t *hotJoinHoist = nullptr;
    uint32_t *savedHotP = nullptr;
    // Opt 2B: Multi-base hoisted fast path for Thumb SP/imm stores (zero SMC/page lookup!)
    if ((opcode & 0xF000u) != 0x5000u) {
        uint8_t hBase = 0, hSz = 0, hRd = 0;
        int32_t hOff = 0;
        bool hSt = false;
        if (decodeHoistMemOp(true, cpu->arm7, opcode, hBase, hOff, hSz, hSt, hRd) && hSt) {
            int hSlot = findHoistSlot(hBase, hOff, hSz, true);
            if (hSlot >= 0) {
                const uint8_t hReg = s_hoist[hSlot].ppcReg;
                uint8_t valR = regOrLoad(p, hRd, JitPpc::R8);
                *p++ = JitPpc::cmpwi(0, hReg, 0);
                uint32_t *bHoistMiss = p++;
                int32_t disp = hOff - s_hoist[hSlot].spanLo;
                if (hSz == 1) {
                    *p++ = JitPpc::stb(valR, hReg, (int16_t)disp);
                } else if (hSz == 2) {
                    if (disp == 0)
                        *p++ = JitPpc::sthbrx(valR, 0, hReg);
                    else {
                        *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                        *p++ = JitPpc::sthbrx(valR, hReg, JitPpc::R7);
                    }
                } else {
                    if (disp == 0)
                        *p++ = JitPpc::stwbrx(valR, 0, hReg);
                    else {
                        *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                        *p++ = JitPpc::stwbrx(valR, hReg, JitPpc::R7);
                    }
                }
                if (canUseColdBuf(160)) {
                    hotJoinHoist = p;
                    savedHotP = p;
                    s_coldBranches[s_coldBranchCnt++] = {bHoistMiss, (uint32_t)(s_coldP - s_coldBuf), 0};
                    p = s_coldP;
                } else {
                    bHoistDone = p++;
                    *bHoistMiss = JitPpc::beq((int16_t)((p - bHoistMiss) * 4));
                }
            }
        }
    }

    if ((opcode & 0xF800u) == 0x9000u) { // STR Rd, [SP, #imm8<<2]
        rd = (uint8_t)((opcode >> 8) & 7u);
        uint32_t off = (opcode & 0xFFu) << 2;
        uint8_t spR = regOrLoad(p, 13, JitPpc::R3);
        if (off)
            *p++ = JitPpc::addi(JitPpc::R3, spR, (int16_t)off);
        else if (spR != JitPpc::R3)
            *p++ = JitPpc::mr(JitPpc::R3, spR);
    } else if ((opcode & 0xF000u) == 0x5000u) { // STR/STRH/STRB Rd, [Rb, Ro]
        rd = (uint8_t)(opcode & 7u);
        uint8_t rb = (uint8_t)((opcode >> 3) & 7u);
        uint8_t ro = (uint8_t)((opcode >> 6) & 7u);
        uint8_t sub = (uint8_t)((opcode >> 9) & 7u);
        if (sub == 1)
            isHalf = true;
        else if (sub == 2)
            isByte = true;
        uint8_t bR = regOrLoad(p, rb, JitPpc::R3);
        uint8_t oR = regOrLoad(p, ro, JitPpc::R4);
        *p++ = JitPpc::add(JitPpc::R3, bR, oR);
    } else {
        rd = (uint8_t)(opcode & 7u);
        uint8_t rb = (uint8_t)((opcode >> 3) & 7u);
        uint32_t imm5 = (opcode >> 6) & 0x1Fu;
        if ((opcode & 0xF800u) == 0x7000u) {
            isByte = true;
        } else if ((opcode & 0xF800u) == 0x8000u) {
            isHalf = true;
            imm5 <<= 1;
        } else {
            imm5 <<= 2;
        }
        uint8_t bR = regOrLoad(p, rb, JitPpc::R3);
        if (imm5)
            *p++ = JitPpc::addi(JitPpc::R3, bR, (int16_t)imm5);
        else if (bR != JitPpc::R3)
            *p++ = JitPpc::mr(JitPpc::R3, bR);
    }
    uint8_t valR = regOrLoad(p, rd, JitPpc::R8);

    const uint32_t wmTblOff =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, writeMap7) : offsetof(Memory, writeMap9A)));
    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R3, 22, 10, 29); // (address >> 12) * 4
    // The Core and its inline page tables remain stable until JIT reset.
    emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + wmTblOff);
    *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R6, 1u); // page-tagged zero-cost SMC bit
    uint32_t *bSmcTag = p++;
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    uint32_t *bSlow = p++;

    uint32_t *doStore = p;
    *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, (uint8_t)(isByte ? 31 : (isHalf ? 30 : 29)));
    if (isByte)
        *p++ = JitPpc::stbx(valR, JitPpc::R6, JitPpc::R7);
    else if (isHalf)
        *p++ = JitPpc::sthbrx(valR, JitPpc::R6, JitPpc::R7);
    else
        *p++ = JitPpc::stwbrx(valR, JitPpc::R6, JitPpc::R7);
    const bool coldSlowOnly = (!savedHotP && canUseColdBuf(128));
    uint32_t *bOver = nullptr;
    uint32_t *hotJoinSlow = nullptr;
    if (coldSlowOnly) {
        hotJoinSlow = p;
        s_coldBranches[s_coldBranchCnt++] = {bSmcTag, (uint32_t)(s_coldP - s_coldBuf), 1};
        p = s_coldP;
    } else {
        bOver = p++;
    }

    uint32_t *smcCheck = p;
    emitBlTracked(p, s_smcCheck);
    uint32_t *bBusy = p++;
    *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R6, 0, 0, 30); // strip bit 0
    if (coldSlowOnly) {
        emitColdJumpBack(p, doStore);
    } else {
        *p = JitPpc::b((int32_t)((doStore - p) * 4));
        ++p;
    }

    uint32_t *slow = p;
    if (coldSlowOnly) {
        s_coldBranches[s_coldBranchCnt++] = {bSlow, (uint32_t)(slow - s_coldBuf), 0};
    }
    uint32_t *ioHitJump = nullptr;
#if NOODS_V130_JIT
    if (!isByte) {
        if (!cpu->arm7 && !isHalf) {
            if (valR != JitPpc::R8) *p++ = JitPpc::mr(JitPpc::R8, valR);
            emitLoadTimeShift(p);
            emitBlTracked(p, s_ioWriteWord9);
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            uint32_t *miss = p++;
            ioHitJump = p++;
            *miss = JitPpc::beq((int16_t)((p - miss) * 4));
        } else if (!cpu->arm7 && isHalf) {
            if (valR != JitPpc::R8) *p++ = JitPpc::mr(JitPpc::R8, valR);
            emitLoadTimeShift(p);
            emitBlTracked(p, s_ioWriteHalf9);
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            uint32_t *miss = p++;
            ioHitJump = p++;
            *miss = JitPpc::beq((int16_t)((p - miss) * 4));
        } else if (cpu->arm7 && !isHalf) {
            if (valR != JitPpc::R8) *p++ = JitPpc::mr(JitPpc::R8, valR);
            emitBlTracked(p, s_ioWriteWord7);
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            uint32_t *miss = p++;
            ioHitJump = p++;
            *miss = JitPpc::beq((int16_t)((p - miss) * 4));
        }
    }
#endif
    uintptr_t helper = resolveThumbHandler(opcode);
    if (NOODS_STORE_WORD9 && !cpu->arm7 && !isByte && !isHalf) {
        // v1.117: R3 = address, valR = value (s_smcCheck preserves R8 and R20..R27)
        *p++ = JitPpc::mr(JitPpc::R4, JitPpc::R3);
        *p++ = JitPpc::mr(JitPpc::R5, valR);
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&ArmPpcJit::storeWord9);
    } else {
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R4, opcode);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
    }
    emitSlowCall(p); // v1.121: shared trampoline (R12 = helper)
    // An MMIO leaf hit lands here too: the leaves use R10 as scratch, and R10 is hoist slot 0's host
    // pointer, so skipping the invalidate lets the next hoisted access write through a stale pointer.
    uint32_t *invAll = p;
    emitInvalidateAllHoist(p);

    uint32_t *join = p;
    if (bHoistDone) *bHoistDone = JitPpc::b((int32_t)((join - bHoistDone) * 4));
    if (!coldSlowOnly) *bSmcTag = JitPpc::bne((int16_t)((smcCheck - bSmcTag) * 4));
    *bBusy = JitPpc::bne((int16_t)((slow - bBusy) * 4));
    if (!coldSlowOnly) *bSlow = JitPpc::beq((int16_t)((slow - bSlow) * 4));
    if (bOver) *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
    if (ioHitJump) *ioHitJump = JitPpc::b((int32_t)((invAll - ioHitJump) * 4));
    if (savedHotP) {
        emitColdJumpBack(p, hotJoinHoist);
        s_coldP = p;
        p = savedHotP;
    } else if (coldSlowOnly) {
        emitColdJumpBack(p, hotJoinSlow);
        s_coldP = p;
        p = hotJoinSlow;
    }

    outCycles = cpu->arm7 ? 2 : 1;
    return true;
}

bool ArmPpcJit::emitNativePushPop(uint32_t *&p, Interpreter *cpu, uint16_t regMask, bool isLoad, uint32_t rawOpcode,
                                  bool isThumb, int &outCycles, uint8_t baseReg, bool pre, bool up, bool writeback,
                                  bool userBank)
{
    int m = __builtin_popcount((unsigned)regMask);
    if (m <= 0) return false;

    uint32_t *slowFix[6];
    int slowCnt = 0;

    // Compute lowest accessed address (startAddr = base + startDelta) and writeback offset from startAddr.
    int32_t startDelta, wbFromStart;
    if (up) {
        startDelta = pre ? 4 : 0;
        wbFromStart = pre ? (4 * (m - 1)) : (4 * m);
    } else {
        startDelta = pre ? (-4 * m) : (-4 * (m - 1));
        wbFromStart = pre ? 0 : -4;
    }

    uint8_t baseIn = regOrLoad(p, baseReg, JitPpc::R3);
    const bool directSingleBase =
        (m == 1 && !userBank && startDelta == 0 && !(isLoad && writeback && (regMask & (1u << baseReg))));
    uint8_t addrReg = JitPpc::R3;
    if (directSingleBase) {
        addrReg = baseIn;
    } else if (startDelta != 0) {
        *p++ = JitPpc::addi(JitPpc::R3, baseIn, (int16_t)startDelta);
    } else if (baseIn != JitPpc::R3) {
        *p++ = JitPpc::mr(JitPpc::R3, baseIn);
    }
    if (userBank) {
        s_regCache.emitFlushDirty(p);
        emitFlushPinned(p);
    }
    // Require word alignment & all m words inside the same 2 KB codeLineBits / 4 KB page window!
    *p++ = JitPpc::andi_rc(JitPpc::R0, addrReg, 3u);
    slowFix[slowCnt++] = p++; // bne slow
    if (m > 1) {
        *p++ = JitPpc::addi(JitPpc::R4, addrReg, (int16_t)(4 * (m - 1)));
        *p++ = JitPpc::xor_(JitPpc::R5, addrReg, JitPpc::R4);
        *p++ = JitPpc::srwi(JitPpc::R5, JitPpc::R5, 11);
        *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
        slowFix[slowCnt++] = p++; // bne slow
    }
    const uint32_t tblOff =
        (uint32_t)(offsetof(Core, memory) +
                   (isLoad ? (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A))
                           : (cpu->arm7 ? offsetof(Memory, writeMap7) : offsetof(Memory, writeMap9A))));
    *p++ = JitPpc::rlwinm(JitPpc::R5, addrReg, 22, 10, 29); // (address >> 12) * 4
    emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + tblOff);
    if (!isLoad) {
        *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R6, 1u);
        slowFix[slowCnt++] = p++; // bne slow (rare: STM into code page)
    }
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    uint32_t *bNull = p++;

    // R7 = page offset (m==1 uses hardware R6+R7 indexing; m>1 materializes host pointer R6+R7)
    *p++ = JitPpc::rlwinm(JitPpc::R7, addrReg, 0, 20, 29);
    const bool indexedSingle = (m == 1 && !userBank);
    if (!indexedSingle) {
        *p++ = JitPpc::add(JitPpc::R7, JitPpc::R6, JitPpc::R7);
    }

    const int16_t offRegUsr = (int16_t)offsetof(Interpreter, registersUsr);
    int slot = 0;
    for (int reg = 0; reg < 15; reg++) {
        if (!(regMask & (1u << reg))) continue;
        if (slot > 0) *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R7, 4);
        if (userBank) {
            if (isLoad) {
                *p++ = JitPpc::lwbrx(JitPpc::R8, 0, JitPpc::R7);
                *p++ = JitPpc::stw(JitPpc::R8, JitPpc::R31, (int16_t)(offRegUsr + reg * 4));
            } else {
                *p++ = JitPpc::lwz(JitPpc::R8, JitPpc::R31, (int16_t)(offRegUsr + reg * 4));
                *p++ = JitPpc::stwbrx(JitPpc::R8, 0, JitPpc::R7);
            }
        } else if (isLoad) {
            uint8_t dst = regOrScratch((uint8_t)reg, JitPpc::R8);
            *p++ = JitPpc::lwbrx(dst, indexedSingle ? JitPpc::R6 : 0, JitPpc::R7);
            commitGuestReg(p, (uint8_t)reg, dst);
        } else {
            uint8_t src = regOrLoad(p, (uint8_t)reg, JitPpc::R8);
            *p++ = JitPpc::stwbrx(src, indexedSingle ? JitPpc::R6 : 0, JitPpc::R7);
        }
        slot++;
    }
    if (writeback) {
        uint8_t baseDst = regOrScratch(baseReg, JitPpc::R3);
        if (wbFromStart != 0) {
            *p++ = JitPpc::addi(baseDst, addrReg, (int16_t)wbFromStart);
        } else if (baseDst != addrReg) {
            *p++ = JitPpc::mr(baseDst, addrReg);
        }
        commitGuestReg(p, baseReg, baseDst);
    }
    const bool coldSlowPP = (!userBank && canUseColdBuf(160) && s_coldBranchCnt + slowCnt + 2 <= MAX_COLD_BRANCHES);
    uint32_t *bOver = nullptr;
    uint32_t *hotJoinPP = nullptr;
    if (coldSlowPP) {
        hotJoinPP = p;
        uint32_t coldOff = (uint32_t)(s_coldP - s_coldBuf);
        for (int i = 0; i < slowCnt; i++)
            s_coldBranches[s_coldBranchCnt++] = {slowFix[i], coldOff, 1};
        s_coldBranches[s_coldBranchCnt++] = {bNull, coldOff, 0};
        p = s_coldP;
    } else {
        bOver = p++;
    }

    // Slow path: invoke exact original interpreter handler
    uint32_t *slow = p;
    uint32_t *cpFastJump = nullptr;
    uint32_t *ieIfFastJump = nullptr;
    if (!userBank && !cpu->arm7 && !writeback && !pre && up && (m == 4 || m == 2)) {
        if (isLoad && m == 2) {
            // OS_IrqHandler: LDMIA r12, {r1, r2} from 0x04000210 (IE + IF)
            emitLoadImm32(p, JitPpc::R4, 0x04000210u);
            *p++ = JitPpc::cmplw(0, JitPpc::R3, JitPpc::R4);
            uint32_t *bNotIeIf = p++;
            const int16_t ieIfOffs[2] = {(int16_t)offsetof(Interpreter, ie), (int16_t)offsetof(Interpreter, irf)};
            int k = 0;
            for (int reg = 0; reg < 15; reg++) {
                if (!(regMask & (1u << reg))) continue;
                uint8_t dst = regOrScratch((uint8_t)reg, JitPpc::R8);
                *p++ = JitPpc::lwz(dst, JitPpc::R31, ieIfOffs[k++]);
                commitGuestReg(p, (uint8_t)reg, dst);
            }
            ieIfFastJump = p++;
            *bNotIeIf = JitPpc::bne((int16_t)((p - bNotIeIf) * 4));
        }
        const uint32_t targetIo = (m == 4) ? 0x04000290u : 0x040002B8u;
        emitLoadImm32(p, JitPpc::R4, targetIo);
        *p++ = JitPpc::cmplw(0, JitPpc::R3, JitPpc::R4);
        uint32_t *bNotCp = p++;
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, core));
        emitLoadImm32(p, JitPpc::R5, (uint32_t)offsetof(Core, divSqrt));
        *p++ = JitPpc::add(JitPpc::R4, JitPpc::R4, JitPpc::R5);
        // Big-endian PowerPC: low 32-bit word is at +4, high 32-bit word is at +0
        const int16_t offs4[4] = {
            (int16_t)(offsetof(DivSqrt, divNumer) + 4), (int16_t)(offsetof(DivSqrt, divNumer) + 0),
            (int16_t)(offsetof(DivSqrt, divDenom) + 4), (int16_t)(offsetof(DivSqrt, divDenom) + 0)};
        const int16_t offs2[2] = {(int16_t)(offsetof(DivSqrt, sqrtParam) + 4),
                                  (int16_t)(offsetof(DivSqrt, sqrtParam) + 0)};
        int k = 0;
        for (int reg = 0; reg < 15; reg++) {
            if (!(regMask & (1u << reg))) continue;
            int16_t off = (m == 4) ? offs4[k++] : offs2[k++];
            if (isLoad) {
                uint8_t dst = regOrScratch((uint8_t)reg, JitPpc::R8);
                *p++ = JitPpc::lwz(dst, JitPpc::R4, off);
                commitGuestReg(p, (uint8_t)reg, dst);
            } else {
                uint8_t src = regOrLoad(p, (uint8_t)reg, JitPpc::R8);
                *p++ = JitPpc::stw(src, JitPpc::R4, off);
            }
        }
        if (!isLoad) {
            if (m == 4) {
                *p++ = JitPpc::li(JitPpc::R5, 1);
                *p++ = JitPpc::stb(JitPpc::R5, JitPpc::R4, (int16_t)offsetof(DivSqrt, divDirty));
            } else {
                const uint32_t g = (uint32_t)(uintptr_t)&cpu->core->globalCycles;
                const int16_t gLo = (int16_t)(g & 0xFFFFu);
                const int16_t gHi = (int16_t)((g - (uint32_t)(int32_t)gLo) >> 16);
                *p++ = JitPpc::lhz(JitPpc::R5, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
                *p++ = JitPpc::ori(JitPpc::R5, JitPpc::R5, 0x8000u);
                *p++ = JitPpc::sth(JitPpc::R5, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtCnt));
                *p++ = JitPpc::li(JitPpc::R5, 1);
                *p++ = JitPpc::stb(JitPpc::R5, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtDirty));
                *p++ = JitPpc::lis(JitPpc::R5, gHi);
                *p++ = JitPpc::lwz(JitPpc::R5, JitPpc::R5, gLo);
                *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R5, (int16_t)(s_emitTimeShift + 26));
                *p++ = JitPpc::stw(JitPpc::R5, JitPpc::R4, (int16_t)offsetof(DivSqrt, sqrtReadyCycle));
            }
        }
        cpFastJump = p++;
        *bNotCp = JitPpc::bne((int16_t)((p - bNotCp) * 4));
    }
    uintptr_t helper = isThumb ? resolveThumbHandler((uint16_t)rawOpcode) : resolveArmHandler(rawOpcode);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, rawOpcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
    emitSlowCall(p); // v1.121: shared trampoline (R12 = helper)

    uint32_t *join = p;
    if (!coldSlowPP) {
        for (int i = 0; i < slowCnt; i++)
            *slowFix[i] = JitPpc::bne((int16_t)((slow - slowFix[i]) * 4));
        *bNull = JitPpc::beq((int16_t)((slow - bNull) * 4));
        *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
    }
    if (cpFastJump) *cpFastJump = JitPpc::b((int32_t)((join - cpFastJump) * 4));
    if (ieIfFastJump) *ieIfFastJump = JitPpc::b((int32_t)((join - ieIfFastJump) * 4));
    if (coldSlowPP) {
        emitColdJumpBack(p, hotJoinPP);
        s_coldP = p;
        p = hotJoinPP;
    }
    if (userBank && isLoad) {
        s_regCache.emitReloadAll(p);
        emitReloadPinned(p);
    }

    outCycles = isLoad ? (m + (cpu->arm7 ? 2 : (m < 2))) : (m + (cpu->arm7 || m < 2));
    return true;
}

bool ArmPpcJit::emitNativeLoadArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    const bool single = (opcode & 0x0C000000u) == 0x04000000u;
    const uint8_t shField = (uint8_t)((opcode >> 5) & 3u);
    const bool isByte = single ? ((opcode & (1u << 22)) != 0) : (shField == 2u);
    const bool isHalf = !single && (shField == 1u || shField == 3u);
    const bool isSigned = !single && (shField >= 2u);
    const bool pre = (opcode & (1u << 24)) != 0;
    const bool up = (opcode & (1u << 23)) != 0;
    const bool wb = ((opcode & (1u << 21)) != 0) || !pre;
    const uint8_t rn = (uint8_t)((opcode >> 16) & 0xF);
    const uint8_t rd = (uint8_t)((opcode >> 12) & 0xF);
    const bool immOff = single ? ((opcode & (1u << 25)) == 0) : ((opcode & (1u << 22)) != 0);
    const uint32_t offTblOff =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));

    // Opt 2A: PC-relative literal pool LDR/LDRB Rd, [PC, +/-#imm12] (compile-time constant page slot)
    if (rn == 15 && single && pre && !wb && immOff && rd != 15) {
        uint32_t off = opcode & 0xFFFu;
        uint32_t addr = up ? (s_emitInstrR15 + off) : (s_emitInstrR15 - off);
        if (canUseRamFastPath(cpu) && (addr & 0xFFC00000u) == 0x02000000u) {
            s_ramFastCompiled = true;
            uint32_t hostAddr = (uint32_t)(uintptr_t)&cpu->core->memory.ram[addr & (isByte ? 0x3FFFFFu : 0x3FFFFCu)];
            uint8_t dst = regOrScratch(rd, JitPpc::R8);
            if (isByte) {
                int16_t hLo = (int16_t)(hostAddr & 0xFFFFu);
                uint16_t hHi = (uint16_t)((hostAddr - (uint32_t)(int32_t)hLo) >> 16);
                *p++ = JitPpc::lis(JitPpc::R4, (int16_t)hHi);
                *p++ = JitPpc::lbz(dst, JitPpc::R4, hLo);
            } else {
                emitLoadImm32(p, JitPpc::R4, hostAddr);
                *p++ = JitPpc::lwbrx(dst, 0, JitPpc::R4);
                if ((addr & 3u) != 0u) {
                    *p++ = JitPpc::rotrwi(dst, dst, (uint8_t)((addr & 3u) * 8u));
                }
            }
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        uint32_t slotAddr = (uint32_t)(uintptr_t)cpu->core + offTblOff + ((addr >> 12) << 2);
        int16_t sLo = (int16_t)(slotAddr & 0xFFFFu);
        uint16_t sHi = (uint16_t)((slotAddr - (uint32_t)(int32_t)sLo) >> 16);
        uint32_t pageOff = addr & (isByte ? 0xFFFu : 0xFFCu);

        *p++ = JitPpc::lis(JitPpc::R4, (int16_t)sHi);
        *p++ = JitPpc::lwz(JitPpc::R6, JitPpc::R4, sLo);
        *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
        uint32_t *bSlow = p++;

        uint8_t dst = regOrScratch(rd, JitPpc::R8);
        if (isByte) {
            *p++ = JitPpc::lbz(dst, JitPpc::R6, (int16_t)pageOff);
        } else {
            if (pageOff == 0) {
                *p++ = JitPpc::lwbrx(dst, 0, JitPpc::R6);
            } else {
                *p++ = JitPpc::li(JitPpc::R7, (int16_t)pageOff);
                *p++ = JitPpc::lwbrx(dst, JitPpc::R6, JitPpc::R7);
            }
            if ((addr & 3u) != 0u) {
                *p++ = JitPpc::rotrwi(dst, dst, (uint8_t)((addr & 3u) * 8u));
            }
        }
        commitGuestReg(p, rd, dst);
        uint32_t *bOver = p++;

        uint32_t *slow = p;
        uint32_t *fastJumps[2];
        int fastJumpCnt = 0;
#if NOODS_V130_JIT
        if (!isByte) {
            emitLoadImm32(p, JitPpc::R3, addr);
            if (!cpu->arm7) emitLoadTimeShift(p);
            uint32_t *ioStub = cpu->arm7 ? s_ioReadWord7 : s_ioReadWord9;
            *p = JitPpc::bl((int32_t)((ioStub - p) * 4));
            ++p;
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            uint32_t *miss = p++;
            emitStoreGuestReg(p, JitPpc::R8, rd);
            fastJumps[fastJumpCnt++] = p++;
            *miss = JitPpc::beq((int16_t)((p - miss) * 4));
        }
#endif
        uintptr_t helper = resolveArmHandler(opcode);
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R4, opcode);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
        emitSlowCall(p);
        uint32_t *invAll = p;
        emitInvalidateAllHoist(p);

        uint32_t *join = p;
        *bSlow = JitPpc::beq((int16_t)((slow - bSlow) * 4));
        *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
        for (int i = 0; i < fastJumpCnt; i++)
            *fastJumps[i] = JitPpc::b((int32_t)((invAll - fastJumps[i]) * 4));

        outCycles = cpu->arm7 ? 3 : 1;
        return true;
    }

    uint32_t *bHoistDone = nullptr;
    uint32_t *hotJoinHoist = nullptr;
    uint32_t *savedHotP = nullptr;
    // Opt 2B: Multi-base hoisted fast path for ARM pre-indexed non-wb imm loads
    if (pre && !wb && immOff && rd < 15) {
        uint32_t rawOff = single ? (opcode & 0xFFFu) : (((opcode >> 4) & 0xF0u) | (opcode & 0xFu));
        int32_t hOff = up ? (int32_t)rawOff : -(int32_t)rawOff;
        uint8_t hSz = isByte ? 1 : (isHalf ? 2 : 4);
        bool offAligned = (hSz == 1) || (hSz == 2 && (hOff & 1) == 0) || (hSz == 4 && (hOff & 3) == 0);
        int hSlot = offAligned ? findHoistSlot(rn, hOff, hSz, false) : -1;
        if (hSlot >= 0) {
            const uint8_t hReg = s_hoist[hSlot].ppcReg;
            *p++ = JitPpc::cmpwi(0, hReg, 0);
            uint32_t *bHoistMiss = p++;
            uint8_t dst = regOrScratch(rd, JitPpc::R8);
            int32_t disp = hOff - s_hoist[hSlot].spanLo;
            if (isByte) {
                *p++ = JitPpc::lbz(dst, hReg, (int16_t)disp);
                if (isSigned) *p++ = JitPpc::extsb(dst, dst);
            } else if (isHalf) {
                if (disp == 0)
                    *p++ = JitPpc::lhbrx(dst, 0, hReg);
                else {
                    *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                    *p++ = JitPpc::lhbrx(dst, hReg, JitPpc::R7);
                }
                if (isSigned) *p++ = JitPpc::extsh(dst, dst);
            } else {
                if (disp == 0)
                    *p++ = JitPpc::lwbrx(dst, 0, hReg);
                else {
                    *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                    *p++ = JitPpc::lwbrx(dst, hReg, JitPpc::R7);
                }
            }
            commitGuestReg(p, rd, dst);
            if (canUseColdBuf(160)) {
                hotJoinHoist = p;
                savedHotP = p;
                s_coldBranches[s_coldBranchCnt++] = {bHoistMiss, (uint32_t)(s_coldP - s_coldBuf), 0};
                p = s_coldP;
            } else {
                bHoistDone = p++;
                *bHoistMiss = JitPpc::beq((int16_t)((p - bHoistMiss) * 4));
            }
        }
    }

    // R3 = guest address (compile-time constant for [PC, +/-#imm]!)
    if (rn == 15) {
        uint32_t off = single ? (opcode & 0xFFFu) : (((opcode >> 4) & 0xF0u) | (opcode & 0xFu));
        uint32_t addr = up ? (s_emitInstrR15 + off) : (s_emitInstrR15 - off);
        emitLoadImm32(p, JitPpc::R3, addr);
    } else {
        uint8_t rnR = regOrLoad(p, rn, JitPpc::R3);
        if (pre) {
            if (immOff) {
                uint32_t off = single ? (opcode & 0xFFFu) : (((opcode >> 4) & 0xF0u) | (opcode & 0xFu));
                if (off != 0) {
                    *p++ = JitPpc::addi(JitPpc::R3, rnR, (int16_t)(up ? (int32_t)off : -(int32_t)off));
                } else if (rnR != JitPpc::R3) {
                    *p++ = JitPpc::mr(JitPpc::R3, rnR);
                }
            } else {
                uint8_t rm = (uint8_t)(opcode & 0xF);
                uint8_t sh = single ? (uint8_t)((opcode >> 7) & 0x1F) : (uint8_t)0;
                uint8_t st = single ? (uint8_t)((opcode >> 5) & 3u) : (uint8_t)0;
                uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
                if (st == 0) {
                    if (sh) {
                        *p++ = JitPpc::slwi(JitPpc::R4, rmR, sh);
                        rmR = JitPpc::R4;
                    }
                } else if (st == 1) {
                    if (sh)
                        *p++ = JitPpc::srwi(JitPpc::R4, rmR, sh);
                    else
                        *p++ = JitPpc::li(JitPpc::R4, 0);
                    rmR = JitPpc::R4;
                } else if (st == 2) {
                    *p++ = JitPpc::srawi(JitPpc::R4, rmR, sh ? sh : 31);
                    rmR = JitPpc::R4;
                } else {
                    *p++ = JitPpc::rotrwi(JitPpc::R4, rmR, sh);
                    rmR = JitPpc::R4;
                }
                if (up)
                    *p++ = JitPpc::add(JitPpc::R3, rnR, rmR);
                else
                    *p++ = JitPpc::subf(JitPpc::R3, rmR, rnR);
            }
            if (wb) *p++ = JitPpc::mr(JitPpc::R28, JitPpc::R3);
        } else {
            if (rnR != JitPpc::R3) *p++ = JitPpc::mr(JitPpc::R3, rnR);
            if (immOff) {
                uint32_t off = single ? (opcode & 0xFFFu) : (((opcode >> 4) & 0xF0u) | (opcode & 0xFu));
                if (off != 0) {
                    *p++ = JitPpc::addi(JitPpc::R28, rnR, (int16_t)(up ? (int32_t)off : -(int32_t)off));
                } else {
                    *p++ = JitPpc::mr(JitPpc::R28, rnR);
                }
            } else {
                uint8_t rm = (uint8_t)(opcode & 0xF);
                uint8_t sh = single ? (uint8_t)((opcode >> 7) & 0x1F) : (uint8_t)0;
                uint8_t st = single ? (uint8_t)((opcode >> 5) & 3u) : (uint8_t)0;
                uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
                if (st == 0) {
                    if (sh) {
                        *p++ = JitPpc::slwi(JitPpc::R4, rmR, sh);
                        rmR = JitPpc::R4;
                    }
                } else if (st == 1) {
                    if (sh)
                        *p++ = JitPpc::srwi(JitPpc::R4, rmR, sh);
                    else
                        *p++ = JitPpc::li(JitPpc::R4, 0);
                    rmR = JitPpc::R4;
                } else if (st == 2) {
                    *p++ = JitPpc::srawi(JitPpc::R4, rmR, sh ? sh : 31);
                    rmR = JitPpc::R4;
                } else {
                    *p++ = JitPpc::rotrwi(JitPpc::R4, rmR, sh);
                    rmR = JitPpc::R4;
                }
                if (up)
                    *p++ = JitPpc::add(JitPpc::R28, rnR, rmR);
                else
                    *p++ = JitPpc::subf(JitPpc::R28, rmR, rnR);
            }
        }
    }

    uint32_t *fastJumps[6];
    int fastJumpCnt = 0;
#if !NOODS_V130_JIT
    if (isHalf && !isSigned) {
        emitGuardedPollHalfLoad(p, cpu, rd, &ArmPpcJit::emitStoreGuestReg, fastJumps, fastJumpCnt);
    }
#endif

    if (!savedHotP && !bHoistDone && rd != 15 && canUseRamFastPath(cpu)) {
        s_ramFastCompiled = true;
        *p++ = JitPpc::xoris(JitPpc::R4, JitPpc::R3, 0x0200u);
        const uint8_t mb = isByte ? 0u : (isHalf ? 31u : 30u);
        *p++ = JitPpc::rlwinm(JitPpc::R0, JitPpc::R4, 0, mb, 9, true);
        uint32_t *bRamMiss = p++;
        uint8_t rDst = regOrScratch(rd, JitPpc::R8);
        if (isByte) {
            *p++ = JitPpc::lbzx(rDst, JitPpc::R19, JitPpc::R4);
            if (isSigned) *p++ = JitPpc::extsb(rDst, rDst);
        } else if (isHalf) {
            *p++ = JitPpc::lhbrx(rDst, JitPpc::R19, JitPpc::R4);
            if (isSigned) *p++ = JitPpc::extsh(rDst, rDst);
        } else {
            *p++ = JitPpc::lwbrx(rDst, JitPpc::R19, JitPpc::R4);
        }
        commitGuestReg(p, rd, rDst);
        if (wb && rn != 15 && rn != rd) {
            emitStoreGuestReg(p, JitPpc::R28, rn);
        }
        if (canUseColdBuf(192)) {
            hotJoinHoist = p;
            savedHotP = p;
            s_coldBranches[s_coldBranchCnt++] = {bRamMiss, (uint32_t)(s_coldP - s_coldBuf), 1};
            p = s_coldP;
        } else {
            bHoistDone = p++;
            *bRamMiss = JitPpc::bne((int16_t)((p - bRamMiss) * 4));
        }
    }

    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R3, 22, 10, 29); // (address >> 12) * 4
    // The Core and its inline page tables remain stable until JIT reset.
    emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + offTblOff);
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    uint32_t *bSlow = p++;

    if (isByte)
        *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, 31);
    else if (isHalf)
        *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, 30);
    else
        *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, 29);
    uint8_t dst = regOrScratch(rd, JitPpc::R8);
    if (isByte) {
        *p++ = JitPpc::lbzx(dst, JitPpc::R6, JitPpc::R7);
        if (isSigned) *p++ = JitPpc::extsb(dst, dst);
    } else if (isHalf) {
        *p++ = JitPpc::lhbrx(dst, JitPpc::R6, JitPpc::R7);
        if (isSigned) {
            *p++ = JitPpc::extsh(dst, dst);
            if (cpu->arm7) {
                *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
                *p++ = JitPpc::sraw(dst, dst, JitPpc::R9);
            }
        } else if (cpu->arm7) {
            *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 28, 28);
            *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
            *p++ = JitPpc::rlwnm(dst, dst, JitPpc::R9, 0, 31);
        }
    } else {
        *p++ = JitPpc::lwbrx(dst, JitPpc::R6, JitPpc::R7);
        if (!(rn == 15 && (((s_emitInstrR15 + (up ? (opcode & 0xFFFu) : -(opcode & 0xFFFu))) & 3u) == 0u))) {
            *p++ = JitPpc::rlwinm(JitPpc::R9, JitPpc::R3, 3, 27, 28);
            *p++ = JitPpc::subfic(JitPpc::R9, JitPpc::R9, 32);
            *p++ = JitPpc::rlwnm(dst, dst, JitPpc::R9, 0, 31);
        }
    }
    commitGuestReg(p, rd, dst);
    if (wb && rn != 15 && rn != rd) {
        emitStoreGuestReg(p, JitPpc::R28, rn);
    }
    const bool coldSlowOnly = (!savedHotP && canUseColdBuf(128));
    uint32_t *bOver = nullptr;
    uint32_t *hotJoinSlow = nullptr;
    if (coldSlowOnly) {
        hotJoinSlow = p;
        s_coldBranches[s_coldBranchCnt++] = {bSlow, (uint32_t)(s_coldP - s_coldBuf), 0};
        p = s_coldP;
    } else {
        bOver = p++;
    }

    uint32_t *slow = p;
#if NOODS_V130_JIT
    if (isHalf && !isSigned && !wb) {
        emitGuardedPollHalfLoad(p, cpu, rd, &ArmPpcJit::emitStoreGuestReg, fastJumps, fastJumpCnt);
    } else if (single && !isByte && rd != 15) {
        if (!cpu->arm7) emitLoadTimeShift(p);
        uint32_t *ioStub = cpu->arm7 ? s_ioReadWord7 : s_ioReadWord9;
        emitBlTracked(p, ioStub);
        *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
        uint32_t *miss = p++;
        emitStoreGuestReg(p, JitPpc::R8, rd);
        if (wb && rn != 15 && rn != rd) emitStoreGuestReg(p, JitPpc::R28, rn);
        fastJumps[fastJumpCnt++] = p++;
        *miss = JitPpc::beq((int16_t)((p - miss) * 4));
    }
#endif
    uintptr_t helper = resolveArmHandler(opcode);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, opcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
    emitSlowCall(p); // v1.121: shared trampoline (R12 = helper)
    uint32_t *invAll = p;
    emitInvalidateAllHoist(p);

    uint32_t *join = p;
    if (bHoistDone) *bHoistDone = JitPpc::b((int32_t)((join - bHoistDone) * 4));
    if (!coldSlowOnly) *bSlow = JitPpc::beq((int16_t)((slow - bSlow) * 4));
    if (bOver) *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
    for (int i = 0; i < fastJumpCnt; i++)
        *fastJumps[i] = JitPpc::b((int32_t)((invAll - fastJumps[i]) * 4));
    if (savedHotP) {
        emitColdJumpBack(p, hotJoinHoist);
        s_coldP = p;
        p = savedHotP;
    } else if (coldSlowOnly) {
        emitColdJumpBack(p, hotJoinSlow);
        s_coldP = p;
        p = hotJoinSlow;
    }

    outCycles = cpu->arm7 ? 3 : 1;
    return true;
}

bool ArmPpcJit::emitNativeStoreArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    // STR / STRB / STRH, pre- or post-indexed, immediate or LSL register offsets
    const bool single = (opcode & 0x0C000000u) == 0x04000000u;
    const bool isByte = single && (opcode & (1u << 22)) != 0;
    const bool isHalf = !single;
    const bool pre = (opcode & (1u << 24)) != 0;
    const bool up = (opcode & (1u << 23)) != 0;
    const bool wb = ((opcode & (1u << 21)) != 0) || !pre;
    const bool immOff = single ? ((opcode & (1u << 25)) == 0) : ((opcode & (1u << 22)) != 0);
    const uint8_t rn = (uint8_t)((opcode >> 16) & 0xF);
    const uint8_t rd = (uint8_t)((opcode >> 12) & 0xF);
    const uint8_t rm = (uint8_t)(opcode & 0xF);
    const uint8_t shift = single ? (uint8_t)((opcode >> 7) & 0x1F) : 0;
    const uint32_t imm = single ? (opcode & 0xFFFu) : (uint32_t)(((opcode >> 4) & 0xF0u) | (opcode & 0xFu));
    uint32_t *bHoistDone = nullptr;

    uint32_t *hotJoinHoist = nullptr;
    uint32_t *savedHotP = nullptr;
    // Opt 2B: Multi-base hoisted fast path for ARM pre-indexed non-wb imm stores
    if (pre && !wb && immOff && rd < 15) {
        int32_t hOff = up ? (int32_t)imm : -(int32_t)imm;
        uint8_t hSz = isByte ? 1 : (isHalf ? 2 : 4);
        bool offAligned = (hSz == 1) || (hSz == 2 && (hOff & 1) == 0) || (hSz == 4 && (hOff & 3) == 0);
        int hSlot = offAligned ? findHoistSlot(rn, hOff, hSz, true) : -1;
        if (hSlot >= 0) {
            const uint8_t hReg = s_hoist[hSlot].ppcReg;
            uint8_t valR = regOrLoad(p, rd, JitPpc::R8);
            *p++ = JitPpc::cmpwi(0, hReg, 0);
            uint32_t *bHoistMiss = p++;
            int32_t disp = hOff - s_hoist[hSlot].spanLo;
            if (isByte) {
                *p++ = JitPpc::stb(valR, hReg, (int16_t)disp);
            } else if (isHalf) {
                if (disp == 0)
                    *p++ = JitPpc::sthbrx(valR, 0, hReg);
                else {
                    *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                    *p++ = JitPpc::sthbrx(valR, hReg, JitPpc::R7);
                }
            } else {
                if (disp == 0)
                    *p++ = JitPpc::stwbrx(valR, 0, hReg);
                else {
                    *p++ = JitPpc::li(JitPpc::R7, (int16_t)disp);
                    *p++ = JitPpc::stwbrx(valR, hReg, JitPpc::R7);
                }
            }
            if (canUseColdBuf(160)) {
                hotJoinHoist = p;
                savedHotP = p;
                s_coldBranches[s_coldBranchCnt++] = {bHoistMiss, (uint32_t)(s_coldP - s_coldBuf), 0};
                p = s_coldP;
            } else {
                bHoistDone = p++;
                *bHoistMiss = JitPpc::beq((int16_t)((p - bHoistMiss) * 4));
            }
        }
    }

    uint8_t rnR = regOrLoad(p, rn, JitPpc::R3);
    if (pre) {
        if (immOff) {
            if (imm != 0)
                *p++ = JitPpc::addi(JitPpc::R3, rnR, (int16_t)(up ? (int32_t)imm : -(int32_t)imm));
            else if (rnR != JitPpc::R3)
                *p++ = JitPpc::mr(JitPpc::R3, rnR);
        } else {
            uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
            const uint8_t st = single ? (uint8_t)((opcode >> 5) & 3u) : (uint8_t)0;
            if (st == 0) {
                if (shift) {
                    *p++ = JitPpc::slwi(JitPpc::R4, rmR, shift);
                    rmR = JitPpc::R4;
                }
            } else if (st == 1) {
                if (shift)
                    *p++ = JitPpc::srwi(JitPpc::R4, rmR, shift);
                else
                    *p++ = JitPpc::li(JitPpc::R4, 0);
                rmR = JitPpc::R4;
            } else if (st == 2) {
                *p++ = JitPpc::srawi(JitPpc::R4, rmR, shift ? shift : 31);
                rmR = JitPpc::R4;
            } else {
                *p++ = JitPpc::rotrwi(JitPpc::R4, rmR, shift);
                rmR = JitPpc::R4;
            }
            if (up)
                *p++ = JitPpc::add(JitPpc::R3, rnR, rmR);
            else
                *p++ = JitPpc::subf(JitPpc::R3, rmR, rnR);
        }
        if (wb) *p++ = JitPpc::mr(JitPpc::R28, JitPpc::R3);
    } else {
        if (rnR != JitPpc::R3) *p++ = JitPpc::mr(JitPpc::R3, rnR);
        if (immOff) {
            *p++ = JitPpc::addi(JitPpc::R28, rnR, (int16_t)(up ? (int32_t)imm : -(int32_t)imm));
        } else {
            uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
            const uint8_t st = single ? (uint8_t)((opcode >> 5) & 3u) : (uint8_t)0;
            if (st == 0) {
                if (shift) {
                    *p++ = JitPpc::slwi(JitPpc::R4, rmR, shift);
                    rmR = JitPpc::R4;
                }
            } else if (st == 1) {
                if (shift)
                    *p++ = JitPpc::srwi(JitPpc::R4, rmR, shift);
                else
                    *p++ = JitPpc::li(JitPpc::R4, 0);
                rmR = JitPpc::R4;
            } else if (st == 2) {
                *p++ = JitPpc::srawi(JitPpc::R4, rmR, shift ? shift : 31);
                rmR = JitPpc::R4;
            } else {
                *p++ = JitPpc::rotrwi(JitPpc::R4, rmR, shift);
                rmR = JitPpc::R4;
            }
            if (up)
                *p++ = JitPpc::add(JitPpc::R28, rnR, rmR);
            else
                *p++ = JitPpc::subf(JitPpc::R28, rmR, rnR);
        }
    }
    uint8_t valR = regOrLoad(p, rd, JitPpc::R8);

    const uint32_t wmTblOff =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, writeMap7) : offsetof(Memory, writeMap9A)));
    *p++ = JitPpc::rlwinm(JitPpc::R5, JitPpc::R3, 22, 10, 29); // (address >> 12) * 4
    // The Core and its inline page tables remain stable until JIT reset.
    emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + wmTblOff);
    *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R6, 1u); // page-tagged zero-cost SMC bit
    uint32_t *bSmcTag = p++;
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    uint32_t *bSlow = p++;

    uint32_t *doStore = p;
    *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R3, 0, 20, (uint8_t)(isByte ? 31 : (isHalf ? 30 : 29)));
    if (isByte)
        *p++ = JitPpc::stbx(valR, JitPpc::R6, JitPpc::R7);
    else if (isHalf)
        *p++ = JitPpc::sthbrx(valR, JitPpc::R6, JitPpc::R7);
    else
        *p++ = JitPpc::stwbrx(valR, JitPpc::R6, JitPpc::R7);
    if (wb) emitStoreGuestReg(p, JitPpc::R28, rn);
    const bool coldSlowOnly = (!savedHotP && canUseColdBuf(128));
    uint32_t *bOver = nullptr;
    uint32_t *hotJoinSlow = nullptr;
    if (coldSlowOnly) {
        hotJoinSlow = p;
        s_coldBranches[s_coldBranchCnt++] = {bSmcTag, (uint32_t)(s_coldP - s_coldBuf), 1};
        p = s_coldP;
    } else {
        bOver = p++;
    }

    uint32_t *smcCheck = p;
    emitBlTracked(p, s_smcCheck);
    uint32_t *bBusy = p++;
    *p++ = JitPpc::rlwinm(JitPpc::R6, JitPpc::R6, 0, 0, 30); // strip bit 0
    if (coldSlowOnly) {
        emitColdJumpBack(p, doStore);
    } else {
        *p = JitPpc::b((int32_t)((doStore - p) * 4));
        ++p;
    }

    uint32_t *slow = p;
    if (coldSlowOnly) {
        s_coldBranches[s_coldBranchCnt++] = {bSlow, (uint32_t)(slow - s_coldBuf), 0};
    }
    uint32_t *ioHitJump = nullptr;
#if NOODS_V130_JIT
    if (!isByte && rd != 15) {
        if (!cpu->arm7 && single && !isHalf) {
            if (valR != JitPpc::R8) *p++ = JitPpc::mr(JitPpc::R8, valR);
            emitLoadTimeShift(p);
            emitBlTracked(p, s_ioWriteWord9);
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            uint32_t *miss = p++;
            if (wb) emitStoreGuestReg(p, JitPpc::R28, rn);
            ioHitJump = p++;
            *miss = JitPpc::beq((int16_t)((p - miss) * 4));
        } else if (!cpu->arm7 && isHalf) {
            if (valR != JitPpc::R8) *p++ = JitPpc::mr(JitPpc::R8, valR);
            emitLoadTimeShift(p);
            emitBlTracked(p, s_ioWriteHalf9);
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            uint32_t *miss = p++;
            if (wb) emitStoreGuestReg(p, JitPpc::R28, rn);
            ioHitJump = p++;
            *miss = JitPpc::beq((int16_t)((p - miss) * 4));
        } else if (cpu->arm7 && single && !isHalf) {
            if (valR != JitPpc::R8) *p++ = JitPpc::mr(JitPpc::R8, valR);
            emitBlTracked(p, s_ioWriteWord7);
            *p++ = JitPpc::cmpwi(0, JitPpc::R0, 0);
            uint32_t *miss = p++;
            if (wb) emitStoreGuestReg(p, JitPpc::R28, rn);
            ioHitJump = p++;
            *miss = JitPpc::beq((int16_t)((p - miss) * 4));
        }
    }
#endif
    uintptr_t helper = resolveArmHandler(opcode);
    if (NOODS_STORE_WORD9 && !cpu->arm7 && single && !isByte && pre && !wb && rd != 15 && rn != 15 &&
        (immOff || rm != 15)) {
        // v1.117: plain STR Rd,[Rn,...] without writeback: R3 = address, valR = value
        *p++ = JitPpc::mr(JitPpc::R4, JitPpc::R3);
        *p++ = JitPpc::mr(JitPpc::R5, valR);
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&ArmPpcJit::storeWord9);
    } else {
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R4, opcode);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
    }
    emitSlowCall(p); // v1.121: shared trampoline (R12 = helper)
    // An MMIO leaf hit lands here too: the leaves use R10 as scratch, and R10 is hoist slot 0's host
    // pointer, so skipping the invalidate lets the next hoisted access write through a stale pointer.
    uint32_t *invAll = p;
    emitInvalidateAllHoist(p);

    uint32_t *join = p;
    if (bHoistDone) *bHoistDone = JitPpc::b((int32_t)((join - bHoistDone) * 4));
    if (!coldSlowOnly) *bSmcTag = JitPpc::bne((int16_t)((smcCheck - bSmcTag) * 4));
    *bBusy = JitPpc::bne((int16_t)((slow - bBusy) * 4));
    if (!coldSlowOnly) *bSlow = JitPpc::beq((int16_t)((slow - bSlow) * 4));
    if (bOver) *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
    if (ioHitJump) *ioHitJump = JitPpc::b((int32_t)((invAll - ioHitJump) * 4));
    if (savedHotP) {
        emitColdJumpBack(p, hotJoinHoist);
        s_coldP = p;
        p = savedHotP;
    } else if (coldSlowOnly) {
        emitColdJumpBack(p, hotJoinSlow);
        s_coldP = p;
        p = hotJoinSlow;
    }

    outCycles = cpu->arm7 ? 2 : 1;
    return true;
}

// v1p190: native status-register forms (MRS Rd,CPSR / MSR CPSR,Rm / MSR CPSR,#imm).
//
// Native code keeps guest registers and flags in Interpreter memory between
// instructions, so these can be compiled as long as the ARM9 is privileged at run
// time (checked at run time - the CPSR mode is guest state), the bits this window may
// modify cannot change the CPU mode (bit 4) or the Thumb state (bit 5), and an MSR
// cannot raise an interrupt: that is the only CPSR side effect that is not a plain
// store - setCpsr() schedules ARM9_INTERRUPT when IME & IE & IRF are set and CPSR.I
// ends up clear. Mask bits are the same in both encodings (bit16 = low byte, bit19 =
// flags byte).
static constexpr uint32_t MSR_BITS_I = 0x00000080u;     // CPSR bit 7
static constexpr uint32_t MSR_BITS_MODE = 0x00000010u;  // CPSR bit 4
static constexpr uint32_t MSR_BITS_THUMB = 0x00000020u; // CPSR bit 5

// MSR CPSR,Rm  -> cond 1110 000 10 R 10 1111 0000 0000 Rm
static inline bool isNativeMsrRegArm(bool arm7, uint32_t opcode)
{
    if (arm7) return false;
    if ((opcode >> 28) != 0xEu) return false;
    if ((opcode & 0x0FB0F000u) != 0x0120F000u) return false; // R = 0: CPSR, not SPSR
    if ((opcode & 0xFFu) == 15u) return false;               // Rm != PC
    return true;
}

// MSR CPSR,#rotated imm -> cond 001 10 R 10 1111 0000 rotate imm8
static inline bool isNativeMsrImmArm(bool arm7, uint32_t opcode)
{
    if (arm7) return false;
    if ((opcode >> 28) != 0xEu) return false;
    if ((opcode & 0x0FB0F000u) != 0x0320F000u) return false;
    if (!(opcode & (1u << 16))) return false; // needs the low control byte
    return true;
}

// MRS Rd,CPSR -> cond 00010 R 00 1111 Rd 0000 0000 0000
static inline bool isNativeMrsArm(bool arm7, uint32_t opcode)
{
    (void)arm7;
    if ((opcode >> 28) != 0xEu) return false;
    if ((opcode & 0x0FBF0FFFu) != 0x010F0000u) return false; // R = 0: CPSR, not SPSR
    return ((opcode >> 12) & 0xFu) != 15u;                   // Rd == PC is a branch
}

// The CPU whose instruction stream is being inspected. Only the emulation thread compiles
// (see s_slowSave), and the block compiler sets this for the duration of a scan.
static Interpreter *s_psrCpu = nullptr;


// ---------------------------------------------------------------------------
// v1p190: native MRS/MSR(CPSR) emission.
//
// Interpreter::msrRc/msrIc compute, with R (bit 22) == 0 so the CPSR is meant:
//     mask = flags(bit 19) ? 0xF8000000 : 0 | control(bit 16, privileged) ? 0xEF : 0
//     setCpsr((cpsr & ~mask) | (value & mask))
// setCpsr() has exactly two side effects besides the store: it swaps the banked
// registers when CPSR[3:0] changes, and it schedules ARM9_INTERRUPT when
// ime && (ie & irf) && !(cpsr & I). MRS Rd,CPSR is a plain read of cpu->cpsr.
//
// A form is compiled only when it is safe *without any run-time check*, so the block
// never has to leave early or call a helper in the middle of its instruction stream:
//
//   MRS                      always (pure read; the register bank is untouched).
//   MSR with the flags byte  only N,Z,C,V,Q are written, which no bank depends on.
//   MSR with the control     the CPU is privileged, the written value keeps CPSR[5:0]
//   byte, immediate form     (mode and T) exactly, and writing I cannot schedule an
//                            interrupt (I stays set, or nothing is pending and I stays
//                            clear).
//
// Everything else keeps the v1.190 behaviour: psrArmCompilable() says no, the block
// ends in front of the instruction and the dispatcher runs it through the interpreter
// (or its step block). That is why the emitter below cannot fail.
//
// armWrittenFlagsMask() reports all four flags for these forms, which closes the
// block's CR0 condition group: the CPSR is read at run time, so a tag cached before
// this instruction does not describe it.
// (psrWriteMask / psrArmCompilable live in ArmPpcJit: Interpreter's fields are private.)

static constexpr uint32_t PSR_CTRL_MASK = 0x000000EFu;
static constexpr uint32_t PSR_FLAG_MASK = 0xF8000000u;

uint32_t ArmPpcJit::psrWriteMask(Interpreter *cpu, uint32_t opcode)
{
    const bool priv = (cpu->cpsr & 0x1Fu) != 0x10u;
    return ((opcode & (1u << 19)) ? PSR_FLAG_MASK : 0u) | (((opcode & (1u << 16)) && priv) ? PSR_CTRL_MASK : 0u);
}

bool ArmPpcJit::psrArmCompilable(Interpreter *cpu, uint32_t opcode)
{
    // ARM7 keeps the v1.190 rule (see isNativeMsr*Arm): compile whatever cannot schedule an
    // interrupt. Refusing a form here is not free - a refused head instruction gets no block
    // and no step block, so it is interpreted on every visit - and ARM7 code is full of these
    // (the IRQ glue's MSR/MRS pairs). The DS ARM7 has no MPU and no mode-switching from the
    // main loop in the tests that cover it, so the guaranteed-preserved-mode rule below
    // would cost far more than it buys.
    if (cpu->arm7) {
        if (isNativeMrsArm(true, opcode)) return true;
        if (!isNativeMsrRegArm(true, opcode) && !isNativeMsrImmArm(true, opcode)) return false;
        const uint32_t m = psrWriteMask(cpu, opcode);
        if (!(m & 0x80u)) return true;      // I is not written
        if (cpu->cpsr & 0x80u) return true; // I stays set unless the value clears it
        return false;                       // I writable from clear: interpreter
    }
    if (isNativeMrsArm(false, opcode)) return true;
    if (!isNativeMsrRegArm(false, opcode) && !isNativeMsrImmArm(false, opcode)) return false;
    const uint32_t mask = psrWriteMask(cpu, opcode);
    if (mask == 0) return true;               // handler writes nothing
    if (!(mask & PSR_CTRL_MASK)) return true; // flags byte only: no control bits
    // Control byte written: mode and T must be preserved, and the I-bit rule must hold
    // for every possible value of the register.
    if (isNativeMsrImmArm(false, opcode)) {
        const uint32_t imm = opcode & 0xFFu;
        const uint32_t rot = (opcode >> 8) & 0xFu;
        const uint32_t value = rot ? ((imm >> (rot * 2)) | (imm << (32 - rot * 2))) : imm;
        if ((value & 0x3Fu) != (cpu->cpsr & 0x3Fu)) return false;
        const bool iNow = (cpu->cpsr & 0x80u) != 0;
        const bool iNew = (value & 0x80u) != 0;
        if (!iNow && !iNew && cpu->ime && (cpu->ie & cpu->irf)) return false;
        return true;
    }
    return false; // register value is unknown
}

bool ArmPpcJit::emitNativePsrArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    if (isNativeMrsArm(cpu->arm7, opcode)) {
        uint8_t cR = cpsrOrLoad(p, JitPpc::R4);
        emitStoreGuestReg(p, cR, (uint8_t)((opcode >> 12) & 0xFu));
        outCycles = 2 - cpu->arm7; // mrsRc
        return true;
    }
    const uint32_t mask = psrWriteMask(cpu, opcode);
    if (mask != 0) {
        uint8_t valueReg = JitPpc::R4;
        if (isNativeMsrImmArm(cpu->arm7, opcode)) {
            const uint32_t imm = opcode & 0xFFu;
            const uint32_t rot = (opcode >> 8) & 0xFu;
            const uint32_t value = rot ? ((imm >> (rot * 2)) | (imm << (32 - rot * 2))) : imm;
            emitLoadImm32(p, JitPpc::R4, value & mask);
        } else {
            valueReg = regOrLoad(p, (uint8_t)(opcode & 0xFu), JitPpc::R4);
        }
        // cpsr = (cpsr & ~mask) | (value & mask)
        emitLoadImm32(p, JitPpc::R7, mask);
        uint8_t cR = cpsrOrLoad(p, JitPpc::R6);
        *p++ = JitPpc::andc(cR, cR, JitPpc::R7);
        *p++ = JitPpc::and_(JitPpc::R5, valueReg, JitPpc::R7);
        *p++ = JitPpc::or_(cR, cR, JitPpc::R5);
        commitCpsr(p, cR);
    }
    outCycles = 1; // msrRc / msrIc
    return true;
}

bool ArmPpcJit::emitNativeDspMulArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    if (cpu->arm7) return false;
    const uint8_t rd = (uint8_t)((opcode >> 16) & 0xFu);
    const uint8_t rn = (uint8_t)((opcode >> 12) & 0xFu);
    const uint8_t rs = (uint8_t)((opcode >> 8) & 0xFu);
    const uint8_t rm = (uint8_t)(opcode & 0xFu);
    const bool x = (opcode & (1u << 6)) != 0;
    const bool y = (opcode & (1u << 5)) != 0;
    // SMULxy: Rd = Rm[x] * Rs[y]
    if ((opcode & 0x0FF00090u) == 0x01600080u) {
        uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
        uint8_t rsR = regOrLoad(p, rs, JitPpc::R5);
        if (x)
            *p++ = JitPpc::srawi(JitPpc::R4, rmR, 16);
        else
            *p++ = JitPpc::extsh(JitPpc::R4, rmR);
        if (y)
            *p++ = JitPpc::srawi(JitPpc::R5, rsR, 16);
        else
            *p++ = JitPpc::extsh(JitPpc::R5, rsR);
        uint8_t dst = regOrScratch(rd, JitPpc::R3);
        *p++ = JitPpc::mullw(dst, JitPpc::R4, JitPpc::R5);
        commitGuestReg(p, rd, dst);
        outCycles = 1;
        return true;
    }
    // SMLAxy: Rd = (Rm[x] * Rs[y]) + Rn (sets Q on signed 32-bit overflow)
    if ((opcode & 0x0FF00090u) == 0x01000080u) {
        uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
        uint8_t rsR = regOrLoad(p, rs, JitPpc::R5);
        uint8_t rnR = regOrLoad(p, rn, JitPpc::R6);
        if (x)
            *p++ = JitPpc::srawi(JitPpc::R4, rmR, 16);
        else
            *p++ = JitPpc::extsh(JitPpc::R4, rmR);
        if (y)
            *p++ = JitPpc::srawi(JitPpc::R5, rsR, 16);
        else
            *p++ = JitPpc::extsh(JitPpc::R5, rsR);
        uint8_t dst = regOrScratch(rd, JitPpc::R3);
        *p++ = JitPpc::mullw(JitPpc::R3, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::add(JitPpc::R9, JitPpc::R3, rnR);
        *p++ = JitPpc::xor_(JitPpc::R7, JitPpc::R9, rnR);
        *p++ = JitPpc::eqv(JitPpc::R8, JitPpc::R3, rnR);
        *p++ = JitPpc::and_(JitPpc::R7, JitPpc::R7, JitPpc::R8);
        *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R7, 28, 4, 4); // sign-bit overflow -> ARM Q (bit 27)
        if (dst != JitPpc::R9) *p++ = JitPpc::mr(dst, JitPpc::R9);
        uint8_t cR = cpsrOrLoad(p, JitPpc::R8);
        *p++ = JitPpc::or_(cR, cR, JitPpc::R7);
        commitCpsr(p, cR);
        commitGuestReg(p, rd, dst);
        outCycles = 1;
        return true;
    }
    // SMULWy: Rd = (Rm * Rs[y]) >> 16
    if ((opcode & 0x0FF000B0u) == 0x012000A0u) {
        uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
        uint8_t rsR = regOrLoad(p, rs, JitPpc::R5);
        if (y)
            *p++ = JitPpc::rlwinm(JitPpc::R5, rsR, 0, 0, 15);
        else
            *p++ = JitPpc::rlwinm(JitPpc::R5, rsR, 16, 0, 15);
        uint8_t dst = regOrScratch(rd, JitPpc::R3);
        *p++ = JitPpc::mulhw(dst, rmR, JitPpc::R5);
        commitGuestReg(p, rd, dst);
        outCycles = 1;
        return true;
    }
    // SMLAWy: Rd = ((Rm * Rs[y]) >> 16) + Rn (sets Q on signed 32-bit overflow)
    if ((opcode & 0x0FF000B0u) == 0x01200080u) {
        uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
        uint8_t rsR = regOrLoad(p, rs, JitPpc::R5);
        uint8_t rnR = regOrLoad(p, rn, JitPpc::R6);
        if (y)
            *p++ = JitPpc::rlwinm(JitPpc::R5, rsR, 0, 0, 15);
        else
            *p++ = JitPpc::rlwinm(JitPpc::R5, rsR, 16, 0, 15);
        uint8_t dst = regOrScratch(rd, JitPpc::R3);
        *p++ = JitPpc::mulhw(JitPpc::R3, rmR, JitPpc::R5);
        *p++ = JitPpc::add(JitPpc::R9, JitPpc::R3, rnR);
        *p++ = JitPpc::xor_(JitPpc::R7, JitPpc::R9, rnR);
        *p++ = JitPpc::eqv(JitPpc::R8, JitPpc::R3, rnR);
        *p++ = JitPpc::and_(JitPpc::R7, JitPpc::R7, JitPpc::R8);
        *p++ = JitPpc::rlwinm(JitPpc::R7, JitPpc::R7, 28, 4, 4); // sign-bit overflow -> ARM Q (bit 27)
        if (dst != JitPpc::R9) *p++ = JitPpc::mr(dst, JitPpc::R9);
        uint8_t cR = cpsrOrLoad(p, JitPpc::R8);
        *p++ = JitPpc::or_(cR, cR, JitPpc::R7);
        commitCpsr(p, cR);
        commitGuestReg(p, rd, dst);
        outCycles = 1;
        return true;
    }
    // SMLALxy: [RdHi, RdLo] = (Rm[x] * Rs[y]) + [RdHi, RdLo]
    if ((opcode & 0x0FF00090u) == 0x01400080u) {
        uint8_t rmR = regOrLoad(p, rm, JitPpc::R4);
        uint8_t rsR = regOrLoad(p, rs, JitPpc::R5);
        uint8_t loR = regOrLoad(p, rn, JitPpc::R6);  // RdLo
        uint8_t hiR = regOrLoad(p, rd, JitPpc::R10); // RdHi
        if (x)
            *p++ = JitPpc::srawi(JitPpc::R4, rmR, 16);
        else
            *p++ = JitPpc::extsh(JitPpc::R4, rmR);
        if (y)
            *p++ = JitPpc::srawi(JitPpc::R5, rsR, 16);
        else
            *p++ = JitPpc::extsh(JitPpc::R5, rsR);
        *p++ = JitPpc::mullw(JitPpc::R3, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::srawi(JitPpc::R7, JitPpc::R3, 31);
        uint8_t loDst = regOrScratch(rn, JitPpc::R3);
        uint8_t hiDst = regOrScratch(rd, JitPpc::R7);
        *p++ = JitPpc::addc(loDst, JitPpc::R3, loR);
        *p++ = JitPpc::adde(hiDst, JitPpc::R7, hiR);
        commitGuestReg(p, rn, loDst);
        commitGuestReg(p, rd, hiDst);
        outCycles = 2;
        return true;
    }
    return false;
}

bool ArmPpcJit::emitNativeMrcArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    if (cpu->arm7) return false;
    const uint8_t rd = (uint8_t)((opcode >> 12) & 0xFu);
    const uint8_t cn = (uint8_t)((opcode >> 16) & 0xFu);
    const uint8_t cm = (uint8_t)(opcode & 0xFu);
    const uint8_t cp = (uint8_t)((opcode >> 5) & 0x7u);

    // Fast-path immediate constants:
    if (cn == 0 && cm == 0) {
        if (cp == 0 || (cp >= 3 && cp <= 7)) {
            emitLoadImm32(p, JitPpc::R3, 0x41059461u);
            emitStoreGuestReg(p, JitPpc::R3, rd);
            outCycles = 1;
            return true;
        } else if (cp == 1) {
            emitLoadImm32(p, JitPpc::R3, 0x0F0D2112u);
            emitStoreGuestReg(p, JitPpc::R3, rd);
            outCycles = 1;
            return true;
        } else if (cp == 2) {
            emitLoadImm32(p, JitPpc::R3, 0x00140180u);
            emitStoreGuestReg(p, JitPpc::R3, rd);
            outCycles = 1;
            return true;
        }
    }

    const int16_t offCore = (int16_t)offsetof(Interpreter, core);
    *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offCore); // R4 = cpu->core

    // CP15 C5 readback packs eight region permissions into 2-bit or 4-bit
    // fields. Emit the packing natively, matching Cp15::read exactly.
    if (cn == 5 && cm == 0 && cp <= 3) {
        const unsigned bits = cp >= 2 ? 4u : 2u;
        emitLoadImm32(p, JitPpc::R5, (uint32_t)(offsetof(Core, cp15) + offsetof(Cp15, regionPerms)));
        *p++ = JitPpc::add(JitPpc::R5, JitPpc::R4, JitPpc::R5);
        *p++ = JitPpc::li(JitPpc::R3, 0);
        for (unsigned region = 0; region < 8; ++region) {
            *p++ = JitPpc::lbz(JitPpc::R6, JitPpc::R5, (int16_t)region);
            if ((cp & 1u) == 0) *p++ = JitPpc::srwi(JitPpc::R6, JitPpc::R6, 4);
            *p++ = JitPpc::andi_rc(JitPpc::R6, JitPpc::R6, bits == 4 ? 15u : 3u);
            if (region) *p++ = JitPpc::slwi(JitPpc::R6, JitPpc::R6, region * bits);
            *p++ = JitPpc::or_(JitPpc::R3, JitPpc::R3, JitPpc::R6);
        }
        emitStoreGuestReg(p, JitPpc::R3, rd);
        outCycles = 1;
        return true;
    }

    uint32_t memberOff = 0;
    bool isDirectMember = true;
    switch ((cn << 16) | (cm << 8) | cp) {
    case 0x010000:
        memberOff = (uint32_t)offsetof(Cp15, ctrlReg);
        break;
    case 0x020000:
        memberOff = (uint32_t)offsetof(Cp15, dataCacheConfig);
        break;
    case 0x020001:
        memberOff = (uint32_t)offsetof(Cp15, instructionCacheConfig);
        break;
    case 0x030000:
        memberOff = (uint32_t)offsetof(Cp15, writeBufferControl);
        break;
    case 0x090100:
        memberOff = (uint32_t)offsetof(Cp15, dtcmReg);
        break;
    case 0x090101:
        memberOff = (uint32_t)offsetof(Cp15, itcmReg);
        break;
    case 0x0D0001:
    case 0x0D0101:
        memberOff = (uint32_t)offsetof(Cp15, procId);
        break;
    default:
        if (cn == 6 && cm < 8 && cp <= 1) {
            memberOff = (uint32_t)offsetof(Cp15, regionControl) + (uint32_t)(cm * 4);
        } else {
            isDirectMember = false;
        }
        break;
    }

    if (isDirectMember) {
        uint32_t cp15Off = (uint32_t)offsetof(Core, cp15) + memberOff;
        emitLoadImm32(p, JitPpc::R5, cp15Off);
        *p++ = JitPpc::lwzx(JitPpc::R3, JitPpc::R4, JitPpc::R5); // R3 = *(cpu->core + cp15Off)
        emitStoreGuestReg(p, JitPpc::R3, rd);
        outCycles = 1;
        return true;
    }

    // Unknown registers read as zero in Cp15::read; emit that value directly.
    *p++ = JitPpc::li(JitPpc::R3, 0);
    emitStoreGuestReg(p, JitPpc::R3, rd);
    outCycles = 1;
    return true;
}

bool ArmPpcJit::emitNativeMrsArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    const uint8_t rd = (uint8_t)((opcode >> 12) & 0xFu);
    const bool useSpsr = (opcode & (1u << 22)) != 0u;
    if (!useSpsr) {
        uint8_t cR = cpsrOrLoad(p, JitPpc::R3);
        emitStoreGuestReg(p, cR, rd);
    } else {
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, (int16_t)offsetof(Interpreter, spsr));
        *p++ = JitPpc::cmpwi(0, JitPpc::R4, 0);
        uint32_t *bNull = p++;
        *p++ = JitPpc::lwz(JitPpc::R3, JitPpc::R4, 0);
        emitStoreGuestReg(p, JitPpc::R3, rd);
        *bNull = JitPpc::beq((int16_t)((p - bNull) * 4));
    }
    outCycles = 2 - cpu->arm7;
    return true;
}

bool ArmPpcJit::emitNativeSwpArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    const bool isByte = (opcode & (1u << 22)) != 0u;
    const uint8_t rn = (uint8_t)((opcode >> 16) & 0xFu);
    const uint8_t rd = (uint8_t)((opcode >> 12) & 0xFu);
    const uint8_t rm = (uint8_t)(opcode & 0xFu);

    uint8_t rnR = regOrLoad(p, rn, JitPpc::R3);
    uint8_t rmR = regOrLoad(p, rm, JitPpc::R8);

    uint32_t *bUnalign = nullptr;
    if (!isByte) {
        *p++ = JitPpc::andi_rc(JitPpc::R0, rnR, 3u);
        bUnalign = p++;
    }

    const uint32_t wmTblOff =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, writeMap7) : offsetof(Memory, writeMap9A)));
    const uint32_t rmTblOff =
        (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7) : offsetof(Memory, readMap9A)));
    *p++ = JitPpc::rlwinm(JitPpc::R5, rnR, 22, 10, 29); // (addr >> 12) * 4
    emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + wmTblOff);
    *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R6, 1u);
    uint32_t *bBusy = p++;
    *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
    uint32_t *bSlowW = p++;

    // On ARM7 writeMap7[p] != nullptr always matches readMap7[p]; on ARM9 TCM load-only mode can differ.
    uint8_t rdBase = JitPpc::R6;
    uint32_t *bSlowR = nullptr;
    if (!cpu->arm7) {
        emitLoadTablePtr(p, JitPpc::R9, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + rmTblOff);
        *p++ = JitPpc::cmpwi(0, JitPpc::R9, 0);
        bSlowR = p++;
        rdBase = JitPpc::R9;
    }

    *p++ = JitPpc::rlwinm(JitPpc::R7, rnR, 0, 20, (uint8_t)(isByte ? 31 : 29));
    // Avoid clobbering rmR before the store when rd == rm; otherwise load directly into cached rd!
    uint8_t dst = (rd == rm) ? JitPpc::R10 : regOrScratch(rd, JitPpc::R10);
    if (isByte)
        *p++ = JitPpc::lbzx(dst, rdBase, JitPpc::R7);
    else
        *p++ = JitPpc::lwbrx(dst, rdBase, JitPpc::R7);
    if (isByte)
        *p++ = JitPpc::stbx(rmR, JitPpc::R6, JitPpc::R7);
    else
        *p++ = JitPpc::stwbrx(rmR, JitPpc::R6, JitPpc::R7);
    if (rd == rm) {
        emitStoreGuestReg(p, dst, rd);
    } else {
        commitGuestReg(p, rd, dst);
    }

    const int needBr = (bUnalign ? 1 : 0) + (bSlowR ? 1 : 0) + 2;
    const bool coldSlow = (canUseColdBuf(32) && s_coldBranchCnt + needBr <= MAX_COLD_BRANCHES);
    uint32_t *bOver = nullptr;
    uint32_t *hotJoin = nullptr;
    if (coldSlow) {
        hotJoin = p;
        uint32_t coldOff = (uint32_t)(s_coldP - s_coldBuf);
        if (bUnalign) s_coldBranches[s_coldBranchCnt++] = {bUnalign, coldOff, 1};
        s_coldBranches[s_coldBranchCnt++] = {bBusy, coldOff, 1};
        s_coldBranches[s_coldBranchCnt++] = {bSlowW, coldOff, 0};
        if (bSlowR) s_coldBranches[s_coldBranchCnt++] = {bSlowR, coldOff, 0};
        p = s_coldP;
    } else {
        bOver = p++;
    }

    uint32_t *slow = p;
    uintptr_t helper = resolveArmHandler(opcode);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, opcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
    emitSlowCall(p);

    if (coldSlow) {
        emitColdJumpBack(p, hotJoin);
        s_coldP = p;
        p = hotJoin;
    } else {
        uint32_t *join = p;
        if (bUnalign) *bUnalign = JitPpc::bne((int16_t)((slow - bUnalign) * 4));
        *bBusy = JitPpc::bne((int16_t)((slow - bBusy) * 4));
        *bSlowW = JitPpc::beq((int16_t)((slow - bSlowW) * 4));
        if (bSlowR) *bSlowR = JitPpc::beq((int16_t)((slow - bSlowR) * 4));
        *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
    }

    outCycles = (cpu->arm7 << 1) + 2;
    return true;
}

bool ArmPpcJit::emitNativeMsrCpsrRegArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles)
{
    const uint8_t rm = (uint8_t)(opcode & 0xFu);
    const bool writeF = (opcode & (1u << 19)) != 0u;
    const bool writeC = (opcode & (1u << 16)) != 0u;
    const uint32_t mask = (writeF ? (cpu->arm7 ? 0xF0000000u : 0xF8000000u) : 0u) | (writeC ? 0x000000EFu : 0u);

    uint8_t valR = regOrLoad(p, rm, JitPpc::R4);
    uint8_t cR = cpsrOrLoad(p, JitPpc::R6);

    if (!writeC) {
        emitLoadImm32(p, JitPpc::R7, mask);
        *p++ = JitPpc::andc(cR, cR, JitPpc::R7);
        *p++ = JitPpc::and_(JitPpc::R5, valR, JitPpc::R7);
        *p++ = JitPpc::or_(cR, cR, JitPpc::R5);
        commitCpsr(p, cR);
        outCycles = 1;
        return true;
    }

    // Fast path requires: privileged mode, mode+T bits unchanged, and no pending IRQ if clearing I.
    *p++ = JitPpc::andi_rc(JitPpc::R0, cR, 0x0Fu);
    uint32_t *bUser = p++; // beq slow
    *p++ = JitPpc::xor_(JitPpc::R5, valR, cR);
    *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R5, 0x3Fu);
    uint32_t *bModeChg = p++; // bne slow

    *p++ = JitPpc::andi_rc(JitPpc::R0, valR, 0x80u);
    uint32_t *bIrqOff = p++; // bne fast (I=1 cannot trigger IRQ)
    *p++ = JitPpc::lbz(JitPpc::R5, JitPpc::R31, (int16_t)offsetof(Interpreter, ime));
    *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
    uint32_t *bImeZero = p++; // beq fast
    *p++ = JitPpc::lwz(JitPpc::R5, JitPpc::R31, (int16_t)offsetof(Interpreter, ie));
    *p++ = JitPpc::lwz(JitPpc::R7, JitPpc::R31, (int16_t)offsetof(Interpreter, irf));
    *p++ = JitPpc::and_(JitPpc::R5, JitPpc::R5, JitPpc::R7);
    *p++ = JitPpc::cmpwi(0, JitPpc::R5, 0);
    uint32_t *bIrqPend = p++; // bne slow

    uint32_t *fast = p;
    *bIrqOff = JitPpc::bne((int16_t)((fast - bIrqOff) * 4));
    *bImeZero = JitPpc::beq((int16_t)((fast - bImeZero) * 4));
    emitLoadImm32(p, JitPpc::R7, mask);
    *p++ = JitPpc::andc(cR, cR, JitPpc::R7);
    *p++ = JitPpc::and_(JitPpc::R5, valR, JitPpc::R7);
    *p++ = JitPpc::or_(cR, cR, JitPpc::R5);
    commitCpsr(p, cR);
    uint32_t *bOver = p++;

    uint32_t *slow = p;
    *bUser = JitPpc::beq((int16_t)((slow - bUser) * 4));
    *bModeChg = JitPpc::bne((int16_t)((slow - bModeChg) * 4));
    *bIrqPend = JitPpc::bne((int16_t)((slow - bIrqPend) * 4));
    uintptr_t helper = resolveArmHandler(opcode);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, opcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)helper);
    emitSlowCall(p);

    uint32_t *join = p;
    *bOver = JitPpc::b((int32_t)((join - bOver) * 4));
    outCycles = 1;
    return true;
}

bool ArmPpcJit::emitNativeArm(uint32_t *&p, Interpreter *cpu, uint32_t opcode, int &outCycles, bool emitFlags)
{
    if (isNativeLoadArm(cpu->arm7, opcode)) return emitNativeLoadArm(p, cpu, opcode, outCycles);
    if (isNativeStoreArm(cpu->arm7, opcode)) return emitNativeStoreArm(p, cpu, opcode, outCycles);
    if (isNativeSwpArm(opcode)) return emitNativeSwpArm(p, cpu, opcode, outCycles);
    if (isNativePushPopArm(opcode)) {
        return emitNativePushPop(p, cpu, (uint16_t)(opcode & 0xFFFFu), (opcode & (1u << 20)) != 0u, opcode, false,
                                 outCycles, (uint8_t)((opcode >> 16) & 0xFu), (opcode & (1u << 24)) != 0u,
                                 (opcode & (1u << 23)) != 0u, (opcode & (1u << 21)) != 0u, (opcode & (1u << 22)) != 0u);
    }
    if (isNativeMrcArm(cpu->arm7, opcode)) {
        return emitNativeMrcArm(p, cpu, opcode, outCycles);
    }
    if (isNativeMcrNopArm(cpu->arm7, opcode)) {
        outCycles = 1;
        return true;
    }
    // Other ARM9 CP15 instructions exit to interpreter
    if (!cpu->arm7 && (opcode & 0x0F000010u) == 0x0E000010u) {
        return false;
    }
    if (isNativeMrsAllArm(opcode)) {
        return emitNativeMrsArm(p, cpu, opcode, outCycles);
    }
    if (isNativeMsrCpsrRegArm(opcode)) {
        return emitNativeMsrCpsrRegArm(p, cpu, opcode, outCycles);
    }

    // v1p190: status-register forms
#if NOODS_JIT_PSR_COMPILE
    if (isNativeMrsArm(cpu->arm7, opcode) || isNativeMsrRegArm(cpu->arm7, opcode) ||
        isNativeMsrImmArm(cpu->arm7, opcode)) {
        return emitNativePsrArm(p, cpu, opcode, outCycles);
    }
#endif
    // NOTE: s_emitPrefixCycles / hadHelperCall are not plumbed into emitNativeArm (the
    // fallback helper needs no prefix-cycle sync: it runs the instruction through its
    // interpreter handler with the pipeline intact and Core::globalCycles untouched).

    // ARMv5TE CLZ Rd, Rm (0x016F0F10)
    if ((opcode & 0x0FFF0FF0u) == 0x016F0F10u) {
        uint8_t rd = (uint8_t)((opcode >> 12) & 0xF);
        uint8_t rm = (uint8_t)(opcode & 0xF);
        if (rd == 15 || rm == 15) return false;
        if (!cpu->arm7) {
            emitLoadGuestReg(p, JitPpc::R4, rm);
            *p++ = JitPpc::cntlzw(JitPpc::R3, JitPpc::R4);
            emitStoreGuestReg(p, JitPpc::R3, rd);
        }
        outCycles = 1;
        return true;
    }

    if (isNativeMulArm(cpu->arm7, opcode) || (cpu->arm7 && isNativeArm7Mul(opcode))) {
        const uint8_t rdHi = (uint8_t)((opcode >> 16) & 0xF), rdLo = (uint8_t)((opcode >> 12) & 0xF);
        const uint8_t rs = (uint8_t)((opcode >> 8) & 0xF), rm = (uint8_t)(opcode & 0xF);
        const bool lng = (opcode & 0x00800000u) != 0, acc = (opcode & 0x00200000u) != 0;
        const bool sgn = (opcode & 0x00400000u) != 0;
        emitLoadGuestReg(p, JitPpc::R4, rm);
        emitLoadGuestReg(p, JitPpc::R5, rs);
        *p++ = JitPpc::mullw(JitPpc::R3, JitPpc::R4, JitPpc::R5);
        if (!lng) {
            if (acc) {
                emitLoadGuestReg(p, JitPpc::R6, rdLo);
                *p++ = JitPpc::add(JitPpc::R3, JitPpc::R3, JitPpc::R6);
            }
            emitStoreGuestReg(p, JitPpc::R3, rdHi);
        } else {
            *p++ = sgn ? JitPpc::mulhw(JitPpc::R7, JitPpc::R4, JitPpc::R5)
                       : JitPpc::mulhwu(JitPpc::R7, JitPpc::R4, JitPpc::R5);
            if (acc) {
                uint8_t loR = regOrLoad(p, rdLo, JitPpc::R6);
                uint8_t hiR = regOrLoad(p, rdHi, JitPpc::R8);
                *p++ = JitPpc::addc(JitPpc::R3, JitPpc::R3, loR);
                *p++ = JitPpc::adde(JitPpc::R7, JitPpc::R7, hiR);
            }
            emitStoreGuestReg(p, JitPpc::R3, rdLo);
            emitStoreGuestReg(p, JitPpc::R7, rdHi);
        }
        if (cpu->arm7) {
            // Exact ARM7TDMI variable multiplier cycles into R3 via cntlzw:
            // unsigned: 4 - (cntlzw(rs | 1) >> 3), signed: 4 - (cntlzw((rs ^ (rs >> 31)) | 1) >> 3)
            const int base = lng ? (acc ? 3 : 2) : (acc ? 2 : 1);
            if (!lng || sgn) {
                *p++ = JitPpc::srawi(JitPpc::R7, JitPpc::R5, 31);
                *p++ = JitPpc::xor_(JitPpc::R6, JitPpc::R5, JitPpc::R7);
            } else {
                *p++ = JitPpc::mr(JitPpc::R6, JitPpc::R5);
            }
            *p++ = JitPpc::ori(JitPpc::R6, JitPpc::R6, 1);
            *p++ = JitPpc::cntlzw(JitPpc::R6, JitPpc::R6);
            *p++ = JitPpc::srwi(JitPpc::R6, JitPpc::R6, 3);
            *p++ = JitPpc::subfic(JitPpc::R3, JitPpc::R6, (int16_t)(4 + base));
            outCycles = 4 + base; // upper bound for fastDispatch event-budget check
            return true;
        }
        outCycles = lng ? 3 : 2;
        return true;
    }

    if (isNativeDspMulArm(cpu->arm7, opcode)) {
        return emitNativeDspMulArm(p, cpu, opcode, outCycles);
    }

    // Data processing: bits 27..26 == 00
    if ((opcode & 0x0C000000u) != 0x00000000u) return false;

    bool isImm = (opcode & (1u << 25)) != 0;
    const bool regShift = !isImm && isRegShiftAluArm(cpu->arm7, opcode);
    if (!isImm) {
        // Reject multiplies / misc / halfword transfers (bit 4 == 1)
        if ((opcode & (1u << 4)) != 0 && !regShift) return false;
    }

    uint8_t aluOp = (uint8_t)((opcode >> 21) & 0xF);
    bool rawSetFlags = (opcode & (1u << 20)) != 0;
    uint8_t rn = (uint8_t)((opcode >> 16) & 0xF);
    uint8_t rd = (uint8_t)((opcode >> 12) & 0xF);

    // Exclude MSR/MRS encodings (aluOp 8..11 with rawSetFlags == false)
    if (aluOp >= 0x8 && aluOp <= 0xB && !rawSetFlags) return false;
    // Exclude R15 writes (branches/pipeline flushes)
    if (rd == 15) return false;
    // ADC/SBC/RSC (both non-S and S==1) are emitted natively via PPC XER.CA (addic + adde/subfe).
    if (!isImm && !regShift) {
        uint8_t shiftType = (uint8_t)((opcode >> 5) & 0x3);
        uint8_t shiftImm = (uint8_t)((opcode >> 7) & 0x1F);
        // RRX (shiftType == 3 && shiftImm == 0) uses CPSR.C; leave to fallback
        if (shiftType == 3 && shiftImm == 0) return false;
    }

    bool setFlags = rawSetFlags && emitFlags;
    // Test/compare with dead flags is a 1-cycle no-op
    if (aluOp >= 0x8 && aluOp <= 0xB && !setFlags) {
        outCycles = regShift ? 2 : 1;
        return true;
    }

    // Prepare operand 2 in R5 (and track shifter carry-out for logical S==1 ops)
    bool logicalOp = (aluOp == 0x0 || aluOp == 0x1 || aluOp == 0x8 || aluOp == 0x9 || aluOp == 0xC || aluOp == 0xD ||
                      aluOp == 0xE || aluOp == 0xF);
    bool hasShifterCarry = false;
    uint8_t carrySrcReg = 0;
    uint8_t carrySrcBit = 0;

    // Fast single-instruction immediate folding for non-flag ARM ALU ops
    if (isImm && !setFlags) {
        uint32_t imm8 = opcode & 0xFFu;
        uint8_t rot = (uint8_t)((opcode >> 7) & 0x1Eu);
        uint32_t val = rot ? ((imm8 << (32 - rot)) | (imm8 >> rot)) : imm8;
        if (aluOp == 0xD) { // MOV Rd, #imm
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            emitLoadImm32(p, dst, val);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if (aluOp == 0xF) { // MVN Rd, #imm
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            emitLoadImm32(p, dst, ~val);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if (aluOp == 0x4 && (int32_t)val >= -32768 && (int32_t)val <= 32767) { // ADD Rd, Rn, #simm16
            uint8_t op1 = regOrLoad(p, rn, JitPpc::R4);
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            if (val != 0 || dst != op1) *p++ = JitPpc::addi(dst, op1, (int16_t)val);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if (aluOp == 0x2 && (int32_t)(-(int32_t)val) >= -32768 && (int32_t)(-(int32_t)val) <= 32767 &&
            val != 0x80000000u) { // SUB Rd, Rn, #simm16
            uint8_t op1 = regOrLoad(p, rn, JitPpc::R4);
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            int16_t neg = (int16_t)(-(int32_t)val);
            if (neg != 0 || dst != op1) *p++ = JitPpc::addi(dst, op1, neg);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if (aluOp == 0xC && val <= 0xFFFFu) { // ORR Rd, Rn, #uimm16
            uint8_t op1 = regOrLoad(p, rn, JitPpc::R4);
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            *p++ = JitPpc::ori(dst, op1, (uint16_t)val);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
        if (aluOp == 0x1 && val <= 0xFFFFu) { // EOR Rd, Rn, #uimm16
            uint8_t op1 = regOrLoad(p, rn, JitPpc::R4);
            uint8_t dst = regOrScratch(rd, JitPpc::R3);
            *p++ = JitPpc::xori(dst, op1, (uint16_t)val);
            commitGuestReg(p, rd, dst);
            outCycles = 1;
            return true;
        }
    }

    uint8_t op2 = JitPpc::R5;
    if (isImm) {
        uint32_t imm8 = opcode & 0xFFu;
        uint8_t rot = (uint8_t)((opcode >> 7) & 0x1Eu);
        uint32_t val = rot ? ((imm8 << (32 - rot)) | (imm8 >> rot)) : imm8;
        if (!(aluOp == 0xA && val == 0u)) emitLoadImm32(p, JitPpc::R5, val);
        if (setFlags && logicalOp && rot != 0) {
            hasShifterCarry = true;
            carrySrcReg = JitPpc::R5;
            carrySrcBit = 31; // bit 31 of rotated val equals imm8[rot - 1]
        }
    } else if (regShift) {
        // Amount = low byte of Rs. LSL/LSR give 0 from 32 up, ASR saturates, ROR wraps.
        uint8_t rm = (uint8_t)(opcode & 0xF);
        uint8_t rs = (uint8_t)((opcode >> 8) & 0xF);
        uint8_t shiftType = (uint8_t)((opcode >> 5) & 0x3);
        uint8_t rsReg = regOrLoad(p, rs, JitPpc::R6);
        uint8_t rmReg = regOrLoad(p, rm, JitPpc::R8);
        *p++ = JitPpc::rlwinm(JitPpc::R6, rsReg, 0, 24, 31); // R6 = shift amount (Rs & 0xFF)
        if (setFlags && logicalOp) {
            hasShifterCarry = true;
            carrySrcReg = JitPpc::R10;
            carrySrcBit = 0;
            uint8_t cr = cpsrOrLoad(p, JitPpc::R10);
            *p++ = JitPpc::rlwinm(JitPpc::R10, cr, 3, 31, 31); // R10 = old CPSR.C (used if R6 == 0)
        }
        if (shiftType == 3) {
            *p++ = JitPpc::neg(JitPpc::R7, JitPpc::R6); // rotate left by -n (mod 32)
            *p++ = JitPpc::rlwnm(JitPpc::R5, rmReg, JitPpc::R7, 0, 31);
            if (setFlags && logicalOp) {
                *p++ = JitPpc::cmpwi(1, JitPpc::R6, 0);
                uint32_t *bZero = p++;
                *p++ = JitPpc::srwi(JitPpc::R10, JitPpc::R5, 31);
                *bZero = JitPpc::beq((int16_t)((p - bZero) * 4), 1);
            }
        } else {
            if (setFlags && logicalOp) {
                *p++ = JitPpc::cmpwi(1, JitPpc::R6, 0);
                uint32_t *bZero = p++;
                if (shiftType == 0) {
                    *p++ = JitPpc::cmplwi(1, JitPpc::R6, 32);
                    uint32_t *bGt = p++;
                    *p++ = JitPpc::subfic(JitPpc::R7, JitPpc::R6, 32);
                    *p++ = JitPpc::srw(JitPpc::R10, rmReg, JitPpc::R7);
                    uint32_t *bDone = p++;
                    *bGt = JitPpc::bgt((int16_t)((p - bGt) * 4), 1);
                    *p++ = JitPpc::li(JitPpc::R10, 0);
                    *bDone = JitPpc::b((int32_t)((p - bDone) * 4));
                } else if (shiftType == 1) {
                    *p++ = JitPpc::cmplwi(1, JitPpc::R6, 32);
                    uint32_t *bGt = p++;
                    *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R6, -1);
                    *p++ = JitPpc::srw(JitPpc::R10, rmReg, JitPpc::R7);
                    uint32_t *bDone = p++;
                    *bGt = JitPpc::bgt((int16_t)((p - bGt) * 4), 1);
                    *p++ = JitPpc::li(JitPpc::R10, 0);
                    *bDone = JitPpc::b((int32_t)((p - bDone) * 4));
                } else {
                    *p++ = JitPpc::addi(JitPpc::R7, JitPpc::R6, -1);
                    *p++ = JitPpc::cmplwi(1, JitPpc::R7, 31);
                    uint32_t *bLe = p++;
                    *p++ = JitPpc::li(JitPpc::R7, 31);
                    *bLe = JitPpc::ble((int16_t)((p - bLe) * 4), 1);
                    *p++ = JitPpc::srw(JitPpc::R10, rmReg, JitPpc::R7);
                }
                *bZero = JitPpc::beq((int16_t)((p - bZero) * 4), 1);
            }
            *p++ = JitPpc::cmplwi(1, JitPpc::R6, 32);
            uint32_t *b = p++;
            *p++ = JitPpc::li(JitPpc::R6, 32); // slw/srw/sraw use 6 bits: 32 = "all out"
            *b = JitPpc::blt((int16_t)((p - b) * 4), 1);
            if (shiftType == 0)
                *p++ = JitPpc::slw(JitPpc::R5, rmReg, JitPpc::R6);
            else if (shiftType == 1)
                *p++ = JitPpc::srw(JitPpc::R5, rmReg, JitPpc::R6);
            else
                *p++ = JitPpc::sraw(JitPpc::R5, rmReg, JitPpc::R6);
        }
    } else {
        uint8_t rm = (uint8_t)(opcode & 0xF);
        uint8_t shiftType = (uint8_t)((opcode >> 5) & 0x3);
        uint8_t shiftImm = (uint8_t)((opcode >> 7) & 0x1F);
        // RRX (shiftType == 3 && shiftImm == 0) uses CPSR.C; leave to fallback
        if (shiftType == 3 && shiftImm == 0) return false;

        if (setFlags && logicalOp && !(shiftType == 0 && shiftImm == 0)) {
            hasShifterCarry = true;
            uint8_t rmReg = regOrLoad(p, rm, JitPpc::R10);
            carrySrcReg = rmReg;
            if (shiftType == 0) { // LSL (shiftImm > 0)
                *p++ = JitPpc::slwi(JitPpc::R5, rmReg, shiftImm);
                carrySrcBit = (uint8_t)(32 - shiftImm);
            } else if (shiftType == 1) { // LSR
                if (shiftImm == 0)
                    *p++ = JitPpc::li(JitPpc::R5, 0);
                else
                    *p++ = JitPpc::srwi(JitPpc::R5, rmReg, shiftImm);
                carrySrcBit = (uint8_t)(shiftImm ? (shiftImm - 1) : 31);
            } else if (shiftType == 2) { // ASR
                *p++ = JitPpc::srawi(JitPpc::R5, rmReg, (uint8_t)(shiftImm ? shiftImm : 31));
                carrySrcBit = (uint8_t)(shiftImm ? (shiftImm - 1) : 31);
            } else { // ROR (shiftImm > 0)
                *p++ = JitPpc::rotrwi(JitPpc::R5, rmReg, shiftImm);
                carrySrcBit = (uint8_t)(shiftImm - 1);
            }
        } else if (shiftType == 0 && shiftImm == 0) {
            op2 = regOrLoad(p, rm, JitPpc::R5);
        } else {
            uint8_t rmReg = regOrLoad(p, rm, JitPpc::R5);
            if (shiftType == 0) { // LSL
                *p++ = JitPpc::slwi(JitPpc::R5, rmReg, shiftImm);
            } else if (shiftType == 1) { // LSR
                if (shiftImm == 0)
                    *p++ = JitPpc::li(JitPpc::R5, 0);
                else
                    *p++ = JitPpc::srwi(JitPpc::R5, rmReg, shiftImm);
            } else if (shiftType == 2) { // ASR
                *p++ = JitPpc::srawi(JitPpc::R5, rmReg, (uint8_t)(shiftImm ? shiftImm : 31));
            } else { // ROR (shiftImm != 0)
                *p++ = JitPpc::rotrwi(JitPpc::R5, rmReg, shiftImm);
            }
        }
    }

    // Resolve Rn directly (zero-copy when cached) for binary ops
    uint8_t op1 = JitPpc::R4;
    if (aluOp != 0xD && aluOp != 0xF) {
        op1 = regOrLoad(p, rn, JitPpc::R4);
    }

    auto emitLogicalFlags = [&](uint8_t resReg) {
        if (!setFlags) return;
        if (!hasShifterCarry) {
            emitUpdateNZ(p, resReg);
        } else {
            if (s_cr6Req == CR6_ZERO) {
                *p++ = JitPpc::cmpwi(6, resReg, 0);
                s_cr6Ready = true;
                s_cr6ReadyMode = CR6_ZERO;
            }
            uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
            emitInsertBit(p, cr, resReg, 31, 31);
            *p++ = JitPpc::cntlzw(JitPpc::R7, resReg);
            emitInsertBit(p, cr, JitPpc::R7, 30, 5);
            emitInsertBit(p, cr, carrySrcReg, 29, carrySrcBit);
            commitCpsr(p, cr);
        }
    };

    uint8_t dst = regOrScratch(rd, JitPpc::R3);
    // Avoid clobbering carrySrcReg before emitLogicalFlags reads it
    if (hasShifterCarry && dst == carrySrcReg) dst = JitPpc::R3;

    switch (aluOp) {
    case 0x0: // AND
        *p++ = JitPpc::and_(dst, op1, op2);
        emitLogicalFlags(dst);
        commitGuestReg(p, rd, dst);
        break;
    case 0x1: // EOR
        *p++ = JitPpc::xor_(dst, op1, op2);
        emitLogicalFlags(dst);
        commitGuestReg(p, rd, dst);
        break;
    case 0x2: // SUB
        if (setFlags) {
            if (dst == op1 || dst == op2) dst = JitPpc::R3;
            *p++ = JitPpc::subfc(dst, op2, op1);
            emitUpdateSubNZCV(p, dst, op1, op2);
            commitGuestReg(p, rd, dst);
        } else {
            *p++ = JitPpc::subf(dst, op2, op1);
            commitGuestReg(p, rd, dst);
        }
        break;
    case 0x3: // RSB (res = op2 - op1)
        if (setFlags) {
            if (dst == op1 || dst == op2) dst = JitPpc::R3;
            *p++ = JitPpc::subfc(dst, op1, op2);
            emitUpdateSubNZCV(p, dst, op2, op1);
            commitGuestReg(p, rd, dst);
        } else {
            *p++ = JitPpc::subf(dst, op1, op2);
            commitGuestReg(p, rd, dst);
        }
        break;
    case 0x4: // ADD
        if (setFlags) {
            if (dst == op1 || dst == op2) dst = JitPpc::R3;
            *p++ = JitPpc::addc(dst, op1, op2);
            emitUpdateAddNZCV(p, dst, op1, op2);
            commitGuestReg(p, rd, dst);
        } else {
            *p++ = JitPpc::add(dst, op1, op2);
            commitGuestReg(p, rd, dst);
        }
        break;
    case 0x5: { // ADC / ADCS: Rd = op1 + op2 + C
        uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
        *p++ = JitPpc::rlwinm(JitPpc::R6, cr, 3, 31, 31); // R6 = (cpsr >> 29) & 1
        if (setFlags) {
            if (dst == op1 || dst == op2) dst = JitPpc::R3;
            *p++ = JitPpc::addic(JitPpc::R6, JitPpc::R6, -1); // XER.CA = C
            *p++ = JitPpc::adde(dst, op1, op2);
            emitUpdateAddNZCV(p, dst, op1, op2);
        } else {
            *p++ = JitPpc::add(JitPpc::R3, op1, op2);
            *p++ = JitPpc::add(dst, JitPpc::R3, JitPpc::R6);
        }
        commitGuestReg(p, rd, dst);
        break;
    }
    case 0x6: { // SBC / SBCS: Rd = op1 - op2 - !C
        uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
        *p++ = JitPpc::rlwinm(JitPpc::R6, cr, 3, 31, 31);
        if (setFlags) {
            if (dst == op1 || dst == op2) dst = JitPpc::R3;
            *p++ = JitPpc::addic(JitPpc::R6, JitPpc::R6, -1); // XER.CA = C
            *p++ = JitPpc::subfe(dst, op2, op1);
            emitUpdateSubNZCV(p, dst, op1, op2);
        } else {
            *p++ = JitPpc::addi(JitPpc::R6, JitPpc::R6, -1); // R6 = C - 1 = -!C
            *p++ = JitPpc::subf(JitPpc::R3, op2, op1);
            *p++ = JitPpc::add(dst, JitPpc::R3, JitPpc::R6);
        }
        commitGuestReg(p, rd, dst);
        break;
    }
    case 0x7: { // RSC / RSCS: Rd = op2 - op1 - !C
        uint8_t cr = cpsrOrLoad(p, JitPpc::R6);
        *p++ = JitPpc::rlwinm(JitPpc::R6, cr, 3, 31, 31);
        if (setFlags) {
            if (dst == op1 || dst == op2) dst = JitPpc::R3;
            *p++ = JitPpc::addic(JitPpc::R6, JitPpc::R6, -1); // XER.CA = C
            *p++ = JitPpc::subfe(dst, op1, op2);
            emitUpdateSubNZCV(p, dst, op2, op1);
        } else {
            *p++ = JitPpc::addi(JitPpc::R6, JitPpc::R6, -1); // R6 = C - 1 = -!C
            *p++ = JitPpc::subf(JitPpc::R3, op1, op2);
            *p++ = JitPpc::add(dst, JitPpc::R3, JitPpc::R6);
        }
        commitGuestReg(p, rd, dst);
        break;
    }
    case 0x8: // TST
        *p++ = JitPpc::and_(JitPpc::R3, op1, op2);
        emitLogicalFlags(JitPpc::R3);
        break;
    case 0x9: // TEQ
        *p++ = JitPpc::xor_(JitPpc::R3, op1, op2);
        emitLogicalFlags(JitPpc::R3);
        break;
    case 0xA: // CMP
        if (isImm && (opcode & 0xFFu) == 0u) {
            emitUpdateCmpZero(p, op1);
        } else {
            *p++ = JitPpc::subfc(JitPpc::R3, op2, op1);
            emitUpdateSubNZCV(p, JitPpc::R3, op1, op2);
        }
        break;
    case 0xB: // CMN
        *p++ = JitPpc::addc(JitPpc::R3, op1, op2);
        emitUpdateAddNZCV(p, JitPpc::R3, op1, op2);
        break;
    case 0xC: // ORR
        *p++ = JitPpc::or_(dst, op1, op2);
        emitLogicalFlags(dst);
        commitGuestReg(p, rd, dst);
        break;
    case 0xD: // MOV
        if (dst != op2) *p++ = JitPpc::mr(dst, op2);
        emitLogicalFlags(dst);
        commitGuestReg(p, rd, dst);
        break;
    case 0xE: // BIC
        *p++ = JitPpc::andc(dst, op1, op2);
        emitLogicalFlags(dst);
        commitGuestReg(p, rd, dst);
        break;
    case 0xF: // MVN
        *p++ = JitPpc::not_(dst, op2);
        emitLogicalFlags(dst);
        commitGuestReg(p, rd, dst);
        break;
    default:
        return false;
    }

    outCycles = regShift ? 2 : 1;
    return true;
}

void *ArmPpcJit::compileStub(Interpreter *cpu, uint32_t instrPC, uint32_t opcode, bool thumb)
{
    s_linkOn = false;
    s_dynLinkOn = false;
    s_linkBudget = 0; // v1.119: linking is for blocks only
    ensureSpace(MAX_STUB_WORDS + 320);
    ensureSlowTramp(cpu);
    alignCodePool();
    uint32_t *start = codePool + poolWordsUsed;
    uint32_t *p = start;
    int cpuIdx = cpu->arm7 ? 1 : 0;

#if NOODS_JIT_BLOCKS
    int nativeCycles = 0;
    // Native loads/stores/push/pop call slow-path helpers with bctrl, which clobbers LR. Blocks restore LR in
    // their epilogue; single-instruction stubs do not, so memory ops in stubs take the plain helper tail call.
    s_emitInstrR15 = instrPC + (thumb ? 4u : 8u);
    bool memStub = thumb ? (isNativeLoadThumb((uint16_t)opcode) || isNativeStoreThumb((uint16_t)opcode) ||
                            isNativePushPopThumb((uint16_t)opcode))
                         : (isNativeLoadArm(cpu->arm7, opcode) || isNativeStoreArm(cpu->arm7, opcode) ||
                            isNativePushPopArm(opcode));
    bool ok = !memStub && (thumb ? emitNativeThumb(p, cpu, (uint16_t)opcode, nativeCycles)
                                 : emitNativeArm(p, cpu, opcode, nativeCycles));
    if (ok) {
        *p++ = JitPpc::li(JitPpc::R3, (int16_t)nativeCycles);
        emitExitReturn(p, false);

        size_t words = (size_t)(p - start);
        assert(words <= MAX_STUB_WORDS);
        poolWordsUsed += words;
        JIT_STAT(stats.poolWordsUsed = poolWordsUsed);
        JIT_STAT(stats.stubCompiles[cpuIdx]++);
        JIT_STAT(stats.nativeInstrs[cpuIdx]++);
        JIT_STAT(if (!stats.firstStubAddr) {
            stats.firstStubAddr = start;
            stats.firstStubWords = words;
            stats.firstStubPc = instrPC;
            stats.firstStubOpcode = opcode;
        });
        flushCodeRange(start, words * sizeof(uint32_t));
        return start;
    }
#endif

    // Phase 1 (or Phase 2 non-native fallback) stub:
    //   r3 = r31 (Interpreter *cpu)
    //   r4 = opcode (already fetched in Interpreter::runOpcode)
    //   bctrl resolved Interpreter handler (or fallback helper)
    //   bctr  jit_exit
    // Another compiled block may link directly into this 1-op fallback stub,
    // so flush pinned regs before calling the C++ handler (jit_exit does not flush).
    emitFlushPinned(p);
    *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
    emitLoadImm32(p, JitPpc::R4, thumb ? (uint32_t)(uint16_t)opcode : opcode);
    uintptr_t helperAddr = thumb ? resolveThumbHandler((uint16_t)opcode) : resolveArmHandler(opcode);
    emitLoadImm32(p, JitPpc::R12, (uint32_t)helperAddr);
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctrl();

    uintptr_t exitAddr = (uintptr_t)&jit_exit;
    emitLoadImm32(p, JitPpc::R12, (uint32_t)exitAddr);
    *p++ = JitPpc::mtctr(JitPpc::R12);
    *p++ = JitPpc::bctr();

    size_t words = (size_t)(p - start);
    assert(words <= MAX_STUB_WORDS);
    poolWordsUsed += words;
    JIT_STAT(stats.poolWordsUsed = poolWordsUsed);
    JIT_STAT(stats.stubCompiles[cpuIdx]++);
    JIT_STAT(stats.fallbackInstrs[cpuIdx]++);
    JIT_STAT(if (!stats.firstStubAddr) {
        stats.firstStubAddr = start;
        stats.firstStubWords = words;
        stats.firstStubPc = instrPC;
        stats.firstStubOpcode = opcode;
    });
    flushCodeRange(start, words * sizeof(uint32_t));
    return start;
}

static inline bool isTerminatorBranchThumb(bool arm7, uint16_t op)
{
    // Conditional branch Bcc (0xD000..0xDDFF), unconditional B (0xE000..0xE7FF),
    // BX Rs (0x4700..0x477F), BLX Rs on ARM9 (0x4780..0x47FF),
    // BL suffix (0xF800..0xFFFF), or BLX suffix on ARM9 (0xE800..0xEFFF)
    if ((op & 0xF000u) == 0xD000u && (op & 0x0F00u) < 0x0E00u) return true;
    if ((op & 0xF800u) == 0xE000u) return true;
    if ((op & 0xFF80u) == 0x4700u) return true;
    if (!arm7 && (op & 0xFF80u) == 0x4780u) return true;
    if ((op & 0xF800u) == 0xF800u) return true;
    if (!arm7 && (op & 0xF800u) == 0xE800u) return true;
    return false;
}

static inline bool isTerminatorBranchArm(bool arm7, uint32_t op)
{
    if ((op >> 28) == 0xFu) return false;
    // B / BL, BX Rm, or ARM9-only BLX Rm. ARM7 BLX stays with its interpreter handler.
    if ((op & 0x0E000000u) == 0x0A000000u) return true;
    if ((op & 0x0FFFFFF0u) == 0x012FFF10u) return true;
    if (!arm7 && (op & 0x0FFFFFF0u) == 0x012FFF30u) return true;
    return false;
}

// Unconditional ARM B/BL (cond == AL). Eligible to START a block (branch-only block).
static inline bool isUncondBranchArm(uint32_t op)
{
    return (op >> 28) == 0xEu && (op & 0x0E000000u) == 0x0A000000u;
}

// Conditional or unconditional branch/BX/BLX may START a block (branch-only block).
static inline bool isBranchHeadArm(bool arm7, uint32_t op)
{
    if ((op >> 28) == 0xFu) return false;
    if ((op & 0x0E000000u) == 0x0A000000u) return true;
    if ((op & 0x0FFFFFF0u) == 0x012FFF10u) return true;
    if (!arm7 && (op & 0x0FFFFFF0u) == 0x012FFF30u) return true;
    return false;
}

static inline bool isBranchHeadThumb(bool arm7, uint16_t op)
{
    if ((op & 0xF000u) == 0xD000u && (op & 0x0F00u) < 0x0E00u) return true;
    if ((op & 0xF800u) == 0xE000u) return true;
    if ((op & 0xFF80u) == 0x4700u) return true;
    if (!arm7 && (op & 0xFF80u) == 0x4780u) return true;
    return false;
}


static inline bool isSingleLoadThumb(uint16_t op)
{
    if ((op & 0xF800u) == 0x4800u) return true;                              // LDR Rd, [PC, #imm8]
    if ((op & 0xF000u) == 0x5000u && (op & 0x0E00u) >= 0x0600u) return true; // LDSB/LDR/LDRH/LDRB/LDSH Rd, [Rb, Ro]
    if ((op & 0xF800u) == 0x6800u) return true;                              // LDR Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x7800u) return true;                              // LDRB Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x8800u) return true;                              // LDRH Rd, [Rb, #imm5]
    if ((op & 0xF800u) == 0x9800u) return true;                              // LDR Rd, [SP, #imm8]
    return false;
}

static inline bool isSingleLoadArm(uint32_t op)
{
    uint8_t rd = (uint8_t)((op >> 12) & 0xF);
    if (rd == 15) return false;
    uint8_t rn = (uint8_t)((op >> 16) & 0xF);
    bool pre = (op & (1u << 24)) != 0;
    bool wb = (op & (1u << 21)) != 0;
    if (rn == 15 && (!pre || wb)) return false;

    // LDR / LDRB (bits 27..26 == 01, L == 1)
    if ((op & 0x0C100000u) == 0x04100000u) {
        if ((op & (1u << 25)) != 0) { // Register offset
            if ((op & (1u << 4)) != 0) return false;
            if ((op & 0xFu) == 15u) return false;
        }
        return true;
    }
    // LDRH / LDRSB / LDRSH (bits 27..25 == 000, L == 1, bits 7..4 == 1011/1101/1111)
    if ((op & 0x0E100090u) == 0x00100090u && (op & 0x00000060u) != 0) {
        if ((op & (1u << 22)) == 0) { // Register offset
            if ((op & 0x00000F00u) != 0) return false;
            if ((op & 0xFu) == 15u) return false;
        }
        return true;
    }
    return false;
}

static inline bool canTranslateNativeThumb(bool arm7, uint16_t opcode)
{
    if (isNativeLoadThumb(opcode)) return true;
    if (isNativeStoreThumb(opcode)) return true;
    if (isNativePushPopThumb(opcode)) return true;
    switch (opcode >> 13) {
    case 0:
    case 1:
        return true;
    case 2:
        if ((opcode & 0xFC00u) == 0x4000u) {
            uint8_t aluOp = (uint8_t)((opcode >> 6) & 0xF);
            if (aluOp == 0xD) return !arm7 && !NO_TMUL; // v1.113: MUL, fixed 4 cycles and N/Z only on the ARM9
            return (aluOp <= 0xCu || aluOp == 0xEu || aluOp == 0xFu);
        }
        if ((opcode & 0xFC00u) == 0x4400u) {
            uint8_t op = (uint8_t)((opcode >> 8) & 0x3);
            uint8_t rd = (uint8_t)(((opcode >> 4) & 0x8) | (opcode & 0x7));
            if (op == 0 && rd != 15) return true;
            if (op == 1) return true;
            if (op == 2 && rd != 15) return true;
        }
        return false;
    case 5:
        return ((opcode & 0xF800u) == 0xA000u || (opcode & 0xF800u) == 0xA800u || (opcode & 0xFF00u) == 0xB000u);
    case 7:
        return ((opcode & 0xF800u) == 0xF000u);
    default:
        return false;
    }
}

// v1.113: ARM9 data processing with a register-specified shift (Rm shifted by Rs).
// Logical S forms need the shifter carry and stay with the interpreter; so does any PC operand.
static inline bool isRegShiftAluArm(bool arm7, uint32_t opcode)
{
    (void)arm7;
    if ((opcode & 0x0E000090u) != 0x00000010u) return false;
    if (((opcode >> 12) & 0xFu) == 15u || ((opcode >> 16) & 0xFu) == 15u || ((opcode >> 8) & 0xFu) == 15u ||
        (opcode & 0xFu) == 15u)
        return false;
    uint8_t aluOp = (uint8_t)((opcode >> 21) & 0xFu);
    bool s = (opcode & (1u << 20)) != 0;
    if (aluOp >= 0x8u && aluOp <= 0xBu && !s) return false;
    return true;
}

// ---------------------------------------------------------------------------
static inline bool canTranslateNativeArm(bool arm7, uint32_t opcode)
{
    if (isNativeLoadArm(arm7, opcode)) return true;
    if (isNativeStoreArm(arm7, opcode)) return true;
    if (isNativeSwpArm(opcode)) return true;
    if (isNativePushPopArm(opcode)) return true;
    if (isNativeMrcArm(arm7, opcode)) return true;
    if (isNativeMcrNopArm(arm7, opcode)) return true;
    if (isNativeMrsAllArm(opcode) || isNativeMsrCpsrRegArm(opcode)) return true;
#if NOODS_JIT_PSR_COMPILE
    if (!arm7 && (isNativeMsrRegArm(false, opcode) || isNativeMsrImmArm(false, opcode))) {
        return s_psrCpu ? ArmPpcJit::psrArmCompilable(s_psrCpu, opcode) : false;
    }
#endif
    if ((opcode & 0x0C000000u) != 0x00000000u) return false;
    bool isImm = (opcode & (1u << 25)) != 0;
    if (!isImm) {
        if ((opcode & (1u << 4)) != 0) {
            if ((opcode & 0x0FFF0FF0u) == 0x016F0F10u) {
                uint8_t rd = (uint8_t)((opcode >> 12) & 0xF);
                uint8_t rm = (uint8_t)(opcode & 0xF);
                return (rd != 15 && rm != 15);
            }
            return isRegShiftAluArm(arm7, opcode) || isNativeMulArm(arm7, opcode) || isNativeDspMulArm(arm7, opcode);
        }
        uint8_t shiftType = (uint8_t)((opcode >> 5) & 0x3);
        uint8_t shiftImm = (uint8_t)((opcode >> 7) & 0x1F);
        if (shiftType == 3 && shiftImm == 0) return false;
    }
    uint8_t rd = (uint8_t)((opcode >> 12) & 0xF);
    if (rd == 15) return false;
    uint8_t aluOp = (uint8_t)((opcode >> 21) & 0xF);
    bool setFlags = (opcode & (1u << 20)) != 0;
    if (aluOp >= 0x8 && aluOp <= 0xB && !setFlags) return false;
    (void)arm7;
    return true;
}

// v1.81: predicated (conditional) ARM data-processing instructions.
//
// ARM9/ARM7 execute any instruction conditionally. Historically any cond != AL
// terminated a block, so blocks averaged 2-3 instructions and a third of all
// dispatches fell back to the interpreter. We can translate them inline instead,
// guarded by a PPC condition-register test.
//
// Only instructions whose interpreter cycle cost is exactly 1 are eligible, so
// the compile-time cycle accounting is identical whether the guard fires or not
// (the interpreter charges 1 cycle for a skipped conditional instruction, and
// register-specified shifts - the only ALU case costing 2 - are excluded).
static inline bool isCondSafeArm(uint32_t opcode)
{
    if ((opcode & 0x0C000000u) != 0x00000000u) return false; // data processing only
    if ((opcode >> 28) == 0xFu) return false;                // NV is not materialisable in CR
    if (((opcode >> 12) & 0xFu) == 0xFu) return false;       // R15 destination
    bool isImm = (opcode & (1u << 25)) != 0;
    if (!isImm) {
        if ((opcode & (1u << 4)) != 0) return false; // multiply / swap / halfword / reg-shift
        uint8_t shiftType = (uint8_t)((opcode >> 5) & 0x3u);
        uint8_t shiftImm = (uint8_t)((opcode >> 7) & 0x1Fu);
        if (shiftType == 3u && shiftImm == 0u) return false; // RRX reads CPSR.C
    }
    // An instruction that reads R15 materialises it with a store that is emitted
    // after the guard: if the guard skips the body, the compile-time
    // appliedPcDelta bookkeeping still advances and the block's exit R15 fix-up
    // adds the wrong delta.  Predicating PC reads is not worth modelling.
    if (((opcode >> 16) & 0xFu) == 0xFu) return false;   // Rn == PC
    if (!isImm && (opcode & 0xFu) == 0xFu) return false; // Rm == PC
    uint8_t aluOp = (uint8_t)((opcode >> 21) & 0xFu);
    bool s = (opcode & (1u << 20)) != 0;
    if (aluOp >= 0x8u && aluOp <= 0xBu && !s) return false; // MRS/MSR encoding space
    return true;
}

static inline bool isCondSafeMemArm(bool arm7, uint32_t opcode)
{
    if (arm7) return false; // ARM7 loads/stores cost 3 cycles vs 1 when skipped
    uint8_t cond = (uint8_t)(opcode >> 28);
    if (cond == 0xEu || cond == 0xFu) return false;
    if (!isNativeLoadArm(false, opcode) && !isNativeStoreArm(false, opcode)) return false;
    if (((opcode >> 16) & 0xFu) == 15u) return false; // Rn == PC
    const bool single = (opcode & 0x0C000000u) == 0x04000000u;
    if (single ? ((opcode & (1u << 25)) != 0u) : ((opcode & (1u << 22)) == 0u)) {
        if ((opcode & 0xFu) == 15u) return false; // Rm == PC
    }
    return true;
}

// CPSR NZCV are copied into CR0 as {LT,GT,EQ,SO} = {N,Z,C,V} with one mtcrf.
// Emit the CR test for an ARM condition. Returns false for AL/NV (no guard).
// `trueWhenSet` says whether the tested bit holds the condition's *true* value;
// the caller turns that into the polarity of the skip branch. Keeping the
// polarity here (rather than in a second table) matters: for LS/LE the CR7
// temporary holds the complementary result (HI/GT), which an earlier version
// of this code got backwards.
static inline bool emitCondTest(uint32_t *&p, uint8_t cond, uint32_t *&slot, uint8_t &bi, bool &trueWhenSet)
{
    // CR0 bit numbers: 0=N, 1=Z, 2=C, 3=V
    trueWhenSet = true;
    switch (cond) {
    case 0x0:
        bi = 1;
        break; // EQ: Z
    case 0x1:
        bi = 1;
        trueWhenSet = false;
        break; // NE: !Z
    case 0x2:
        bi = 2;
        break; // CS: C
    case 0x3:
        bi = 2;
        trueWhenSet = false;
        break; // CC: !C
    case 0x4:
        bi = 0;
        break; // MI: N
    case 0x5:
        bi = 0;
        trueWhenSet = false;
        break; // PL: !N
    case 0x6:
        bi = 3;
        break; // VS: V
    case 0x7:
        bi = 3;
        trueWhenSet = false;
        break;                           // VC: !V
    case 0x8:                            // HI: C && !Z
        *p++ = JitPpc::crnor(28, 1, 1);  // CR7[0] = !Z
        *p++ = JitPpc::crand(28, 2, 28); // CR7[0] = C & !Z
        bi = 28;
        break;
    case 0x9:                            // LS: !(C && !Z)
        *p++ = JitPpc::crnor(28, 1, 1);  // CR7[0] = !Z
        *p++ = JitPpc::crand(28, 2, 28); // CR7[0] = C & !Z  (= HI, i.e. !LS)
        bi = 28;
        trueWhenSet = false;
        break;
    case 0xA: // GE: N == V
        *p++ = JitPpc::creqv(28, 0, 3);
        bi = 28;
        break;
    case 0xB: // LT: N != V
        *p++ = JitPpc::crxor(28, 0, 3);
        bi = 28;
        break;
    case 0xC: // GT: !Z && (N == V)
        *p++ = JitPpc::creqv(28, 0, 3);
        *p++ = JitPpc::crnor(29, 1, 1);
        *p++ = JitPpc::crand(28, 28, 29);
        bi = 28;
        break;
    case 0xD: // LE: !(!Z && (N == V))
        *p++ = JitPpc::creqv(28, 0, 3);
        *p++ = JitPpc::crnor(29, 1, 1);
        *p++ = JitPpc::crand(28, 28, 29); // CR7[0] = GT, i.e. !LE
        bi = 28;
        trueWhenSet = false;
        break;
    default:
        return false; // AL / NV: no guard
    }
    slot = p; // patched to "branch if condition false"
    *p++ = JitPpc::bc(4, bi, 0);
    return true;
}

static inline uint32_t computeTailHash(const uint8_t *pcData0, uint16_t instrCount, bool thumb)
{
    uint32_t h = 2166136261u;
    for (uint16_t m = 2; m < instrCount; m++) {
        uint32_t opM = thumb ? (uint32_t)U8TO16(pcData0 + (m - 2) * 2, 0) : (uint32_t)U8TO32(pcData0 + (m - 2) * 4, 0);
        h = (h ^ opM) * 16777619u;
    }
    return h;
}

static inline bool instrReadsPCThumb(uint16_t op)
{
    if ((op & 0xF800u) == 0xA000u) return true; // ADD Rd, PC, #imm8
    if ((op & 0xF800u) == 0xF000u) return true; // BL setup
    if ((op & 0xFC00u) == 0x4400u) {            // High register op
        uint8_t rd = (uint8_t)(((op >> 4) & 0x8) | (op & 0x7));
        uint8_t rs = (uint8_t)((op >> 3) & 0xF);
        if (rd == 15 || rs == 15) return true;
    }
    return false;
}

static inline bool instrReadsPCArm(uint32_t op)
{
    if (isNativePushPopArm(op) || isNativeSwpArm(op)) return false;
    if (isNativeMrcArm(false, op) || isNativeMcrNopArm(false, op) || isNativeMrsAllArm(op) || isNativeMsrCpsrRegArm(op))
        return false;
    if (isMemClassArm(op)) {
        if (((op >> 16) & 0xFu) == 15u) return true;
        bool regOff = ((op & 0x0C000000u) == 0x04000000u) ? ((op & (1u << 25)) != 0) : ((op & (1u << 22)) == 0);
        return regOff && (op & 0xFu) == 15u;
    }
    if ((op & 0x0FFF0FF0u) == 0x016F0F10u) return false; // CLZ has 0xF in bits 19..16
    if (isNativeMulArm(false, op)) return false;
    if (isNativeDspMulArm(false, op)) return false;
    uint8_t aluOp = (uint8_t)((op >> 21) & 0xF);
    uint8_t rn = (uint8_t)((op >> 16) & 0xF);
    if (aluOp != 0xD && aluOp != 0xF && rn == 15) return true;
    bool isImm = (op & (1u << 25)) != 0;
    if (!isImm && (op & 0xFu) == 15) return true;
    return false;
}

// 4-bit CPSR flag mask: N=8, Z=4, C=2, V=1
static inline uint8_t thumbWrittenFlagsMask(uint16_t opcode)
{
    switch (opcode >> 13) {
    case 0: {
        uint8_t subOp = (uint8_t)((opcode >> 11) & 0x3);
        uint8_t imm5 = (uint8_t)((opcode >> 6) & 0x1F);
        if (subOp == 3) return 0xFu;              // ADD/SUB sets N,Z,C,V
        if (subOp == 0 && imm5 == 0) return 0xCu; // LSL #0 sets N,Z
        return 0xEu;                              // LSL/LSR/ASR sets N,Z,C
    }
    case 1: {
        uint8_t op = (uint8_t)((opcode >> 11) & 0x3);
        return (op == 0) ? 0xCu : 0xFu; // MOV sets N,Z; CMP/ADD/SUB sets N,Z,C,V
    }
    case 2:
        if ((opcode & 0xFC00u) == 0x4000u) {
            uint8_t aluOp = (uint8_t)((opcode >> 6) & 0xF);
            if (aluOp == 0x5 || aluOp == 0x6 || aluOp == 0x9 || aluOp == 0xA || aluOp == 0xB)
                return 0xFu; // ADC/SBC/NEG/CMP/CMN
            return 0xCu;     // AND/EOR/LSL/LSR/ASR/ROR/TST/ORR/BIC/MVN (shifts preserve C when Rs==0)
        }
        if ((opcode & 0xFC00u) == 0x4400u) {
            uint8_t op = (uint8_t)((opcode >> 8) & 0x3);
            return (op == 1) ? 0xFu : 0x0u; // High-reg CMP sets N,Z,C,V; ADD/MOV set none
        }
        return 0x0u;
    default:
        return 0x0u;
    }
}

static inline uint8_t armWrittenFlagsMask(bool arm7, uint32_t opcode)
{
    if (isMemClassArm(opcode)) return 0x0u;
    if (isNativeMrcArm(arm7, opcode) || isNativeMcrNopArm(arm7, opcode)) return 0x0u;
    if (isNativeMrsAllArm(opcode)) return 0x0u;
    if (isNativeMsrCpsrRegArm(opcode)) return (opcode & (1u << 19)) ? 0xFu : 0x0u;
    // v1p190: MSR CPSR with the flags byte writes N,Z,C,V,Q through cpu->cpsr, which the
    // block's CR0 tag does not see. Report them so the native path re-tags or a later
    // predicated instruction re-reads CPSR.
    // v1p190: these forms read or write cpu->cpsr directly, so a CR0 tag cached before the
    // instruction no longer describes CPSR afterwards. Reporting all four flags closes the
    // block's condition group here and the next predicated instruction re-tags CR0.
    if (!arm7 && (isNativeMsrRegArm(false, opcode) || isNativeMsrImmArm(false, opcode)) && (opcode & (1u << 19)))
        return 0xFu;
    if ((opcode & 0x0FFF0FF0u) == 0x016F0F10u) return 0x0u; // CLZ
    if (isNativeMulArm(false, opcode)) return 0x0u;
    if (isNativeDspMulArm(false, opcode)) return 0x0u;
    bool setFlags = (opcode & (1u << 20)) != 0;
    if (!setFlags) return 0x0u;
    uint8_t aluOp = (uint8_t)((opcode >> 21) & 0xF);
    if ((aluOp >= 0x2 && aluOp <= 0x7) || aluOp == 0xA || aluOp == 0xB) {
        return 0xFu; // SUBS/RSBS/ADDS/ADCS/SBCS/RSCS/CMP/CMN set N,Z,C,V
    }
    bool isImm = (opcode & (1u << 25)) != 0;
    if (isImm) {
        uint8_t rot = (uint8_t)((opcode >> 7) & 0x1Eu);
        return rot ? 0xEu : 0xCu;
    } else {
        // Register shift only updates C when (Rs & 0xFF) != 0, so it cannot kill C liveness.
        if ((opcode & (1u << 4)) != 0) return 0xCu;
        uint8_t shiftType = (uint8_t)((opcode >> 5) & 0x3);
        uint8_t shiftImm = (uint8_t)((opcode >> 7) & 0x1F);
        return (shiftType == 0 && shiftImm == 0) ? 0xCu : 0xEu;
    }
}

static inline bool armReadsCarry(uint32_t opcode)
{
    if (isMemClassArm(opcode)) return false;
    if (isNativeMrcArm(false, opcode) || isNativeMcrNopArm(false, opcode) || isNativeMrsAllArm(opcode) ||
        isNativeMsrCpsrRegArm(opcode))
        return false;
    if ((opcode & 0x0FFF0FF0u) == 0x016F0F10u) return false;
    if (isNativeMulArm(false, opcode)) return false;
    if (isNativeDspMulArm(false, opcode)) return false;
    uint8_t aluOp = (uint8_t)((opcode >> 21) & 0xF);
    return (aluOp == 0x5 || aluOp == 0x6 || aluOp == 0x7);
}

#define BLK_N(x)    ((x) & 0xFFu)
#define BLK_PREF(x) ((x) & 0xFFu)
#define BLK_LOOP(x) (((x) >> 8) & 0xFFu)

// Purity classification for poll-loop skipping. 1 = pure (register-only), 2 = pure iff the load address is
// side-effect free (checked at runtime), 0 = impure (stores, system/coprocessor, exception return, MSR/MRS, etc.).
static inline int armPurity(uint32_t op)
{
    if ((op >> 28) == 0xFu) return 0;
    if ((op & 0x0E000000u) == 0x0A000000u) return 1; // B / BL
    if ((op & 0x0E000000u) == 0x08000000u) return 0; // LDM / STM
    if ((op & 0x0C000000u) == 0x0C000000u) return 0; // coprocessor / SWI
    if ((op & 0x0C000000u) == 0x04000000u) {         // single data transfer
        if (!(op & 0x00100000u)) return 0;           // store
        if (op & 0x02000000u) return 0;              // register offset: not analysed
        return 2;
    }
    if ((op & 0x0E000090u) == 0x00000090u) { // multiply / swap / halfword transfer
        if ((op & 0x60u) == 0) {
            if ((op & 0x0FC000F0u) == 0x00000090u) return 1; // MUL / MLA
            if ((op & 0x0F8000F0u) == 0x00800090u) return 1; // UMULL .. SMLAL
            return 0;                                        // SWP / SWPB
        }
        if (!(op & 0x00100000u)) return 0; // halfword store
        if (!(op & 0x00400000u)) return 0; // register offset
        return 2;
    }
    if (isNativeDspMulArm(false, op)) return 1;
    uint32_t dpOp = (op >> 21) & 0xFu; // data processing / PSR transfer
    bool s = (op & 0x00100000u) != 0;
    if (dpOp >= 8u && dpOp <= 11u && !s) return 0; // MRS / MSR / BX / CLZ / ...
    if (s && ((op >> 12) & 0xFu) == 15u) return 0; // SPSR restore form
    return 1;
}

// Runtime check for class-2 loads: the address must not touch I/O with read side effects.
static inline bool armLoadAddrOk(uint32_t op, uint32_t base)
{
    bool halfword = (op & 0x0E000090u) == 0x00000090u;
    uint32_t off = halfword ? (((op >> 4) & 0xF0u) | (op & 0xFu)) : (op & 0xFFFu);
    uint32_t addr = (op & 0x01000000u) ? (((op & 0x00800000u) ? base + off : base - off)) : base;
    switch (addr >> 24) {
    case 0x00:
    case 0x02:
    case 0x03:
    case 0x05:
    case 0x06:
    case 0x07:
        return true;
    case 0x04:
        return addr == 0x04000004u || addr == 0x04000006u || addr == 0x04000180u; // DISPSTAT, VCOUNT, IPC_SYNC
    default:
        return false;
    }
}

static inline bool armPure(uint32_t op, uint32_t base)
{
    int p = armPurity(op);
    return p == 1 || (p == 2 && armLoadAddrOk(op, base));
}

static inline bool isAnyMemThumb(uint16_t op)
{
    return isNativeLoadThumb(op) || isNativeStoreThumb(op) || isNativePushPopThumb(op);
}

static inline bool isAnyStoreOp(bool arm7, uint32_t op, bool thumb)
{
    (void)arm7;
    if (thumb) {
        return isNativeStoreThumb((uint16_t)op) || ((op & 0xFE00u) == 0xB400u && (op & 0x01FFu) != 0u) ||
               ((op & 0xF800u) == 0xC000u && (op & 0x00FFu) != 0u);
    }
    return isNativeStoreArm(arm7, op) || isNativeSwpArm(op) || (isNativePushPopArm(op) && (op & (1u << 20)) == 0u);
}

static inline uint32_t writtenGuestRegsMask(uint32_t op, bool thumb)
{
    if (thumb) {
        uint16_t t = (uint16_t)op;
        if (isNativeStoreThumb(t)) return 0u;
        if ((t & 0xFE00u) == 0xB400u) return (1u << 13);
        if ((t & 0xFF00u) == 0xBC00u) return (t & 0xFFu) | (1u << 13);
        if ((t & 0xF800u) == 0xC000u) return 1u << ((t >> 8) & 7u);
        if ((t & 0xF800u) == 0xC800u) return (t & 0xFFu) | (1u << ((t >> 8) & 7u));
        if ((t & 0xF800u) == 0x4800u || (t & 0xF800u) == 0x9800u) return 1u << ((t >> 8) & 7u);
        if (isNativeLoadThumb(t)) return 1u << (t & 7u);
        switch (t >> 13) {
        case 0:
            return 1u << (t & 7u);
        case 1:
            return (((t >> 11) & 3u) == 1u) ? 0u : (1u << ((t >> 8) & 7u));
        case 2:
            if ((t & 0xFC00u) == 0x4000u) {
                uint8_t a = (uint8_t)((t >> 6) & 0xFu);
                return (a == 8u || a == 10u || a == 11u) ? 0u : (1u << (t & 7u));
            }
            if ((t & 0xFC00u) == 0x4400u) {
                uint8_t o = (uint8_t)((t >> 8) & 3u);
                return (o == 1u) ? 0u : (1u << ((((t >> 4) & 8u) | (t & 7u))));
            }
            return 0u;
        case 5:
            if ((t & 0xFF00u) == 0xB000u) return (1u << 13);
            return 1u << ((t >> 8) & 7u);
        case 7:
            return (1u << 14);
        default:
            return 0xFFFFu;
        }
    }
    if (isNativePushPopArm(op)) {
        uint32_t w = (op & (1u << 20)) ? (op & 0xFFFFu) : 0u;
        if (op & (1u << 21)) w |= (1u << ((op >> 16) & 0xFu));
        return w;
    }
    if (isNativeStoreArm(false, op)) {
        bool pre = (op & (1u << 24)) != 0;
        bool wb = ((op & (1u << 21)) != 0) || !pre;
        return wb ? (1u << ((op >> 16) & 0xFu)) : 0u;
    }
    if (isNativeLoadArm(false, op)) {
        uint8_t rd = (uint8_t)((op >> 12) & 0xFu);
        uint8_t rn = (uint8_t)((op >> 16) & 0xFu);
        bool pre = (op & (1u << 24)) != 0;
        bool wb = ((op & (1u << 21)) != 0) || !pre;
        uint32_t mask = 1u << rd;
        if (wb && rn != 15 && rn != rd) mask |= 1u << rn;
        return mask;
    }
    if (isNativeMrcArm(false, op) || isNativeMrsAllArm(op)) return 1u << ((op >> 12) & 0xFu);
    if (isNativeMcrNopArm(false, op) || isNativeMsrCpsrRegArm(op)) return 0u;
    if (isNativeMsrRegArm(false, op) || isNativeMsrImmArm(false, op)) return 0u;
    if (isMemClassArm(op)) return 1u << ((op >> 12) & 0xFu);
    if ((op & 0x0FFF0FF0u) == 0x016F0F10u) return 1u << ((op >> 12) & 0xFu);
    if (isNativeMulArm(false, op)) {
        uint32_t w = 1u << ((op >> 16) & 0xFu);
        if (op & 0x00800000u) w |= 1u << ((op >> 12) & 0xFu);
        return w;
    }
    if (isNativeDspMulArm(false, op)) {
        if ((op & 0x0FF00090u) == 0x01400080u) { // SMLALxy
            return (1u << ((op >> 16) & 0xFu)) | (1u << ((op >> 12) & 0xFu));
        }
        return 1u << ((op >> 16) & 0xFu);
    }
    uint8_t aluOp = (uint8_t)((op >> 21) & 0xFu);
    if (aluOp >= 8u && aluOp <= 11u) return 0u;
    return 1u << ((op >> 12) & 0xFu);
}

// v1p192: blocks compiled in strict MPU mode carry this tail hash and are never re-adopted
// after a page-epoch bump (see compileBlock).
#ifndef NOODS_STRICT_NO_READOPT
#define NOODS_STRICT_NO_READOPT 1
#endif
static constexpr uint32_t STRICT_TAIL_MARK = 0x5717C7EDu;

bool ArmPpcJit::compileBlock(Interpreter *cpu, uint32_t instrPC, uint32_t opcode0, bool thumb, BlockEntry &entry)
{
    g_evCnt[5]++;
    s_psrCpu = cpu;
    s_linkOn = NOODS_BLOCK_LINK && !cpu->core->dsiMode &&
               (cpu->arm7 || !cpu->core->cp15.mpuRestricted || (cpu->core->cp15.mpuFastPriv && cpu->isPrivileged()));
    s_dynLinkArm7 = cpu->arm7;
    s_dynLinkOn = s_linkOn && ((cpu->arm7 && !cpu->core->gbaMode) || (!cpu->arm7 && soloBit != 0u));
    s_linkBudget = s_linkOn ? NOODS_LINK_BUDGET : 0;
    s_linkBlockPC = instrPC;
    int cpuIdx = cpu->arm7 ? 1 : 0;
    const int16_t step = thumb ? 2 : 4;
    const int16_t offR15 = (int16_t)((uintptr_t)&cpu->registersUsr[15] - (uintptr_t)cpu);
    const int16_t offPcDat = (int16_t)((uintptr_t)&cpu->pcData - (uintptr_t)cpu);
    const int16_t offPipe0 = (int16_t)((uintptr_t)&cpu->pipeline[0] - (uintptr_t)cpu);
    const int16_t offPipe1 = (int16_t)((uintptr_t)&cpu->pipeline[1] - (uintptr_t)cpu);

    // Pass 1: Scan guest instruction stream before touching codePool
    const bool headArm7Mul = !thumb && cpu->arm7 && isNativeArm7Mul(opcode0);
    bool firstIsNative = thumb ? canTranslateNativeThumb(cpu->arm7, (uint16_t)opcode0)
                               : (canTranslateNativeArm(cpu->arm7, opcode0) || isCondSafeArm(opcode0) || headArm7Mul);
    bool firstIsLoad = !firstIsNative && (thumb ? isSingleLoadThumb((uint16_t)opcode0) : isSingleLoadArm(opcode0));
    bool firstIsBranch =
        !firstIsNative && !firstIsLoad &&
        (thumb ? isBranchHeadThumb(cpu->arm7, (uint16_t)opcode0) : isBranchHeadArm(cpu->arm7, opcode0));
    bool firstIsPcLoad =
        !firstIsNative && !firstIsLoad && !firstIsBranch &&
        (thumb ? isPcDestLoadTerminatorThumb((uint16_t)opcode0) : isPcDestLoadTerminatorArm(cpu->arm7, opcode0));
    if (!firstIsNative && !firstIsLoad && !firstIsBranch && !firstIsPcLoad) {
        return false;
    }
    const bool firstIsTerm = firstIsBranch || firstIsPcLoad;

    uint32_t opcode1 = cpu->pipeline[0];
    uint32_t curPageEpoch = pageEpoch[cpuIdx][(instrPC >> 12) & (PAGE_EPOCH_SIZE - 1)];
    uint32_t r15After0 = cpu->registersUsr[15];
    uint8_t *pcData0 = cpu->pcData;

    uint32_t opList[MAX_BLOCK_INSTRS];
    uint32_t opPC[MAX_BLOCK_INSTRS + 4];
    opList[0] = opcode0;
    opPC[0] = instrPC;
    uint16_t count = 1;
    bool hasBranchTerm = false;
    bool hasPcLoadTerm = false;
    uint32_t branchOpcode = 0;
    int fusedTailStart = -1;
    uint8_t fusedTailCond = 0xEu;
    bool sawStore = !firstIsTerm && isAnyStoreOp(cpu->arm7, opcode0, thumb);
    // A block ends two instructions after its first store, because a store may rewrite code
    // and the interpreter has only those two instructions prefetched. With NOODS_STORE_EXIT
    // an unconditional store carries a run-time check instead (see Pass 3): if it took the
    // slow path (code line, I/O, unmapped) the block exits right after it with the two
    // prefetched opcodes in the pipeline; a fast-path store cannot have touched a line that
    // holds compiled code, which includes every instruction of this block, so it continues.
    // Conditional stores (only possible as the first instruction) keep the two-instruction rule.
    const bool soloBlock = NOODS_STORE_EXIT && !cpu->arm7 && soloBit != 0u && !firstIsLoad;
    auto storeCanCheck = [&](uint32_t op) { return soloBlock && (thumb || (op >> 28) == 0xEu); };
    bool legacyStore = sawStore && !storeCanCheck(opcode0);
    // Solo blocks also continue past a not-taken conditional branch ("side exit").
    const bool soloExt = soloBlock && !legacyStore && !firstIsTerm;
    bool sideExit[MAX_BLOCK_INSTRS + 4] = {};
    bool anySideExit = false;
    bool inlinedJump[MAX_BLOCK_INSTRS + 4] = {};
    bool anyInlinedJump = false;
    int inlinedJumpCount = 0;
    const bool strictMpuMode =
        !cpu->arm7 && cpu->core->cp15.mpuRestricted && (!cpu->core->cp15.mpuFastPriv || !cpu->isPrivileged());
    int postStoreLeft = legacyStore ? 2 : 99;

    if (firstIsBranch) {
        hasBranchTerm = true;
        branchOpcode = opcode0;
    } else if (firstIsPcLoad) {
        hasPcLoadTerm = true;
        branchOpcode = opcode0;
    }

    // v1.117: a Thumb MUL (ARM9) is compiled, but only as a block of its own. Letting it sit
    // inside a longer block changed game timing in testing (cause not found); as a one-
    // instruction block it runs exactly when the interpreted instruction did.
    const bool headTMul = thumb && !cpu->arm7 && (opcode0 & 0xFFC0u) == 0x4340u;
    uint32_t curPC = instrPC + (uint32_t)step;
    const uint16_t maxScan = (firstIsTerm || headTMul || headArm7Mul) ? 1u : (uint16_t)MAX_BLOCK_INSTRS;
    while (count < maxScan && postStoreLeft > 0) {
        uint32_t simR15 = curPC + (uint32_t)(2 * step);
        if ((simR15 & 0xFFFu) < 8u || (simR15 & 0xFFFu) > (NOODS_PAGE_TAIL ? 0xFF0u : 0xFA0u)) break;

        uint32_t opM = (curPC == instrPC + (uint32_t)step)
                           ? opcode1
                           : (thumb ? (uint32_t)U8TO16(pcData0 + (curPC - (instrPC + (uint32_t)(2 * step))), 0)
                                    : (uint32_t)U8TO32(pcData0 + (curPC - (instrPC + (uint32_t)(2 * step))), 0));

#if NOODS_MPU_PURE_JIT
        // When compiling through the strict interpreter, end before any
        // potentially memory-touching / control-flow / banking instruction.
        if (strictMpuMode && !(thumb ? mpuPureThumb((uint16_t)opM) : mpuPureArm(opM))) {
            // Solo ARM9 may terminate a register-only block with a direct ARM
            // branch. Dispatch later requires a same-page, inline branch and
            // both execute and data-read permission on that page.
            bool directBranch = soloBit && !thumb && (opM >> 28) != 0xFu && (opM & 0x0E000000u) == 0x0A000000u;
            if (!directBranch) break;
        }
#endif
        if (!thumb && !cpu->arm7 && (opM & 0x0F000010u) == 0x0E000010u) {
            break;
        }

        if (!thumb && (opM >> 28) != 0xEu) {
            if (isTerminatorBranchArm(cpu->arm7, opM)) {
                hasBranchTerm = true;
                branchOpcode = opM;
                opPC[count++] = curPC;
                break;
            }
            // Fused same-condition tail: e.g. `cmp r0, ip; ldmlt r0!, {r2}; strlt r2, [r1]; blt loop`
            // Tests the condition ONCE before the tail and skips directly to the not-taken exit.
            if (!cpu->arm7 && !strictMpuMode && !legacyStore && (opM >> 28) != 0xFu &&
                (isNativePushPopArm(opM) || isCondSafeMemArm(false, opM) || isCondSafeArm(opM))) {
                const uint8_t tCond = (uint8_t)(opM >> 28);
                uint32_t tOps[6];
                uint32_t tPCs[6];
                int tLen = 0;
                uint32_t scanPC = curPC;
                bool matchedTail = false;
                uint32_t matchedBr = 0;
                uint32_t matchedBrPC = 0;
                while (tLen < 5 && (count + tLen + 1) < maxScan) {
                    const uint32_t tSimR15 = scanPC + 8u;
                    if ((tSimR15 & 0xFFFu) < 8u || (tSimR15 & 0xFFFu) > (NOODS_PAGE_TAIL ? 0xFF0u : 0xFA0u)) break;
                    const uint32_t opT =
                        (scanPC == instrPC + 4u) ? opcode1 : (uint32_t)U8TO32(pcData0 + (scanPC - (instrPC + 8u)), 0);
                    if ((opT >> 28) != tCond) break;
                    if (tLen > 0 && (opT & 0x0F000000u) == 0x0A000000u) {
                        const uint32_t tgt = (scanPC + 8u + (uint32_t)((int32_t)(opT << 8) >> 6)) & ~3u;
                        const uint32_t newR15 = tgt + 4u;
                        const int32_t tDelta = (int32_t)newR15 - (int32_t)(instrPC + 8u);
                        const bool samePg = ((((tgt ^ instrPC) | (newR15 ^ instrPC)) >> 12) == 0) && tDelta >= -0x800 &&
                                            tDelta <= 0x7FF;
                        if (samePg || isSafeCrossPageTarget(cpu->core, false, cpu->isPrivileged(), tgt, newR15)) {
                            matchedTail = true;
                            matchedBr = opT;
                            matchedBrPC = scanPC;
                        }
                        break;
                    }
                    if (armWrittenFlagsMask(false, opT) != 0) break;
                    const bool okT = isCondSafeArm(opT) || isCondSafeMemArm(false, opT) || isNativePushPopArm(opT);
                    if (!okT) break;
                    if (isAnyStoreOp(false, opT, false) && !soloBlock) break;
                    tOps[tLen] = opT;
                    tPCs[tLen] = scanPC;
                    tLen++;
                    scanPC += 4u;
                }
                if (matchedTail) {
                    fusedTailStart = (int)count;
                    fusedTailCond = tCond;
                    for (int k = 0; k < tLen; k++) {
                        opPC[count] = tPCs[k];
                        opList[count++] = tOps[k];
                        if (isAnyStoreOp(false, tOps[k], false)) sawStore = true;
                    }
                    hasBranchTerm = true;
                    branchOpcode = matchedBr;
                    opPC[count++] = matchedBrPC;
                    curPC = matchedBrPC + 4u;
                    break;
                }
            }
            if (isPcDestLoadTerminatorArm(cpu->arm7, opM)) {
                hasPcLoadTerm = true;
                branchOpcode = opM;
                opPC[count++] = curPC;
                break;
            }
#if NOODS_V181_COND
            // Predicated data-processing or 1-cycle ARM9 mem op: stays inside the block.
            if (isCondSafeArm(opM) || isCondSafeMemArm(cpu->arm7, opM)) {
                opPC[count] = curPC;
                opList[count++] = opM;
                curPC += (uint32_t)step;
                if (legacyStore) postStoreLeft--;
                if (isAnyStoreOp(cpu->arm7, opM, false)) {
                    sawStore = true;
                    if (!legacyStore && !storeCanCheck(opM)) {
                        legacyStore = true;
                        postStoreLeft = 2;
                    }
                }
                continue;
            }
#endif
            break;
        }

        if (thumb && !cpu->arm7 && (opM & 0xFFC0u) == 0x4340u) break; // v1.117: see headTMul

        if (thumb ? canTranslateNativeThumb(cpu->arm7, (uint16_t)opM) : canTranslateNativeArm(cpu->arm7, opM)) {
            opPC[count] = curPC;
            opList[count++] = opM;
            curPC += (uint32_t)step;
            if (legacyStore) postStoreLeft--;
            if (isAnyStoreOp(cpu->arm7, opM, thumb)) {
                sawStore = true;
                if (!legacyStore && !storeCanCheck(opM)) {
                    legacyStore = true;
                    postStoreLeft = 2; // Match real ARM 2-stage instruction prefetch across self-modifying stores!
                }
            }
            continue;
        }

        if (soloExt && NOODS_SIDE_EXIT && thumb && (opM & 0xF000u) == 0xD000u && (opM & 0x0F00u) < 0x0E00u) {
            // Same conditions as emitInlineBranchThumb: target in this page, short delta.
            const uint32_t brAddr = curPC;
            const uint32_t tgt = (brAddr + 4u + (uint32_t)((int32_t)(int8_t)(opM & 0xFFu) << 1)) & ~1u;
            const int32_t tDelta = (int32_t)(tgt + 2u) - (int32_t)(instrPC + 4u);
            if (tgt != instrPC && (((tgt ^ instrPC) | ((tgt + 2u) ^ instrPC)) >> 12) == 0 && tDelta >= -0x800 &&
                tDelta <= 0x7FF) {
                sideExit[count] = true;
                anySideExit = true;
                opPC[count] = curPC;
                opList[count++] = opM;
                curPC += (uint32_t)step;
                continue;
            }
        }

        // Inline forward same-page unconditional B into the trace so BlockRegCache
        // stays live across the jump with 0 PPC instructions emitted (+3 cycles).
        if (!strictMpuMode && !legacyStore && inlinedJumpCount < 2 && count + 2 <= maxScan) {
            bool isUncondB = (!thumb && (opM & 0xFF000000u) == 0xEA000000u) || (thumb && (opM & 0xF800u) == 0xE000u);
            if (isUncondB) {
                uint32_t tgt = thumb ? ((curPC + 4u + (uint32_t)(((int32_t)(int16_t)((uint16_t)opM << 5)) >> 4)) & ~1u)
                                     : ((curPC + 8u + (uint32_t)((int32_t)(opM << 8) >> 6)) & ~3u);
                uint32_t tgtSimR15 = tgt + (uint32_t)(2 * step);
                if (tgt > curPC && (((tgt ^ instrPC) | (tgtSimR15 ^ instrPC)) >> 12) == 0 &&
                    (tgt - instrPC) <= 0x700u && (tgtSimR15 & 0xFFFu) <= (NOODS_PAGE_TAIL ? 0xFF0u : 0xFA0u)) {
                    inlinedJump[count] = true;
                    anyInlinedJump = true;
                    inlinedJumpCount++;
                    opPC[count] = curPC;
                    opList[count++] = opM;
                    curPC = tgt;
                    continue;
                }
            }
        }

        if (thumb ? isTerminatorBranchThumb(cpu->arm7, (uint16_t)opM) : isTerminatorBranchArm(cpu->arm7, opM)) {
            hasBranchTerm = true;
            branchOpcode = opM;
            opPC[count++] = curPC;
        } else if (thumb ? isPcDestLoadTerminatorThumb((uint16_t)opM) : isPcDestLoadTerminatorArm(cpu->arm7, opM)) {
            hasPcLoadTerm = true;
            branchOpcode = opM;
            opPC[count++] = curPC;
        }
        break;
    }
    opPC[count] = curPC;

    // NOODS_STORE_EXIT: where the pre-v1.104 blocks covering these instructions ended
    // (oldStart[m] / oldEnd[m] = first / last instruction of the old block that held
    // instruction m). An old block ran from its start to its terminating branch, to two
    // instructions past its first store, or for MAX_BLOCK_INSTRS instructions. A load or
    // store that takes its slow path (I/O, code line, unmapped) makes the block end at that
    // same instruction, so interrupts and events raised by the access are seen exactly when
    // they were before. Returns the start of the last (unfinished) old block.
    bool exitAfter[MAX_BLOCK_INSTRS + 4] = {};
    uint8_t oldEnd[MAX_BLOCK_INSTRS + 4];
    uint8_t oldStart[MAX_BLOCK_INSTRS + 4] = {};
    uint16_t prefAt[MAX_BLOCK_INSTRS + 4] = {}; // cycles from block entry to instruction m
    auto simOldBlocks = [&](int n) -> int {
        std::memset(oldEnd, 0xFF, sizeof(oldEnd));
        std::memset(exitAfter, 0, sizeof(exitAfter));
        int segStart = 0, storeEnd = -1;
        bool segMem = false;
        for (int m = 0; m < n; m++) {
            const uint32_t opM = opList[m];
            oldStart[m] = (uint8_t)segStart;
            if (!sideExit[m] && !inlinedJump[m]) {
                if (thumb ? isAnyMemThumb((uint16_t)opM) : isMemClassArm(opM)) segMem = true;
                if (storeEnd < 0 && isAnyStoreOp(cpu->arm7, opM, thumb)) storeEnd = m + 2;
            }
            if (sideExit[m] || inlinedJump[m] || m == storeEnd || m == segStart + MAX_BLOCK_INSTRS - 1) {
                for (int k = segStart; k <= m; k++)
                    oldEnd[k] = (uint8_t)m;
                if (segMem && m < (int)count - 1) exitAfter[m] = true;
                segStart = m + 1;
                storeEnd = -1;
                segMem = false;
            }
        }
        return segStart;
    };
    // A branch back into this block at instruction s >= 1 closes a loop whose head the old
    // blocks dispatched at s. If that head block is a self-loop block it keeps iterating by
    // its own rule (an iteration that starts before the next event runs to its end), which
    // an entry through the dispatcher does not reproduce. End this block before s so the
    // loop is entered through its own block, as before.
    if (soloExt) {
        uint16_t cut = count;
        for (uint16_t k = 1; k < count; k++) {
            const bool lastIsTerm = (k == count - 1) && hasBranchTerm;
            // Terminators are held separately, not necessarily written to opList.
            const uint32_t opK = lastIsTerm ? branchOpcode : opList[k];
            const uint32_t brAddr = opPC[k];
            uint32_t tgt;
            if (thumb) {
                if ((sideExit[k] || lastIsTerm) && (opK & 0xF000u) == 0xD000u && (opK & 0x0F00u) < 0x0E00u)
                    tgt = (brAddr + 4u + (uint32_t)((int32_t)(int8_t)(opK & 0xFFu) << 1)) & ~1u;
                else if (lastIsTerm && (opK & 0xF800u) == 0xE000u)
                    tgt = (brAddr + 4u + (uint32_t)(((int32_t)(int16_t)((uint16_t)opK << 5)) >> 4)) & ~1u;
                else
                    continue;
            } else {
                if (lastIsTerm && (opK & 0x0F000000u) == 0x0A000000u && (opK >> 28) != 0xFu)
                    tgt = (brAddr + 8u + (uint32_t)((int32_t)(opK << 8) >> 6)) & ~3u;
                else
                    continue;
            }
            if (tgt > instrPC && tgt <= brAddr) {
                for (uint16_t sIdx = 1; sIdx <= k; sIdx++) {
                    if (opPC[sIdx] == tgt) {
                        if (sIdx < cut) cut = sIdx;
                        break;
                    }
                }
            }
        }
        if (cut < count) {
            count = cut;
            hasBranchTerm = false;
            hasPcLoadTerm = false;
            anySideExit = false;
            anyInlinedJump = false;
            for (uint16_t k = 0; k < MAX_BLOCK_INSTRS; k++) {
                if (k >= count) {
                    sideExit[k] = false;
                    inlinedJump[k] = false;
                }
                anySideExit |= sideExit[k];
                anyInlinedJump |= inlinedJump[k];
            }
        }
    }
    // The instruction limit stopped the scan in the middle of an old block: end at the last
    // old block boundary instead, so that the next block again starts where an old one did.
    if (soloExt && !hasBranchTerm && !hasPcLoadTerm && count == MAX_BLOCK_INSTRS) {
        const int lastStart = simOldBlocks((int)count);
        if (lastStart > 0 && lastStart < (int)count) {
            count = (uint16_t)lastStart;
            anySideExit = false;
            anyInlinedJump = false;
            for (uint16_t k = 0; k < MAX_BLOCK_INSTRS; k++) {
                if (k >= count) {
                    sideExit[k] = false;
                    inlinedJump[k] = false;
                }
                anySideExit |= sideExit[k];
                anyInlinedJump |= inlinedJump[k];
            }
        }
    }
    // A conditional branch or inlined jump that ended up last is an ordinary terminator.
    if (!hasBranchTerm && !hasPcLoadTerm && (sideExit[count - 1] || inlinedJump[count - 1])) {
        sideExit[count - 1] = false;
        inlinedJump[count - 1] = false;
        hasBranchTerm = true;
        branchOpcode = opList[count - 1];
        anySideExit = false;
        anyInlinedJump = false;
        for (uint16_t k = 0; k < count; k++) {
            anySideExit |= sideExit[k];
            anyInlinedJump |= inlinedJump[k];
        }
    }
    if (count < 2 && !firstIsTerm && !(NOODS_SINGLE_BLOCK && firstIsNative) && !hasBranchTerm) {
        return false;
    }

    // Pass 2: Backward CPSR flag-liveness analysis across the native prefix
    const bool hasTerm = hasBranchTerm || hasPcLoadTerm;
    uint16_t nativeCount = hasTerm ? (uint16_t)(count - 1) : count;
    if (fusedTailStart >= 0) {
        if (!hasBranchTerm || fusedTailStart >= (int)nativeCount) {
            fusedTailStart = -1;
        } else {
            for (int k = fusedTailStart; k < (int)nativeCount; k++) {
                if (exitAfter[k]) {
                    fusedTailStart = -1;
                    break;
                }
            }
        }
    }
    uint16_t nativeStart = firstIsLoad ? 1u : 0u;
    if (nativeCount < nativeStart || (!hasTerm && nativeCount <= nativeStart)) {
        return false;
    }
    if (soloExt) simOldBlocks((int)nativeCount);
    bool emitFlagsList[MAX_BLOCK_INSTRS];
    uint8_t liveFlags = 0xFu;
    for (int m = (int)nativeCount - 1; m >= (int)nativeStart; m--) {
        uint32_t opM = opList[m];
        // The block can end here, and a branch reads the flags: all of them must be up to date.
        if (exitAfter[m] || sideExit[m]) liveFlags = 0xFu;
        if (inlinedJump[m]) {
            emitFlagsList[m] = false;
            continue;
        }
        uint8_t w = thumb ? thumbWrittenFlagsMask((uint16_t)opM) : armWrittenFlagsMask(cpu->arm7, opM);
        uint8_t wTouch = w;
        if (thumb && ((uint16_t)opM & 0xFC00u) == 0x4000u) {
            uint8_t tAlu = (uint8_t)(((uint16_t)opM >> 6) & 0xFu);
            if (tAlu == 0x2u || tAlu == 0x3u || tAlu == 0x4u || tAlu == 0x7u) wTouch = 0xEu;
        } else if (!thumb && (opM & 0x0E000010u) == 0x00000010u && w == 0xCu) {
            wTouch = 0xEu; // register-shifted logical S-op may update C when (Rs & 0xFF) != 0
        }
        emitFlagsList[m] = ((wTouch & liveFlags) != 0);
#if NOODS_V181_COND
        // A predicated instruction may not execute, so its flag write cannot kill
        // liveness, and its guard reads all four flags: everything before it is live.
        if (!thumb && (opM >> 28) != 0xEu) {
            liveFlags = 0xFu;
        } else
#endif
        {
            liveFlags &= (uint8_t)~w;
        }
        // MRS Rd, CPSR reads N,Z,C,V directly; MSR CPSR_c can exit via slow path.
        if (!thumb && ((isNativeMrsAllArm(opM) && (opM & (1u << 22)) == 0u) ||
                       (isNativeMsrCpsrRegArm(opM) && (opM & (1u << 16)) != 0u))) {
            liveFlags = 0xFu;
        } else if (!thumb && armReadsCarry(opM)) {
            liveFlags |= 0x2u;
        } else if (thumb && ((uint16_t)opM & 0xFC00u) == 0x4000u) {
            uint8_t tAlu = (uint8_t)(((uint16_t)opM >> 6) & 0xFu);
            if (tAlu == 0x5u || tAlu == 0x6u) liveFlags |= 0x2u;
        }
    }

    int16_t totalDelta = (int16_t)((int32_t)opPC[count - 1] - (int32_t)instrPC);

    // Analyse memory properties & self-loop eligibility
    bool anyMemInPrefix = firstIsLoad;
    int memLoadCount = firstIsLoad ? 1 : 0;
    int singleHalfPollBaseReg = -1;
    uint32_t bodyWrittenRegs = 0;
    for (uint16_t m = nativeStart; m < nativeCount; m++) {
        if (inlinedJump[m]) continue;
        uint32_t opM = opList[m];
        bodyWrittenRegs |= writtenGuestRegsMask(opM, thumb);
        bool isMem = thumb ? isAnyMemThumb((uint16_t)opM) : isMemClassArm(opM);
        if (isMem) {
            anyMemInPrefix = true;
            memLoadCount++;
            if (thumb && (opM & 0xF800u) == 0x8800u) {
                singleHalfPollBaseReg = (int)((opM >> 3) & 7u);
            } else if (!thumb && (opM & 0x0E5000F0u) == 0x005000B0u) {
                uint8_t rn = (uint8_t)((opM >> 16) & 0xFu);
                if (rn < 8u)
                    singleHalfPollBaseReg = (int)rn;
                else
                    singleHalfPollBaseReg = -2;
            } else {
                singleHalfPollBaseReg = -2;
            }
        }
    }

    // Check if block ends with a backward branch right back to instrPC (hardware self-loop!)
    bool wantSelfLoop = false;
    bool isInlineSamePageBr = false;
    bool isInlineCrossPageBr = false;
    if (hasBranchTerm) {
        if (!thumb && (branchOpcode & 0x0E000000u) == 0x0A000000u && (branchOpcode >> 28) != 0xFu) {
            uint32_t brAddr = instrPC + (uint32_t)totalDelta;
            int32_t off = (int32_t)(branchOpcode << 8) >> 6;
            uint32_t target = (brAddr + 8u + (uint32_t)off) & ~3u;
            uint32_t newR15 = target + 4u;
            int32_t tDelta = (int32_t)newR15 - (int32_t)(instrPC + 8u);
            if ((((target ^ instrPC) | (newR15 ^ instrPC)) >> 12) == 0 && tDelta >= -0x800 && tDelta <= 0x7FF) {
                isInlineSamePageBr = true;
                if (target == instrPC && !firstIsLoad && !sawStore && (branchOpcode & (1u << 24)) == 0u &&
                    ((opcode0 >> 28) == 0xEu || isCondSafeArm(opcode0))) {
                    wantSelfLoop = true;
                }
            } else if (isSafeCrossPageTarget(cpu->core, cpu->arm7, cpu->isPrivileged(), target, newR15)) {
                isInlineCrossPageBr = true;
            }
        } else if (thumb && (((branchOpcode & 0xF000u) == 0xD000u && (branchOpcode & 0x0F00u) < 0x0E00u) ||
                             (branchOpcode & 0xF800u) == 0xE000u)) {
            uint32_t brAddr = instrPC + (uint32_t)totalDelta;
            bool isCond = (branchOpcode & 0xF000u) == 0xD000u;
            int32_t off = isCond ? ((int32_t)(int8_t)(branchOpcode & 0xFFu) << 1)
                                 : (((int32_t)(int16_t)((uint16_t)branchOpcode << 5)) >> 4);
            uint32_t target = (brAddr + 4u + (uint32_t)off) & ~1u;
            uint32_t newR15 = target + 2u;
            int32_t tDelta = (int32_t)newR15 - (int32_t)(instrPC + 4u);
            if ((((target ^ instrPC) | (newR15 ^ instrPC)) >> 12) == 0 && tDelta >= -0x800 && tDelta <= 0x7FF) {
                isInlineSamePageBr = true;
                if (target == instrPC && !firstIsLoad && !sawStore && !anySideExit) {
                    wantSelfLoop = true;
                }
            } else if (isSafeCrossPageTarget(cpu->core, cpu->arm7, cpu->isPrivileged(), target, newR15)) {
                isInlineCrossPageBr = true;
            }
        }
    }
    const bool isInlineBr = isInlineSamePageBr || isInlineCrossPageBr;

    // Do not coalesce loop iterations in restricted MPU mode: retain one
    // branch per dispatch and the existing scheduler/event budget.
    if (anyInlinedJump ||
        (!cpu->arm7 && cpu->core->cp15.mpuRestricted && (!cpu->core->cp15.mpuFastPriv || !cpu->isPrivileged())))
        wantSelfLoop = false;

    // Pass 3: Emit PowerPC code into codePool
    RegCacheScope regCacheScope;
    s_regCache.offRegUsr = (int16_t)offsetof(Interpreter, registersUsr);
    s_regCache.offRegs = (int16_t)offsetof(Interpreter, registers);
    s_regCache.offCpsr = (int16_t)offsetof(Interpreter, cpsr);
    ensureSpace(MAX_BLOCK_WORDS + 1024);
    ensureSlowTramp(cpu); // v1.121 (also emits s_jitExit)
    if (NOODS_LINK_DYN && s_linkOn && !cpu->core->gbaMode && !s_dynStub) emitDynStub(cpu); // v1.119
    if (s_linkOn) emitLinkStub(cpu, thumb);                                                // v1.121
    alignCodePool();
    uint32_t *start = codePool + poolWordsUsed;
    uint32_t *p = start;
    uint16_t prefixCycles = firstIsLoad ? (uint16_t)(cpu->arm7 ? 3 : 1) : 0;
    int16_t appliedPcDelta = 0;

    bool helperInBlock = firstIsLoad || hasPcLoadTerm || anyMemInPrefix;
    if (hasBranchTerm) {
        if (!thumb && ((branchOpcode & 0x0FFFFFF0u) == 0x012FFF10u || (branchOpcode & 0x0FFFFFF0u) == 0x012FFF30u))
            helperInBlock = true;
        if (thumb && (branchOpcode & 0xFF00u) == 0x4700u) helperInBlock = true;
    }

#ifndef NOODS_JIT_CARD_POLL
#define NOODS_JIT_CARD_POLL 1
#endif
    bool loopIdiom = false; // a wait-loop helper was emitted at the head of this block
    // The SDK's CPU cartridge read loop (see execCardPollLoop): call it before the first instruction
    if (NOODS_JIT_CARD_POLL && !thumb && !cpu->arm7 && !cpu->core->gbaMode && !cpu->core->dsiMode &&
        (instrPC & 0xFFFu) <= 0x1000u - 36u) {
        const uint8_t *page = cpu->core->memory.readMap9A[instrPC >> 12];
        uint32_t cardRegs = 0, cardImm = 0;
        if (page && !((uintptr_t)page & 3u) && matchCardPollLoop(page + (instrPC & 0xFFFu), cardRegs, cardImm)) {
            helperInBlock = true;
            loopIdiom = true;
            emitFlushPinned(p);
            *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
            emitLoadImm32(p, JitPpc::R4, cardRegs);
            emitLoadImm32(p, JitPpc::R5, instrPC);
            emitLoadImm32(p, JitPpc::R6, cardImm);
            emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&ArmPpcJit::execCardPollLoop);
            *p++ = JitPpc::mtctr(JitPpc::R12);
            *p++ = JitPpc::bctrl();
            emitReloadPinned(p);
            *p++ = JitPpc::cmpwi(0, JitPpc::R3, 0);
            uint32_t *bFallback = p++;
            emitExitReturn(p, true);
            *bFallback = JitPpc::beq((int16_t)((p - bFallback) * 4));
        }
    }
#ifndef NOODS_JIT_IO_WAIT
#define NOODS_JIT_IO_WAIT 1
#endif
    // A wait on an I/O status bit (see execIoWaitLoop): call it before the first instruction
    if (NOODS_JIT_IO_WAIT && !loopIdiom && !thumb && !cpu->arm7 && !cpu->core->gbaMode &&
        (instrPC & 0xFFFu) <= 0x1000u - 12u) {
        const uint8_t *page = cpu->core->memory.readMap9A[instrPC >> 12];
        uint32_t ioPacked = 0, ioMask = 0;
        if (page && !((uintptr_t)page & 3u) && matchIoWaitLoop(page + (instrPC & 0xFFFu), ioPacked, ioMask)) {
            helperInBlock = true;
            emitFlushPinned(p);
            *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
            emitLoadImm32(p, JitPpc::R4, ioPacked);
            emitLoadImm32(p, JitPpc::R5, instrPC);
            emitLoadImm32(p, JitPpc::R6, ioMask);
            emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&ArmPpcJit::execIoWaitLoop);
            *p++ = JitPpc::mtctr(JitPpc::R12);
            *p++ = JitPpc::bctrl();
            emitReloadPinned(p);
            *p++ = JitPpc::cmpwi(0, JitPpc::R3, 0);
            uint32_t *bFallback = p++;
            emitExitReturn(p, true);
            *bFallback = JitPpc::beq((int16_t)((p - bFallback) * 4));
        }
    }

    if (firstIsLoad) {
        emitFlushPinned(p);
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R4, thumb ? (uint32_t)(uint16_t)opcode0 : opcode0);
        uintptr_t loadHelper = thumb ? resolveThumbHandler((uint16_t)opcode0) : resolveArmHandler(opcode0);
        emitLoadImm32(p, JitPpc::R12, (uint32_t)loadHelper);
        *p++ = JitPpc::mtctr(JitPpc::R12);
        *p++ = JitPpc::bctrl();
        emitReloadPinned(p);
    }

    struct HoistGuard {
        ~HoistGuard()
        {
            clearAllHoistSlots();
            s_coldEnabled = false;
            resetColdBuf();
            s_cr6Req = CR6_NONE;
            s_cr6Ready = false;
            s_cr6ReadyMode = CR6_NONE;
            resetDeferredFlags();
            s_purePollRegCount = 0;
        }
    } hoistGuard;
    clearAllHoistSlots();
    resetColdBuf();
    s_coldEnabled = true;
    s_cr6Req = CR6_NONE;
    s_cr6Ready = false;
    s_cr6ReadyMode = CR6_NONE;
    resetDeferredFlags();
    s_purePollRegCount = 0;

    int slotEndIdx[MAX_HOIST_SLOTS] = {-1, -1, -1};
    int8_t slotBaseReg[MAX_HOIST_SLOTS] = {-1, -1, -1};

    bool anyChecked = false;
    uint32_t *loopTop = nullptr;
    s_selfLoopShiftPatchCnt = 0;
    s_selfLoopCycPatchCnt = 0;
    s_emitInSelfLoop = false;
    if (wantSelfLoop) {
        *p++ = JitPpc::li(JitPpc::R29, 0); // taken iteration accumulator = 0
        // v1.103: count-down delay loop -> skip the guaranteed-taken iterations up front.
        if (nativeCount == 1 && nativeStart == 0 && count == 2) {
            uint32_t spinRd = 16u, spinK = 0u, spinCond = 0u;
            if (!thumb) {
                const uint32_t bc = branchOpcode >> 28;
                if ((opcode0 >> 28) == 0xEu && (opcode0 & 0x0FF00000u) == 0x02500000u &&
                    ((opcode0 >> 16) & 0xFu) == ((opcode0 >> 12) & 0xFu) && (bc == 1u || bc == 2u)) {
                    const uint32_t rot = ((opcode0 >> 8) & 0xFu) * 2u, imm = opcode0 & 0xFFu;
                    spinRd = (opcode0 >> 12) & 0xFu;
                    spinK = rot ? ((imm >> rot) | (imm << (32u - rot))) : imm;
                    spinCond = bc;
                }
            } else {
                const uint16_t o0 = (uint16_t)opcode0, bo = (uint16_t)branchOpcode;
                if ((bo & 0xFF00u) == 0xD100u || (bo & 0xFF00u) == 0xD200u) {
                    if ((o0 & 0xF800u) == 0x3800u) { // SUB Rd, #imm8
                        spinRd = (o0 >> 8) & 7u;
                        spinK = o0 & 0xFFu;
                    } else if ((o0 & 0xFE00u) == 0x1E00u && ((o0 >> 3) & 7u) == (o0 & 7u)) { // SUB Rd, Rd, #imm3
                        spinRd = o0 & 7u;
                        spinK = (o0 >> 6) & 7u;
                    }
                    spinCond = (bo >> 8) & 0xFu;
                }
            }
            if (spinRd < 15u && spinK >= 1u && spinK <= 0xFFFFu) {
                helperInBlock = true;
                *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
                *p++ = JitPpc::mr(JitPpc::R4, JitPpc::R30);
                *p++ = JitPpc::li(JitPpc::R5, (int16_t)spinRd);
                emitLoadImm32(p, JitPpc::R6, spinK);
                *p++ = JitPpc::li(JitPpc::R7, (int16_t)spinCond);
                emitFlushPinned(p);
                emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&ArmPpcJit::spinFastForward);
                *p++ = JitPpc::mtctr(JitPpc::R12);
                *p++ = JitPpc::bctrl();
                emitReloadPinned(p);
                *p++ = JitPpc::add(JitPpc::R29, JitPpc::R29, JitPpc::R3);  // iterations done
                *p++ = JitPpc::subf(JitPpc::R30, JitPpc::R3, JitPpc::R30); // iterations left (>= 1)
            }
        }
        s_regCache.analyzeAndSelect(opList, nativeStart, nativeCount, emitFlagsList, sideExit, thumb, cpu->arm7,
                                    hasBranchTerm, isInlineBr, branchOpcode, true);
        s_regCache.emitPreload(p);
        // Pre-loopTop invariant fastmem+alignment hoisting for self-loops (sawStore is false, minHits=1)
        if (fusedTailStart < 0 && anyMemInPrefix) {
            uint8_t loopHoistRegs[MAX_HOIST_SLOTS];
            int maxLoopHoist = 0;
            loopHoistRegs[maxLoopHoist++] = JitPpc::R10; // slot 0 reserved for straight-line availHoistRegs[0]
#if NOODS_JIT_PINNED
            const int f27 = (BlockRegCache::FIRST_PPC + BlockRegCache::MAX_SLOTS - 1 == JitPpc::R27)
                                ? (BlockRegCache::MAX_SLOTS - 1)
                                : 99;
            const int f26 = (BlockRegCache::FIRST_PPC <= JitPpc::R26) ? (JitPpc::R26 - BlockRegCache::FIRST_PPC) : -1;
            if (!s_regCache.active || s_regCache.slotCount <= f27) loopHoistRegs[maxLoopHoist++] = JitPpc::R27;
            if (f26 >= 0 && (!s_regCache.active || s_regCache.slotCount <= f26))
                loopHoistRegs[maxLoopHoist++] = JitPpc::R26;
#else
            if (!s_regCache.active || s_regCache.slotCount <= 7) loopHoistRegs[maxLoopHoist++] = JitPpc::R27;
            if (!s_regCache.active || s_regCache.slotCount <= 6) loopHoistRegs[maxLoopHoist++] = JitPpc::R26;
#endif
            const uint32_t rmTblOff = (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7)
                                                                                     : offsetof(Memory, readMap9A)));
            for (uint16_t i = nativeStart; i < nativeCount; i++) {
                if (sideExit[i] || inlinedJump[i]) continue;
                uint8_t rn0 = 0, sz0 = 0, rd0 = 0;
                int32_t off0 = 0;
                bool st0 = false;
                if (!decodeHoistMemOp(thumb, cpu->arm7, opList[i], rn0, off0, sz0, st0, rd0) || st0) continue;
                if ((bodyWrittenRegs & (1u << rn0)) != 0u) continue;
                bool alreadyActive = false;
                int freeSlot = -1;
                for (int s = 1; s < maxLoopHoist; s++) {
                    if (slotEndIdx[s] >= 0 && slotBaseReg[s] == (int8_t)rn0) {
                        alreadyActive = true;
                        break;
                    }
                    if (freeSlot < 0 && slotEndIdx[s] < 0) freeSlot = s;
                }
                if (alreadyActive || freeSlot < 0) continue;
                int32_t minOff = off0, maxEnd = off0 + sz0 - 1;
                bool needA4 = (sz0 == 4), needA2 = (sz0 == 2);
                bool allOk = true;
                for (uint16_t j = nativeStart; j < nativeCount; j++) {
                    if (sideExit[j] || inlinedJump[j]) {
                        allOk = false;
                        break;
                    }
                    uint8_t rnJ = 0, szJ = 0, rdJ = 0;
                    int32_t offJ = 0;
                    bool stJ = false;
                    if (decodeHoistMemOp(thumb, cpu->arm7, opList[j], rnJ, offJ, szJ, stJ, rdJ) && rnJ == rn0) {
                        if (stJ || rdJ == rn0) {
                            allOk = false;
                            break;
                        }
                        int32_t nMin = (offJ < minOff) ? offJ : minOff;
                        int32_t nMax = ((offJ + szJ - 1) > maxEnd) ? (offJ + szJ - 1) : maxEnd;
                        if ((nMax - nMin) > 2048) {
                            allOk = false;
                            break;
                        }
                        minOff = nMin;
                        maxEnd = nMax;
                        if (szJ == 4) needA4 = true;
                        if (szJ == 2) needA2 = true;
                    } else if (!instrPreservesHoist(thumb, cpu->arm7, opList[j], emitFlagsList[j], rn0)) {
                        allOk = false;
                        break;
                    }
                }
                if (!allOk) continue;
                const uint8_t hPpc = loopHoistRegs[freeSlot];
                uint32_t *hFails[4];
                int hFailCnt = 0;
                uint8_t rnR = regOrLoad(p, rn0, JitPpc::R3);
                if (needA4) {
                    *p++ = JitPpc::andi_rc(JitPpc::R0, rnR, 3u);
                    hFails[hFailCnt++] = p++;
                } else if (needA2) {
                    *p++ = JitPpc::andi_rc(JitPpc::R0, rnR, 1u);
                    hFails[hFailCnt++] = p++;
                }
                uint8_t loR = rnR;
                if (minOff != 0) {
                    *p++ = JitPpc::addi(JitPpc::R3, rnR, (int16_t)minOff);
                    loR = JitPpc::R3;
                }
                *p++ = JitPpc::rlwinm(JitPpc::R7, loR, 0, 20, 31);
                *p++ = JitPpc::cmplwi(0, JitPpc::R7, (uint16_t)(0xFFFu - (uint32_t)(maxEnd - minOff)));
                uint32_t *bCross = p++;
                *p++ = JitPpc::rlwinm(JitPpc::R5, loR, 22, 10, 29);
                emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + rmTblOff);
                *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
                uint32_t *bNull = p++;
                *p++ = JitPpc::add(hPpc, JitPpc::R6, JitPpc::R7);
                uint32_t *bOk = p++;
                uint32_t *hFail = p;
                *p++ = JitPpc::li(hPpc, 0);
                uint32_t *hDone = p;
                for (int f = 0; f < hFailCnt; f++)
                    *hFails[f] = JitPpc::bne((int16_t)((hFail - hFails[f]) * 4));
                *bCross = JitPpc::bgt((int16_t)((hFail - bCross) * 4));
                *bNull = JitPpc::beq((int16_t)((hFail - bNull) * 4));
                *bOk = JitPpc::b((int32_t)((hDone - bOk) * 4));
                s_hoist[freeSlot] = {true,  hPpc,   (int8_t)rn0, (uint16_t)(nativeCount - 1u), minOff, maxEnd, true,
                                     false, needA4, needA2};
                slotEndIdx[freeSlot] = (int)(nativeCount - 1u);
                slotBaseReg[freeSlot] = (int8_t)rn0;
            }
            // Pure idempotent RAM-poll detection: if every instruction in the self-loop is either
            // a hoisted flat-RAM read or a pure ALU/compare with no loop-carried register/flag dependency,
            // then when all hoisted base pointers are non-null (flat RAM, aligned, in-page, non-MMIO)
            // and iteration 1 takes the back-edge, iterations 2..maxIters are bit-identical and can be
            // fast-forwarded directly to maxIters.
            uint32_t writtenSoFar = 0u;
            uint32_t readBeforeWrite = 0u;
            uint8_t usedPollRegs[2] = {0, 0};
            int usedPollCount = 0;
            bool purePollOk = (nativeCount > nativeStart);
            for (uint16_t m = nativeStart; m < nativeCount && purePollOk; m++) {
                if (sideExit[m] || inlinedJump[m]) {
                    purePollOk = false;
                    break;
                }
                const uint32_t opM = opList[m];
                if (!thumb && (opM >> 28) != 0xEu) {
                    purePollOk = false;
                    break;
                }
                uint8_t rn = 0, sz = 0, rd = 0;
                int32_t off = 0;
                bool st = false;
                if (decodeHoistMemOp(thumb, cpu->arm7, opM, rn, off, sz, st, rd)) {
                    if (st || rn >= 15u || rd >= 15u || rn == rd) {
                        purePollOk = false;
                        break;
                    }
                    int foundSlot = -1;
                    for (int s = 1; s < maxLoopHoist; s++) {
                        if (s_hoist[s].active && s_hoist[s].baseReg == (int8_t)rn && off >= s_hoist[s].spanLo &&
                            (off + (int32_t)sz - 1) <= s_hoist[s].spanHi && (sz != 4u || s_hoist[s].aligned4) &&
                            (sz != 2u || s_hoist[s].aligned2)) {
                            foundSlot = s;
                            break;
                        }
                    }
                    if (foundSlot < 0) {
                        purePollOk = false;
                        break;
                    }
                    bool seenReg = false;
                    for (int k = 0; k < usedPollCount; k++) {
                        if (usedPollRegs[k] == s_hoist[foundSlot].ppcReg) {
                            seenReg = true;
                            break;
                        }
                    }
                    if (!seenReg) {
                        if (usedPollCount >= 2) {
                            purePollOk = false;
                            break;
                        }
                        usedPollRegs[usedPollCount++] = s_hoist[foundSlot].ppcReg;
                    }
                    const uint32_t rMask = (1u << rn);
                    const uint32_t wMask = (1u << rd);
                    readBeforeWrite |= (rMask & ~writtenSoFar);
                    writtenSoFar |= wMask;
                } else {
                    const bool isMemM = thumb ? isAnyMemThumb((uint16_t)opM) : isMemClassArm(opM);
                    if (isMemM) {
                        purePollOk = false;
                        break;
                    }
                    uint32_t rMask = 0u, wMask = 0u;
                    if (!thumb) {
                        if ((opM & 0x0C000000u) != 0u) {
                            purePollOk = false;
                            break;
                        }
                        const bool isImm = (opM & (1u << 25)) != 0u;
                        if (!isImm && (opM & 0x90u) == 0x90u) {
                            purePollOk = false;
                            break;
                        } // mul/swap/halfword
                        const uint8_t aluOp = (uint8_t)((opM >> 21) & 0xFu);
                        const bool sBit = (opM & (1u << 20)) != 0u;
                        if (aluOp >= 8u && aluOp <= 11u && !sBit) {
                            purePollOk = false;
                            break;
                        } // MRS/MSR/BX/CLZ
                        if (aluOp == 5u || aluOp == 6u || aluOp == 7u) {
                            purePollOk = false;
                            break;
                        } // ADC/SBC/RSC
                        if (!isImm && ((opM >> 4) & 7u) == 6u && ((opM >> 7) & 0x1Fu) == 0u) {
                            purePollOk = false;
                            break;
                        } // RRX
                        if (aluOp != 13u && aluOp != 15u) {
                            const uint8_t rnA = (uint8_t)((opM >> 16) & 0xFu);
                            if (rnA < 15u) rMask |= (1u << rnA);
                        }
                        if (!isImm) {
                            const uint8_t rmA = (uint8_t)(opM & 0xFu);
                            if (rmA < 15u) rMask |= (1u << rmA);
                            if (opM & (1u << 4)) {
                                const uint8_t rsA = (uint8_t)((opM >> 8) & 0xFu);
                                if (rsA < 15u) rMask |= (1u << rsA);
                            }
                        }
                        if (aluOp < 8u || aluOp > 11u) {
                            const uint8_t rdA = (uint8_t)((opM >> 12) & 0xFu);
                            if (rdA >= 15u) {
                                purePollOk = false;
                                break;
                            }
                            wMask = (1u << rdA);
                        }
                    } else {
                        const uint16_t o = (uint16_t)opM;
                        const uint8_t top3 = (uint8_t)(o >> 13);
                        if (top3 == 0u) {
                            const uint8_t sub = (uint8_t)((o >> 11) & 3u);
                            rMask |= (1u << ((o >> 3) & 7u));
                            if (sub == 3u && !((o >> 10) & 1u)) rMask |= (1u << ((o >> 6) & 7u));
                            wMask = (1u << (o & 7u));
                        } else if (top3 == 1u) {
                            const uint8_t sub = (uint8_t)((o >> 11) & 3u);
                            const uint8_t rdT = (uint8_t)((o >> 8) & 7u);
                            if (sub != 0u) rMask |= (1u << rdT);
                            if (sub != 1u) wMask = (1u << rdT);
                        } else if ((o & 0xFC00u) == 0x4000u) {
                            const uint8_t aluT = (uint8_t)((o >> 6) & 0xFu);
                            if (aluT == 5u || aluT == 6u) {
                                purePollOk = false;
                                break;
                            } // ADC/SBC
                            const uint8_t rdT = (uint8_t)(o & 7u), rsT = (uint8_t)((o >> 3) & 7u);
                            rMask |= (1u << rsT);
                            if (aluT != 9u && aluT != 15u) rMask |= (1u << rdT);
                            if (aluT != 8u && aluT != 10u && aluT != 11u) wMask = (1u << rdT);
                        } else if ((o & 0xFC00u) == 0x4400u) {
                            const uint8_t sub = (uint8_t)((o >> 8) & 3u);
                            if (sub == 3u) {
                                purePollOk = false;
                                break;
                            } // BX/BLX
                            const uint8_t rdT = (uint8_t)((o & 7u) | ((o & 0x80u) >> 4));
                            const uint8_t rsT = (uint8_t)(((o >> 3) & 7u) | ((o & 0x40u) >> 3));
                            if (rsT < 15u) rMask |= (1u << rsT);
                            if (sub != 2u && rdT < 15u) rMask |= (1u << rdT);
                            if (sub != 1u) {
                                if (rdT >= 15u) {
                                    purePollOk = false;
                                    break;
                                }
                                wMask = (1u << rdT);
                            }
                        } else {
                            purePollOk = false;
                            break;
                        }
                    }
                    readBeforeWrite |= (rMask & ~writtenSoFar);
                    writtenSoFar |= wMask;
                }
            }
            if (purePollOk && usedPollCount > 0 && (readBeforeWrite & writtenSoFar) == 0u) {
                s_purePollRegCount = usedPollCount;
                for (int k = 0; k < usedPollCount; k++)
                    s_purePollRegs[k] = usedPollRegs[k];
            }
        }
        loopTop = p;
    }

#if NOODS_V181_COND
    // Predication state: each guard re-tags CR0 from CPSR{N,Z,C,V}, so no
    // compile-time cache can go stale across a helper call or a flag write.
    bool groupOpen = false;
    uint32_t *groupSlot = nullptr;
    uint8_t groupCond = 0, groupBi = 0;
    bool groupTrueWhenSet = true;
    // The dispatcher only enters a block whose first instruction's condition is
    // true, but for conditional heads or self-loops, we guard from nativeStart.
    const uint16_t guardFrom =
        (!headArm7Mul && (opcode0 >> 28) != 0xEu) ? 0u : ((nativeStart == 0 && !wantSelfLoop) ? 1u : nativeStart);

    auto closeGroup = [&]() {
        if (!groupOpen) return;
        int16_t disp = (int16_t)((p - groupSlot) * 4);
        // Skip the guarded body when the condition is false: branch on the bit
        // being clear if it carries the true value, else on it being set.
        *groupSlot = JitPpc::bc(groupTrueWhenSet ? 4u : 12u, groupBi, disp);
        groupOpen = false;
        groupSlot = nullptr;
    };
#endif

    // NOODS_POLL_LOOP: a wait loop gets a fast-forward call at its head. The descriptor is
    // stored in the code stream, so it lives exactly as long as the block does.
    PollLoop *pollDesc = nullptr;
    if (NOODS_POLL_LOOP && soloExt && thumb && hasBranchTerm && !loopTop && !firstIsLoad && nativeStart == 0 &&
        !anyInlinedJump) {
        PollLoop pd;
        uint32_t ops[MAX_BLOCK_INSTRS];
        std::memcpy(ops, opList, sizeof(uint32_t) * (count - 1u));
        ops[count - 1u] = branchOpcode;
        if (analysePollLoop(ops, (int)count, instrPC, pd)) {
            const uint32_t words = (uint32_t)((sizeof(PollLoop) + 3u) / 4u);
            *p = JitPpc::b((int32_t)((words + 1u) * 4u));
            pollDesc = (PollLoop *)(p + 1);
            std::memcpy(pollDesc, &pd, sizeof(pd));
            p += words + 1u;
            helperInBlock = true;
            *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
            emitLoadImm32(p, JitPpc::R4, (uint32_t)(uintptr_t)pollDesc);
            emitFlushPinned(p);
            emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&ArmPpcJit::pollFastForward);
            *p++ = JitPpc::mtctr(JitPpc::R12);
            *p++ = JitPpc::bctrl();
            emitReloadPinned(p);
        }
    }

    // Detect ARM9 4-instr GXFIFO copy loop: CMP Rn, Rm; LDM<c>IA Rn!, {Rt} (or LDR<c> Rt,[Rn],#4); STR<c> Rt,[Rd]; B<c>
    // instrPC
    uint32_t *gxCopyCycPatch = nullptr;
#ifndef NOODS_JIT_GXFIFO_LOOP
#define NOODS_JIT_GXFIFO_LOOP 1
#endif
    if (NOODS_JIT_GXFIFO_LOOP && !loopTop && !cpu->arm7 && !thumb && !cpu->core->gbaMode && !firstIsLoad &&
        hasBranchTerm && !hasPcLoadTerm && !anySideExit && !anyInlinedJump && nativeStart == 0 && nativeCount == 3 &&
        count == 4 && isInlineSamePageBr && (((instrPC + 20u) ^ instrPC) >> 12) == 0 &&
        (!cpu->core->cp15.mpuRestricted || (cpu->core->cp15.mpuFastPriv && cpu->isPrivileged()))) {
        const uint8_t bCond = (uint8_t)(branchOpcode >> 28);
        const uint32_t brAddrG = instrPC + (uint32_t)totalDelta;
        const int32_t bOffG = (int32_t)(branchOpcode << 8) >> 6;
        const uint32_t bTgtG = (brAddrG + 8u + (uint32_t)bOffG) & ~3u;
        if ((bCond == 0xBu || bCond == 0x3u || bCond == 0x1u) && (branchOpcode & 0x0F000000u) == 0x0A000000u &&
            bTgtG == instrPC) {
            const uint32_t op0G = opList[0], op1G = opList[1], op2G = opList[2];
            if ((op0G & 0xFFF0FFF0u) == 0xE1500000u) {
                const uint32_t rnG = (op0G >> 16) & 0xFu;
                const uint32_t rmG = op0G & 0xFu;
                uint32_t rtG = 16u;
                if ((op1G >> 28) == bCond && (op1G & 0x0FF00000u) == 0x08B00000u && ((op1G >> 16) & 0xFu) == rnG) {
                    const uint32_t rl = op1G & 0xFFFFu;
                    if (rl != 0u && (rl & (rl - 1u)) == 0u) rtG = (uint32_t)__builtin_ctz(rl);
                } else if ((op1G >> 28) == bCond && (op1G & 0x0FF00FFFu) == 0x04900004u &&
                           ((op1G >> 16) & 0xFu) == rnG) {
                    rtG = (op1G >> 12) & 0xFu;
                }
                if (rnG < 15u && rmG < 15u && rnG != rmG && rtG < 15u && rtG != rnG && rtG != rmG &&
                    (op2G >> 28) == bCond && (op2G & 0x0FF00FFFu) == 0x05800000u && ((op2G >> 12) & 0xFu) == rtG) {
                    const uint32_t rdG = (op2G >> 16) & 0xFu;
                    if (rdG < 15u && rdG != rnG && rdG != rmG && rdG != rtG) {
                        helperInBlock = true;
                        const uint32_t packedRegs =
                            rnG | (rmG << 4) | (rtG << 8) | (rdG << 12) | ((uint32_t)bCond << 16);
                        emitFlushPinned(p);
                        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
                        emitLoadImm32(p, JitPpc::R4, packedRegs);
                        emitLoadImm32(p, JitPpc::R5, instrPC);
                        gxCopyCycPatch = p++; // patched below once prefixCycles & fusedSkipCycles are known
                        emitLoadImm32(p, JitPpc::R12, (uint32_t)(uintptr_t)&ArmPpcJit::execGxfifoCopyLoop);
                        *p++ = JitPpc::mtctr(JitPpc::R12);
                        *p++ = JitPpc::bctrl();
                        emitReloadPinned(p);
                        *p++ = JitPpc::cmpwi(0, JitPpc::R3, 0);
                        uint32_t *bFallback = p++;
                        emitExitReturn(p, true);
                        *bFallback = JitPpc::beq((int16_t)((p - bFallback) * 4));
                    }
                }
            }
        }
    }
    if (!loopTop && !headArm7Mul) {
        s_regCache.analyzeAndSelect(opList, nativeStart, nativeCount, emitFlagsList, sideExit, thumb, cpu->arm7,
                                    hasBranchTerm, isInlineBr, branchOpcode, false);
        s_regCache.emitPreload(p);
    }

    // Opt 2B: Plan concurrent multi-base page-table & alignment hoist segments (R10 + unused R27/R26)
    struct HoistSeg {
        uint16_t startIdx, endIdx;
        uint8_t baseReg, slotIdx, ppcReg;
        int32_t spanLo, spanHi;
        bool hasRead, hasWrite, needAlign4, needAlign2;
    };
    uint8_t availHoistRegs[MAX_HOIST_SLOTS];
    int maxConcurrentHoist = 0;
    availHoistRegs[maxConcurrentHoist++] = JitPpc::R10;
#if NOODS_JIT_PINNED
    const int freeForR27 =
        (BlockRegCache::FIRST_PPC + BlockRegCache::MAX_SLOTS - 1 == JitPpc::R27) ? (BlockRegCache::MAX_SLOTS - 1) : 99;
    const int freeForR26 = (BlockRegCache::FIRST_PPC <= JitPpc::R26) ? (JitPpc::R26 - BlockRegCache::FIRST_PPC) : -1;
    if (!s_regCache.active || s_regCache.slotCount <= freeForR27) availHoistRegs[maxConcurrentHoist++] = JitPpc::R27;
    if (freeForR26 >= 0 && (!s_regCache.active || s_regCache.slotCount <= freeForR26))
        availHoistRegs[maxConcurrentHoist++] = JitPpc::R26;
#else
    if (!s_regCache.active || s_regCache.slotCount <= 7) availHoistRegs[maxConcurrentHoist++] = JitPpc::R27;
    if (!s_regCache.active || s_regCache.slotCount <= 6) availHoistRegs[maxConcurrentHoist++] = JitPpc::R26;
#endif

    HoistSeg hoistSegs[24];
    int hoistSegCnt = 0;
    for (uint16_t i = nativeStart; i < nativeCount && hoistSegCnt < 24; i++) {
        for (int s = 0; s < maxConcurrentHoist; s++) {
            if (slotEndIdx[s] >= 0 && slotEndIdx[s] < (int)i) {
                slotEndIdx[s] = -1;
                slotBaseReg[s] = -1;
            }
        }
        if (sideExit[i] || inlinedJump[i]) continue;
        if (fusedTailStart >= 0 && (int)i >= fusedTailStart) break;
        uint8_t rn0 = 0, sz0 = 0, rd0 = 0;
        int32_t off0 = 0;
        bool st0 = false;
        if (!decodeHoistMemOp(thumb, cpu->arm7, opList[i], rn0, off0, sz0, st0, rd0)) continue;
        if (!st0 && rd0 == rn0) continue; // overwrites base reg immediately

        bool alreadyActive = false;
        int freeSlot = -1;
        for (int s = 0; s < maxConcurrentHoist; s++) {
            if (slotEndIdx[s] >= (int)i && slotBaseReg[s] == (int8_t)rn0) {
                alreadyActive = true;
                break;
            }
            if (freeSlot < 0 && slotEndIdx[s] < 0) freeSlot = s;
        }
        if (alreadyActive || freeSlot < 0) continue;

        int32_t minOff = off0, maxEnd = off0 + sz0 - 1;
        bool hasRead = !st0, hasWrite = st0;
        bool needA4 = (sz0 == 4), needA2 = (sz0 == 2);
        int hits = 1;
        uint16_t lastHit = i;

        for (uint16_t j = (uint16_t)(i + 1u); j < nativeCount; j++) {
            if (sideExit[j] || inlinedJump[j]) break;
            if (fusedTailStart >= 0 && (int)j >= fusedTailStart) break;
            uint8_t rnJ = 0, szJ = 0, rdJ = 0;
            int32_t offJ = 0;
            bool stJ = false;
            if (decodeHoistMemOp(thumb, cpu->arm7, opList[j], rnJ, offJ, szJ, stJ, rdJ) && rnJ == rn0) {
                int32_t nMin = (offJ < minOff) ? offJ : minOff;
                int32_t nMax = ((offJ + szJ - 1) > maxEnd) ? (offJ + szJ - 1) : maxEnd;
                if ((nMax - nMin) > 2048) break;
                minOff = nMin;
                maxEnd = nMax;
                if (stJ)
                    hasWrite = true;
                else
                    hasRead = true;
                if (szJ == 4) needA4 = true;
                if (szJ == 2) needA2 = true;
                hits++;
                lastHit = j;
                if (!stJ && rdJ == rn0) break; // overwrites base reg after this load
            } else {
                if (!instrPreservesHoist(thumb, cpu->arm7, opList[j], emitFlagsList[j], rn0)) break;
            }
        }
        int minHits = (hasRead && hasWrite) ? 3 : 2;
        if (hits >= minHits) {
            hoistSegs[hoistSegCnt++] = {i,      lastHit, rn0,     (uint8_t)freeSlot, availHoistRegs[freeSlot],
                                        minOff, maxEnd,  hasRead, hasWrite,          needA4,
                                        needA2};
            slotEndIdx[freeSlot] = (int)lastHit;
            slotBaseReg[freeSlot] = (int8_t)rn0;
        }
    }
    int nextHoistSeg = 0;

    int cr6ProdIdx = -1;
    Cr6FuseMode cr6ProdMode = CR6_NONE;
    {
        int consumerIdx = -1;
        uint8_t consumerCond = 0xEu;
        if (fusedTailStart >= 0) {
            consumerIdx = fusedTailStart;
            consumerCond = fusedTailCond;
        } else if (hasBranchTerm && isInlineBr) {
            if (!thumb && (branchOpcode & 0x0E000000u) == 0x0A000000u) {
                uint8_t c = (uint8_t)(branchOpcode >> 28);
                if (c < 0xEu) {
                    consumerIdx = (int)nativeCount;
                    consumerCond = c;
                }
            } else if (thumb && (branchOpcode & 0xF000u) == 0xD000u && (branchOpcode & 0x0F00u) < 0x0E00u) {
                consumerIdx = (int)nativeCount;
                consumerCond = (uint8_t)((branchOpcode >> 8) & 0xFu);
            }
        }
        if (consumerIdx > (int)nativeStart && consumerCond < 0xEu) {
            for (int k = consumerIdx - 1; k >= (int)nativeStart; k--) {
                if (sideExit[k] || inlinedJump[k]) break;
                uint32_t opK = opList[k];
                if (!thumb && (opK >> 28) != 0xEu) break;
                uint8_t w = thumb ? thumbWrittenFlagsMask((uint16_t)opK) : armWrittenFlagsMask(cpu->arm7, opK);
                if (w != 0u) {
                    if (emitFlagsList[k]) {
                        bool pureSub = thumb ? (((uint16_t)opK & 0xFFC0u) != 0x4180u)
                                             : ((((opK >> 21) & 0xFu) == 0x2u) || (((opK >> 21) & 0xFu) == 0x3u) ||
                                                (((opK >> 21) & 0xFu) == 0xAu));
                        if (consumerCond == 0x0u || consumerCond == 0x1u || consumerCond == 0x4u ||
                            consumerCond == 0x5u) {
                            cr6ProdIdx = k;
                            cr6ProdMode = CR6_ZERO;
                        } else if (pureSub && (consumerCond == 0xAu || consumerCond == 0xBu || consumerCond == 0xCu ||
                                               consumerCond == 0xDu)) {
                            cr6ProdIdx = k;
                            cr6ProdMode = CR6_SUB_SIGNED;
                        } else if (pureSub && (consumerCond == 0x2u || consumerCond == 0x3u || consumerCond == 0x8u ||
                                               consumerCond == 0x9u)) {
                            cr6ProdIdx = k;
                            cr6ProdMode = CR6_SUB_UNSIGN;
                        }
                    }
                    break;
                }
                bool isMemK = thumb ? isAnyMemThumb((uint16_t)opK) : isMemClassArm(opK);
                if (isMemK) break;
            }
        }
    }

    bool deferCr6Prod = false;
    if (cr6ProdIdx >= (int)nativeStart) {
        auto isReadOnlyFlagOp = [&](uint32_t op) -> bool {
            if (thumb) {
                uint16_t o = (uint16_t)op;
                if ((o & 0xF800u) == 0x2800u) return true; // CMP Rd, #imm8
                if ((o & 0xFFC0u) == 0x4200u || (o & 0xFFC0u) == 0x4280u || (o & 0xFFC0u) == 0x42C0u)
                    return true;                           // TST/CMP/CMN reg
                if ((o & 0xFF00u) == 0x4500u) return true; // CMP hi-reg
                return false;
            } else {
                if ((op >> 28) != 0xEu) return false;
                uint32_t top3 = (op >> 25) & 7u;
                if (top3 != 0u && top3 != 1u) return false;
                if (top3 == 0u && (op & 0x90u) == 0x90u) return false;
                uint8_t alu = (uint8_t)((op >> 21) & 0xFu);
                bool sBit = (op & (1u << 20)) != 0u;
                return sBit && (alu >= 0x8u && alu <= 0xBu); // TST, TEQ, CMP, CMN
            }
        };
        auto bodyReadsFlags = [&](int from, int to, bool allowFusedCond) -> bool {
            for (int k = from; k < to; k++) {
                if (inlinedJump[k] || sideExit[k]) return true;
                uint32_t opK = opList[k];
                if (!thumb) {
                    if (!allowFusedCond && (opK >> 28) != 0xEu) return true;
                    if (armReadsCarry(opK)) return true;
                    if ((opK & 0x0FB00FF0u) == 0x01000000u) return true; // MRS
                } else {
                    if (((uint16_t)opK & 0xFC00u) == 0x4000u) {
                        uint8_t tAlu = (uint8_t)(((uint16_t)opK >> 6) & 0xFu);
                        if (tAlu == 0x5u || tAlu == 0x6u) return true; // ADC/SBC
                    }
                }
            }
            return false;
        };
        if (loopTop && fusedTailStart < 0 && cr6ProdIdx == (int)nativeCount - 1 &&
            isReadOnlyFlagOp(opList[cr6ProdIdx]) && !bodyReadsFlags((int)nativeStart, (int)nativeCount, false)) {
            deferCr6Prod = true;
        }
    }

    // Slow-path MMIO exits are emitted out-of-line inside emitSlowCall (zero hot-path cost).
    (void)anyChecked;
    uint32_t *fusedNotTakenSlot = nullptr;
    uint8_t fusedBi = 0;
    bool fusedTrueWhenSet = true;
    int32_t fusedSkipCycles = -1;

    for (uint16_t m = nativeStart; m < nativeCount; m++) {
        // Start hoisted base segment if one begins at instruction m
        if (nextHoistSeg < hoistSegCnt && hoistSegs[nextHoistSeg].startIdx == m) {
#if NOODS_V181_COND
            closeGroup();
#endif
            const HoistSeg &hs = hoistSegs[nextHoistSeg++];
            uint32_t *hFails[8];
            int hFailCnt = 0;
            uint8_t rnR = regOrLoad(p, hs.baseReg, JitPpc::R3);
            if (hs.needAlign4) {
                *p++ = JitPpc::andi_rc(JitPpc::R0, rnR, 3u);
                hFails[hFailCnt++] = p++; // bne fail
            } else if (hs.needAlign2) {
                *p++ = JitPpc::andi_rc(JitPpc::R0, rnR, 1u);
                hFails[hFailCnt++] = p++; // bne fail
            }
            uint8_t loR = rnR;
            if (hs.spanLo != 0) {
                *p++ = JitPpc::addi(JitPpc::R3, rnR, (int16_t)hs.spanLo);
                loR = JitPpc::R3;
            }
            *p++ = JitPpc::rlwinm(JitPpc::R7, loR, 0, 20, 31); // lo & 0xFFF
            *p++ = JitPpc::cmplwi(0, JitPpc::R7, (uint16_t)(0xFFFu - (uint32_t)(hs.spanHi - hs.spanLo)));
            uint32_t *bCross = p++;                             // bgt fail
            *p++ = JitPpc::rlwinm(JitPpc::R5, loR, 22, 10, 29); // (lo >> 12) * 4

            const uint32_t rmTblOff = (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, readMap7)
                                                                                     : offsetof(Memory, readMap9A)));
            const uint32_t wmTblOff = (uint32_t)(offsetof(Core, memory) + (cpu->arm7 ? offsetof(Memory, writeMap7)
                                                                                     : offsetof(Memory, writeMap9A)));
            uint32_t *bNull = nullptr, *bSmc = nullptr, *bDiff = nullptr;
            if (hs.hasWrite) {
                emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + wmTblOff);
                *p++ = JitPpc::andi_rc(JitPpc::R0, JitPpc::R6, 1u);
                bSmc = p++; // bne fail (SMC page)
                *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
                bNull = p++; // beq fail
                if (hs.hasRead) {
                    emitLoadTablePtr(p, JitPpc::R0, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + rmTblOff);
                    *p++ = JitPpc::cmplw(0, JitPpc::R0, JitPpc::R6);
                    bDiff = p++; // bne fail
                }
            } else {
                emitLoadTablePtr(p, JitPpc::R6, JitPpc::R5, (uint32_t)(uintptr_t)cpu->core + rmTblOff);
                *p++ = JitPpc::cmpwi(0, JitPpc::R6, 0);
                bNull = p++; // beq fail
            }
            *p++ = JitPpc::add(hs.ppcReg, JitPpc::R6, JitPpc::R7); // hs.ppcReg = host ptr for [Rn + spanLo]
            uint32_t *bOk = p++;
            uint32_t *hFail = p;
            *p++ = JitPpc::li(hs.ppcReg, 0);
            uint32_t *hDone = p;
            for (int f = 0; f < hFailCnt; f++)
                *hFails[f] = JitPpc::bne((int16_t)((hFail - hFails[f]) * 4));
            *bCross = JitPpc::bgt((int16_t)((hFail - bCross) * 4));
            if (bSmc) *bSmc = JitPpc::bne((int16_t)((hFail - bSmc) * 4));
            if (bNull) *bNull = JitPpc::beq((int16_t)((hFail - bNull) * 4));
            if (bDiff) *bDiff = JitPpc::bne((int16_t)((hFail - bDiff) * 4));
            *bOk = JitPpc::b((int32_t)((hDone - bOk) * 4));

            s_hoist[hs.slotIdx] = {true,      hs.ppcReg,  (int8_t)hs.baseReg, hs.endIdx,     hs.spanLo,
                                   hs.spanHi, hs.hasRead, hs.hasWrite,        hs.needAlign4, hs.needAlign2};
        }
        uint32_t opM = opList[m];
        if (fusedTailStart >= 0 && (int)m == fusedTailStart) {
#if NOODS_V181_COND
            closeGroup();
#endif
            clearAllHoistSlots();
            fusedSkipCycles = (int32_t)prefixCycles + (int32_t)(nativeCount - m) + 1;
            if (s_cr6Ready &&
                emitCr6CondTest(p, fusedTailCond, s_cr6ReadyMode, fusedNotTakenSlot, fusedBi, fusedTrueWhenSet)) {
                s_cr6Ready = false;
            } else {
                s_cr6Ready = false;
                uint8_t guardCpsrReg = cpsrOrLoad(p, JitPpc::R3);
                *p++ = JitPpc::mtcrf(0x80u, guardCpsrReg);
                if (!emitCondTest(p, fusedTailCond, fusedNotTakenSlot, fusedBi, fusedTrueWhenSet)) {
                    return false;
                }
            }
        }
#if NOODS_V181_COND
        const uint8_t mcond = thumb ? 0xEu : (uint8_t)(opM >> 28);
        if (mcond != 0xEu && m >= guardFrom && (fusedTailStart < 0 || (int)m < fusedTailStart)) {
            if (!groupOpen || groupCond != mcond) {
                closeGroup();
                // Re-tag CR0 from CPSR for *every* group. CR0/CR7 are caller-saved,
                // and any helper call inside the block (a load slow path, a shift
                // helper, ...) silently destroys a cached tag; a stale tag means a
                // guarded instruction runs when it must not. Two words per group.
                uint8_t guardCpsrReg = cpsrOrLoad(p, JitPpc::R3);
                *p++ = JitPpc::mtcrf(0x80u, guardCpsrReg); // CR0 = {N,Z,C,V}
                uint32_t *slot = nullptr;
                uint8_t bi = 0;
                bool trueWhenSet = true;
                if (!emitCondTest(p, mcond, slot, bi, trueWhenSet)) {
                    // Condition can't be materialised in CR: abandon the block.
                    return false;
                }
                JIT_STAT(stats.condGuards[cpuIdx]++);
                groupSlot = slot;
                groupCond = mcond;
                groupBi = bi;
                groupTrueWhenSet = trueWhenSet;
                groupOpen = true;
            }
        } else if (groupOpen) {
            closeGroup();
        }
#endif
        bool readsPC = !inlinedJump[m] && (thumb ? instrReadsPCThumb((uint16_t)opM) : instrReadsPCArm(opM));
        if (readsPC) {
            if (loopTop) {
                emitLoadImm32(p, JitPpc::R3, opPC[m] + (uint32_t)(2 * step));
                *p++ = JitPpc::stw(JitPpc::R3, JitPpc::R31, offR15);
            } else if (m > 0) {
                int16_t neededDelta = (int16_t)((int32_t)opPC[m] - (int32_t)instrPC);
                if (appliedPcDelta != neededDelta) {
                    *p++ = JitPpc::lwz(JitPpc::R3, JitPpc::R31, offR15);
                    *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, (int16_t)(neededDelta - appliedPcDelta));
                    *p++ = JitPpc::stw(JitPpc::R3, JitPpc::R31, offR15);
                    appliedPcDelta = neededDelta;
                }
            }
        }
        int cm = 0;
        s_emitInstrR15 = opPC[m] + (uint32_t)(2 * step);
        // NOODS_STORE_EXIT: checked memory access. R30 (loop budget) and R29 (loop counter)
        // are only used by self-loop blocks, which never use this, so they are free here.
        // Every slow path sets R30 to 1 (emitHelperR15Sync). R29 holds the index of the
        // instruction after which the block has to end (0 = none).
        const bool isMemM = !sideExit[m] && !inlinedJump[m] &&
                            (thumb ? isAnyMemThumb((uint16_t)opM)
                                   : (isMemClassArm(opM) || isNativeSwpArm(opM) || isNativeMsrCpsrRegArm(opM)));
        const bool checkedMem = isMemM;
        s_emitCheckedExitIdx = checkedMem ? (int)m : -1;
        if (checkedMem) {
            s_emitExitNextPC = (m < count - 1) ? opPC[m + 1] : (opPC[m] + (uint32_t)step);
            s_emitExitInstrPC = instrPC;
            s_emitExitPrefixCycles = prefixCycles;
            s_emitExitStep = (uint8_t)step;
            s_emitExitThumb = thumb;
            s_emitOffR15 = offR15;
            s_emitOffPcDat = offPcDat;
            s_emitOffPipe0 = offPipe0;
            s_emitOffPipe1 = offPipe1;
        }
        prefAt[m] = prefixCycles;
        s_emitInSelfLoop = (loopTop != nullptr);
        s_emitTimeShift = (int)(prefixCycles << ((cpu->arm7 && !cpu->core->gbaMode) ? 1u : 0u));
        s_emitGlobalCyclesAddr = (uint32_t)(uintptr_t)&cpu->core->globalCycles;
        if (inlinedJump[m]) {
            cm = 3; // Unconditional forward B inlined into trace (0 PPC instructions emitted)
        } else if (sideExit[m]) {
            // Taken: leave exactly like a terminating branch. Not taken: one cycle, carry on.
            bool okS = emitInlineBranchThumb(p, cpu, (uint16_t)opM, instrPC, (int32_t)(opPC[m] - instrPC),
                                             (int32_t)prefixCycles, helperInBlock, nullptr, true);
            assert(okS);
            (void)okS;
            cm = 1;
        } else {
            s_cr6Req = ((int)m == cr6ProdIdx) ? cr6ProdMode : CR6_NONE;
            s_deferCr6Flags = (deferCr6Prod && (int)m == cr6ProdIdx);
            bool okM = thumb ? emitNativeThumb(p, cpu, (uint16_t)opM, cm, emitFlagsList[m])
                             : emitNativeArm(p, cpu, opM, cm, emitFlagsList[m]);
            s_cr6Req = CR6_NONE;
            s_deferCr6Flags = false;
            assert(okM);
            (void)okM;
        }
        s_emitTimeShift = 0;
        s_emitInSelfLoop = false;
        s_emitCheckedExitIdx = -1;
        prefixCycles = (uint16_t)(prefixCycles + cm);

#if NOODS_V181_COND
        // CR0 is stale once the flags change; close the current condition group.
        uint8_t wroteFlags = thumb ? thumbWrittenFlagsMask((uint16_t)opM) : armWrittenFlagsMask(cpu->arm7, opM);
        if (wroteFlags != 0) {
            closeGroup(); // a group may not straddle a flag write
        }
#endif
        for (int s = 0; s < MAX_HOIST_SLOTS; s++) {
            if (s_hoist[s].active && s_hoist[s].endIdx == m) {
                s_hoist[s].active = false;
            }
        }
    }
    clearAllHoistSlots();
#if NOODS_V181_COND
    closeGroup();
#endif
    if (!isInlineBr) {
        s_regCache.emitFlushDirty(p);
        s_regCache.reset();
    }

    if (pollDesc) {
        pollDesc->iterCycles = (uint32_t)prefixCycles + 3u; // closing branch taken
        pollDesc->prefix = (uint32_t)prefixCycles & 0xFFu;
    }
    if (gxCopyCycPatch) {
        const uint32_t iterC = (uint32_t)(prefixCycles + 3);
        const uint32_t ntC = (uint32_t)((fusedSkipCycles >= 0) ? fusedSkipCycles : (prefixCycles + 1));
        const uint32_t prefC = (uint32_t)prefixCycles;
        *gxCopyCycPatch = JitPpc::li(JitPpc::R6, (int16_t)(iterC | (ntC << 5) | (prefC << 10)));
    }
    int16_t remDelta = (int16_t)(totalDelta - appliedPcDelta);
    bool emittedLoop = false;

    if (hasPcLoadTerm) {
        bool ok =
            thumb ? emitPopPcTerminatorThumb(p, cpu, (uint16_t)branchOpcode, instrPC, totalDelta, prefixCycles,
                                             helperInBlock)
                  : emitPcDestLoadTerminatorArm(p, cpu, branchOpcode, instrPC, totalDelta, prefixCycles, helperInBlock);
        if (!ok) {
            return false;
        }
    } else if (hasBranchTerm && !thumb &&
               emitInlineBranchArm(p, cpu, branchOpcode, instrPC, totalDelta, prefixCycles, helperInBlock, loopTop,
                                   fusedNotTakenSlot, fusedBi, fusedTrueWhenSet, fusedSkipCycles)) {
        emittedLoop = (loopTop != nullptr);
    } else if (hasBranchTerm && thumb &&
               emitInlineBranchThumb(p, cpu, (uint16_t)branchOpcode, instrPC, totalDelta, prefixCycles, helperInBlock,
                                     loopTop)) {
        emittedLoop = (loopTop != nullptr);
    } else if (hasBranchTerm && !thumb &&
               emitInlineBxArm(p, cpu, branchOpcode, instrPC, totalDelta, prefixCycles, helperInBlock)) {
        // Inline ARM BX / BLX refill
    } else if (hasBranchTerm && thumb &&
               emitInlineBxThumb(p, cpu, (uint16_t)branchOpcode, instrPC, totalDelta, prefixCycles, helperInBlock)) {
        // Inline Thumb BX / BLX refill
    } else if (hasBranchTerm) {
        *p++ = JitPpc::mr(JitPpc::R3, JitPpc::R31);
        emitLoadImm32(p, JitPpc::R4, branchOpcode);
        *p++ = JitPpc::li(JitPpc::R5, remDelta);
        *p++ = JitPpc::li(JitPpc::R6, totalDelta);
        *p++ = JitPpc::li(JitPpc::R7, (int16_t)prefixCycles);
        uintptr_t helperAddr =
            (uintptr_t)(thumb ? (void *)&ArmPpcJit::execBranchThumb : (void *)&ArmPpcJit::execBranchArm);
        if (NOODS_BLOCK_LINK && NOODS_LINK_DYN && s_dynLinkOn && (cpu->arm7 ? s_dynStub7 : s_dynStub)) {
            // v1.119: call the branch helper, then try to enter the target block directly
            emitFlushPinned(p);
            emitLoadImm32(p, JitPpc::R12, (uint32_t)helperAddr);
            *p++ = JitPpc::mtctr(JitPpc::R12);
            *p++ = JitPpc::bctrl();
            emitReloadPinned(p);
            emitDynLink(p);
        } else {
            emitFlushPinned(p);
            if (helperInBlock) {
                *p++ = JitPpc::lwz(JitPpc::R0, JitPpc::R1, JIT_LR_SAVE_OFF);
                *p++ = JitPpc::mtlr(JitPpc::R0);
            }
            emitLoadImm32(p, JitPpc::R12, (uint32_t)helperAddr);
            *p++ = JitPpc::mtctr(JitPpc::R12);
            *p++ = JitPpc::lmw(JIT_SAVE_FIRST_REG, JitPpc::R1, JIT_SAVE_OFF);
            *p++ = JitPpc::addi(JitPpc::R1, JitPpc::R1, JIT_FRAME_SIZE);
            *p++ = JitPpc::bctr();
        }
    } else {
        if (remDelta != 0) {
            *p++ = JitPpc::lwz(JitPpc::R3, JitPpc::R31, offR15);
            *p++ = JitPpc::addi(JitPpc::R3, JitPpc::R3, remDelta);
            *p++ = JitPpc::stw(JitPpc::R3, JitPpc::R31, offR15);
        }
        *p++ = JitPpc::lwz(JitPpc::R4, JitPpc::R31, offPcDat);
        *p++ = JitPpc::addi(JitPpc::R4, JitPpc::R4, totalDelta);
        bool tailLinked = false;
        if (!headArm7Mul) {
            s_linkBudget = (s_linkOn && NOODS_LINK_FALL) ? 1 : 0;
            tailLinked =
                emitLinkTry(p, cpu, opPC[count - 1] + (uint32_t)step, thumb, (int32_t)prefixCycles, helperInBlock);
        }
        if (!tailLinked) {
            *p++ = JitPpc::stw(JitPpc::R4, JitPpc::R31, offPcDat);
            *p++ = JitPpc::addi(JitPpc::R5, JitPpc::R4, (int16_t)(-step));
            if (thumb) {
                *p++ = JitPpc::lhbrx(JitPpc::R6, 0, JitPpc::R5);
                *p++ = JitPpc::lhbrx(JitPpc::R7, 0, JitPpc::R4);
            } else {
                *p++ = JitPpc::lwbrx(JitPpc::R6, 0, JitPpc::R5);
                *p++ = JitPpc::lwbrx(JitPpc::R7, 0, JitPpc::R4);
            }
            *p++ = JitPpc::stw(JitPpc::R6, JitPpc::R31, offPipe0);
            *p++ = JitPpc::stw(JitPpc::R7, JitPpc::R31, offPipe1);
            if (!headArm7Mul) *p++ = JitPpc::li(JitPpc::R3, (int16_t)prefixCycles);
            emitExitReturn(p, helperInBlock);
        }
    }

    if (s_selfLoopShiftPatchCnt > 0) {
        const int16_t iterShift = (int16_t)((prefixCycles + 3u) << ((cpu->arm7 && !cpu->core->gbaMode) ? 1u : 0u));
        for (int i = 0; i < s_selfLoopShiftPatchCnt; i++) {
            *s_selfLoopShiftPatches[i] = JitPpc::mulli(JitPpc::R10, JitPpc::R29, iterShift);
        }
        s_selfLoopShiftPatchCnt = 0;
    }
    if (s_selfLoopCycPatchCnt > 0) {
        const int16_t iterCyc = (int16_t)(prefixCycles + 3u);
        for (int i = 0; i < s_selfLoopCycPatchCnt; i++) {
            *s_selfLoopCycPatches[i] = JitPpc::mulli(JitPpc::R10, JitPpc::R29, iterCyc);
        }
        s_selfLoopCycPatchCnt = 0;
    }
    if (s_coldP > s_coldBuf) {
        size_t coldWords = (size_t)(s_coldP - s_coldBuf);
        if ((size_t)(p - start) + coldWords > MAX_BLOCK_WORDS) return false;
        uint32_t *coldBase = p;
        memcpy(coldBase, s_coldBuf, coldWords * sizeof(uint32_t));
        p += coldWords;
        for (int i = 0; i < s_coldBranchCnt; i++) {
            uint32_t *slot = s_coldBranches[i].hotSlot;
            uint32_t *dst = coldBase + s_coldBranches[i].coldOff;
            int32_t diff = (int32_t)((dst - slot) * 4);
            if (diff < -32768 || diff > 32764) return false;
            if (s_coldBranches[i].kind == 0)
                *slot = JitPpc::beq((int16_t)diff);
            else if (s_coldBranches[i].kind == 1)
                *slot = JitPpc::bne((int16_t)diff);
            else
                *slot = JitPpc::b(diff);
        }
        for (int i = 0; i < s_coldReturnCnt; i++) {
            uint32_t *slot = coldBase + s_coldReturns[i].coldOff;
            int32_t diff = (int32_t)((s_coldReturns[i].hotTarget - slot) * 4);
            *slot = JitPpc::b(diff);
        }
        for (int i = 0; i < s_coldCallCnt; i++) {
            uint32_t *slot = coldBase + s_coldCalls[i].coldOff;
            int32_t diff = (int32_t)((s_coldCalls[i].target - slot) * 4);
            *slot = JitPpc::bl(diff);
        }
    }

    size_t words = (size_t)(p - start);
    assert(words <= MAX_BLOCK_WORDS);
    poolWordsUsed += words;
    JIT_STAT(stats.poolWordsUsed = poolWordsUsed);
    JIT_STAT(stats.blockCompiles[cpuIdx]++);
    JIT_STAT(stats.nativeInstrs[cpuIdx] += (nativeCount - nativeStart));
    JIT_STAT(if (firstIsLoad) stats.fallbackInstrs[cpuIdx]++);

    JIT_STAT(if (!stats.firstBlockAddr) {
        stats.firstBlockAddr = start;
        stats.firstBlockWords = words;
        stats.firstBlockPc = instrPC;
    });
#if NOODS_JIT_FORWARD
    const unsigned forwarded = NoodsJit::forwardPpcGuestLoads(start, words, (int)offsetof(Interpreter, registersUsr));
    s_forwardLoads += forwarded;
    s_forwardBlocks += forwarded != 0;
#endif
    flushCodeRange(start, words * sizeof(uint32_t));

    // Mark exact 64-byte code lines covered by executed instructions + 2-stage prefetch,
    // and tag bit 0 of writeMap9A/writeMap7 for touched 4 KB pages so non-code stores skip s_smcCheck!
    if ((instrPC >> 27) == 0u) {
        s_activeCore = cpu->core;
        Memory &mem = cpu->core->memory;
        auto markLine = [&](uint32_t line) {
            codeLineBits[(line >> 5) & (CODE_LINE_WORDS - 1)] |= (1u << (line & 31u));
            uint32_t pg = line >> 6;
            if (pg < 0x8000u) {
                if (mem.writeMap9A[pg]) mem.writeMap9A[pg] = (uint8_t *)((uintptr_t)mem.writeMap9A[pg] | 1u);
                if (mem.writeMap7[pg]) mem.writeMap7[pg] = (uint8_t *)((uintptr_t)mem.writeMap7[pg] | 1u);
            }
        };
        if (!anyInlinedJump) {
            uint32_t endCodeAddr = instrPC + (uint32_t)((count + 2) * step);
            for (uint32_t line = (instrPC >> 6); line <= (endCodeAddr >> 6); line++) {
                markLine(line);
            }
        } else {
            for (uint16_t k = 0; k < count; k++) {
                markLine(opPC[k] >> 6);
                markLine((opPC[k] + (uint32_t)(2 * step)) >> 6);
            }
        }
    }
    size_t pageIdx = (instrPC >> 12) & (PAGE_EPOCH_SIZE - 1);
    pageHasBlockBits[cpuIdx][pageIdx >> 5] |= (1u << (pageIdx & 31));

    uint8_t loopCyclesVal = emittedLoop ? (uint8_t)(prefixCycles + 3u) : 0u;
    uint16_t loopKindFlags = 0u;
    if (emittedLoop) {
        if (!anyMemInPrefix) {
            loopKindFlags = (1u << 10); // Pure register loop: independent of other CPU!
        } else if (memLoadCount == 1 && singleHalfPollBaseReg >= 0 &&
                   (bodyWrittenRegs & (1u << singleHalfPollBaseReg)) == 0u) {
            loopKindFlags = (uint16_t)((3u << 10) | ((uint16_t)singleHalfPollBaseReg << 12));
        } else {
            loopKindFlags = (2u << 10); // Shared RAM / IPCSYNC loop
        }
    }
    bool gbaPureAlu = !anyMemInPrefix && !sawStore && !hasPcLoadTerm && (!hasBranchTerm || isInlineSamePageBr);
    uint16_t metaFlags = (gbaPureAlu ? 0x0100u : 0u) | (hasBranchTerm ? 0x0200u : 0u) | loopKindFlags;

    entry.pc = instrPC;
    entry.opcode0 = opcode0;
    entry.opcode1 = opcode1;
    entry.tailHash = computeTailHash(pcData0, count, thumb);
#if NOODS_STRICT_NO_READOPT
    // A block compiled while the MPU forces strict mode (user mode, or a moment when some
    // region denies privileged access) stops before every memory access and branch. It is
    // correct in any mode but slow, so it must not outlive that mode: the sentinel keeps the
    // re-adopt path in tryExecuteBlock from validating it again after the next MPU change
    // bumps the page epoch, and it is compiled afresh in whatever mode is current then.
    if (strictMpuMode) entry.tailHash = STRICT_TAIL_MARK;
#endif
    entry.epochAndFlags = (currentEpoch << 2) | (thumb ? 3u : 1u);
    entry.pageEpoch = curPageEpoch;
    bool blockPure = false;
#if NOODS_JIT_POLL_SKIP
    if (!thumb) {
        blockPure = hasPcLoadTerm ? false : (!hasBranchTerm || armPurity(branchOpcode) == 1);
        for (uint16_t m = 0; blockPure && m < nativeCount; m++) {
            int pm = armPurity(opList[m]);
            blockPure = (m == 0) ? (pm == 1 || pm == 2) : (pm == 1);
        }
    }
#endif
#if NOODS_MPU_PURE_JIT
    // 0x0400 is otherwise used only as a loop-kind bit. It marks a
    // no-loop, no-control-flow block, independently classified instruction by
    // instruction. Linked-block generation is disabled in this build.
    const bool strictSoloBranch = soloBit && !thumb && hasBranchTerm && isInlineSamePageBr && !emittedLoop;
    bool strictPure = !cpu->arm7 && (!hasBranchTerm || strictSoloBranch) && !hasPcLoadTerm && !anySideExit &&
                      !anyInlinedJump && !firstIsLoad && !anyMemInPrefix && !sawStore && !emittedLoop;
    const uint16_t strictCount = hasBranchTerm ? nativeCount : count;
    for (uint16_t m = 0; strictPure && m < strictCount; ++m)
        strictPure = thumb ? mpuPureThumb((uint16_t)opList[m]) : mpuPureArm(opList[m]);
    if (strictPure) {
        metaFlags |= 0x0400u;
        MPU_PATH_STAT(++g_mpuPureJitStats[0]);
    }
#endif
    entry.instrCount = (uint16_t)((count & 0xFFu) | metaFlags | (blockPure ? 0x8000u : 0u));
    uint16_t basePref = hasTerm ? prefixCycles : (uint16_t)(prefixCycles - 1);
    entry.prefixCycles = (uint16_t)((basePref & 0xFFu) | ((uint16_t)loopCyclesVal << 8));
    entry.code = start;
    return true;
}

#if NOODS_JIT_STATS
// Diagnostics: why the slow path did not run a block. 0 no pcData, 1 warm-up, 2 rejected site,
// 3 untranslatable head, 4 page edge, 5 second instruction not usable, 7 event budget,
// 8/9 rejected site with untranslatable/translatable head.
static uint32_t s_fbReason[2][12];
#if NOODS_JIT_STATS
static uint8_t s_rejWhy[2][ArmPpcJit::BLOCK_TABLE_SIZE]; // reason a site was rejected (3, 4, 5, 6 = compile failed)
#endif
static uint32_t s_fbRej[2][8];
#endif
template <bool Track>
FORCE_INLINE int ArmPpcJit::tryExecuteBlock(Interpreter *cpu, uint32_t instrPC, uint32_t opcode, bool thumb,
                                            bool &outIsNative0, bool *outPure, uint32_t remIndep, uint32_t remShared)
{
    if (Track && outPure) *outPure = false;
    // The PSR classifiers need the CPU whose stream is being inspected; every block lookup
    // (including this one, which compiles on a miss) goes through this entry.
    s_psrCpu = cpu;
    if (!cpu->pcData) {
        outIsNative0 = thumb ? canTranslateNativeThumb(cpu->arm7, (uint16_t)opcode)
                             : (canTranslateNativeArm(cpu->arm7, opcode) || isCondSafeArm(opcode) ||
                                (cpu->arm7 && isNativeArm7Mul(opcode)));
        JIT_STAT(s_fbReason[cpu->arm7 ? 1 : 0][0]++);
        return 0;
    }

    int cpuIdx = cpu->arm7 ? 1 : 0;
#if NOODS_JIT_ENTRY_ONLY
    const bool sequential = instrPC == s_sequentialPC[cpuIdx] && thumb == s_sequentialThumb[cpuIdx];
    s_sequentialPC[cpuIdx] = instrPC + (thumb ? 2u : 4u);
    s_sequentialThumb[cpuIdx] = thumb;
#endif
    size_t bIdx = ((instrPC >> (thumb ? 1 : 2)) ^ (instrPC >> 17)) & (BLOCK_TABLE_SIZE - 1);
    BlockEntry *const bTbl = cpuIdx ? blockTable[1] : arm9Table;
    BlockEntry *bp = &bTbl[bIdx];
    uint32_t opcode1 = cpu->pipeline[0];
    uint32_t curPageEpoch = pageEpoch[cpuIdx][(instrPC >> 12) & (PAGE_EPOCH_SIZE - 1)];
    uint32_t expectedFlags = (currentEpoch << 2) | (thumb ? 3u : 1u);

    bool hit = ((*bp).pc == instrPC && (*bp).opcode0 == opcode && (*bp).opcode1 == opcode1 &&
                (*bp).epochAndFlags == expectedFlags);
    // v1.113: other homes for a block whose table slot is taken by another live block.
    for (size_t way = 1, ways = spillFlag(bTbl, bIdx) ? BLOCK_WAYS : 2; way < ways && !hit; way++) {
        BlockEntry *alt = &bTbl[bIdx ^ BLOCK_WAY_XOR[way]];
        if (alt->pc == instrPC && alt->opcode0 == opcode && alt->opcode1 == opcode1 &&
            alt->epochAndFlags == expectedFlags) {
            bp = alt;
            hit = true;
        }
    }

    if (__builtin_expect(hit, 1)) {
        if (__builtin_expect((*bp).pageEpoch != curPageEpoch, 0)) {
            if ((!NOODS_STRICT_NO_READOPT || (*bp).tailHash != STRICT_TAIL_MARK) &&
                (BLK_N((*bp).instrCount) <= 2 ||
                 computeTailHash(cpu->pcData, BLK_N((*bp).instrCount), thumb) == (*bp).tailHash)) {
                (*bp).pageEpoch = curPageEpoch;
            } else {
                hit = false;
                g_evCnt[9]++;
            }
        }
    }

#if NOODS_STEP_BLOCK
    // v1.117: a step block is only for the inline dispatcher; here the pipeline has already
    // been shifted, so the instruction is interpreted as before.
    if (hit && ((*bp).instrCount & 0x8000u)) {
        if (instrPC == noFitNext[cpuIdx]) noFitNext[cpuIdx] = instrPC + (thumb ? 2u : 4u);
        return 0; // v1.121: ARM step blocks too
    }
#endif
    // v1.123: a block that does not fit before the next event is stepped one instruction at
    // a time up to that event. Those addresses used to count as places where code starts:
    // after three such visits each got its own block, a copy of the tail of the block
    // being stepped through, which (being one instruction shorter) rarely fits either. A
    // 20-instruction block grew up to 19 such copies. Now an address reached this way, with
    // the same event still pending, is just interpreted. The address where execution
    // resumes after the event is treated as before.
    if (NOODS_NOFIT_CHAIN && !hit && !cpu->core->gbaMode && noFitLen[cpuIdx]) {
        if ((uint32_t)(instrPC - noFitStart[cpuIdx]) < noFitLen[cpuIdx]) return 0;
        noFitLen[cpuIdx] = 0;
    }
    if (__builtin_expect(!hit, 0)) {
#if NOODS_JIT_ENTRY_ONLY
        // A fall-through address being interpreted is not a new basic-block
        // entry. Do not compile overlapping tails simply because a scheduler
        // event or cold-code budget temporarily forced single stepping.
        if (sequential) {
            ++s_sequentialSuppressed;
            return 0;
        }
#endif
        if (s_candPc[candidateContext(cpuIdx)][bIdx] != instrPC) {
            s_candPc[candidateContext(cpuIdx)][bIdx] = instrPC;
            s_candHits[candidateContext(cpuIdx)][bIdx] = 1;
            JIT_STAT(s_fbReason[cpuIdx][1]++);
            return 0;
        }
        uint8_t ch = s_candHits[candidateContext(cpuIdx)][bIdx];
        if (ch == 0xFFu) {
            JIT_STAT(s_fbReason[cpuIdx][2]++);
            JIT_STAT(s_fbRej[cpuIdx][s_rejWhy[cpuIdx][bIdx] & 7]++);
            JIT_STAT(
                s_fbReason[cpuIdx][8 + ((thumb ? canTranslateNativeThumb(cpu->arm7, (uint16_t)opcode)
                                               : (canTranslateNativeArm(cpu->arm7, opcode) || isCondSafeArm(opcode)))
                                            ? 1
                                            : 0)]++);
            return 0;
        }
        if (ch < NOODS_JIT_HOT_VISITS) {
            s_candHits[candidateContext(cpuIdx)][bIdx] = ++ch;
            if (ch < NOODS_JIT_HOT_VISITS) {
                JIT_STAT(s_fbReason[cpuIdx][1]++);
                return 0;
            }
        }
        if (!codegenAllowed()) return 0;

        bool firstIsNative = thumb ? canTranslateNativeThumb(cpu->arm7, (uint16_t)opcode)
                                   : (canTranslateNativeArm(cpu->arm7, opcode) || isCondSafeArm(opcode) ||
                                      (cpu->arm7 && isNativeArm7Mul(opcode)));
        outIsNative0 = firstIsNative;
        bool firstIsLoad = !firstIsNative && (thumb ? isSingleLoadThumb((uint16_t)opcode) : isSingleLoadArm(opcode));
        bool firstIsBranch =
            !firstIsNative && !firstIsLoad &&
            (thumb ? isBranchHeadThumb(cpu->arm7, (uint16_t)opcode) : isBranchHeadArm(cpu->arm7, opcode));
        bool firstIsPcLoad =
            !firstIsNative && !firstIsLoad && !firstIsBranch &&
            (thumb ? isPcDestLoadTerminatorThumb((uint16_t)opcode) : isPcDestLoadTerminatorArm(cpu->arm7, opcode));
        if (!firstIsNative && !firstIsLoad && !firstIsBranch && !firstIsPcLoad) {
#if NOODS_STEP_BLOCK
            // v1.117: an instruction that cannot start a compiled block gets a "step block":
            // one call to its interpreter handler. Only the inline dispatcher enters it (this
            // slow path still interprets the instruction itself, see the 0x8000 test below),
            // which saves the walk runOpcode -> executeThumb -> block lookup miss -> handler
            // every time the instruction comes round again. Same handler, same cycle count.
            if (makeStepBlock(cpu, instrPC, opcode, opcode1, thumb)) return 0;
#endif
            JIT_STAT(s_fbReason[cpuIdx][3]++);
            JIT_STAT(s_rejWhy[cpuIdx][bIdx] = 3);
            s_candHits[candidateContext(cpuIdx)][bIdx] = 0xFFu;
            return 0;
        }
        const bool firstIsTerm = firstIsBranch || firstIsPcLoad;
        if (firstIsTerm) {
            bool selfLoop = thumb ? ((opcode & 0xFFFFu) == 0xE7FEu ||
                                     ((opcode & 0xF0FFu) == 0xD0FEu && ((opcode >> 8) & 0xFu) < 0xEu))
                                  : ((opcode & 0x0FFFFFFFu) == 0x0AFFFFFEu);
#ifndef NOODS_BRANCH_HEAD_BLOCKS
#define NOODS_BRANCH_HEAD_BLOCKS 1
#endif
            // v1.103: a lone branch is compiled as a one-instruction block. Since v1.101 a
            // block hit is dispatched inline, which is much cheaper than the interpreter path
            // (runOpcode -> executeArm/Thumb -> block lookup miss -> handler).
            if (!selfLoop && !NOODS_BRANCH_HEAD_BLOCKS) {
                s_candHits[candidateContext(cpuIdx)][bIdx] = 0xFFu;
                return 0;
            }
            (void)selfLoop;
        }

        uint32_t r15After0 = cpu->registersUsr[15];
        // The scan in compileBlock stops a block before the end of the page instruction by
        // instruction, so the head only has to leave room for itself.
        if ((r15After0 & 0xFFFu) < 8u || (r15After0 & 0xFFFu) > (NOODS_PAGE_TAIL ? 0xFF0u : 0xF80u)) {
            // v1p191: too close to the page end for a block, but a one-instruction step block
            // still fits (see makeStepBlock). Without this, the last instructions of every
            // page - where the ARM7 keeps its interrupt glue - were never compiled at all.
            JIT_STAT(s_fbReason[cpuIdx][4]++);
            JIT_STAT(s_rejWhy[cpuIdx][bIdx] = 4);
            if (!makeStepBlock(cpu, instrPC, opcode, opcode1, thumb))
                s_candHits[candidateContext(cpuIdx)][bIdx] = 0xFFu;
            return 0;
        }

        if (!firstIsTerm && !(NOODS_SINGLE_BLOCK && firstIsNative)) {
            if (thumb) {
                if (!canTranslateNativeThumb(cpu->arm7, (uint16_t)opcode1) &&
                    !isTerminatorBranchThumb(cpu->arm7, (uint16_t)opcode1)) {
                    JIT_STAT(s_fbReason[cpuIdx][5]++);
                    JIT_STAT(s_rejWhy[cpuIdx][bIdx] = 5);
                    if (!makeStepBlock(cpu, instrPC, opcode, opcode1, thumb)) // v1.121
                        s_candHits[candidateContext(cpuIdx)][bIdx] = 0xFFu;
                    return 0;
                }
            } else {
                bool op1Usable = ((opcode1 >> 28) == 0xEu && canTranslateNativeArm(cpu->arm7, opcode1)) ||
                                 isCondSafeArm(opcode1) || isTerminatorBranchArm(cpu->arm7, opcode1) ||
                                 isPcDestLoadTerminatorArm(cpu->arm7, opcode1);
                if (!op1Usable) {
                    JIT_STAT(s_fbReason[cpuIdx][5]++);
                    JIT_STAT(s_rejWhy[cpuIdx][bIdx] = 5);
                    if (!makeStepBlock(cpu, instrPC, opcode, opcode1, thumb)) // v1.121
                        s_candHits[candidateContext(cpuIdx)][bIdx] = 0xFFu;
                    return 0;
                }
            }
        }

        if (NOODS_JIT_WAY_STRESS ||
            (bp->pc != instrPC && (bp->epochAndFlags & 1u) && (bp->epochAndFlags >> 2) == currentEpoch)) {
            // The slot holds another block compiled since the last pool wrap: keep it and use
            // an alternate slot that is free or stale.
            bool evicts = false;
            bp = blockSlotFor(bTbl, bIdx, instrPC, &evicts);
            if (evicts) g_evCnt[8]++;
        }
        s_candHits[candidateContext(cpuIdx)][bIdx] = NOODS_JIT_HOT_VISITS;
        if (bp->pc == instrPC && (bp->epochAndFlags >> 2) == currentEpoch) {
            g_evCnt[11]++;
            if (bp->opcode0 != opcode)
                g_evCnt[10]++;
            else if (bp->opcode1 != opcode1)
                g_evCnt[10] += 0x10000;
        }
#if NOODS_JIT_DYN_CACHE
        if (bp->code) {
            if (bTbl == blockTable[2])
                dynCacheInvalidateEntry(0, bp->pc, (bp->epochAndFlags & 2u) != 0);
            else if (bTbl == blockTable[1])
                dynCacheInvalidateEntry(1, bp->pc, (bp->epochAndFlags & 2u) != 0);
        }
#endif
#if NOODS_DIRECT_CHAIN
        if (bTbl == blockTable[2])
            unpatchDirectSlot(0, (size_t)(bp - blockTable[2]));
        else if (bTbl == blockTable[1])
            unpatchDirectSlot(1, (size_t)(bp - blockTable[1]));
#endif
#if NOODS_JIT_CHURN_STATS
        const uint64_t churnBytesBefore = s_codegenTotal;
#endif
        if (!compileBlock(cpu, instrPC, opcode, thumb, (*bp))) {
            if (!makeStepBlock(cpu, instrPC, opcode, opcode1, thumb)) // v1.121
                s_candHits[candidateContext(cpuIdx)][bIdx] = 0xFFu;
            JIT_STAT(stats.blockCompileFails[cpuIdx]++);
            JIT_STAT(s_rejWhy[cpuIdx][bIdx] = 6);
            return 0;
        }
#if NOODS_JIT_CHURN_STATS
        churnRecord(bTbl == blockTable[2] ? 2u : (unsigned)cpuIdx, instrPC, BLK_N((*bp).instrCount), thumb ? 2u : 4u,
                    s_codegenTotal - churnBytesBefore);
#endif
    }

#if NOODS_MPU_PURE_JIT
    if (!cpu->arm7 && cpu->core->cp15.mpuRestricted && (!cpu->core->cp15.mpuFastPriv || !cpu->isPrivileged())) {
        const unsigned strictFlags = (*bp).instrCount & 0x0700u;
        const bool soloBranch = strictFlags == 0x0700u && soloBit &&
                                (cpu->core->cp15.getPagePerm(instrPC >> 12) & (cpu->isPrivileged() ? 0x01u : 0x08u));
        if ((strictFlags != 0x0500u && !soloBranch) || BLK_LOOP((*bp).prefixCycles) != 0u) {
            MPU_PATH_STAT(++g_mpuPureJitStats[3]);
            return 0;
        }
    }
#endif
    // Verify scheduler cycle budget so block never crosses a scheduled hardware event boundary
    Core *core = cpu->core;
    uint32_t nextEventCycles = (!core->gbaMode && linkLimit) ? linkLimit : core->events[0].cycles;
    uint32_t shift = (cpu->arm7 && !core->gbaMode) ? 1u : 0u;
    const uint32_t basePref = (uint32_t)BLK_PREF((*bp).prefixCycles);
    uint32_t scaledPrefix = basePref << shift;
    uint32_t startCycles = core->gbaMode ? cpu->cycles : core->globalCycles;
    if (__builtin_expect(startCycles + scaledPrefix >= nextEventCycles, 0)) {
        {
            const uint32_t stp = thumb ? 2u : 4u;
            const uint32_t cnt = (*bp).instrCount & 0xFFu;
            noFitNext[cpuIdx] = instrPC + stp;
            noFitEv[cpuIdx] = nextEventCycles;
            noFitStart[cpuIdx] = instrPC + stp;
            noFitLen[cpuIdx] = (cnt > 1u ? (cnt - 1u) : 1u) * stp;
        }
        JIT_STAT(s_fbReason[cpuIdx][7]++);
        outIsNative0 = thumb ? canTranslateNativeThumb(cpu->arm7, (uint16_t)opcode)
                             : (canTranslateNativeArm(cpu->arm7, opcode) || isCondSafeArm(opcode) ||
                                (cpu->arm7 && isNativeArm7Mul(opcode)));
        return 0;
    }

    uint32_t maxIters = 1u;
    uint8_t loopCyc = (uint8_t)BLK_LOOP((*bp).prefixCycles);
    if (loopCyc != 0u) {
        uint8_t kind = (uint8_t)(((*bp).instrCount >> 10) & 3u);
        bool useIndep = (kind == 1u);
        if (kind == 3u) {
            uint32_t baseAddr = cpu->registersUsr[((*bp).instrCount >> 12) & 7u];
            useIndep = ((baseAddr - 0x04000000u) < 0x140u); // DISPSTAT / VCOUNT / KEYINPUT!
        }
        uint32_t rem = useIndep ? remIndep : remShared;
        if (rem > basePref + 1u) {
            maxIters = (rem - basePref - 1u) / (uint32_t)loopCyc + 1u;
            if (maxIters > 4096u) maxIters = 4096u;
        }
    }

    JIT_STAT(stats.blockHits[cpuIdx]++);
    JIT_STAT(stats.blockInstrsExecuted[cpuIdx] += BLK_N((*bp).instrCount));
    PROF_MARK(thumb ? 0 : (isSingleLoadArm(opcode) ? 8 : 0));
    if (Track && outPure) {
        int p = thumb ? 0 : armPurity(opcode);
        *outPure = ((*bp).instrCount & 0x8000) &&
                   (p == 1 || (p == 2 && armLoadAddrOk(opcode, cpu->registersUsr[(opcode >> 16) & 0xFu])));
    }
#if NOODS_MPU_PURE_JIT && NOODS_MPU_PATH_STATS
    if (!cpu->arm7 && cpu->core->cp15.mpuRestricted && (!cpu->core->cp15.mpuFastPriv || !cpu->isPrivileged()))
        MPU_PATH_STAT(++g_mpuPureJitStats[2]);
#endif
#if NOODS_CMD_PROFILE
    {
        extern void hostTimeRecord(uint32_t pc, uint32_t dt);
        uint32_t t0, t1;
        asm volatile("mftb %0" : "=r"(t0));
        int rr = jit_enter((*bp).code, cpu, maxIters, cpu->core->memory.ram);
        asm volatile("mftb %0" : "=r"(t1));
        hostTimeRecord(instrPC | (cpu->arm7 ? 1u : 0u), t1 - t0);
        return rr;
    }
#endif
    return jit_enter((*bp).code, cpu, maxIters, cpu->core->memory.ram);
}

bool ArmPpcJit::tryExecuteGbaFast(Interpreter *cpu, uint16_t waitCnt, uint32_t targetCycles)
{
    if (!initialized) init();
    Core *core = cpu->core;

    bool thumb = (cpu->cpsr & (1u << 5)) != 0u;
    uint32_t r15Before = cpu->registersUsr[15];
    uint32_t instrPC = r15Before - (thumb ? 2u : 4u);
    size_t bIdx = ((instrPC >> (thumb ? 1 : 2)) ^ (instrPC >> 17)) & (BLOCK_TABLE_SIZE - 1);
    if (s_candPc[1][bIdx] == instrPC && s_candHits[1][bIdx] == 0xFFu) return false;

    uint8_t region = (uint8_t)(instrPC >> 24);

    uint32_t seqCost = 1u;
    uint32_t deltaTaken = 0u;
    if (region >= 0x08u) {
        if ((waitCnt & (1u << 14)) || region >= 0x0Eu) return false;
        if ((instrPC & 0x1F000u) == 0u || ((instrPC + 64u) & 0x1F000u) == 0u) return false;
        uint32_t s = (uint32_t)GbaBus::romWaitS(instrPC, waitCnt);
        uint32_t n = (uint32_t)GbaBus::romWaitN(instrPC, waitCnt);
        seqCost = thumb ? s : (2u * s);
        deltaTaken = n - s; // n >= s? Note: romWaitN can be 3 while romWaitS is 5 for WS1/2! Handle signed below!
        int32_t signedDelta = (int32_t)n - (int32_t)s;
        if (signedDelta < 0) return false; // Rare inverted waitstate config: fall back cleanly to runGbaOpcode
        deltaTaken = (uint32_t)signedDelta;
    } else {
        if (region == 0x04u) return false;
        if (region == 0x02u)
            seqCost = thumb ? 3u : 6u;
        else if (region == 0x05u || region == 0x06u)
            seqCost = thumb ? 1u : 2u;
        else
            seqCost = 1u;
    }

    // Must ensure r15 increment for instruction 0 stays inside the mapped page!
    uint32_t nextR15 = r15Before + (thumb ? 2u : 4u);
    if ((nextR15 & 0xFFFu) < 8u || (nextR15 & 0xFFFu) > 0xF80u) return false;

    uint32_t opcode0 = cpu->pipeline[0];
    if (!thumb && (opcode0 >> 28) != 0xEu) {
        uint8_t c = Interpreter::condition[((opcode0 >> 24) & 0xF0u) | (cpu->cpsr >> 28)];
        if (c != 1u) return false;
    }

    // Lookup existing block (or compile if eligible pure ALU!)
    uint32_t opcode1 = cpu->pipeline[1];
    BlockEntry &bEntry = blockTable[1][bIdx];
    uint32_t curPageEpoch = pageEpoch[1][(instrPC >> 12) & (PAGE_EPOCH_SIZE - 1)];
    uint32_t expectedFlags = (currentEpoch << 2) | (thumb ? 3u : 1u);

    bool hit = (bEntry.pc == instrPC && bEntry.opcode0 == opcode0 && bEntry.opcode1 == opcode1 &&
                bEntry.epochAndFlags == expectedFlags);
    if (hit && bEntry.pageEpoch != curPageEpoch) {
        // Note: cpu->pcData currently points to instrPC + step (pipeline[1]); after step 0 advance it points to instrPC
        // + 2*step!
        uint8_t *pcDataAfter0 = cpu->pcData + (thumb ? 2 : 4);
        if (BLK_N(bEntry.instrCount) <= 2 ||
            computeTailHash(pcDataAfter0, BLK_N(bEntry.instrCount), thumb) == bEntry.tailHash) {
            bEntry.pageEpoch = curPageEpoch;
        } else {
            hit = false;
        }
    }

    if (!hit) {
        if (s_candPc[1][bIdx] != instrPC) {
            s_candPc[1][bIdx] = instrPC;
            s_candHits[1][bIdx] = 1;
            return false;
        }
        uint8_t ch = s_candHits[1][bIdx];
        if (++ch < 8u) {
            s_candHits[1][bIdx] = ch;
            return false;
        }

        // Quick precheck: reject memory instructions at slot 0 or slot 1 before compiling!
        bool mem0 = thumb ? isAnyMemThumb((uint16_t)opcode0) : isMemClassArm(opcode0);
        bool branch0 = thumb ? isBranchHeadThumb(true, (uint16_t)opcode0) : isBranchHeadArm(true, opcode0);
        bool mem1 = !branch0 && (thumb ? isAnyMemThumb((uint16_t)opcode1) : isMemClassArm(opcode1));
        if (mem0 || mem1) {
            s_candHits[1][bIdx] = 0xFFu;
            return false;
        }
        // Temporarily advance pipeline by 1 step (exact same state as runOpcode entry), compile, and if rejected roll
        // back!
        uint8_t *savedPcData = cpu->pcData;
        uint32_t savedP0 = cpu->pipeline[0];
        uint32_t savedP1 = cpu->pipeline[1];
        cpu->registersUsr[15] = nextR15;
        cpu->pcData = savedPcData + (thumb ? 2 : 4);
        cpu->pipeline[0] = savedP1;
        cpu->pipeline[1] = thumb ? U8TO16(cpu->pcData, 0) : U8TO32(cpu->pcData, 0);
        bool ok = compileBlock(cpu, instrPC, opcode0, thumb, bEntry);
        bool worthwhile = ok && (bEntry.instrCount & 0x0100u) &&
                          (BLK_LOOP(bEntry.prefixCycles) != 0u || BLK_N(bEntry.instrCount) >= 4u);
        if (!worthwhile) {
            if (ok) bEntry.epochAndFlags = 0u;
            s_candHits[1][bIdx] = 0xFFu;
            cpu->registersUsr[15] = r15Before;
            cpu->pcData = savedPcData;
            cpu->pipeline[0] = savedP0;
            cpu->pipeline[1] = savedP1;
            return false;
        }
        s_candHits[1][bIdx] = 3u;
    } else {
        if (!(bEntry.instrCount & 0x0100u) || (BLK_LOOP(bEntry.prefixCycles) == 0u && BLK_N(bEntry.instrCount) < 4u))
            return false;
        if (core->gbaBus.active && (bEntry.instrCount & 0x0200u)) return false;
        // Advance pipeline for instruction 0 before entering block!
        cpu->registersUsr[15] = nextR15;
        cpu->pcData += (thumb ? 2 : 4);
        cpu->pipeline[0] = opcode1;
        cpu->pipeline[1] = thumb ? U8TO16(cpu->pcData, 0) : U8TO32(cpu->pcData, 0);
    }

    if (core->gbaBus.active && (bEntry.instrCount & 0x0200u)) {
        // Rollback pre-advanced pipeline if active prefetcher meets a branch block right after compile
        cpu->registersUsr[15] = r15Before;
        cpu->pcData -= (thumb ? 2 : 4);
        cpu->pipeline[1] = cpu->pipeline[0];
        cpu->pipeline[0] = opcode0;
        return false;
    }

    uint32_t maxSingleCyc = ((uint32_t)BLK_PREF(bEntry.prefixCycles) + 3u) * seqCost + deltaTaken;
    if (cpu->cycles + maxSingleCyc >= targetCycles) {
        cpu->registersUsr[15] = r15Before;
        cpu->pcData -= (thumb ? 2 : 4);
        cpu->pipeline[1] = cpu->pipeline[0];
        cpu->pipeline[0] = opcode0;
        return false;
    }

    uint32_t maxIters = 1u;
    uint8_t loopCyc = (uint8_t)BLK_LOOP(bEntry.prefixCycles);
    if (loopCyc != 0u) {
        uint32_t iterGbaCyc = (uint32_t)loopCyc * seqCost + deltaTaken;
        uint32_t rem = targetCycles - cpu->cycles;
        if (rem > 1u && iterGbaCyc > 0u) {
            maxIters = (rem - 1u) / iterGbaCyc + 1u;
            if (maxIters > 4096u) maxIters = 4096u;
        }
    }

    JIT_STAT(stats.dispatches[1]++);
    JIT_STAT(stats.blockHits[1]++);
    JIT_STAT(stats.blockInstrsExecuted[1] += BLK_N(bEntry.instrCount));

    int rawCyc = jit_enter(bEntry.code, cpu, maxIters, cpu->core->memory.ram);
    uint32_t taken = 0u;
    if (loopCyc != 0u) {
        taken = (uint32_t)rawCyc / (uint32_t)loopCyc;
    } else if ((bEntry.instrCount & 0x0200u) && rawCyc == (int)BLK_PREF(bEntry.prefixCycles) + 3) {
        taken = 1u;
    }
    uint32_t totalGbaCyc = (uint32_t)rawCyc * seqCost + taken * deltaTaken;

    core->gbaBus.lastFetchUsedDuty = false;
    if (taken > 0u) {
        core->gbaBus.active = false;
        core->gbaBus.count = 0;
        core->gbaBus.duty = 0;
    } else if (region < 0x08u) {
        core->gbaBus.advancePrefetchOnly((int)totalGbaCyc, waitCnt);
    }
    core->gbaBus.nextSeq = true;
    cpu->cycles = (core->globalCycles += totalGbaCyc);
    core->memory.clearGbaDmaOpenBus();
    return true;
}

int ArmPpcJit::executeArm(Interpreter *cpu, uint32_t opcode, uint32_t remIndep, uint32_t remShared)
{
#if NOODS_JIT_POLL_SKIP
    (void)remIndep;
    (void)remShared;
    return pollExecArm(cpu, opcode);
#else
    return executeArmCore<false>(cpu, opcode, nullptr, remIndep, remShared);
#endif
}

template <bool Track>
int ArmPpcJit::executeArmCore(Interpreter *cpu, uint32_t opcode, bool *outPure, uint32_t remIndep, uint32_t remShared)
{
    if (Track && outPure) *outPure = false;
    PROF_GUARD(cpu->arm7, opcode, false);
    if (!initialized) init();
    int cpuIdx = cpu->arm7 ? 1 : 0;
    JIT_STAT(stats.dispatches[cpuIdx]++);
#if NOODS_JIT_HOTPC
    const uint32_t fbHistPC = cpu->registersUsr[15] - 8;
    const int fbHistIdx = cpuIdx;
    fbSiteRecord(fbHistIdx, fbHistPC, opcode, FBK_BLOCK);
#endif

#if NOODS_JIT_BLOCKS
    const bool headBranch = isBranchHeadArm(cpu->arm7, opcode);
    const bool headPushPop = isNativePushPopArm(opcode);
    const bool headMrc = isNativeMrcArm(cpu->arm7, opcode) || isNativeMcrNopArm(cpu->arm7, opcode);
    if ((opcode & 0x08000000u) != 0 && !headBranch && !headPushPop && !headMrc &&
        !isPcDestLoadTerminatorArm(cpu->arm7, opcode)) {
        if (!cpu->arm7 && (opcode & 0x0F000010u) == 0x0E000010u) {
            JIT_STAT(stats.cp15Exits[0]++);
        } else {
            JIT_STAT(stats.fallbackInstrs[cpuIdx]++);
        }
        if (cpuIdx == 1)
            JIT_STAT({
                stats.fbOpc7[(opcode >> 20) & 0xFF]++;
                stats.fbLast7[(opcode >> 20) & 0xFF] = opcode;
            });
#if NOODS_JIT_HOTPC
        fbSiteRecord(fbHistIdx, fbHistPC, opcode, FBK_FALLBACK);
#endif
        stepCandArm(cpu, opcode); // v1.121
        {
            if (Track && outPure) *outPure = armPure(opcode, cpu->registersUsr[(opcode >> 16) & 0xFu]);
            return dispatchArm(cpu, opcode);
        }
    }
    if ((opcode & 0x0000F000u) == 0x0000F000u && !headBranch && !headPushPop && !headMrc &&
        !isNativeMsrCpsrRegArm(opcode) && !isPcDestLoadTerminatorArm(cpu->arm7, opcode)) {
        JIT_STAT(stats.fallbackInstrs[cpuIdx]++);
        JIT_STAT(stats.fbClassArm[cpuIdx][(opcode >> 25) & 7]++);
        if (cpuIdx == 1)
            JIT_STAT({
                stats.fbOpc7[(opcode >> 20) & 0xFF]++;
                stats.fbLast7[(opcode >> 20) & 0xFF] = opcode;
            });
#if NOODS_JIT_HOTPC
        fbSiteRecord(fbHistIdx, fbHistPC, opcode, FBK_FALLBACK);
#endif
        stepCandArm(cpu, opcode); // v1.121
        {
            if (Track && outPure) *outPure = armPure(opcode, cpu->registersUsr[(opcode >> 16) & 0xFu]);
            return dispatchArm(cpu, opcode);
        }
    }
#endif

    uint32_t instrPC = cpu->registersUsr[15] - 8;

#if NOODS_JIT_BLOCKS
    bool isNative0 = false;
    if (int blockCycles =
            tryExecuteBlock<Track>(cpu, instrPC, opcode, false, isNative0, outPure, remIndep, remShared)) {
        return blockCycles;
    }
    JIT_STAT(stats.fallbackInstrs[cpuIdx]++);
    JIT_STAT(stats.fbClassArm[cpuIdx][(opcode >> 25) & 7]++);
    if (cpuIdx == 1)
        JIT_STAT({
            stats.fbOpc7[(opcode >> 20) & 0xFF]++;
            stats.fbLast7[(opcode >> 20) & 0xFF] = opcode;
        });
#if NOODS_JIT_HOTPC
    fbSiteRecord(fbHistIdx, fbHistPC, opcode, FBK_FALLBACK);
#endif
    {
        if (Track && outPure) *outPure = armPure(opcode, cpu->registersUsr[(opcode >> 16) & 0xFu]);
        return dispatchArm(cpu, opcode);
    }
#else

    size_t idx = ((instrPC >> 2) ^ (instrPC >> 17)) & (STUB_TABLE_SIZE - 1);
    StubEntry &entry = stubTable[cpuIdx][idx];
    uint32_t expectedFlags = (currentEpoch << 2) | 1u;

    if (entry.pc == instrPC && entry.opcode == opcode && entry.epochAndFlags == expectedFlags && entry.code) {
        JIT_STAT(stats.stubHits[cpuIdx]++);
    } else {
        if (!codegenAllowed()) return dispatchArm(cpu, opcode);
        void *code = compileStub(cpu, instrPC, opcode, false);
        expectedFlags = (currentEpoch << 2) | 1u;
        entry.pc = instrPC;
        entry.opcode = opcode;
        entry.epochAndFlags = expectedFlags;
        entry.code = code;
    }

    if (Track && outPure) *outPure = armPure(opcode, cpu->registersUsr[(opcode >> 16) & 0xFu]);
#if NOODS_JIT_HOTPC
    fbSiteRecord(fbHistIdx, fbHistPC, opcode, FBK_STUB);
#endif
    PROF_MARK(1);
    return jit_enter(entry.code, cpu, 1u, cpu->core->memory.ram);
#endif
}

int ArmPpcJit::executeThumb(Interpreter *cpu, uint32_t opcode, uint32_t remIndep, uint32_t remShared)
{
#if NOODS_JIT_POLL_SKIP
    pollEpoch++;
#endif
    PROF_GUARD(cpu->arm7, opcode, true);
    if (!initialized) init();
    int cpuIdx = cpu->arm7 ? 1 : 0;
    JIT_STAT(stats.dispatches[cpuIdx]++);
#if NOODS_JIT_HOTPC
    fbSiteRecord(2 + cpuIdx, cpu->registersUsr[15] - 4, opcode & 0xFFFFu, FBK_BLOCK);
#endif

    uint32_t instrPC = cpu->registersUsr[15] - 4;

#if NOODS_JIT_BLOCKS
    bool isNative0 = false;
    if (int blockCycles = tryExecuteBlock(cpu, instrPC, opcode, true, isNative0, nullptr, remIndep, remShared)) {
        return blockCycles;
    }
    JIT_STAT(stats.fallbackInstrs[cpuIdx]++);
    JIT_STAT(stats.fbClassThumb[cpuIdx][(opcode >> 13) & 7]++);
#if NOODS_JIT_HOTPC
    fbSiteRecord(2 + cpuIdx, cpu->registersUsr[15] - 4, opcode & 0xFFFFu, FBK_FALLBACK);
#endif
#if NOODS_JIT_THUMB_HIST
    if (cpu->arm7) s_thumbFallback7[((uint16_t)opcode >> 10) & 63u]++;
#endif
    return dispatchThumb(cpu, opcode);
#else

    size_t idx = ((instrPC >> 1) ^ (instrPC >> 17) ^ 0x1357u) & (STUB_TABLE_SIZE - 1);
    StubEntry &entry = stubTable[cpuIdx][idx];
    uint32_t expectedFlags = (currentEpoch << 2) | 3u;

    if (entry.pc == instrPC && entry.opcode == opcode && entry.epochAndFlags == expectedFlags && entry.code) {
        JIT_STAT(stats.stubHits[cpuIdx]++);
    } else {
        if (!codegenAllowed()) return dispatchThumb(cpu, opcode);
        void *code = compileStub(cpu, instrPC, opcode, true);
        expectedFlags = (currentEpoch << 2) | 3u;
        entry.pc = instrPC;
        entry.opcode = opcode;
        entry.epochAndFlags = expectedFlags;
        entry.code = code;
    }

    PROF_MARK(1);
    return jit_enter(entry.code, cpu, 1u, cpu->core->memory.ram);
#endif
}

void ArmPpcJit::invalidateMpuExec()
{
    if (!initialized) return;
    for (size_t w = 0; w < PAGE_EPOCH_SIZE / 32; ++w) {
        uint32_t bits = pageHasBlockBits[0][w];
        if (!bits) continue;
        pageHasBlockBits[0][w] = 0;
        while (bits) {
            unsigned b = (unsigned)__builtin_ctz(bits);
            bits &= bits - 1u;
            size_t p = (w << 5) | b;
            if (++pageEpoch[0][p] == 0) pageEpoch[0][p] = 1;
#if NOODS_DIRECT_CHAIN
            unpatchDirectPage(0, p);
#endif
        }
    }
}

void ArmPpcJit::invalidateAddr(bool arm7, uint32_t addr)
{
    if (!initialized) return;
    if ((addr >> 27) != 0u || !hasCodeAtAddr(addr)) return;
    int cpuIdx = arm7 ? 1 : 0;
    size_t pageIdx = (addr >> 12) & (PAGE_EPOCH_SIZE - 1);
    if (pageHasBlockBits[cpuIdx][pageIdx >> 5] & (1u << (pageIdx & 31))) {
        JIT_STAT(stats.smcInvalidations[cpuIdx]++);
        pageEpoch[cpuIdx][pageIdx]++;
        if (pageEpoch[cpuIdx][pageIdx] == 0) pageEpoch[cpuIdx][pageIdx] = 1;
#if NOODS_DIRECT_CHAIN
        unpatchDirectPage(cpuIdx, pageIdx);
#endif
    }
}

void ArmPpcJit::invalidateSharedAddr(uint32_t addr)
{
    if (!initialized) return;
    if ((addr >> 27) != 0u || !hasCodeAtAddr(addr)) return;
    size_t pageIdx = (addr >> 12) & (PAGE_EPOCH_SIZE - 1);
    size_t wordIdx = pageIdx >> 5;
    uint32_t bitMask = 1u << (pageIdx & 31);
    for (int c = 0; c < 2; c++) {
        if (pageHasBlockBits[c][wordIdx] & bitMask) {
            JIT_STAT(stats.smcInvalidations[c]++);
            pageEpoch[c][pageIdx]++;
            if (pageEpoch[c][pageIdx] == 0) pageEpoch[c][pageIdx] = 1;
#if NOODS_DIRECT_CHAIN
            unpatchDirectPage(c, pageIdx);
#endif
        }
    }
}

void ArmPpcJit::invalidateRange(bool arm7, uint32_t startAddr, uint32_t endAddr)
{
    (void)arm7;
    if (!initialized || endAddr < startAddr) return;
    if ((startAddr >> 27) != 0u) return;
    uint32_t clampedEnd = (endAddr >= 0x08000000u) ? 0x07FFFFFFu : endAddr;
    uint32_t wStart = startAddr >> 11; // 2 KB chunks (1 word of codeLineBits = 32 x 64B lines)
    uint32_t wEnd = clampedEnd >> 11;
    for (uint32_t w = wStart; w <= wEnd; w++) {
        uint32_t bits = codeLineBits[w & (CODE_LINE_WORDS - 1)];
        if (!bits) continue;
        // At least one 64B code line exists in this 2 KB half-page: bump its 4 KB pageEpoch!
        size_t pageIdx = (w >> 1) & (PAGE_EPOCH_SIZE - 1);
        for (int c = 0; c < 2; c++) {
            if (pageHasBlockBits[c][pageIdx >> 5] & (1u << (pageIdx & 31))) {
                JIT_STAT(stats.smcInvalidations[c]++);
#if NOODS_JIT_CHURN_STATS
                s_churnWipeEpochBumps++;
#endif
                pageEpoch[c][pageIdx]++;
                if (pageEpoch[c][pageIdx] == 0) pageEpoch[c][pageIdx] = 1;
#if NOODS_DIRECT_CHAIN
                unpatchDirectPage(c, pageIdx);
#endif
            }
        }
        w |= 1u; // Skip second half of same 4 KB page since pageEpoch already bumped!
    }
    // Clear negative-cache entries on self-modifying code writes so modified instructions can recompile
    if (startAddr < 0x04000000u) std::memset(s_candHits, 0, sizeof(uint8_t) * CAND_CONTEXTS * BLOCK_TABLE_SIZE);
#if NOODS_JIT_CHURN_STATS
    if (startAddr < 0x04000000u) s_churnWipes++;
#endif
}

void ArmPpcJit::invalidateMapRange(bool arm7, uint32_t startAddr, uint32_t endAddr)
{
    if (!initialized || endAddr <= startAddr) return;
    if (!arm7 && s_ramFastCompiled && startAddr < 0x02400000u && endAddr > 0x02000000u) {
        s_ramFastCompiled = false;
        invalidateCpu(false);
        return;
    }
    int cpuIdx = arm7 ? 1 : 0;
    // Check 128 KB chunks via pageHasBlockBits words; if no code lives in [startAddr..endAddr) (e.g. VRAMCNT!), zero
    // cost!
    if (startAddr >= 0x08000000u) {
        // High BIOS / cartridge window: only invalidate if any block exists at all and PC could alias
        return;
    }
    uint32_t clampedEnd = (endAddr > 0x08000000u) ? 0x08000000u : endAddr;
    uint32_t pStart = startAddr >> 12;
    uint32_t pEnd = (clampedEnd - 1u) >> 12;
    uint32_t wStart = pStart >> 5;
    uint32_t wEnd = pEnd >> 5;
    bool any = false;
    for (uint32_t w = wStart; w <= wEnd; w++) {
        uint32_t mask = pageHasBlockBits[cpuIdx][w];
        if (!mask) continue;
        for (uint32_t b = 0; b < 32u; b++) {
            if (!(mask & (1u << b))) continue;
            uint32_t p = (w << 5) | b;
            if (p < pStart || p > pEnd) continue;
            pageEpoch[cpuIdx][p]++;
            if (pageEpoch[cpuIdx][p] == 0) pageEpoch[cpuIdx][p] = 1;
#if NOODS_DIRECT_CHAIN
            unpatchDirectPage(cpuIdx, p);
#endif
#if NOODS_JIT_RANGE_INVALIDATE
            // All descriptors headed by this page are discarded below. Do not
            // retain a historical code bit that makes every future VRAM rebank
            // invalidate unrelated main-RAM code.
            pageHasBlockBits[cpuIdx][w] &= ~(1u << b);
#endif
            any = true;
        }
    }
    if (any) {
        g_evCnt[4]++;
#if NOODS_JIT_RANGE_INVALIDATE
        // Blocks never span a 4 KiB guest page. Force affected descriptors
        // invalid (not just a tail-hash recheck), and preserve unrelated ones.
        // Both ARM9 scheduler tables must be treated identically; all inline
        // and linked dispatch paths test epochAndFlags before entering code.
        for (int table = cpuIdx; table <= (cpuIdx ? 1 : 2); table += 2) {
            for (size_t i = 0; i < BLOCK_TABLE_SIZE; ++i) {
                BlockEntry &entry = blockTable[table][i];
                const uint32_t page = entry.pc >> 12;
                if ((entry.epochAndFlags & 1u) && page >= pStart && page <= pEnd) entry.epochAndFlags = 0;
            }
        }
#else
        std::memset(blockTable[cpuIdx], 0, sizeof(BlockEntry) * BLOCK_TABLE_SIZE);
        if (cpuIdx == 0) std::memset(blockTable[2], 0, sizeof(BlockEntry) * BLOCK_TABLE_SIZE);
#endif
        JIT_STAT(stats.mapInvalidations[cpuIdx]++);
    }
}

void ArmPpcJit::invalidateCpu(bool arm7)
{
    if (!arm7) s_ramFastCompiled = false;
    if (!initialized) return;
    int cpuIdx = arm7 ? 1 : 0;
    for (size_t i = 0; i < PAGE_EPOCH_SIZE; i++) {
        pageEpoch[cpuIdx][i]++;
        if (pageEpoch[cpuIdx][i] == 0) pageEpoch[cpuIdx][i] = 1;
    }
    std::memset(blockTable[cpuIdx], 0, sizeof(BlockEntry) * BLOCK_TABLE_SIZE);
    if (cpuIdx == 0) std::memset(blockTable[2], 0, sizeof(BlockEntry) * BLOCK_TABLE_SIZE);
    std::memset(pageHasBlockBits[cpuIdx], 0, sizeof(pageHasBlockBits[cpuIdx]));
#if NOODS_DIRECT_CHAIN
    unpatchDirectCpu(cpuIdx);
#endif
#if NOODS_JIT_DYN_CACHE
    dynCacheResetCpu(cpuIdx);
#endif
    JIT_STAT(stats.mapInvalidations[cpuIdx]++);
}

void ArmPpcJit::invalidateAll()
{
    if (!initialized) return;
    invalidateCpu(false);
    invalidateCpu(true);
}


#if NOODS_JIT_POLL_SKIP
uint32_t ArmPpcJit::pollEpoch = 0;
ArmPpcJit::PollTrack ArmPpcJit::pollTrack[2];

void ArmPpcJit::pollSnapshot(PollTrack &t, Interpreter *cpu, uint32_t S)
{
    for (int i = 0; i < 16; i++)
        t.snap[i] = cpu->registersUsr[i];
    t.snap[16] = cpu->cpsr;
    t.snap[17] = cpu->pipeline[0];
    t.snap[18] = cpu->pipeline[1];
    t.snapStart = S;
    t.snapEpoch = pollEpoch;
}

// Fixed-point poll-loop skipping.
//
// A CPU is "looping" when it arrives at the same head PC twice with an identical post-fetch state (registers,
// CPSR, pipeline) and no impure dispatch or event happened in between (pollEpoch unchanged). The iteration
// between two arrivals is then deterministic: every input is register state (identical), or memory (unchanged,
// since memory only changes via impure dispatches or events). So every further iteration repeats exactly, and
// its duration is the measured period.
//
// A joint skip is applied at a closing dispatch (post-dispatch PC = head+4) when the other CPU is also looping
// (or halted) under the same epoch. Both CPUs are then advanced by whole iterations that end at or before the
// next scheduled event. Their registers do not change, and nothing else can change before that event, so cycle
// counts and state match stepping one dispatch at a time. The skip never crosses an event, so partial iterations
// run normally.
int ArmPpcJit::pollExecArm(Interpreter *cpu, uint32_t opcode)
{
    Core *core = cpu->core;
    if (core->gbaMode || core->dsiMode) return executeArmCore<false>(cpu, opcode, nullptr);

    const int ci = cpu->arm7 ? 1 : 0;
    PollTrack &t = pollTrack[ci];
    const uint32_t P = cpu->registersUsr[15] - 8u;
    const uint32_t S = core->globalCycles;

    if (t.armed && P == t.head) {
        bool same = (t.snapEpoch == pollEpoch) && cpu->cpsr == t.snap[16] && cpu->pipeline[0] == t.snap[17] &&
                    cpu->pipeline[1] == t.snap[18];
        for (int i = 0; same && i < 16; i++)
            same = (cpu->registersUsr[i] == t.snap[i]);
        if (same && S > t.snapStart) {
            t.period = S - t.snapStart;
            t.valid = true;
            t.validEpoch = pollEpoch;
        } else {
            t.valid = false;
        }
        pollSnapshot(t, cpu, S);
    } else if (P <= t.prevPC) {
        // A backward or self branch: treat its target as the head of a candidate loop
        t.armed = true;
        t.head = P;
        t.valid = false;
        pollSnapshot(t, cpu, S);
    }
    t.prevPC = P;

    bool pure = false;
    int r = executeArmCore<true>(cpu, opcode, &pure);
    if (!pure) pollEpoch++;

    if (t.valid && t.validEpoch == pollEpoch && r > 0 && cpu->registersUsr[15] == t.head + 4u)
        r = pollJointSkip(cpu, S, r, ci);
    return r;
}

int ArmPpcJit::pollJointSkip(Interpreter *cpu, uint32_t S, int r, int ci)
{
    Core *core = cpu->core;
    const int shift = ci ? 1 : 0; // NDS mode only (GBA and DSi excluded by the caller)
    PollTrack &tc = pollTrack[ci];
    Interpreter &o = core->interpreter[ci ^ 1];
    PollTrack &to = pollTrack[ci ^ 1];

    // The other CPU must be halted or looping under the current epoch
    if (!o.halted && !(to.armed && to.valid && to.validEpoch == pollEpoch)) return r;
    if (!tc.period || (!o.halted && !to.period)) return r;

    const uint32_t E = (!core->gbaMode && linkLimit) ? linkLimit : core->events[0].cycles;

    // This CPU: its next iteration starts at tC; skip whole iterations that end at or before E
    const uint32_t tC = S + ((uint32_t)r << shift);
    uint32_t nC = (E > tC) ? (E - tC) / tc.period : 0;
    uint32_t extra = nC * tc.period;
    if (nC && !(shift && (extra & 1u))) {
        tc.snapStart = tC + extra - tc.period;
        r += (int)(extra >> shift);
        JIT_STAT(stats.pollSkips[ci]++);
        JIT_STAT(stats.pollSkipIters[ci] += nC);
    }

    // Other CPU: parked at its own head; advance its clock directly (its state is unchanged)
    if (!o.halted) {
        uint32_t tO = o.cycles;
        uint32_t nO = (E > tO) ? (E - tO) / to.period : 0;
        uint32_t addO = nO * to.period;
        if (nO && !((ci ^ 1) && (addO & 1u))) {
            o.cycles = tO + addO;
            to.snapStart = o.cycles - to.period;
            JIT_STAT(stats.pollSkips[ci ^ 1]++);
            JIT_STAT(stats.pollSkipIters[ci ^ 1] += nO);
        }
    }
    return r;
}
#endif

#if NOODS_JIT && NOODS_JIT_BLOCKS
uint32_t g_fdWhy[2][FD_N];
uint32_t g_fdMissSub[2][6];
uint32_t g_fdMissNull[2];
#endif
extern uint32_t g_interpCount[2];

void ArmPpcJit::dumpStats(FILE *f)
{
#if NOODS_ACWW_SAMPLE
    if (f)
        for (unsigned s = 0; s < 4; s++) {
            fprintf(f, "AC_SAMPLE_INFO stream=%u dropped=%u rng=%08X\n", s, s_acDrops[s], g_acSampleRng[s]);
            for (unsigned i = 0; i < 4096; i++) {
                const AcwwSite &e = s_acSites[s][i];
                if (e.count)
                    fprintf(f, "AC_SAMPLE stream=%u pc=%08X op=%08X thumb=%u count=%u\n", s, e.pc, e.op, e.thumb,
                            e.count);
            }
            // Make every checkpoint a separate sample window, avoiding table
            // saturation and allowing later scene-only analysis.
            std::memset(s_acSites[s], 0, sizeof(s_acSites[s]));
            s_acDrops[s] = 0;
        }
#endif
#if NOODS_TEST_POOL_INFO
    if (f)
        fprintf(f, "POOL_INFO ptr=%p used_words=%zu limit_words=%zu capacity_words=%zu fallback_words=%zu\n",
                (void *)codePool, poolWordsUsed, poolLimitWords, s_codeCapacityWords,
                sizeof(s_mem1CodePool) / sizeof(uint32_t));
#endif
    fprintf(f, "JIT_FORWARD enabled=%u blocks=%u loads=%u\n", (unsigned)NOODS_JIT_FORWARD, s_forwardBlocks,
            s_forwardLoads);
    if (!f) return;
    // runOpcode calls may execute a JIT block; they are not an instruction count.
    fprintf(f, "JIT_DISPATCH_STATS enabled=%u\n", (unsigned)NOODS_JIT_DISPATCH_STATS);
#if NOODS_JIT_LINK_STATS
    fprintf(
        f,
        "JIT_LINK_STATS directChain=%u linkCalls=[%u,%u,%u,%u] linkHits=[%u,%u,%u,%u] directHits=[%u,%u] dynCalls=[%u,%u] dynCacheHits=[%u,%u] dynCacheMisses=[%u,%u] patched=%u unpatched=%u tramps=%u edgesHigh=%u edgesLive=%u edgesFree=%u reused=%u evicted=%u\n",
        (unsigned)NOODS_DIRECT_CHAIN, g_linkStubCalls[0], g_linkStubCalls[1], g_linkStubCalls[2], g_linkStubCalls[3],
        g_linkStubHits[0], g_linkStubHits[1], g_linkStubHits[2], g_linkStubHits[3], g_directChainHits[0],
        g_directChainHits[1], g_dynStubCalls[0], g_dynStubCalls[1],
#if NOODS_JIT_DYN_CACHE
        g_dynCacheHits[0], g_dynCacheHits[1], g_dynCacheMisses[0], g_dynCacheMisses[1],
#else
        0u, 0u, 0u, 0u,
#endif
        g_directPatched, g_directUnpatched, g_directTramps, s_linkEdgeCount, s_liveEdgeCount, s_freeEdgeCount,
        g_directReused, g_directEvicted);
#endif
#if NOODS_JIT_DISPATCH_STATS
    fprintf(f, "JIT_INTERP arm9=%u arm7=%u\n", g_interpCount[0], g_interpCount[1]);
    fprintf(f, "JIT_FD9 enter=%u wrap=%u miss=%u stale=%u step=%u mpu=%u budget=%u\n", g_fdWhy[0][FD_ENTER],
            g_fdWhy[0][FD_WRAP], g_fdWhy[0][FD_MISS], g_fdWhy[0][FD_STALE], g_fdWhy[0][FD_STEP], g_fdWhy[0][FD_MPU],
            g_fdWhy[0][FD_BUDGET]);
    fprintf(f, "JIT_FD7 enter=%u wrap=%u miss=%u stale=%u step=%u mpu=%u budget=%u\n", g_fdWhy[1][FD_ENTER],
            g_fdWhy[1][FD_WRAP], g_fdWhy[1][FD_MISS], g_fdWhy[1][FD_STALE], g_fdWhy[1][FD_STEP], g_fdWhy[1][FD_MPU],
            g_fdWhy[1][FD_BUDGET]);
    fprintf(
        f,
        "JIT_MISS9 free=%u pc_collision=%u opcode_mismatch=%u null_pcdata=%u | MISS7 free=%u pc_collision=%u opcode_mismatch=%u null_pcdata=%u\n",
        g_fdMissSub[0][0], g_fdMissSub[0][1], g_fdMissSub[0][2], g_fdMissNull[0], g_fdMissSub[1][0], g_fdMissSub[1][1],
        g_fdMissSub[1][2], g_fdMissNull[1]);
#endif
    fprintf(f, "CODEGEN kib_per_vi=%u hot_visits=%u aligned=%u emitted_bytes=%llu deferred=%u\n",
            (unsigned)NOODS_JIT_CODEGEN_KIB, (unsigned)NOODS_JIT_HOT_VISITS, (unsigned)NOODS_JIT_LINE_ALIGN,
            (unsigned long long)s_codegenTotal, s_codegenDeferred);
    fprintf(f, "ENTRY_POLICY enabled=%u sequential_deferred=%u\n", (unsigned)NOODS_JIT_ENTRY_ONLY,
            s_sequentialSuppressed);
#if NOODS_JIT_CHURN_STATS
    fprintf(f, "JIT_CAND_WIPES ranges=%u epoch_bumps=%u\n", s_churnWipes, s_churnWipeEpochBumps);
    for (unsigned table = 0; table < 3; table++)
        fprintf(f, "JIT_CHURN table=%u fresh=%u bytes=%llu inside=%u bytes=%llu again=%u bytes=%llu\n", table,
                s_churnBlocks[table][CHURN_FRESH], (unsigned long long)s_churnBytes[table][CHURN_FRESH],
                s_churnBlocks[table][CHURN_INSIDE], (unsigned long long)s_churnBytes[table][CHURN_INSIDE],
                s_churnBlocks[table][CHURN_AGAIN], (unsigned long long)s_churnBytes[table][CHURN_AGAIN]);
#endif
#if NOODS_JIT_LOAD_HIST
    for (unsigned c = 0; c < 2; ++c) {
        for (unsigned i = 0; i < 256; ++i) {
            if (s_leadingLoadCount[c][i] > 1000)
                fprintf(f, "JIT_LEAD_LOAD cpu=%u bits27_20=%02X count=%u last=%08X\n", c ? 7u : 9u, i,
                        s_leadingLoadCount[c][i], s_leadingLoadLast[c][i]);
        }
    }
#endif
#if NOODS_JIT_THUMB_HIST
    for (unsigned i = 0; i < 64; i++) {
        if (s_thumbFallback7[i] > 1000) fprintf(f, "JIT_THUMB_FB bits15_10=%02X count=%u\n", i, s_thumbFallback7[i]);
    }
#endif
#if NOODS_JIT_STATS
    fprintf(f, "JIT_POLL cpu=9 skips=%u iters=%llu cpu=7 skips=%u iters=%llu\n", (unsigned)stats.pollSkips[0],
            (unsigned long long)stats.pollSkipIters[0], (unsigned)stats.pollSkips[1],
            (unsigned long long)stats.pollSkipIters[1]);
#endif
#if NOODS_JIT_HOTPC
    {
        static const char *const siteNames[4] = {"ARM9_arm", "ARM7_arm", "ARM9_thumb", "ARM7_thumb"};
        for (int idx = 0; idx < 4; idx++) {
            static FbSite sorted[FBPC_SLOTS];
            std::memcpy(sorted, s_fbSite[idx], sizeof(sorted));
            for (int a = 1; a < FBPC_SLOTS; a++) {
                FbSite v = sorted[a];
                uint32_t vTotal = v.n[0] + v.n[1] + v.n[2];
                if (!vTotal) continue;
                int b = a - 1;
                while (b >= 0) {
                    uint32_t t = sorted[b].n[0] + sorted[b].n[1] + sorted[b].n[2];
                    if (t < vTotal) {
                        sorted[b + 1] = sorted[b];
                        b--;
                    } else
                        break;
                }
                sorted[b + 1] = v;
            }
            for (int r = 0; r < 60; r++) {
                uint32_t total = sorted[r].n[0] + sorted[r].n[1] + sorted[r].n[2];
                if (!total) break;
                fprintf(f, "JIT_HOTPC cpu=%s pc=%08X opcode=%08X disp=%u block=%u stub=%u fallback=%u\n",
                        siteNames[idx], sorted[r].pc, sorted[r].opcode, total, sorted[r].n[0], sorted[r].n[1],
                        sorted[r].n[2]);
            }
            std::memset(s_fbSite[idx], 0, sizeof(s_fbSite[idx]));
        }
    }
#endif
#if NOODS_JIT_PROFILE
    for (int c = 0; c < 2; c++) {
        for (int b = 0; b < 16; b++) {
            if (!s_profCount[c][b]) continue;
            fprintf(f, "JIT_PROF cpu=%d bucket=%s count=%llu ticks=%llu us=%llu\n", c == 0 ? 9 : 7, s_profNames[b],
                    (unsigned long long)s_profCount[c][b], (unsigned long long)s_profTicks[c][b],
                    (unsigned long long)PPCTicksToUs(s_profTicks[c][b]));
        }
    }
#endif
#if NOODS_JIT_STATS
    for (int c = 0; c < 2; c++) {
        fprintf(f, "JIT_FBREASON cpu=%d", c ? 7 : 9);
        for (int k = 0; k < 12; k++)
            fprintf(f, " %u", (unsigned)s_fbReason[c][k]);
        fprintf(f, " rej:");
        for (int k = 0; k < 8; k++)
            fprintf(f, " %u", (unsigned)s_fbRej[c][k]);
        fprintf(f, "\n");
    }
    for (int c = 0; c < 2; c++)
        for (int t = 0; t < 2; t++)
            for (int k = 0; k < 256; k++)
                if (s_fbHist[c][t][k])
                    fprintf(f, "JIT_FB cpu=%d %s class=%02X count=%u last=%08X\n", c ? 7 : 9, t ? "thumb" : "arm", k,
                            (unsigned)s_fbHist[c][t][k], (unsigned)s_fbHistLast[c][t][k]);
    fprintf(f,
            "JIT_STATS enabled=1 blocks=%d "
            "disp9=%llu disp7=%llu "
            "stubComp9=%llu stubComp7=%llu "
            "stubHit9=%llu stubHit7=%llu "
            "blkComp9=%llu blkComp7=%llu "
            "blkHit9=%llu blkHit7=%llu "
            "blkInsn9=%llu blkInsn7=%llu "
            "natInsn9=%llu natInsn7=%llu "
            "fbInsn9=%llu fbInsn7=%llu "
            "cp15Exit9=%llu "
            "smcInv9=%llu smcInv7=%llu guards9=%llu "
            "mapInv9=%llu mapInv7=%llu "
            "poolUsed=%zu poolLimit=%zu poolWraps=%llu "
            "poolAddr=%p "
            "blkFail7=%llu blkFail9=%llu "
            "fbArm7=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu "
            "fbThumb7=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
            (int)NOODS_JIT_BLOCKS, (unsigned long long)stats.dispatches[0], (unsigned long long)stats.dispatches[1],
            (unsigned long long)stats.stubCompiles[0], (unsigned long long)stats.stubCompiles[1],
            (unsigned long long)stats.stubHits[0], (unsigned long long)stats.stubHits[1],
            (unsigned long long)stats.blockCompiles[0], (unsigned long long)stats.blockCompiles[1],
            (unsigned long long)stats.blockHits[0], (unsigned long long)stats.blockHits[1],
            (unsigned long long)stats.blockInstrsExecuted[0], (unsigned long long)stats.blockInstrsExecuted[1],
            (unsigned long long)stats.nativeInstrs[0], (unsigned long long)stats.nativeInstrs[1],
            (unsigned long long)stats.fallbackInstrs[0], (unsigned long long)stats.fallbackInstrs[1],
            (unsigned long long)stats.cp15Exits[0], (unsigned long long)stats.smcInvalidations[0],
            (unsigned long long)stats.smcInvalidations[1], (unsigned long long)stats.condGuards[0],
            (unsigned long long)stats.mapInvalidations[0], (unsigned long long)stats.mapInvalidations[1],
            stats.poolWordsUsed, stats.poolLimitWords, (unsigned long long)stats.poolWraps, (void *)codePool,
            (unsigned long long)stats.blockCompileFails[1], (unsigned long long)stats.blockCompileFails[0],
            (unsigned long long)stats.fbClassArm[1][0], (unsigned long long)stats.fbClassArm[1][1],
            (unsigned long long)stats.fbClassArm[1][2], (unsigned long long)stats.fbClassArm[1][3],
            (unsigned long long)stats.fbClassArm[1][4], (unsigned long long)stats.fbClassArm[1][5],
            (unsigned long long)stats.fbClassArm[1][6], (unsigned long long)stats.fbClassArm[1][7],
            (unsigned long long)stats.fbClassThumb[1][0], (unsigned long long)stats.fbClassThumb[1][1],
            (unsigned long long)stats.fbClassThumb[1][2], (unsigned long long)stats.fbClassThumb[1][3],
            (unsigned long long)stats.fbClassThumb[1][4], (unsigned long long)stats.fbClassThumb[1][5],
            (unsigned long long)stats.fbClassThumb[1][6], (unsigned long long)stats.fbClassThumb[1][7]);

    for (unsigned i = 0; i < 256; i++) {
        if (stats.fbOpc7[i] > 1000)
            fprintf(f, "JIT_FBOPC7 bits27_20=%02X count=%u last=%08X\n", i, stats.fbOpc7[i], stats.fbLast7[i]);
    }

    if (stats.firstStubAddr && stats.firstStubWords > 0) {
        fprintf(f, "JIT_FIRST_STUB addr=%p guest_pc=%08X opcode=%08X words=%zu:", (const void *)stats.firstStubAddr,
                stats.firstStubPc, stats.firstStubOpcode, stats.firstStubWords);
        for (size_t i = 0; i < stats.firstStubWords; i++) {
            fprintf(f, " %08X", stats.firstStubAddr[i]);
        }
        fprintf(f, "\n");
    }
    if (stats.firstBlockAddr && stats.firstBlockWords > 0) {
        fprintf(f, "JIT_FIRST_BLOCK addr=%p guest_pc=%08X words=%zu:", (const void *)stats.firstBlockAddr,
                stats.firstBlockPc, stats.firstBlockWords);
        for (size_t i = 0; i < stats.firstBlockWords; i++) {
            fprintf(f, " %08X", stats.firstBlockAddr[i]);
        }
        fprintf(f, "\n");
    }
#else
    fprintf(f, "JIT_STATS enabled=0 counters=disabled\n");
#endif
}
