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

/* sr-exec: each form of exec_forms.h run by the CPU (ref_N of exec_ref.asm, in
 * 64-bit mode) and as SR translated it (exec_call(N): the procedure of fN of
 * exec_pe.asm), from the same registers, flags and memory; the registers,
 * the flags the form defines, and the memory (_data) must be the same; after an
 * x87 form (run on ST(0..2) from the state) also TOP, the registers in use, the
 * control word and the condition bits the form defines.
 *
 * Usage: sr-exec [ITERATIONS [SEED]] */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stddef.h>

/* _cpu of SR's llasm-support/llasm_cpu.h with PTROFS_64BIT (that header defines
 * eax, eflags... as macros, so it is not included here) */
typedef struct {
    uint32_t _eax, _ecx, _edx, _ebx, _esp, _ebp, _esi, _edi, _eflags;
    uint32_t _st_top, _st_sw_cond, _st_cw;
    double _st[8];
    uint64_t _pointer_offset;
    int64_t _st_result;
    void *stack_bottom, *stack_top;
    int64_t _st_i64[8];
    uint32_t _st_i64_valid;
    uint64_t _mm[8];
} _cpu;

struct exec_state {
    uint32_t r[8];      /* eax, ecx, edx, ebx, esp (not used), ebp, esi, edi */
    uint32_t eflags;
    uint32_t fcw;       /* x87: the control word, ST(0..2) (offsets 36, 40) */
    double fin[3];
    uint8_t fsave[108]; /* fnsave after the form (offset 64) */
};

struct exec_form {
    const char *text;
    void (*ref)(struct exec_state *);
    uint32_t flags;     /* the flags the form defines (a shift: see shift_flags) */
    int shift;          /* -1, or 0 rol, 1 ror, 2 rcl, 3 rcr, 4 shl, 5 shr, 7 sar, 8 shld, 9 shrd */
    int count;          /* a shift's count, -1: cl */
    int size;           /* the operand's bits */
    int limits;         /* LIM_* */
    uint32_t readers[6];/* setcc after the form: flag << 8 | reg << 4 | byte, 0 ends */
    int fpu;            /* FPU_* */
    int fmem;           /* FMEM_*: what fvar holds */
    uint32_t fcond;     /* the condition bits (C0..C3) of the status word to compare */
};

enum { LIM_DIV = 1, LIM_IDIV = 2, LIM_BTMEM = 4, LIM_STRING = 8, LIM_XLAT = 16, LIM_EAXPTR = 32,
       LIM_CX8 = 64, LIM_SHXD16 = 128, LIM_FUNIT = 0x100, LIM_FSMALL = 0x200, LIM_FPOS = 0x400,
       LIM_FTRIG = 0x800, LIM_FSCALE = 0x1000, LIM_FPREM = 0x2000, LIM_FI16 = 0x4000, LIM_FI32 = 0x8000,
       LIM_FRC = 0x10000 };
enum { FPU_ON = 1, FPU_TRANS = 2 };
enum { FMEM_NONE, FMEM_F32, FMEM_F64, FMEM_I16, FMEM_I32, FMEM_I64, FMEM_BCD, FMEM_EXT, FMEM_CW };
enum { FCF = 0x1, FPF = 0x4, FAF = 0x10, FZF = 0x40, FSF = 0x80, FDF = 0x400, FOF = 0x800 };
#define FALL (FCF | FPF | FAF | FZF | FSF | FDF | FOF)

#include "exec_forms.h"

/* the offsets exec_ref.asm uses */
_Static_assert(offsetof(struct exec_state, eflags) == 32, "eflags");
_Static_assert(offsetof(struct exec_state, fcw) == 36, "fcw");
_Static_assert(offsetof(struct exec_state, fin) == 40, "fin");
_Static_assert(offsetof(struct exec_state, fsave) == 64, "fsave");

#define NFORMS ((int)(sizeof(exec_forms) / sizeof(exec_forms[0])))
#define DATA_SIZE 80
#define XS 80                               /* x87: the status word, the control word (_data + 80) */

extern unsigned char _data[];               /* var (64 bytes), fvar (16), xs (16): the translated program's */
extern void exec_call(_cpu *cpu, int index); /* the procedure of fN (exec_glue.ll) */
extern uint32_t exec_exit_address(void);    /* a procedure that returns to exec_call */

/* of the runtime, for llasm-support (not called) */
uint8_t X86_InterruptFlag = 1;
void X86_InterruptProcedure(const uint8_t IntNum, void *regs) { (void)IntNum; (void)regs; }

static uint32_t guest_stack[1024];
static uint64_t rng_state;

static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 16);
}

/* a register value: an edge value often, else random */
static uint32_t rnd_value(void)
{
    static const uint32_t edges[] = { 0, 1, 2, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff,
                                      0x80000000, 0xffffffff, 0x80000001, 0xfffffffe, 0x100, 0x10000 };
    uint32_t k = rnd() % 8;
    if (k == 0) return edges[rnd() % (sizeof(edges) / sizeof(edges[0]))];
    if (k == 1) return rnd() & 0x1f;
    return rnd();
}

/* the flags a shift defines, with its count masked to 5 bits */
static uint32_t shift_flags(const struct exec_form *f, uint32_t ecx)
{
    unsigned int c = ((f->count < 0) ? ecx : (uint32_t)f->count) & 0x1f;
    uint32_t flags = FALL;

    if (c == 0) return FALL;                /* nothing changes */
    if (c != 1) flags &= ~FOF;
    if (f->shift >= 4) flags &= ~FAF;       /* shl, shr, sar, shld, shrd */
    if ((f->shift == 4 || f->shift == 5) && f->size < 32 && c >= (unsigned int)f->size) flags &= ~FCF;
    return flags;
}

/* x87: a value of the input */
static double rnd_double(int limits)
{
    static const double pool[] = { 0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1.5, 2.5, -2.5, 3.75, 100.25,
                                   -12345.678, 1e9, -2e9, 1e15, -7.5e14, 1e-5, 0.3, 65535.5, -32768.4,
                                   0.1, 7.0, -3.0, 123456789.0 };
    double v;
    uint32_t k = rnd() % 4;

    if (limits & LIM_FUNIT) return ((double)rnd() / 4294967296.0) * 2.0 - 1.0;
    if (limits & LIM_FSMALL) return (((double)rnd() / 4294967296.0) * 2.0 - 1.0) * 0.29;
    if (limits & LIM_FTRIG) return (k == 0) ? pool[rnd() % 12] : (((double)rnd() / 4294967296.0) * 2.0 - 1.0) * 1000.0;
    if (k == 0) v = pool[rnd() % (sizeof(pool) / sizeof(pool[0]))];
    else if (k == 1) v = (double)(int32_t)(rnd() % 200001 - 100000) / 64.0;
    else if (k == 2) v = (double)(int32_t)rnd_value();
    else v = (((double)rnd() / 4294967296.0) * 2.0 - 1.0) * ldexp(1.0, (int)(rnd() % 80) - 20);
    if (limits & LIM_FI16) v = fmod(v, 32000.0);
    if (limits & LIM_FI32) v = fmod(v, 2.1e9);
    if ((limits & LIM_FPOS) && !(v > 0)) v = (v == 0) ? 0.75 : -v;
    return v;
}

static void put_fmem(int fmem, unsigned char *p)
{
    double v = rnd_double((fmem == FMEM_I16) ? LIM_FI16 : (fmem == FMEM_I32) ? LIM_FI32 : 0);
    int i;

    switch (fmem)
    {
    case FMEM_F32: { float x = (float)v; memcpy(p, &x, 4); } break;
    case FMEM_F64: memcpy(p, &v, 8); break;
    case FMEM_I16: { int16_t x = (int16_t)v; memcpy(p, &x, 2); } break;
    case FMEM_I32: { int32_t x = (int32_t)v; memcpy(p, &x, 4); } break;
    case FMEM_I64: { int64_t x = (int64_t)v; if (rnd() & 1) x = (int64_t)(((uint64_t)rnd() << 32) | rnd()); memcpy(p, &x, 8); } break;
    case FMEM_EXT: { long double x = v; memset(p, 0, 10); memcpy(p, &x, 10); } break;
    case FMEM_BCD:
        {
            uint64_t x = (uint64_t)fabs(fmod(v, 1e15));
            for (i = 0; i < 9; i++) { p[i] = (uint8_t)((x % 10) | (((x / 10) % 10) << 4)); x /= 100; }
            p[9] = (v < 0) ? 0x80 : 0;
        }
        break;
    case FMEM_CW:
        {
            /* the exceptions masked; the precision and the rounding control random */
            uint16_t cw = (uint16_t)(0x7f | ((rnd() & 1) ? 0x300 : 0x200) | ((rnd() & 3) << 10));
            memcpy(p, &cw, 2);
        }
        break;
    }
}

static void setup(const struct exec_form *f, struct exec_state *s, unsigned char *mem)
{
    int i;
    uint32_t data = (uint32_t)(uintptr_t)_data;

    for (i = 0; i < 8; i++) s->r[i] = rnd_value();
    for (i = 0; i < DATA_SIZE; i++) mem[i] = (uint8_t)rnd();
    s->r[4] = 0;
    s->r[3] = rnd() & 7;                    /* ebx: the index of [var + ebx * n] */
    s->eflags = 0x202 | (rnd() & (FCF | FPF | FAF | FZF | FSF | FOF));

    if (f->limits & (LIM_DIV | LIM_IDIV))
    {
        /* no #DE: a zero high half, a divisor not 0, a small dividend for idiv */
        for (i = 0; i < DATA_SIZE; i++) if (mem[i] == 0) mem[i] = 1;
        if (f->size == 32) s->r[2] = 0;
        else if (f->size == 16) s->r[2] &= 0xffff0000u;
        else s->r[0] &= 0xffff00ffu;
        if (f->limits & LIM_IDIV) s->r[0] &= (f->size == 32) ? 0x7fffffffu : (f->size == 16) ? 0xffff7fffu : 0xffffff7fu;
        if ((s->r[0] & ((f->size == 32) ? 0xffffffffu : (f->size == 16) ? 0xffffu : 0xffu)) == 0) s->r[0] |= 1;
    }
    if (f->limits & LIM_BTMEM) s->r[0] &= 0xff;     /* the bit offset: in the data */
    if (f->limits & LIM_STRING)
    {
        s->r[1] = rnd() & 7;
        s->r[6] = data + 32 + (rnd() % 9);
        s->r[7] = data + 32 + (rnd() % 9);
        if (rnd() & 1) s->eflags |= FDF;
    }
    if (f->limits & LIM_XLAT) { s->r[0] &= 0xffffff3fu; s->r[3] = data; }   /* [ebx + al] in var */
    if (f->limits & LIM_EAXPTR) s->r[0] = data + (rnd() % 64);
    if ((f->limits & LIM_CX8) && !(f->limits & LIM_EAXPTR) && (rnd() & 1))
    {
        /* [var]: equal half the time ([eax]: eax is the address) */
        memcpy(&s->r[0], mem, 4);
        memcpy(&s->r[2], mem + 4, 4);
    }
    if (f->limits & LIM_SHXD16) s->r[1] = (s->r[1] & ~0x1fu) | (rnd() % 17);

    /* x87: the precision control at double (as SR calculates), the exceptions masked */
    s->fcw = 0x27f;
    if (f->limits & LIM_FRC) s->fcw |= (rnd() & 3) << 10;
    for (i = 0; i < 3; i++) s->fin[i] = rnd_double(i ? 0 : f->limits);
    if (f->limits & LIM_FSCALE) s->fin[1] = (double)((int)(rnd() % 61) - 30) + ((rnd() & 1) ? 0.5 : 0.0);
    if (f->limits & LIM_FPREM)
    {
        s->fin[0] = (((double)rnd() / 4294967296.0) * 2.0 - 1.0) * 1000.0;
        s->fin[1] = (0.5 + ((double)rnd() / 4294967296.0) * 100.0) * ((rnd() & 1) ? -1.0 : 1.0);
    }
    if (f->fpu) put_fmem(f->fmem, mem + 64);
    memset(s->fsave, 0, sizeof(s->fsave));
}

/* x87: the same value: NaN as NaN, an approximation (FPU_TRANS) to 1e-12 */
static int same_double(double a, double b, int trans)
{
    if (isnan(a) || isnan(b)) return isnan(a) && isnan(b);
    if (a == b) return signbit(a) == signbit(b);
    if (trans && !isinf(a) && !isinf(b)) return fabs(a - b) <= 1e-12 * fabs(a) || fabs(a - b) < 1e-15;
    return 0;
}

static double ext_to_double(const uint8_t *p)
{
    long double x = 0;
    memcpy(&x, p, 10);
    return (double)x;
}

/* x87: TOP, the registers the CPU has in use, the control word and the condition bits;
   print: report the difference */
static int fpu_differs(const struct exec_form *f, const struct exec_state *in, const struct exec_state *ref,
                       const _cpu *cpu, const uint8_t *mem, const uint8_t *ref_xs, const uint8_t *sr_xs, int print)
{
    uint16_t ref_sw = (uint16_t)(ref->fsave[4] | (ref->fsave[5] << 8));
    uint16_t ref_tag = (uint16_t)(ref->fsave[8] | (ref->fsave[9] << 8));
    unsigned int top = (ref_sw >> 11) & 7, i;
    uint16_t sw_mask = (uint16_t)(0x3800 | f->fcond);
    uint16_t ref_fsw = (uint16_t)(ref_xs[0] | (ref_xs[1] << 8)), sr_fsw = (uint16_t)(sr_xs[0] | (sr_xs[1] << 8));
    uint16_t ref_fcw = (uint16_t)(ref_xs[2] | (ref_xs[3] << 8)), sr_fcw = (uint16_t)(sr_xs[2] | (sr_xs[3] << 8));
    int bad = 0;

    if (print)
    {
        printf("  st in: %.17g %.17g %.17g, fcw %03x, fvar", in->fin[0], in->fin[1], in->fin[2], in->fcw);
        for (i = 0; i < 10; i++) printf(" %02x", mem[64 + i]);
        printf("\n");
    }
    if (cpu->_st_top != top)
    {
        bad = 1;
        if (print) printf("  top: cpu %u sr %u\n", top, cpu->_st_top);
    }
    if ((ref_fsw ^ sr_fsw) & sw_mask)
    {
        bad = 1;
        if (print) printf("  fnstsw (of %04x): cpu %04x sr %04x\n", sw_mask, ref_fsw & sw_mask, sr_fsw & sw_mask);
    }
    if ((ref_fcw ^ sr_fcw) & 0x1f3f)
    {
        bad = 1;
        if (print) printf("  fnstcw: cpu %04x sr %04x\n", ref_fcw, sr_fcw);
    }
    if (cpu->_st_top == top)
    {
        for (i = 0; i < 8; i++)
        {
            unsigned int phys = (top + i) & 7;
            double a, b;
            if (((ref_tag >> (2 * phys)) & 3) == 3) continue;     /* empty */
            a = ext_to_double(ref->fsave + 28 + 10 * i);
            b = cpu->_st[phys];
            if (!same_double(a, b, f->fpu & FPU_TRANS))
            {
                bad = 1;
                if (print) printf("  st%u: cpu %.17g sr %.17g\n", i, a, b);
            }
        }
    }
    return bad;
}

static const char *const regnames[8] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };

int main(int argc, char **argv)
{
    int iterations = (argc > 1) ? atoi(argv[1]) : 2000;
    unsigned int seed = (argc > 2) ? (unsigned int)atoi(argv[2]) : 1;
    int index, failed = 0;
    static _cpu cpu;

    rng_state = 0x9e3779b97f4a7c15ull ^ seed;

    for (index = 0; index < NFORMS; index++)
    {
        const struct exec_form *f = &exec_forms[index];
        int it, reported = 0;

        for (it = 0; it < iterations && reported < 3; it++)
        {
            struct exec_state in, ref;
            unsigned char mem[DATA_SIZE], ref_mem[DATA_SIZE], ref_xs[4];
            uint32_t flags, diff_flags;
            int bad = 0, r;

            setup(f, &in, mem);

            /* the CPU */
            ref = in;
            memcpy(_data, mem, DATA_SIZE);
            memset(_data + XS, 0, 4);
            f->ref(&ref);
            memcpy(ref_mem, _data, DATA_SIZE);
            memcpy(ref_xs, _data + XS, 4);

            /* the translation */
            memcpy(_data, mem, DATA_SIZE);
            memset(&cpu, 0, sizeof(cpu));
            cpu._eax = in.r[0]; cpu._ecx = in.r[1]; cpu._edx = in.r[2]; cpu._ebx = in.r[3];
            cpu._ebp = in.r[5]; cpu._esi = in.r[6]; cpu._edi = in.r[7];
            cpu._eflags = in.eflags;
            cpu._st_cw = 0x37f;
            memset(_data + XS, 0, 4);
            if (f->fpu)
            {
                cpu._st_cw = in.fcw;
                cpu._st_top = 5;
                cpu._st[5] = in.fin[0];
                cpu._st[6] = in.fin[1];
                cpu._st[7] = in.fin[2];
            }
            guest_stack[1000] = exec_exit_address();
            cpu._esp = (uint32_t)(uintptr_t)&guest_stack[1000];
            exec_call(&cpu, index);

            flags = (f->shift >= 0) ? shift_flags(f, in.r[1]) : f->flags;
            diff_flags = (ref.eflags ^ cpu._eflags) & flags;
            if (diff_flags) bad = 1;
            {
                uint32_t got[8] = { cpu._eax, cpu._ecx, cpu._edx, cpu._ebx, 0, cpu._ebp, cpu._esi, cpu._edi };
                const uint32_t *rd;
                /* a setcc of a flag the form leaves undefined: its byte is undefined too */
                for (rd = f->readers; *rd; rd++)
                {
                    if (!((*rd >> 8) & flags))
                    {
                        int reg = (*rd >> 4) & 0xf, sh = (*rd & 0xf) * 8;
                        got[reg] = (got[reg] & ~(0xffu << sh)) | (ref.r[reg] & (0xffu << sh));
                    }
                }
                for (r = 0; r < 8; r++)
                {
                    if (r == 4) continue;
                    /* bsf, bsr of 0: the destination is undefined */
                    if ((f->flags == (FZF | FDF)) && (ref.eflags & FZF) && r == 0) continue;
                    if (got[r] != ref.r[r]) bad = 1;
                }
                if (memcmp(ref_mem, _data, DATA_SIZE) != 0) bad = 1;
                if (cpu._esp != (uint32_t)(uintptr_t)&guest_stack[1001]) bad = 1;
                if (f->fpu && fpu_differs(f, &in, &ref, &cpu, mem, ref_xs, _data + XS, 0)) bad = 1;

                if (bad)
                {
                    if (!reported) { failed++; printf("FAIL %d: %s\n", index, f->text); }
                    reported++;
                    printf("  in: ");
                    for (r = 0; r < 8; r++) if (r != 4) printf("%s=%08x ", regnames[r], in.r[r]);
                    printf("fl=%03x\n", in.eflags & 0xfff);
                    for (r = 0; r < 8; r++)
                        if (r != 4 && got[r] != ref.r[r]) printf("  %s: cpu %08x sr %08x\n", regnames[r], ref.r[r], got[r]);
                    if (diff_flags) printf("  flags (of %03x): cpu %03x sr %03x\n", flags, ref.eflags & flags, cpu._eflags & flags);
                    if (memcmp(ref_mem, _data, DATA_SIZE) != 0)
                    {
                        for (r = 0; r < DATA_SIZE; r++)
                            if (ref_mem[r] != _data[r]) printf("  mem[%d]: cpu %02x sr %02x\n", r, ref_mem[r], _data[r]);
                    }
                    if (cpu._esp != (uint32_t)(uintptr_t)&guest_stack[1001]) printf("  esp: %08x\n", cpu._esp);
                    if (f->fpu) fpu_differs(f, &in, &ref, &cpu, mem, ref_xs, _data + XS, 1);
                }
            }
        }
    }
    printf("forms %d, iterations %d, failed %d\n", NFORMS, iterations, failed);
    return failed ? 1 : 0;
}
