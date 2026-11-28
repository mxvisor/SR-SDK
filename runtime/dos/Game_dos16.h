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

#ifndef _GAME_DOS16_H_INCLUDED_
#define _GAME_DOS16_H_INCLUDED_

#include <stdint.h>

/* A real-mode program (an MZ with 16-bit code, SR's frontends/mz), for a game
 * that says GAME_DOS_REAL16 in Game_hooks.h; Game_dos16.c.  Its image is at
 * GAME_DOS_REAL16_SEGMENT (the real_mode_load_segment of its SR.cfg) in the
 * DOS memory, which is the low megabyte of the guest window as it is.
 *
 * With GAME_DOS_NE16 too, the program is a 16-bit protected-mode one (an NE
 * of a DOS extender, SR's frontends/ne): SR has loaded it, and its segments
 * go to the bases SR gave them (ne_load_base, above the megabyte);
 * GAME_GUEST_LOW_MEMORY() of Game_hooks.h must hold GAME_DOS_NE16_MEMORY. */

#ifdef __cplusplus
extern "C" {
#endif

/* Loads the program (GAME_DOS_REAL16_EXE of the game directory) and sets its
 * segment registers; the SP it starts with, 0 on an error. */
uint32_t Game_Dos16Start(void *cpu);

/* A hardware interrupt (the timer, the keyboard) to the program's handler of
 * the vector, or to the BIOS's; 1 if the program's ran. */
int Game_Dos16CallInterrupt(uint8_t vector);
int Game_Dos16IsrRunning(void);

#ifdef __cplusplus
}
#endif

#endif
