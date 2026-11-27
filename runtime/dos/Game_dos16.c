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

/* A real-mode program (an MZ with 16-bit code, SR's frontends/mz), for a game
 * that says GAME_DOS_REAL16 in Game_hooks.h (with GAME_DOS_REAL16_EXE, the
 * program's file, and GAME_DOS_REAL16_SEGMENT, the segment SR loaded it at):
 * what the translated code calls (SR's core/SR_full_llasm_real16.inc) and the
 * DOS and BIOS it sees.
 *
 * The memory is the low megabyte of the guest window: a DOS address, segment
 * << 4 plus offset, is the guest address (Game_dosmem.h).  The interrupt
 * vectors are at 0, the BIOS data at 400h, the PSP at 1000h with the
 * environment behind it, the program at GAME_DOS_REAL16_SEGMENT, loaded and
 * relocated as DOS does.  The translated code keeps the bases of CS, DS, ES
 * and SS in x86_cs, x86_ds, x86_es, x86_ss; SP is the esp register.
 *
 * A vector the program has not set points at F000:E000 + n, the BIOS: an
 * `int n` there is the runtime's service (Game_DosDispatch, with the DOS
 * functions that take a pointer turned to real mode here), a far call or a
 * return there is the BIOS handler's iret.  A vector the program set
 * (INT 21h AH=25h) points at its code: `int n` and the hardware interrupts
 * run it.  A procedure the host calls returns to 0000:0000, which is the
 * way back to the host. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Game_defs.h"
#include "Game_memory.h"
#include "Game_vars.h"
#include "Game_vfs.h"
#include "Game_hooks.h"

#ifdef GAME_DOS_REAL16

#include "Game_dos16.h"
#include "Game_dosint.h"
#include "Game_dosmem.h"
#include "Game_dosfile.h"
#include "Game_doskbd.h"
#include "Game_doscd.h"
#include "Game_dosifgm.h"
#include "llasm_cpu.h"
#undef eax
#undef ebx
#undef ecx
#undef edx
#undef esi
#undef edi
#undef ebp
#undef esp
#undef eflags

extern "C" void CCALL c_RunProcECX(CPU);
extern "C" void CCALL Game_ExitMain_Asm(int32_t status);
extern "C" _cpu *x86_initialize_cpu(void);
extern "C" uint32_t X86_InterruptFlag;
extern "C" uint32_t CCALL X86_InPortProcedure(uint16_t port, uint32_t size);
extern "C" void CCALL X86_OutPortProcedure(uint16_t port, uint32_t size, uint32_t value);
/* SR's table of the translated code: linear address, procedure; by address,
 * ended by 0xffffffff */
extern "C" const uint32_t real16_targets[];

extern "C" {
uint32_t x86_cs, x86_ds, x86_es, x86_ss;
}

#define BIOS_SEGMENT 0xf000u
#define BIOS_VECTOR_OFFSET 0xe000u
#define PSP_SEGMENT (DOS_PSP_ADDRESS >> 4)
#define TOP_SEGMENT (DOS_MEMORY_END >> 4)
/* the guest memory a real-mode program reaches: the megabyte and the 64 KiB
 * above it (FFFF:FFFF) */
#define REAL_MEMORY_END 0x110000u

#define FLAG_CF 0x0001u
#define FLAG_PF 0x0004u
#define FLAG_AF 0x0010u
#define FLAG_ZF 0x0040u
#define FLAG_SF 0x0080u
#define FLAG_DF 0x0400u
#define FLAG_OF 0x0800u

static int trace16(void)
{
    static int enabled = -1;
    if (enabled < 0) enabled = getenv(GAME_ENV("TRACE_REAL16")) != NULL;
    return enabled;
}

static inline uint8_t *mem(uint32_t linear)
{
    return (uint8_t *)GAME_GUEST32_TO_PTR(linear & 0x1fffffu);
}

static inline uint16_t rd16(uint32_t linear)
{
    uint16_t value;
    memcpy(&value, mem(linear), 2);
    return value;
}

static inline void wr16(uint32_t linear, uint16_t value)
{
    memcpy(mem(linear), &value, 2);
}

/* ---- the code: linear address -> translated procedure ---- */

static size_t target_count;

static uint32_t lookup(uint32_t linear)
{
    size_t low = 0, high;

    if (target_count == 0) while (real16_targets[2 * target_count] != 0xffffffffu) target_count++;
    high = target_count;
    while (low < high) {
        const size_t middle = (low + high) / 2;
        if (real16_targets[2 * middle] < linear) low = middle + 1;
        else high = middle;
    }
    return (low < target_count && real16_targets[2 * low] == linear) ? real16_targets[2 * low + 1] : 0;
}

static uint16_t pop16(_cpu *cpu)
{
    const uint16_t value = rd16(x86_ss + (cpu->_esp & 0xffffu));
    cpu->_esp = (cpu->_esp + 2) & 0xffffu;
    return value;
}

static void push16(_cpu *cpu, uint16_t value)
{
    cpu->_esp = (cpu->_esp - 2) & 0xffffu;
    wr16(x86_ss + cpu->_esp, value);
}

/* The procedure of the code at a linear address (a return, a far pointer, a
 * jump through memory).  0000:0000 is the way back to the host (SR's
 * real16_host_return, the first of the table); the BIOS segment is the BIOS
 * handler of a vector, which returns at once (iret). */
/* the last targets, for the message of a miss */
#define RECENT 16
static uint32_t recent[RECENT], recent_sp[RECENT];
static unsigned int recent_at;

static void report_miss(_cpu *cpu, uint32_t linear)
{
    static uint32_t seen[32];
    static unsigned int seen_count;
    const char *dump = getenv(GAME_ENV("DUMP_FILE"));

    /* one report for an address: a miss in a loop would flood the log */
    for (unsigned int index = 0; index < seen_count; index++) if (seen[index] == linear) return;
    if (seen_count < sizeof(seen) / sizeof(seen[0])) seen[seen_count++] = linear;

    if (dump != NULL && *dump != 0) {
        /* the whole low megabyte, for looking at code the program makes */
        FILE *file = fopen(dump, "wb");
        if (file != NULL) {
            fwrite((const void *)(uintptr_t)GAME_GUEST32_TO_PTR(0), 1, REAL_MEMORY_END, file);
            fclose(file);
            fprintf(stderr, GAME_NAME ": guest memory in %s\n", dump);
        }
    }
    fprintf(stderr, GAME_NAME ": no translated code at %05X; "
            "an entry of the program's SR input is missing (code_entry_points.sci)\n", linear);
    fprintf(stderr, "  ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x bp=%04x sp=%04x ds=%04x es=%04x ss=%04x\n",
            cpu->_eax & 0xffffu, cpu->_ebx & 0xffffu, cpu->_ecx & 0xffffu, cpu->_edx & 0xffffu, cpu->_esi & 0xffffu,
            cpu->_edi & 0xffffu, cpu->_ebp & 0xffffu, cpu->_esp & 0xffffu, x86_ds >> 4, x86_es >> 4, x86_ss >> 4);
    fprintf(stderr, "  stack from sp-8:");
    for (unsigned int index = 0; index < 12; index++) fprintf(stderr, " %04x", rd16(x86_ss + ((cpu->_esp - 8 + 2 * index) & 0xffffu)));
    fprintf(stderr, "\n  last targets (sp):");
    for (unsigned int index = 0; index < RECENT; index++) fprintf(stderr, " %05X(%04x)", recent[(recent_at + index) % RECENT], recent_sp[(recent_at + index) % RECENT]);
    fprintf(stderr, "\n");
}

extern "C" uint32_t CCALL x86_dispatch16(CPU, uint32_t linear)
{
    for (;;) {
        recent[recent_at] = linear;
        recent_sp[recent_at] = cpu->_esp & 0xffffu;
        recent_at = (recent_at + 1) % RECENT;
        if ((linear >> 4) >= BIOS_SEGMENT && linear < 0x100000u) {
            const uint16_t ip = pop16(cpu);
            const uint16_t cs = pop16(cpu);
            const uint16_t flags = pop16(cpu);
            cpu->_eflags = (cpu->_eflags & ~0x0dd5u) | (flags & 0x0dd5u);
            x86_cs = (uint32_t)cs << 4;
            linear = x86_cs + ip;
            continue;
        }
        const uint32_t proc = lookup(linear);
        if (proc != 0) return proc;
        report_miss(cpu, linear);
        if (getenv(GAME_ENV("MISS_FATAL")) != NULL) {
            Game_ExitMain_Asm(255);
            return 0;
        }
        /* Not translated code: end this guest call here, as a return to
         * 0000:0000 does.  run_handler and run_guest restore the CPU state
         * they saved, so an interrupt or a callback this happens in is dropped
         * and the code it interrupted goes on. */
        return lookup(0);
    }
}

/* ---- the string instructions ---- */

static void set_sub_flags(_cpu *cpu, uint32_t a, uint32_t b, unsigned int size)
{
    const uint32_t mask = size == 1 ? 0xffu : (size == 2 ? 0xffffu : 0xffffffffu);
    const uint32_t sign = size == 1 ? 0x80u : (size == 2 ? 0x8000u : 0x80000000u);
    const uint32_t result = (a - b) & mask;
    uint32_t flags = 0, parity = result & 0xffu;

    a &= mask;
    b &= mask;
    if (b > a) flags |= FLAG_CF;
    if (result == 0) flags |= FLAG_ZF;
    if (result & sign) flags |= FLAG_SF;
    if (((a ^ b) & (a ^ result)) & sign) flags |= FLAG_OF;
    if (((a ^ b ^ result) & 0x10u) != 0) flags |= FLAG_AF;
    parity ^= parity >> 4;
    parity ^= parity >> 2;
    parity ^= parity >> 1;
    if ((parity & 1u) == 0) flags |= FLAG_PF;
    cpu->_eflags = (cpu->_eflags & ~(FLAG_CF | FLAG_PF | FLAG_AF | FLAG_ZF | FLAG_SF | FLAG_OF)) | flags;
}

static uint32_t read_size(uint32_t linear, unsigned int size)
{
    uint32_t value = 0;
    memcpy(&value, mem(linear), size);
    return value;
}

static void write_size(uint32_t linear, uint32_t value, unsigned int size)
{
    memcpy(mem(linear), &value, size);
}

/* kind: SR's SR_STRING16_* | size << 4 | rep << 8 (1 rep/repe, 2 repne) |
 * segment of DS:SI << 12 (0 DS, 1 ES, 2 CS, 3 SS) */
extern "C" void CCALL x86_string16(CPU, uint32_t kind)
{
    const unsigned int op = kind & 0xfu, size = (kind >> 4) & 0xfu, rep = (kind >> 8) & 0xfu;
    uint32_t source_base;
    const int step = (cpu->_eflags & FLAG_DF) ? -(int)size : (int)size;
    const uint32_t mask = size == 1 ? 0xffu : (size == 2 ? 0xffffu : 0xffffffffu);

    switch ((kind >> 12) & 0xfu) {
    case 1: source_base = x86_es; break;
    case 2: source_base = x86_cs; break;
    case 3: source_base = x86_ss; break;
    default: source_base = x86_ds; break;
    }

    for (;;) {
        uint16_t si = (uint16_t)cpu->_esi, di = (uint16_t)cpu->_edi;
        if (rep != 0 && (cpu->_ecx & 0xffffu) == 0) break;

        switch (op) {
        case 0: /* movs */
            write_size(x86_es + di, read_size(source_base + si, size), size);
            si += step; di += step;
            break;
        case 1: /* stos */
            write_size(x86_es + di, cpu->_eax & mask, size);
            di += step;
            break;
        case 2: /* lods */
            if (size == 4) cpu->_eax = read_size(source_base + si, 4);
            else cpu->_eax = (cpu->_eax & ~mask) | read_size(source_base + si, size);
            si += step;
            break;
        case 3: /* scas */
            set_sub_flags(cpu, cpu->_eax, read_size(x86_es + di, size), size);
            di += step;
            break;
        case 4: /* cmps */
            set_sub_flags(cpu, read_size(source_base + si, size), read_size(x86_es + di, size), size);
            si += step; di += step;
            break;
        case 5: /* ins */
            write_size(x86_es + di, X86_InPortProcedure((uint16_t)cpu->_edx, size), size);
            di += step;
            break;
        default: /* outs */
            X86_OutPortProcedure((uint16_t)cpu->_edx, size, read_size(source_base + si, size));
            si += step;
            break;
        }
        cpu->_esi = (cpu->_esi & 0xffff0000u) | si;
        cpu->_edi = (cpu->_edi & 0xffff0000u) | di;

        if (rep == 0) break;
        cpu->_ecx = (cpu->_ecx & 0xffff0000u) | ((cpu->_ecx - 1) & 0xffffu);
        if (op == 3 || op == 4) {
            if (rep == 1 && !(cpu->_eflags & FLAG_ZF)) break;
            if (rep == 2 && (cpu->_eflags & FLAG_ZF)) break;
        }
    }
}

/* daa, das, aaa, aas (kind 0-3), as the 80286 does them */
extern "C" void CCALL x86_bcd16(CPU, uint32_t kind)
{
    uint32_t al = cpu->_eax & 0xffu, ah = (cpu->_eax >> 8) & 0xffu, flags = cpu->_eflags;
    const uint32_t old_al = al, old_cf = flags & FLAG_CF;
    uint32_t cf = 0, af = 0;

    if (kind <= 1) {
        if ((al & 0x0fu) > 9 || (flags & FLAG_AF)) {
            al = (kind == 0 ? al + 6 : al - 6) & 0xffu;
            af = FLAG_AF;
            cf = old_cf || (kind == 0 ? old_al > 0xf9u : old_al < 6) ? FLAG_CF : 0;
        }
        if (old_al > 0x99u || old_cf) {
            al = (kind == 0 ? al + 0x60 : al - 0x60) & 0xffu;
            cf = FLAG_CF;
        }
    } else {
        if ((al & 0x0fu) > 9 || (flags & FLAG_AF)) {
            if (kind == 2) { al += 6; ah++; } else { al -= 6; ah--; }
            af = cf = FLAG_AF | FLAG_CF;
            cf = FLAG_CF;
        }
        al &= 0x0fu;
        ah &= 0xffu;
    }
    {
        uint32_t parity = al;
        parity ^= parity >> 4; parity ^= parity >> 2; parity ^= parity >> 1;
        flags &= ~(FLAG_CF | FLAG_PF | FLAG_AF | FLAG_ZF | FLAG_SF | FLAG_OF);
        flags |= cf | af | ((parity & 1u) ? 0 : FLAG_PF) | (al == 0 ? FLAG_ZF : 0) | ((al & 0x80u) ? FLAG_SF : 0);
    }
    cpu->_eflags = flags;
    cpu->_eax = (cpu->_eax & 0xffff0000u) | (ah << 8) | al;
}

/* ---- running the program's code from the host ---- */

/* Runs the translated procedure proc through the llasm glue (c_RunProcECX).
 * The glue's wrapper pushes a return address the 32-bit way, 4 bytes at the
 * flat address esp - 4, and leaves esp 4 lower: here esp is SP, so those 4
 * bytes of the low memory are kept and SP is 4 higher for it.  The code
 * returns to 0000:0000 (real16_host_return). */
static void run_proc(_cpu *cpu, uint32_t proc)
{
    uint8_t kept[4];
    const uint32_t sp = cpu->_esp & 0xffffu;

    memcpy(kept, mem(sp), 4);
    cpu->_esp = sp + 4;
    cpu->_ecx = proc;
    c_RunProcECX(cpu);
    memcpy(mem(sp), kept, 4);
}

static int isr_running;

/* Runs the code at the linear address as an interrupt handler: FLAGS, CS and
 * IP (0000:0000, back to the host) on the program's stack.  The state of the
 * code it interrupts is kept. */
static uint32_t vector_linear(uint8_t vector);

static int run_handler(uint8_t vector)
{
    const uint32_t linear = vector_linear(vector);
    _cpu *cpu = x86_initialize_cpu();
    const _cpu saved = *cpu;
    const uint32_t saved_cs = x86_cs, saved_ds = x86_ds, saved_es = x86_es, saved_ss = x86_ss, saved_flag = X86_InterruptFlag;
    uint32_t proc;

    push16(cpu, (uint16_t)(cpu->_eflags | 0x0202u));
    push16(cpu, 0);
    push16(cpu, 0);
    x86_cs = (uint32_t)rd16(vector * 4u + 2) << 4;
    proc = x86_dispatch16(cpu, linear);
    if (proc != 0) {
        isr_running++;
        X86_InterruptFlag = 0;
        run_proc(cpu, proc);
        isr_running--;
    }
    *cpu = saved;
    x86_cs = saved_cs; x86_ds = saved_ds; x86_es = saved_es; x86_ss = saved_ss;
    X86_InterruptFlag = saved_flag;
    return proc != 0;
}

static uint32_t vector_linear(uint8_t vector)
{
    return ((uint32_t)rd16(vector * 4u + 2) << 4) + rd16(vector * 4u);
}

static int vector_is_bios(uint8_t vector)
{
    return rd16(vector * 4u + 2) == BIOS_SEGMENT;
}

int Game_Dos16IsrRunning(void)
{
    return isr_running;
}

int Game_Dos16CallInterrupt(uint8_t vector)
{
    if (vector == 0x08) {
        /* the BIOS's tick: 0040:006C, and its INT 1Ch */
        uint32_t ticks;
        memcpy(&ticks, mem(0x46c), 4);
        ticks++;
        if (ticks >= 0x1800b0u) { ticks = 0; mem(0x470)[0] = 1; }
        memcpy(mem(0x46c), &ticks, 4);
    }
    if (X86_InterruptFlag == 0 || isr_running) return 0;
    if (vector_is_bios(vector)) {
        if (vector == 0x08 && !vector_is_bios(0x1c)) return run_handler(0x1c);
        return 0;
    }
    if (trace16() > 1) fprintf(stderr, "real16: irq vector %02x -> %05X\n", vector, vector_linear(vector));
    return run_handler(vector);
}

/* ---- DOS memory: the program's block from the PSP, and blocks above it ---- */

#define MAX_BLOCKS 64
static struct { uint16_t segment, paragraphs; } blocks[MAX_BLOCKS];
static unsigned int block_count;
/* the end of the PSP's block */
static uint16_t psp_end;

/* the free paragraphs from segment on, up to the next block */
static uint32_t free_from(uint32_t segment)
{
    uint32_t end = TOP_SEGMENT;
    for (unsigned int index = 0; index < block_count; index++)
        if (blocks[index].segment >= segment && blocks[index].segment < end) end = blocks[index].segment;
    return end > segment ? end - segment : 0;
}

static int mem_alloc(Game_DosRegs *regs)
{
    const uint16_t wanted = Game_DosBX(regs);
    uint32_t best = 0, largest = 0;
    uint32_t segment = psp_end;

    /* first fit, from the end of the PSP's block up */
    for (;;) {
        uint32_t room = free_from(segment), next = TOP_SEGMENT;
        if (room > largest) largest = room;
        if (room >= wanted && best == 0) best = segment;
        for (unsigned int index = 0; index < block_count; index++)
            if (blocks[index].segment >= segment && blocks[index].segment < next) next = blocks[index].segment;
        if (next >= TOP_SEGMENT) break;
        for (unsigned int index = 0; index < block_count; index++)
            if (blocks[index].segment == next) { segment = next + blocks[index].paragraphs; break; }
    }
    if (best == 0 || block_count == MAX_BLOCKS) {
        Game_DosSetBX(regs, (uint16_t)(largest > 0xffffu ? 0xffffu : largest));
        Game_DosError(regs, 8);
        return 1;
    }
    blocks[block_count].segment = (uint16_t)best;
    blocks[block_count].paragraphs = wanted;
    block_count++;
    Game_DosSetAX(regs, (uint16_t)best);
    Game_DosSetCarry(regs, 0);
    return 1;
}

static int mem_free(Game_DosRegs *regs, uint16_t segment)
{
    for (unsigned int index = 0; index < block_count; index++) {
        if (blocks[index].segment == segment) {
            blocks[index] = blocks[--block_count];
            Game_DosSetCarry(regs, 0);
            return 1;
        }
    }
    Game_DosError(regs, 9);
    return 1;
}

static int mem_resize(Game_DosRegs *regs, uint16_t segment)
{
    const uint16_t wanted = Game_DosBX(regs);

    if (segment == PSP_SEGMENT) {
        uint32_t room = free_from(PSP_SEGMENT + 1) + 1;
        for (unsigned int index = 0; index < block_count; index++)
            if (blocks[index].segment > PSP_SEGMENT && blocks[index].segment - PSP_SEGMENT < room) room = blocks[index].segment - PSP_SEGMENT;
        if (wanted > room) {
            Game_DosSetBX(regs, (uint16_t)room);
            Game_DosError(regs, 8);
            return 1;
        }
        psp_end = (uint16_t)(PSP_SEGMENT + wanted);
        Game_DosSetCarry(regs, 0);
        return 1;
    }
    for (unsigned int index = 0; index < block_count; index++) {
        if (blocks[index].segment == segment) {
            const uint32_t room = blocks[index].paragraphs + free_from(segment + blocks[index].paragraphs);
            if (wanted > room) {
                Game_DosSetBX(regs, (uint16_t)room);
                Game_DosError(regs, 8);
                return 1;
            }
            blocks[index].paragraphs = wanted;
            Game_DosSetCarry(regs, 0);
            return 1;
        }
    }
    Game_DosError(regs, 9);
    return 1;
}

/* ---- INT 21h: the functions that take or give a segment ---- */

static void *linear_pointer(uint32_t address)
{
    return mem(address);
}

static int dos21(Game_DosRegs *regs, uint16_t ds, uint16_t *es)
{
    const uint8_t function = Game_DosAH(regs);

    switch (function) {
    case 0x09: {
        const char *text = (const char *)mem(((uint32_t)ds << 4) + Game_DosDX(regs));
        for (; *text != '$'; text++) fputc(*text, stdout);
        fflush(stdout);
        Game_DosSetCarry(regs, 0);
        return 1;
    }
    case 0x1a: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x3f: case 0x40:
    case 0x41: case 0x43: case 0x4e: {
        /* DS:DX, a linear address for Game_dosfile.c */
        const uint32_t edx = regs->edx;
        int done;
        regs->edx = ((uint32_t)ds << 4) + Game_DosDX(regs);
        done = Game_DosFileCall(regs, linear_pointer);
        regs->edx = edx;
        return done;
    }
    case 0x2f: {
        /* the DTA, as ES:BX */
        if (!Game_DosFileCall(regs, linear_pointer)) return 0;
        const uint32_t dta = regs->ebx;
        *es = (uint16_t)(dta >> 4);
        regs->ebx = dta & 0xfu;
        return 1;
    }
    case 0x0e:
        /* select the drive: AL = the number of drives */
        Game_DosSetAL(regs, 26);
        return 1;
    case 0x19:
        /* the current drive: C: */
        Game_DosSetAL(regs, 2);
        return 1;
    case 0x25: {
        const uint8_t vector = Game_DosAL(regs);
        if (trace16()) fprintf(stderr, "real16: set vector %02x = %04X:%04X\n", vector, ds, Game_DosDX(regs));
        wr16(vector * 4u, Game_DosDX(regs));
        wr16(vector * 4u + 2, ds);
        return 1;
    }
    case 0x35: {
        const uint8_t vector = Game_DosAL(regs);
        Game_DosSetBX(regs, rd16(vector * 4u));
        *es = rd16(vector * 4u + 2);
        return 1;
    }
    case 0x33:
        /* ctrl-break checking: off */
        if (Game_DosAL(regs) == 0) regs->edx &= 0xffffff00u;
        return 1;
    case 0x47: {
        /* the current directory of the drive, at DS:SI: the root */
        mem(((uint32_t)ds << 4) + (uint16_t)regs->esi)[0] = 0;
        Game_DosSetCarry(regs, 0);
        return 1;
    }
    case 0x48:
        return mem_alloc(regs);
    case 0x49:
        return mem_free(regs, *es);
    case 0x4a:
        return mem_resize(regs, *es);
    case 0x4b: {
        /* no other programs (the sound drivers, the command interpreter); a
         * sample driver of the IFGM kind is the runtime's (Game_dosifgm.c),
         * and every command ends at once */
        const char *program = (const char *)mem(((uint32_t)ds << 4) + Game_DosDX(regs));
        if (trace16()) fprintf(stderr, "real16: exec %s\n", program);
#ifdef GAME_DOS_IFGM
        {
            const uint32_t block = ((uint32_t)*es << 4) + Game_DosBX(regs);
            const uint8_t *tail = mem(((uint32_t)rd16(block + 4) << 4) + rd16(block + 2));
            char text[128];
            const size_t length = tail[0] < sizeof(text) ? tail[0] : sizeof(text) - 1;
            memcpy(text, tail + 1, length);
            text[length] = 0;
            if (Game_DosIfgmExec(program, text)) {
                Game_DosIfgmBlock(mem(((uint32_t)GAME_IFGM_SEGMENT << 4) + GAME_IFGM_OFFSET));
                wr16(GAME_IFGM_VECTOR * 4u, GAME_IFGM_OFFSET);
                wr16(GAME_IFGM_VECTOR * 4u + 2, GAME_IFGM_SEGMENT);
            }
            Game_DosSetCarry(regs, 0);
            return 1;
        }
#else
        Game_DosError(regs, 2);
        return 1;
#endif
    }
    case 0x4c:
        Game_ExitMain_Asm(Game_DosAL(regs));
        return 1;
    case 0x50:
        return 1;
    case 0x51:
    case 0x62:
        Game_DosSetBX(regs, PSP_SEGMENT);
        return 1;
    case 0x58:
        /* the allocation strategy: first fit */
        if (Game_DosAL(regs) == 0) Game_DosSetAX(regs, 0);
        Game_DosSetCarry(regs, 0);
        return 1;
    default:
        return 0;
    }
}

/* ---- INT n ---- */

static void interrupt16(_cpu *cpu, uint8_t number)
{
    Game_DosRegs regs;
    uint16_t ds = (uint16_t)(x86_ds >> 4), es = (uint16_t)(x86_es >> 4);
    int done = 0;

    regs.eax = cpu->_eax; regs.ebx = cpu->_ebx; regs.ecx = cpu->_ecx; regs.edx = cpu->_edx;
    regs.esi = cpu->_esi; regs.edi = cpu->_edi; regs.ebp = cpu->_ebp; regs.ignored_esp = cpu->_esp;
    regs.eflags = cpu->_eflags;

    if (trace16()) fprintf(stderr, "real16: int %02x ax=%04x bx=%04x cx=%04x dx=%04x ds=%04x es=%04x\n",
                           number, Game_DosAX(&regs), Game_DosBX(&regs), Game_DosCX(&regs), Game_DosDX(&regs), ds, es);

    switch (number) {
    case 0x21:
        done = dos21(&regs, ds, &es);
        break;
    case 0x2f:
        done = Game_DosCdCall(&regs, es);
        if (!done) { Game_DosSetAL(&regs, 0); done = 1; }
        break;
    case 0x67:
        /* no EMS */
        regs.eax = (regs.eax & 0xffff00ffu) | 0x8400u;
        done = 1;
        break;
    case 0x11:
        /* the equipment list: a VGA in colour, a floppy, no FPU */
        Game_DosSetAX(&regs, 0x0021);
        done = 1;
        break;
    case 0x12:
        Game_DosSetAX(&regs, 640);
        done = 1;
        break;
#ifdef GAME_DOS_IFGM
    case GAME_IFGM_VECTOR:
        /* the sample driver (Game_dosifgm.c), set by INT 21h AH=4Bh */
        Game_DosIfgmCall(&regs, mem(((uint32_t)es << 4) + (uint16_t)regs.esi));
        done = 1;
        break;
#endif
    case 0x1a:
        if (Game_DosAH(&regs) == 0x00) {
            uint32_t ticks;
            memcpy(&ticks, mem(0x46c), 4);
            Game_DosSetCX(&regs, (uint16_t)(ticks >> 16));
            Game_DosSetDX(&regs, (uint16_t)ticks);
            regs.eax &= 0xffffff00u;
            done = 1;
        }
        break;
    default:
        break;
    }
    if (!done) {
        /* INT 10h AX=1002h/1012h/1017h take their table at ES:DX */
        Game_DosIntSetRealModeEs(es);
        Game_DosDispatch(number, &regs);
        Game_DosIntSetRealModeEs(-1);
    }

    if (trace16()) fprintf(stderr, "real16:   -> ax=%04x bx=%04x cx=%04x dx=%04x es=%04x cf=%u\n",
                           Game_DosAX(&regs), Game_DosBX(&regs), Game_DosCX(&regs), Game_DosDX(&regs), es, regs.eflags & FLAG_CF);

    cpu->_eax = regs.eax; cpu->_ebx = regs.ebx; cpu->_ecx = regs.ecx; cpu->_edx = regs.edx;
    cpu->_esi = regs.esi; cpu->_edi = regs.edi; cpu->_ebp = regs.ebp;
    cpu->_eflags = (cpu->_eflags & ~(FLAG_CF | FLAG_ZF)) | (regs.eflags & (FLAG_CF | FLAG_ZF));
    x86_es = (uint32_t)es << 4;
}

/* `int n` of the translated code (SR: call x86_int16 $, n) */
extern "C" void CCALL x86_int16(CPU, uint32_t number)
{
    number &= 0xffu;
    if (!vector_is_bios((uint8_t)number)) {
        /* the program's own handler: a nested run, as the CPU would push
         * the flags and the return address */
        const _cpu saved = *cpu;
        const uint32_t saved_cs = x86_cs, saved_ds = x86_ds, saved_es = x86_es;
        uint32_t proc;
        push16(cpu, (uint16_t)(cpu->_eflags | 0x0002u));
        push16(cpu, 0);
        push16(cpu, 0);
        x86_cs = (uint32_t)rd16(number * 4u + 2) << 4;
        proc = x86_dispatch16(cpu, vector_linear((uint8_t)number));
        if (proc != 0) {
            /* the handler's registers and flags are its results; its iret
             * popped what was pushed (and set CS to 0000, the host's) */
            run_proc(cpu, proc);
            x86_cs = saved_cs;
            return;
        }
        *cpu = saved;
        x86_cs = saved_cs; x86_ds = saved_ds; x86_es = saved_es;
    }
    interrupt16(cpu, (uint8_t)number);
}

/* ---- the start ---- */

uint32_t Game_Dos16Start(void *cpu_pointer)
{
    _cpu *cpu = (_cpu *)cpu_pointer;
    char path[1024];
    FILE *file;
    long size;
    uint8_t *data;
    uint32_t header, image, relocs, count, base = GAME_DOS_REAL16_SEGMENT;

    if (commit_guest_low(REAL_MEMORY_END) != 0) {
        fprintf(stderr, GAME_NAME ": no guest memory for the real-mode megabyte\n");
        return 0;
    }
    file = NULL;
    if (Game_DataRoot() != NULL && snprintf(path, sizeof(path), "%s/%s", Game_DataRoot(), GAME_DOS_REAL16_EXE) < (int)sizeof(path))
        file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, GAME_NAME ": cannot open %s\n", GAME_DOS_REAL16_EXE);
        return 0;
    }
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    data = (uint8_t *)malloc(size > 0 ? size : 1);
    if (data == NULL || size < 0x1c || fread(data, 1, size, file) != (size_t)size) {
        fclose(file);
        free(data);
        fprintf(stderr, GAME_NAME ": cannot read %s\n", GAME_DOS_REAL16_EXE);
        return 0;
    }
    fclose(file);

#define W(o) ((uint32_t)data[o] | ((uint32_t)data[(o) + 1] << 8))
    header = W(8) * 16u;
    image = W(4) * 512u - (W(2) != 0 ? 512u - W(2) : 0) - header;
    relocs = W(0x18);
    count = W(6);
    if (header + image > (uint32_t)size || (base << 4) + image > DOS_MEMORY_END) {
        free(data);
        fprintf(stderr, GAME_NAME ": %s is not the program SR translated\n", GAME_DOS_REAL16_EXE);
        return 0;
    }

    /* the interrupt vectors: the BIOS's; the BIOS data; the program */
    for (unsigned int vector = 0; vector < 256; vector++) {
        wr16(vector * 4u, (uint16_t)(BIOS_VECTOR_OFFSET + vector));
        wr16(vector * 4u + 2, BIOS_SEGMENT);
    }
    memset(mem(0x400), 0, 0x100);
    wr16(0x410, 0x0021);        /* equipment */
    wr16(0x413, 640);           /* memory in KiB */
    mem(0x449)[0] = 3;          /* video mode */
    wr16(0x44a, 80);            /* columns */
    mem(0x484)[0] = 24;         /* rows - 1 */
    memcpy(mem(base << 4), data + header, image);
    for (uint32_t index = 0; index < count; index++) {
        const uint32_t site = (base << 4) + (W(relocs + 4 * index + 2) << 4) + W(relocs + 4 * index);
        wr16(site, (uint16_t)(rd16(site) + base));
    }

    /* DS = ES = the PSP; SS:SP; the PSP's block is all the memory */
    x86_ds = x86_es = DOS_PSP_ADDRESS;
    x86_ss = ((W(0x0e) + base) & 0xffffu) << 4;
    x86_cs = ((W(0x16) + base) & 0xffffu) << 4;
    /* the wrapper of the entry (c_start_) takes 4 from esp (run_proc) */
    cpu->_esp = W(0x10) + 4;
    psp_end = TOP_SEGMENT;
    block_count = 0;
#undef W
    free(data);

    if (trace16()) fprintf(stderr, "real16: %s at %04X:0000, %u relocations, SS:SP %04X:%04X\n",
                           GAME_DOS_REAL16_EXE, base, count, x86_ss >> 4, cpu->_esp - 4);
    return cpu->_esp;
}

#endif
