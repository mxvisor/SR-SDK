/**
 *
 *  Copyright (C) 2026 mxvisor
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a copy of
 *  this software and associated documentation files (the "Software"), to deal in
 *  the Software without restriction, including without limitation the rights to
 *  use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 *  of the Software, and to permit persons to whom the Software is furnished to do
 *  so, subject to the following conditions:
 *
 *  The above copyright notice and this permission notice shall be included in all
 *  copies or substantial portions of the Software.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 *  SOFTWARE.
 *
 */

#ifndef _GAME_DOSMASI_H_INCLUDED_
#define _GAME_DOSMASI_H_INCLUDED_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* MASI on the host (Game_dosmasi.c, GAME_DOS_MASI) */
typedef struct {
    uint32_t eax, ebx, ecx, edx, esi, edi;
} Game_MasiRegs;

/* A far call into a module of MASI at base (its block's linear address),
 * offset into it: 1 answered (regs out), 0 not a function it knows */
int Game_DosMasiCall(uint32_t base, uint32_t offset, Game_MasiRegs *regs);

/* Game_dos16.c: a far pointer (selector:offset) of the program to its linear address */
uint32_t Game_Dos16FarLinear(uint32_t far_pointer);

#ifdef __cplusplus
}
#endif

#endif
