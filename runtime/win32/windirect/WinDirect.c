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

/* SciTech WinDirect for Win32 (WDIR32.DLL, with the PM library of SciTech MGL) for a
 * game with windirect=yes in game.cfg.  MGL loads the DLL itself (LoadLibrary and
 * GetProcAddress of every name below; one missing is fatal), and the original is only a
 * flat thunk to the 16-bit WDIR16.DLL, which the port cannot run.  Here the functions are
 * the port's own: on the DirectDraw path MGL takes the window and the events from the
 * winapi layer and asks WinDirect only for the suspend callback, the BIOS selector, a
 * block of real-mode memory and the saved DS.  The full-screen mode of WinDirect itself
 * (its own display modes, GDI switched off, its event queue) is not there: those
 * functions report their first call on stderr and answer 0.
 *
 * All the functions are cdecl (the caller removes the arguments); the bridges are in
 * llasm/WinDirect-asm.llasm. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "Game_defs.h"
#include "Game_memory.h"
#include "WinDirect.h"

#ifdef __cplusplus
extern "C" {
#endif

uint32_t CCALL GlobalAlloc_c(uint32_t a0, uint32_t a1);

static uint32_t suspend_callback;

/* void WD_setSuspendAppCallback(int (*saveState)(int flags)): the function that saves
 * and restores the program's state when the user switches away; the port never
 * suspends the program behind its back, so it is only kept */
uint32_t CCALL WD_setSuspendAppCallback_c(uint32_t callback)
{
    suspend_callback = callback;
    return 0;
}

/* uint PM_getBIOSSelector(void): a selector of the BIOS data area (0x400, 64 KiB); the
 * program only keeps it */
uint32_t CCALL PM_getBIOSSelector_c(void)
{
    return 0x0040;
}

/* void *PM_allocRealSeg(uint size, uint *sel, uint *off, uint *r_seg, uint *r_off): a
 * block below 1 MiB for real-mode calls; the port has no real mode, so the block is
 * plain memory of the program and its selector and real-mode address are 0 */
uint32_t CCALL PM_allocRealSeg_c(uint32_t size, uint32_t sel, uint32_t off, uint32_t r_seg, uint32_t r_off)
{
    uint32_t block = GlobalAlloc_c(0x0040, size);                 /* GMEM_ZEROINIT */

    if (sel != 0) *(uint32_t *)GUEST_MEM(sel) = 0;
    if (off != 0) *(uint32_t *)GUEST_MEM(off) = 0;
    if (r_seg != 0) *(uint32_t *)GUEST_MEM(r_seg) = 0;
    if (r_off != 0) *(uint32_t *)GUEST_MEM(r_off) = 0;
    return block;
}

/* void PM_saveDS(void): keeps DS for a later PM_loadDS, which the flat port has no use for */
uint32_t CCALL PM_saveDS_c(void)
{
    return 0;
}

/* void WD_restoreGDI(void): back from WinDirect's full-screen mode, which the port never
 * enters */
uint32_t CCALL WD_restoreGDI_c(void)
{
    return 0;
}

/* void WD_registerFullScreenWindow(HWND hwnd) */
uint32_t CCALL WD_registerFullScreenWindow_c(uint32_t hwnd)
{
    (void)hwnd;
    return 0;
}

/* void WD_setMouseCallback(void (*)(...)): the cursor of WinDirect's full-screen mode */
uint32_t CCALL WD_setMouseCallback_c(uint32_t callback)
{
    (void)callback;
    return 0;
}

/* void WD_setMousePos(int x, int y) */
uint32_t CCALL WD_setMousePos_c(uint32_t x, uint32_t y)
{
    (void)x; (void)y;
    return 0;
}

/* the rest: WinDirect's own full-screen mode, its event queue, and the PM library's
 * real-mode and selector calls; X(the C name, the export name) */
#define WINDIRECT_UNSUPPORTED(X) \
    X(WD_startFullScreen, "_WD_startFullScreen") \
    X(WD_changeResolution, "_WD_changeResolution") \
    X(WD_getEvent, "_WD_getEvent") \
    X(WD_peekEvent, "_WD_peekEvent") \
    X(WD_postEvent, "_WD_postEvent") \
    X(WD_flushEvent, "_WD_flushEvent") \
    X(WD_haltEvent, "_WD_haltEvent") \
    X(WD_setTimerTick, "_WD_setTimerTick") \
    X(WD_isSafeMode, "_WD_isSafeMode") \
    X(WD_doSuspendApp, "__WD_doSuspendApp") \
    X(WD_registerEventProc, "_WD_registerEventProc") \
    X(WD_setAppInstance, "_WD_setAppInstance") \
    X(WD_getMousePos, "_WD_getMousePos") \
    X(PM_getByte, "_PM_getByte") \
    X(PM_getWord, "_PM_getWord") \
    X(PM_getLong, "_PM_getLong") \
    X(PM_setByte, "_PM_setByte") \
    X(PM_setWord, "_PM_setWord") \
    X(PM_setLong, "_PM_setLong") \
    X(PM_memcpynf, "_PM_memcpynf") \
    X(PM_memcpyfn, "_PM_memcpyfn") \
    X(PM_createSelector, "_PM_createSelector") \
    X(PM_freeSelector, "_PM_freeSelector") \
    X(PM_mapPhysicalAddr, "_PM_mapPhysicalAddr") \
    X(PM_mapRealPointer, "_PM_mapRealPointer") \
    X(PM_freeRealSeg, "_PM_freeRealSeg") \
    X(PM_callRealMode, "_PM_callRealMode") \
    X(PM_int86, "_PM_int86") \
    X(PM_int86x, "_PM_int86x") \
    X(PM_availableMemory, "_PM_availableMemory") \
    X(VF_available, "_VF_available") \
    X(VF_init, "_VF_init") \
    X(VF_exit, "_VF_exit") \
    X(PM_setBankA, "_PM_setBankA") \
    X(PM_setBankAB, "_PM_setBankAB") \
    X(PM_setCRTStart, "_PM_setCRTStart") \
    X(PM_getRMvect, "__PM_getRMvect") \
    X(PM_setRMvect, "__PM_setRMvect")

#define WINDIRECT_STUB(cname, export_name) \
    uint32_t CCALL cname##_c(void) \
    { \
        static int reported; \
        if (!reported) \
        { \
            reported = 1; \
            fprintf(stderr, "WinDirect: %s is not supported\n", export_name); \
        } \
        return 0; \
    }
WINDIRECT_UNSUPPORTED(WINDIRECT_STUB)

/* every name MGL asks GetProcAddress for */
#define WINDIRECT_SUPPORTED(X) \
    X(WD_setSuspendAppCallback, "_WD_setSuspendAppCallback") \
    X(PM_getBIOSSelector, "_PM_getBIOSSelector") \
    X(PM_allocRealSeg, "_PM_allocRealSeg") \
    X(PM_saveDS, "_PM_saveDS") \
    X(WD_restoreGDI, "_WD_restoreGDI") \
    X(WD_registerFullScreenWindow, "_WD_registerFullScreenWindow") \
    X(WD_setMouseCallback, "_WD_setMouseCallback") \
    X(WD_setMousePos, "_WD_setMousePos")

#define WINDIRECT_PROC_EXTERN(cname, export_name) extern void cname##_asm2c(void);
WINDIRECT_SUPPORTED(WINDIRECT_PROC_EXTERN)
WINDIRECT_UNSUPPORTED(WINDIRECT_PROC_EXTERN)

struct windirect_proc { const char *name; void (*proc)(void); };
#define WINDIRECT_PROC_ENTRY(cname, export_name) { export_name, cname##_asm2c },
static const struct windirect_proc windirect_procs[] = {
    WINDIRECT_SUPPORTED(WINDIRECT_PROC_ENTRY)
    WINDIRECT_UNSUPPORTED(WINDIRECT_PROC_ENTRY)
};

uint32_t WinDirect_ProcLookup(const char *name)
{
    for (unsigned int i = 0; i < sizeof(windirect_procs) / sizeof(windirect_procs[0]); i++)
    {
        if (strcmp(name, windirect_procs[i].name) == 0)
        {
            return GAME_PTR_TO_GUEST32((void *)windirect_procs[i].proc);
        }
    }
    return 0;
}

#ifdef __cplusplus
}
#endif
