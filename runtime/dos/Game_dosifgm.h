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

#ifndef _GAME_DOSIFGM_H_INCLUDED_
#define _GAME_DOSIFGM_H_INCLUDED_

#include <stdint.h>
#include "Game_dosregs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The vector of the sample driver (INT F1h) and the place of its block in the
 * BIOS's segment: the iret, the signature the game checks ("IFGM" at +2) and
 * the status word (+10h) the game reads through the pointer of AH=10h. */
#define GAME_IFGM_VECTOR 0xf1u
#define GAME_IFGM_SEGMENT 0xf000u
#define GAME_IFGM_OFFSET 0xd000u
#define GAME_IFGM_STATUS 0x10u

/* INT 21h AH=4Bh of the game: the program and its command tail (C strings).
 * 1 when the command loads a sample driver of the IFGM kind (a .COM file of
 * the game's directory with the signature "IFGM"): the runtime then writes
 * the block (Game_DosIfgmBlock) and points the vector at it.  Every command
 * ends at once, as though it had run (the drivers, CLEARDRV). */
int Game_DosIfgmExec(const char *program, const char *tail);

/* The block's 32 bytes, to write at GAME_IFGM_SEGMENT:GAME_IFGM_OFFSET; the
 * status word in it is the host pointer the driver keeps. */
void Game_DosIfgmBlock(uint8_t *block);

/* INT F1h: the driver's functions (AH), ES:SI at the host pointer sample. */
void Game_DosIfgmCall(Game_DosRegs *regs, const uint8_t *sample);

/* From the game's timer (SR_CheckTimer): the status word goes to 0 when the
 * sample has played out, as the driver's IRQ at the end of the DMA does. */
void Game_DosIfgmTick(void);

void Game_DosIfgmShutdown(void);

#ifdef __cplusplus
}
#endif

#endif /* _GAME_DOSIFGM_H_INCLUDED_ */
