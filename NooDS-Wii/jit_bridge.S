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

/*
 * jit_bridge.S — Broadway / PowerPC 750CL EABI assembly bridge for NooDS-Wii JIT
 *
 * Signature:
 *   extern "C" int jit_enter(void *code, Interpreter *cpu);
 *   extern "C" void jit_exit(void);
 *
 * Calling Convention & Register Contract (PowerPC EABI / SysV):
 *   Entry arguments:
 *     r3 = void *code         (Target compiled PPC stub/block in MEM2 or MEM1)
 *     r4 = Interpreter *cpu   (Pointer to active guest CPU: ARM9 or ARM7)
 *
 *   Stack frame layout (32 bytes, 16-byte aligned):
 *     0(r1)  : Backchain pointer to caller's r1
 *     4(r1)  : Reserved for callee LR save
 *     8(r1)  : Padding / alignment
 *     12(r1) : Padding / alignment
 *     16(r1) : Saved caller r28 (callee-saved scratch)
 *     20(r1) : Saved caller r29 (callee-saved scratch)
 *     24(r1) : Saved caller r30 (callee-saved accumulated block cycle counter)
 *     28(r1) : Saved caller r31 (callee-saved dedicated Interpreter* pointer)
 *     36(r1) : Saved caller LR (at +4 of caller's stack frame per PowerPC EABI)
 *
 *   Register usage inside generated PPC code:
 *     r1      : Stack pointer (preserved)
 *     r2, r13 : System/SDA anchors (strictly reserved, never touched)
 *     r0      : Scratch for SPR moves; NEVER used as RA base in D-form instructions
 *               unless literal 0 is intended (li/lis)
 *     r3..r10 : Volatile scratch / C helper arguments & return value
 *     r11..r12: Volatile call target / address materialization scratch
 *     r28..r29: Callee-saved JIT scratch registers
 *     r30     : Callee-saved cycle accumulator across multi-instruction blocks
 *     r31     : Callee-saved Interpreter* pointer
 *
 *   Return value:
 *     r3 = int (exact guest cycles executed by the stub or basic block)
 */

    .section .text
    .align 4
    .globl jit_enter
    .type jit_enter, @function
#if defined(NOODS_JIT_REGCACHE) && NOODS_JIT_REGCACHE
#if defined(NOODS_RAM_FAST) && NOODS_RAM_FAST
#define JIT_BRIDGE_FRAME 80
#define JIT_BRIDGE_LR    84
#define JIT_BRIDGE_FIRST 19
#else
#define JIT_BRIDGE_FRAME 64
#define JIT_BRIDGE_LR    68
#define JIT_BRIDGE_FIRST 20
#endif
#else
#define JIT_BRIDGE_FRAME 32
#define JIT_BRIDGE_LR    36
#define JIT_BRIDGE_FIRST 28
#endif

jit_enter:
    stwu    1, -JIT_BRIDGE_FRAME(1)
    mflr    0
    stw     0, JIT_BRIDGE_LR(1)
    stmw    JIT_BRIDGE_FIRST, 16(1)
    mr      31, 4
    mr      30, 5
#if defined(NOODS_JIT_REGCACHE) && NOODS_JIT_REGCACHE && defined(NOODS_RAM_FAST) && NOODS_RAM_FAST
    mr      19, 6
#endif
#if defined(NOODS_JIT_REGCACHE) && NOODS_JIT_REGCACHE && defined(NOODS_JIT_PINNED) && NOODS_JIT_PINNED
#if NOODS_JIT_PIN_GPRS >= 1
    lwz     20, 164(31)
#endif
#if NOODS_JIT_PIN_GPRS >= 2
    lwz     21, 168(31)
#endif
#if NOODS_JIT_PIN_GPRS >= 3
    lwz     22, 172(31)
#endif
#if NOODS_JIT_PIN_GPRS >= 4
    lwz     23, 176(31)
#endif
#if NOODS_JIT_PIN_GPRS >= 5
    lwz     24, 180(31)
#endif
#if NOODS_JIT_PIN_GPRS >= 6
    lwz     25, 184(31)
#endif
    lwz     (20 + NOODS_JIT_PIN_GPRS), 288(31)
#endif
    mtctr   3
    bctr
    .size jit_enter, .-jit_enter

    .align 4
    .globl jit_exit
    .type jit_exit, @function
jit_exit:
    lmw     JIT_BRIDGE_FIRST, 16(1)
    lwz     0, JIT_BRIDGE_LR(1)
    mtlr    0
    addi    1, 1, JIT_BRIDGE_FRAME
    blr
    .size jit_exit, .-jit_exit
