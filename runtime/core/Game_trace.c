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

/* LLASM_TRACE_INDIRECT=1 (scons/README.md): llasm.py calls llasm_trace_indirect
 * before every indirect jump or call of the guest's code, with the target and
 * the address of the procedure it is in (0 in a hand-written .llasm file).  The
 * target of a sound one is a translated procedure or a bridge, in the program's
 * code; anything else is a routine SR left as data, or a broken pointer.  A
 * build without the setting never calls this. */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "Game_memory.h"

#ifdef __cplusplus
extern "C"
#endif
void llasm_trace_indirect(uint32_t target, uint32_t caller);

/* the mapping of the program's code: the one this file's code is in */
static int Trace_CodeRange(uintptr_t *first, uintptr_t *last)
{
    uintptr_t self = (uintptr_t)&llasm_trace_indirect;
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION info;

    uintptr_t at;

    /* VirtualQuery starts its answer at the page it is asked about */
    if (VirtualQuery((LPCVOID)self, &info, sizeof(info)) == 0) return 0;
    at = (uintptr_t)info.AllocationBase;
    do
    {
        if (VirtualQuery((LPCVOID)at, &info, sizeof(info)) == 0) return 0;
        *first = at;
        at += info.RegionSize;
    } while (at <= self);
    *last = at;
    return 1;
#else
    FILE *maps = fopen("/proc/self/maps", "r");
    char line[512];
    int found = 0;

    if (maps == NULL) return 0;
    while (!found && fgets(line, sizeof(line), maps) != NULL)
    {
        uintptr_t start, end;

        if (sscanf(line, "%" SCNxPTR "-%" SCNxPTR, &start, &end) == 2 && self >= start && self < end)
        {
            *first = start;
            *last = end;
            found = 1;
        }
    }
    fclose(maps);
    return found;
#endif
}

void llasm_trace_indirect(uint32_t target, uint32_t caller)
{
    /* the threads of the guest that come here first find the same range */
    static volatile uintptr_t code_first, code_last;
    uintptr_t host = (uintptr_t)pointer_offset + target;

    if (code_last == 0)
    {
        uintptr_t first = 0, last = UINTPTR_MAX;

        if (!Trace_CodeRange(&first, &last)) fprintf(stderr, "LLASM-INDIRECT: the program's code is not found, nothing is checked\n");
        code_first = first;
        code_last = last;
    }

    if (host < code_first || host >= code_last)
    {
        fprintf(stderr, "LLASM-INDIRECT: loc_%" PRIX32 " jumps to %08" PRIx32 " (host %#" PRIxPTR "), not code of the program\n", caller, target, host);
    }
}
