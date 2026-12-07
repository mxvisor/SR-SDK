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

/* sr-exec's flow test: the procedures of fN of flow.asm as SR translated them,
 * called with registers (exec_call of the glue, as for the forms); eax and edx
 * must be what the comments of flow.asm say.
 *
 * Usage: sr-flow */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* the start of _cpu of SR's llasm-support/llasm_cpu.h (see harness.c) */
typedef struct {
    uint32_t _eax, _ecx, _edx, _ebx, _esp, _ebp, _esi, _edi, _eflags;
    uint32_t _st_top, _st_sw_cond, _st_cw;
    double _st[8];
    uint64_t _pointer_offset;
    uint8_t rest[256];
} _cpu;

extern void (*ptr_initialize_pointers)(int64_t);    /* the addresses of the tables (daddr) */
extern void exec_call(_cpu *cpu, int index);
extern uint32_t exec_exit_address(void);

static uint32_t guest_stack[2000];
static _cpu cpu;
static int bad;

static void run(int n, uint32_t eax, uint32_t ebx, uint32_t ecx, uint32_t edx, int reg, uint32_t expected)
{
    uint32_t result;

    memset(&cpu, 0, sizeof(cpu));
    cpu._eax = eax;
    cpu._ebx = ebx;
    cpu._ecx = ecx;
    cpu._edx = edx;
    cpu._eflags = 0x202;
    guest_stack[1000] = exec_exit_address();
    cpu._esp = (uint32_t)(uintptr_t)&guest_stack[1000];
    exec_call(&cpu, n);

    result = reg ? cpu._edx : cpu._eax;
    if (result != expected || cpu._esp != (uint32_t)(uintptr_t)&guest_stack[1001])
    {
        printf("f%d (eax %u, ebx %u, ecx %d, edx %u): %s %u, expected %u\n", n, eax, ebx, (int)ecx, edx, reg ? "edx" : "eax", result, expected);
        bad++;
    }
}

int main(void)
{
    uint32_t e;
    int c, same;

    ptr_initialize_pointers(0);

    for (e = 0; e < 12; e++)
    {
        for (same = 0; same < 2; same++)
        {
            run(0, 5, same ? 5 : 6, e, 0, 0, e == 7);
            run(3, 5, same ? 5 : 6, e, 0, 0, e < 3);
            run(5, 5, same ? 5 : 6, e, 0, 0, e != 7);
            run(7, 5, same ? 5 : 6, e, 0, 0, same);
            run(8, 5, same ? 5 : 6, e, 0, 0, e == 0 ? same : e == 7);
            run(9, 5, same ? 5 : 6, e, 0, 0, e == 0 ? same : e == 1 ? !same : e == 2 ? 7 : 0);
            run(10, 5, same ? 5 : 6, e, 0, 0, e == 1 ? same : e == 2 ? !same : e == 3 ? 7 : 0);
        }
    }
    for (e = 1; e <= 3; e++) run(1, e, 0, 0, 0, 0, 10 + e);
    for (c = -7; c <= 0; c++) run(2, 100, 0, (uint32_t)c, 0, 0, (uint32_t)(100 - c));
    for (e = 0; e <= 7; e++) run(4, 0, 0, e, 50, 1, 50 + e);
    for (c = -4; c <= -1; c++) run(6, 100, 0, (uint32_t)c, 0, 0, (uint32_t)(100 - 1 - c));

    printf("flow: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
