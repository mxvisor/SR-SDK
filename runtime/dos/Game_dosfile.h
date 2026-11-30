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

#ifndef _GAME_DOSFILE_H_INCLUDED_
#define _GAME_DOSFILE_H_INCLUDED_

#include <stddef.h>
#include <stdint.h>
#include "Game_dosregs.h"

/* The file functions of INT 21h for a DOS4GW game, on the game directory,
 * the disc and the handle table of Game_gamedir.c (Game_vfs.h). */

#ifdef __cplusplus
extern "C" {
#endif

/* The default DTA, no search in progress. */
void Game_DosFileInit(void);
void Game_DosFileDeinit(void);
/* AH = 1Ah (set DTA), 2Fh (get DTA), 3Bh (chdir), 3Ch (create), 3Dh (open), 3Eh (close),
 * 3Fh (read), 40h (write), 42h (seek), 47h (getcwd), 4Eh (find first), 4Fh (find next):
 * done, with CF and AX as DOS leaves them, and 1 returned.  Any other AH: 0,
 * the registers untouched.  `pointer` turns a guest address (DS:EDX, the DTA)
 * into a host pointer, as the game's runtime does. */
int Game_DosFileCall(Game_DosRegs *regs, void *(*pointer)(uint32_t address));

/* The current directory of C: (AH=3Bh, 47h; COMMAND /C CD of Game_dosexec.c):
 * "" the root, else "DIR\SUB".  Game_DosFullPath: a relative path of C: from
 * it ("C:\DIR\SUB\path", in `out`), or `path` itself (an absolute one, another
 * drive's, a device, or any path while the directory is the root).
 * Game_DosChangeDir: 0, or DOS's error (3 path not found, 0Fh drive). */
#define GAME_DOS_DIR_SIZE 64
const char *Game_DosFullPath(const char *path, char *out, size_t size);
int Game_DosChangeDir(const char *path);
const char *Game_DosCurrentDir(void);

#ifdef __cplusplus
}
#endif

#endif
