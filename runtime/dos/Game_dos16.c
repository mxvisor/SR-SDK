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
#include "Game_dosmasi.h"
#include "Game_dosvga.h"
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
/* the bases of the segment registers; of an NE, the selectors in them too
 * (SR's frontends/ne: a load of a segment register is x86_segment16), and
 * with real_mode_unreal the values x86_segment_unreal16 loaded */
uint32_t x86_cs, x86_ds, x86_es, x86_ss, x86_fs, x86_gs;
uint32_t x86_cs_sel, x86_ds_sel, x86_es_sel, x86_ss_sel, x86_fs_sel, x86_gs_sel;
}

#ifdef GAME_DOS_NE16
/* SR's tables of an NE (seg_real16_ne.llinc): the header (the image: the
 * bytes of each segment in the file, one after another; then
 * CS, IP, SS, SP, the selector of the automatic data, the count of the
 * descriptors, the first index the runtime's own selectors take), the
 * descriptors (selector, kind, base, limit, extra: 16 bytes each) and the
 * names of the modules the program imports from */
extern "C" const uint8_t real16_ne_header[];
extern "C" const uint8_t real16_ne_ldt[];
extern "C" const char real16_ne_names[];
#ifndef GAME_DOS_NE16_MEMORY
/* the guest memory of a protected-mode program: the megabyte of DOS, then
 * its segments (SR's ne_load_base) and the blocks it allocates; at most
 * GAME_GUEST_LOW_MEMORY() of Game_hooks.h */
#define GAME_DOS_NE16_MEMORY (16u * 1024u * 1024u)
#endif
#endif

#define BIOS_SEGMENT 0xf000u
#define BIOS_VECTOR_OFFSET 0xe000u
#define PSP_SEGMENT (DOS_PSP_ADDRESS >> 4)
#define TOP_SEGMENT (DOS_MEMORY_END >> 4)
/* the guest memory a real-mode program reaches: the megabyte and the 64 KiB
 * above it (FFFF:FFFF) */
#define REAL_MEMORY_END 0x110000u
#ifndef GAME_DOS_REAL16_MEMORY
/* the guest memory of a real-mode program: REAL_MEMORY_END, or more for one in
 * the unreal mode (SR.cfg real_mode_unreal), which reaches beyond the megabyte
 * with 32-bit addresses; at most GAME_GUEST_LOW_MEMORY() of Game_hooks.h */
#define GAME_DOS_REAL16_MEMORY REAL_MEMORY_END
#endif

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
#ifdef GAME_DOS_NE16
    return (uint8_t *)GAME_GUEST32_TO_PTR(linear);
#else
    return (uint8_t *)GAME_GUEST32_TO_PTR(linear < GAME_DOS_REAL16_MEMORY ? linear : (linear & 0x1fffffu));
#endif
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

/* ---- an NE: the descriptors of its selectors ---- */

#ifdef GAME_DOS_NE16
/* the kinds of SR's descriptors (and of the runtime's) */
#define NE_KIND_SEGMENT 0
#define NE_KIND_CONSTANT 1
#define NE_KIND_THUNK 2
#define NE_KIND_DATA 0x100
#define NE_SELECTORS 8192
/* the thunks of the imported modules: base 0xFF000000 + module << 16, the
 * offset is the ordinal (SR_ne_is_import) */
#define NE_THUNK_BASE 0xff000000u

static struct ne_descriptor {
    uint32_t base, limit;
    uint16_t kind;
    uint8_t present;
} ne_ldt[NE_SELECTORS];

static inline uint32_t ne_u16(const uint8_t *data) { return (uint32_t)data[0] | ((uint32_t)data[1] << 8); }
static inline uint32_t ne_u32(const uint8_t *data) { return ne_u16(data) | (ne_u16(data + 2) << 16); }

static const char *ne_module_name(unsigned int module)
{
    const char *name = real16_ne_names;
    for (; module != 0 && *name != 0; module--) name += strlen(name) + 1;
    return *name != 0 ? name : "?";
}

/* The selectors of the runtime, from ne_dynamic up: the PSP, the handlers of
 * the vectors the program did not set (BIOS_INDEX: base NE_BIOS_BASE, the
 * offset is the vector; an iret), the environment; then what the program
 * allocates.  The linear memory of the blocks is above SR's segments. */
#define NE_BIOS_BASE 0xfe000000u
#define NE_PSP_INDEX (ne_dynamic)
#define NE_BIOS_INDEX (ne_dynamic + 1)
#define NE_ENV_INDEX (ne_dynamic + 2)
#define NE_SELECTOR(index) ((uint16_t)(((index) << 3) | 7u))

static uint32_t ne_dynamic;
static uint32_t ne_heap_base;

/* the blocks of linear memory (by base), each with the selectors that map
 * it: one per 64 KiB, __AHINCR (8) apart */
#define NE_MAX_BLOCKS 4096
static struct ne_block { uint32_t base, size; uint16_t index, tiles; } ne_blocks[NE_MAX_BLOCKS];
static unsigned int ne_block_count;

/* the blocks of DOS memory (GlobalDosAlloc, DPMI 0100h): selector, segment */
#define NE_MAX_DOS 64
static struct { uint16_t index, segment; } ne_dos[NE_MAX_DOS];
static unsigned int ne_dos_count;

/* the vectors of protected mode (INT 21h AH=25h, DPMI 0205h) and the
 * exception handlers (DPMI 0203h, kept, never called): selector, offset */
static struct { uint16_t selector, offset; } ne_vectors[256], ne_exceptions[32];

/* the DTA as the program gave it (INT 21h AH=1Ah) */
static uint16_t ne_dta_selector, ne_dta_offset;

/* `mov sreg, x` (and lds, les, pop, retf, a far jump or call) of the
 * translated code: the selector into the variable of the register, its base
 * into the register's (segment: 0 ES, 1 CS, 2 SS, 3 DS, 4 FS, 5 GS, as the
 * CPU numbers them).  The CPU would raise a fault on a selector with no
 * descriptor; here it is in the log, and the base is 0. */
extern "C" void CCALL x86_segment16(CPU, uint32_t segment, uint32_t selector)
{
    static uint32_t * const bases[6] = { &x86_es, &x86_cs, &x86_ss, &x86_ds, &x86_fs, &x86_gs };
    static uint32_t * const selectors[6] = { &x86_es_sel, &x86_cs_sel, &x86_ss_sel, &x86_ds_sel, &x86_fs_sel, &x86_gs_sel };
    const struct ne_descriptor *descriptor = &ne_ldt[(selector & 0xffffu) >> 3];
    uint32_t base = 0;

    (void)cpu;
    segment = segment < 6 ? segment : 3;
    selector &= 0xffffu;
    if (descriptor->present) base = descriptor->base;
    else if ((selector >> 2) != 0 || segment == 2) {
        /* the null selector (0-3) is a valid value of DS, ES, FS, GS, and in CS
         * the way back to the host (a return to 0000:0000) */
        static uint32_t reported[16];
        static unsigned int count;
        unsigned int index;
        for (index = 0; index < count && reported[index] != (selector | (segment << 16)); index++) {}
        if (index == count) {
            if (count < sizeof(reported) / sizeof(reported[0])) reported[count++] = selector | (segment << 16);
            fprintf(stderr, GAME_NAME ": selector %04X in %s has no descriptor (cs=%04X ds=%04X)\n", selector,
                    &"ES\0CS\0SS\0DS\0FS\0GS"[3 * segment], x86_cs_sel, x86_ds_sel);
        }
    }
    *bases[segment] = base;
    *selectors[segment] = selector;
}

static uint32_t ne_import(_cpu *cpu, uint32_t linear);
static uint32_t ne_masi_module(uint32_t linear);
static uint32_t ne_masi_call(_cpu *cpu, uint32_t base, uint32_t linear);
static int ne_run_code(_cpu *cpu, uint32_t *linear);

/* verr (kind 0), verw (1) of the translated code: ZF if the selector has a
 * descriptor to read (write) through: a data segment, an alias, or a code
 * segment to read */
extern "C" void CCALL x86_verify16(CPU, uint32_t selector, uint32_t kind)
{
    const struct ne_descriptor *descriptor = &ne_ldt[(selector & 0xffffu) >> 3];
    int ok = (selector & 0xfffcu) != 0 && descriptor->present && (descriptor->kind & 0xffu) != NE_KIND_THUNK;

    if (ok && kind == 1) ok = (descriptor->kind & NE_KIND_DATA) != 0;
    cpu->_eflags = ok ? (cpu->_eflags | FLAG_ZF) : (cpu->_eflags & ~FLAG_ZF);
}
#endif

/* The way of a real-mode program to the unreal mode: lgdt, PE on in CR0, a
 * segment register loaded with a selector (its base from the GDT), PE off;
 * the base stays until the register is loaded again.  SR translates lgdt,
 * mov cr0, lmsw and smsw always, a load of a segment register with
 * real_mode_unreal (SR.cfg) as x86_segment_unreal16.  The limits are not
 * kept: every segment reaches the 4 GiB (of GAME_DOS_REAL16_MEMORY). */
extern "C" {
uint32_t x86_cr0 = 0x10u;
}
static uint32_t gdt_base, gdt_limit;
/* the segment registers x86_segment_unreal16 loaded (a bit each), the value
 * (in x86_*_sel) and the base of the load; the runtime clears the bit when it
 * sets a base itself (unreal_forget) */
static uint32_t * const unreal_selectors[6] = { &x86_es_sel, &x86_cs_sel, &x86_ss_sel, &x86_ds_sel, &x86_fs_sel, &x86_gs_sel };
static uint32_t unreal_loaded_base[6], unreal_loaded;

/* the runtime set the base of a segment register (0 ES ... 5 GS) itself:
 * its value is the base >> 4 again, even when the base is the one of the
 * program's last load */
static inline void unreal_forget(int segment)
{
    unreal_loaded &= ~(1u << segment);
}

/* lgdt: the limit and the base at linear; a 24-bit base, or with o32 (66) a
 * 32-bit one */
extern "C" void CCALL x86_lgdt16(CPU, uint32_t linear, uint32_t o32)
{
    uint32_t base;

    (void)cpu;
    memcpy(&base, mem(linear + 2), 4);
    gdt_limit = rd16(linear);
    gdt_base = o32 ? base : (base & 0xffffffu);
}

/* a load of a segment register (0 ES, 1 CS, 2 SS, 3 DS, 4 FS, 5 GS) with
 * real_mode_unreal: segment << 4, or while PE is on the base of the
 * descriptor of the selector in the GDT */
extern "C" void CCALL x86_segment_unreal16(CPU, uint32_t segment, uint32_t value)
{
    static uint32_t * const bases[6] = { &x86_es, &x86_cs, &x86_ss, &x86_ds, &x86_fs, &x86_gs };
    uint32_t base;

    (void)cpu;
    segment = segment < 6 ? segment : 3;
    value &= 0xffffu;
    if (!(x86_cr0 & 1u)) base = value << 4;
    else if ((value & ~7u) == 0) base = 0;   /* the null selector */
    else if ((value & 4u) || (value | 7u) > gdt_limit) {
        fprintf(stderr, GAME_NAME ": selector %04X is not in the GDT (limit %04X)\n", value, gdt_limit);
        base = 0;
    } else {
        const uint8_t *descriptor = mem(gdt_base + (value & ~7u));
        base = descriptor[2] | ((uint32_t)descriptor[3] << 8) | ((uint32_t)descriptor[4] << 16) | ((uint32_t)descriptor[7] << 24);
    }
    *bases[segment] = base;
    *unreal_selectors[segment] = value;
    unreal_loaded_base[segment] = base;
    unreal_loaded |= 1u << segment;
}

/* the value of a segment register (0 ES ... 5 GS) with real_mode_unreal: what
 * the program loaded last (a selector stays in the register when PE goes
 * off), until the runtime sets the base itself (ES of a DOS function, CS of
 * an interrupt: unreal_forget), then the base >> 4 */
extern "C" uint32_t CCALL x86_segment_value16(CPU, uint32_t segment)
{
    static uint32_t * const bases[6] = { &x86_es, &x86_cs, &x86_ss, &x86_ds, &x86_fs, &x86_gs };

    (void)cpu;
    segment = segment < 6 ? segment : 3;
    if ((unreal_loaded & (1u << segment)) && *bases[segment] == unreal_loaded_base[segment]) return *unreal_selectors[segment];
    return (*bases[segment] >> 4) & 0xffffu;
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
#ifdef GAME_DOS_NE16
    const uint32_t ds = x86_ds_sel, es = x86_es_sel, ss = x86_ss_sel;
#else
    const uint32_t ds = x86_ds >> 4, es = x86_es >> 4, ss = x86_ss >> 4;
#endif
    fprintf(stderr, "  ax=%04x bx=%04x cx=%04x dx=%04x si=%04x di=%04x bp=%04x sp=%04x ds=%04x es=%04x ss=%04x\n",
            cpu->_eax & 0xffffu, cpu->_ebx & 0xffffu, cpu->_ecx & 0xffffu, cpu->_edx & 0xffffu, cpu->_esi & 0xffffu,
            cpu->_edi & 0xffffu, cpu->_ebp & 0xffffu, cpu->_esp & 0xffffu, ds, es, ss);
    fprintf(stderr, "  stack from sp-8:");
    for (unsigned int index = 0; index < 12; index++) fprintf(stderr, " %04x", rd16(x86_ss + ((cpu->_esp - 8 + 2 * index) & 0xffffu)));
    fprintf(stderr, "\n  last targets (sp):");
    for (unsigned int index = 0; index < RECENT; index++) fprintf(stderr, " %05X(%04x)", recent[(recent_at + index) % RECENT], recent_sp[(recent_at + index) % RECENT]);
    fprintf(stderr, "\n");
}

#ifndef GAME_DOS_NE16
/* the reset vector of the CPU, FFFF:0000: a jump there restarts the machine */
#define RESET_LINEAR 0xffff0u
#ifdef GAME_DOS_XMS
/* the entry point of the XMS driver (INT 2Fh AX=4310h) */
#define XMS_ENTRY_SEGMENT 0xd000u
#define XMS_ENTRY_LINEAR (XMS_ENTRY_SEGMENT << 4)
static void xms_call(_cpu *cpu);
#endif
#ifdef GAME_DOS_REAL16_INTERPRETER
static int rm_run_code(_cpu *cpu, uint32_t *linear);
#endif
#endif

extern "C" uint32_t CCALL x86_dispatch16(CPU, uint32_t linear)
{
    for (;;) {
        recent[recent_at] = linear;
        recent_sp[recent_at] = cpu->_esp & 0xffffu;
        recent_at = (recent_at + 1) % RECENT;
#ifdef GAME_DOS_NE16
        if (linear >= NE_THUNK_BASE) {
            linear = ne_import(cpu, linear);
            continue;
        }
        if (linear >= NE_BIOS_BASE) {
            /* the BIOS's handler of a vector: iret */
            const uint16_t ip = pop16(cpu);
            const uint16_t cs = pop16(cpu);
            const uint16_t flags = pop16(cpu);
            cpu->_eflags = (cpu->_eflags & ~0x0dd5u) | (flags & 0x0dd5u);
            x86_segment16(cpu, 1, cs);
            linear = x86_cs + ip;
            continue;
        }
#else
        if (linear == RESET_LINEAR) {
            fprintf(stderr, GAME_NAME ": the program restarts the machine (FFFF:0000): the end\n");
            Game_ExitMain_Asm(0);
            return 0;
        }
        if ((linear >> 4) >= BIOS_SEGMENT && linear < 0x100000u) {
            const uint16_t ip = pop16(cpu);
            const uint16_t cs = pop16(cpu);
            const uint16_t flags = pop16(cpu);
            cpu->_eflags = (cpu->_eflags & ~0x0dd5u) | (flags & 0x0dd5u);
            x86_cs = (uint32_t)cs << 4;
            unreal_forget(1);
            linear = x86_cs + ip;
            continue;
        }
#ifdef GAME_DOS_XMS
        if (linear == XMS_ENTRY_LINEAR) {
            /* the call of the driver, then its far return */
            uint16_t ip, cs;
            xms_call(cpu);
            ip = pop16(cpu);
            cs = pop16(cpu);
            x86_cs = (uint32_t)cs << 4;
            unreal_forget(1);
            linear = x86_cs + ip;
            continue;
        }
#endif
#endif
        const uint32_t proc = lookup(linear);
        if (proc != 0) return proc;
#if defined(GAME_DOS_REAL16_INTERPRETER) && !defined(GAME_DOS_NE16)
        {
            /* code SR did not translate (a routine reached only by a computed or
             * memory pointer): run it on this CPU and the guest memory until the
             * next instruction is one SR did translate, then go on there */
            const int run = rm_run_code(cpu, &linear);
            if (run > 0) continue;
        }
#endif
#ifdef GAME_DOS_NE16
        {
            const uint32_t module = ne_masi_module(linear);
            if (module != 0) {
                linear = ne_masi_call(cpu, module, linear);
                continue;
            }
        }
        {
            /* code the program made in a block of its memory */
            const int run = ne_run_code(cpu, &linear);
            if (run > 0) continue;
        }
#endif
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

/* A byte of guest memory for code the runtime runs itself (the string
 * instructions, ne_run_code).  The VGA window in a planar mode is the planes
 * (Game_DosVgaPlanarRead/Write: the latches, the write mode, the Bit Mask), as
 * the card takes what reaches it; *vga: 0 not yet asked, 1 the planes taken
 * (Game_DosVgaPlanarEnd when done), -1 no planes. */
static inline int vga_planes(int *vga, uint32_t linear)
{
    if (linear - DOS_VGA_ADDRESS >= 0x10000u) return 0;
    if (*vga == 0) *vga = Game_DosVgaPlanarBegin() ? 1 : -1;
    return *vga > 0;
}

static uint8_t guest_read8(int *vga, uint32_t linear)
{
    if (vga_planes(vga, linear)) return Game_DosVgaPlanarRead(linear - DOS_VGA_ADDRESS);
    return *mem(linear);
}

static void guest_write8(int *vga, uint32_t linear, uint8_t value)
{
    if (vga_planes(vga, linear)) Game_DosVgaPlanarWrite(linear - DOS_VGA_ADDRESS, value);
    else *mem(linear) = value;
}

static uint32_t read_size(int *vga, uint32_t linear, unsigned int size)
{
    uint32_t value = 0;
    if (linear - DOS_VGA_ADDRESS < 0x10000u + 4u || DOS_VGA_ADDRESS - linear < 4u) {
        for (unsigned int index = 0; index < size; index++) value |= (uint32_t)guest_read8(vga, linear + index) << (8 * index);
        return value;
    }
    memcpy(&value, mem(linear), size);
    return value;
}

static void write_size(int *vga, uint32_t linear, uint32_t value, unsigned int size)
{
    if (linear - DOS_VGA_ADDRESS < 0x10000u + 4u || DOS_VGA_ADDRESS - linear < 4u) {
        for (unsigned int index = 0; index < size; index++) guest_write8(vga, linear + index, (uint8_t)(value >> (8 * index)));
        return;
    }
    memcpy(mem(linear), &value, size);
}

/* kind: SR's SR_STRING16_* | size << 4 | rep << 8 (1 rep/repe, 2 repne) |
 * segment of DS:SI << 12 (0 DS, 1 ES, 2 CS, 3 SS, 4 FS, 5 GS) */
extern "C" void CCALL x86_string16(CPU, uint32_t kind)
{
    const unsigned int op = kind & 0xfu, size = (kind >> 4) & 0xfu, rep = (kind >> 8) & 0xfu;
    /* bit 16: the address-size prefix (67): ESI, EDI and ECX instead of SI, DI and CX */
    const uint32_t amask = (kind & 0x10000u) ? 0xffffffffu : 0xffffu;
    uint32_t source_base;
    const int step = (cpu->_eflags & FLAG_DF) ? -(int)size : (int)size;
    const uint32_t mask = size == 1 ? 0xffu : (size == 2 ? 0xffffu : 0xffffffffu);
    int vga = 0;

    switch ((kind >> 12) & 0xfu) {
    case 1: source_base = x86_es; break;
    case 2: source_base = x86_cs; break;
    case 3: source_base = x86_ss; break;
    case 4: source_base = x86_fs; break;
    case 5: source_base = x86_gs; break;
    default: source_base = x86_ds; break;
    }

    for (;;) {
        uint32_t si = cpu->_esi & amask, di = cpu->_edi & amask;
        if (rep != 0 && (cpu->_ecx & amask) == 0) break;

        switch (op) {
        case 0: /* movs */
            write_size(&vga, x86_es + di, read_size(&vga, source_base + si, size), size);
            si += step; di += step;
            break;
        case 1: /* stos */
            write_size(&vga, x86_es + di, cpu->_eax & mask, size);
            di += step;
            break;
        case 2: /* lods */
            if (size == 4) cpu->_eax = read_size(&vga, source_base + si, 4);
            else cpu->_eax = (cpu->_eax & ~mask) | read_size(&vga, source_base + si, size);
            si += step;
            break;
        case 3: /* scas */
            set_sub_flags(cpu, cpu->_eax, read_size(&vga, x86_es + di, size), size);
            di += step;
            break;
        case 4: /* cmps */
            set_sub_flags(cpu, read_size(&vga, source_base + si, size), read_size(&vga, x86_es + di, size), size);
            si += step; di += step;
            break;
        case 5: /* ins */
            write_size(&vga, x86_es + di, X86_InPortProcedure((uint16_t)cpu->_edx, size), size);
            di += step;
            break;
        default: /* outs */
            X86_OutPortProcedure((uint16_t)cpu->_edx, size, read_size(&vga, source_base + si, size));
            si += step;
            break;
        }
        cpu->_esi = (cpu->_esi & ~amask) | (si & amask);
        cpu->_edi = (cpu->_edi & ~amask) | (di & amask);

        if (rep == 0) break;
        cpu->_ecx = (cpu->_ecx & ~amask) | ((cpu->_ecx - 1) & amask);
        if (op == 3 || op == 4) {
            if (rep == 1 && !(cpu->_eflags & FLAG_ZF)) break;
            if (rep == 2 && (cpu->_eflags & FLAG_ZF)) break;
        }
    }
    if (vga > 0) Game_DosVgaPlanarEnd();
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

/* A shift or rotation whose flags the code reads, where SR's 32-bit cases do
 * not compute them (a count in CL; shld, shrd): SR's r16_shift.  kind: the
 * operation (0 rol, 1 ror, 2 rcl, 3 rcr, 4 shl, 5 shr, 7 sar, 8 shld, 9 shrd)
 * | the operand's bytes << 4 | the count << 8; other is the second operand of
 * shld and shrd.  The result, the flags as the 386 sets them: the count
 * masked to 5 bits, 0 changes nothing, a rotation sets CF and OF only. */
extern "C" uint32_t CCALL x86_shift16(CPU, uint32_t value, uint32_t other, uint32_t kind)
{
    const unsigned int op = kind & 0xfu, bits = ((kind >> 4) & 0xfu) * 8u;
    const unsigned int count = (kind >> 8) & 0x1fu;
    const uint32_t mask = bits >= 32 ? 0xffffffffu : (1u << bits) - 1u;
    const uint32_t sign = 1u << (bits - 1);
    uint32_t result, cf, of, flags = cpu->_eflags;
    int rotation = 0;

    value &= mask;
    other &= mask;
    if (count == 0 || bits == 0) return value;
    switch (op) {
    case 0: { /* rol */
        const unsigned int c = count % bits;
        result = c != 0 ? ((value << c) | (value >> (bits - c))) & mask : value;
        cf = result & 1u;
        of = ((result & sign) != 0) ^ cf;
        rotation = 1;
        break;
    }
    case 1: { /* ror */
        const unsigned int c = count % bits;
        result = c != 0 ? ((value >> c) | (value << (bits - c))) & mask : value;
        cf = (result & sign) != 0;
        of = ((result ^ (result << 1)) & sign) != 0;
        rotation = 1;
        break;
    }
    case 2: case 3: { /* rcl, rcr: through CF, bits + 1 wide */
        const unsigned int c = count % (bits + 1);
        uint64_t wide = value | ((uint64_t)(flags & FLAG_CF) << bits);
        const uint64_t wide_mask = ((uint64_t)1 << (bits + 1)) - 1;
        if (op == 3) of = ((value & sign) != 0) ^ (flags & FLAG_CF);
        if (c != 0) {
            if (op == 2) wide = ((wide << c) | (wide >> (bits + 1 - c))) & wide_mask;
            else wide = ((wide >> c) | (wide << (bits + 1 - c))) & wide_mask;
        }
        result = (uint32_t)wide & mask;
        cf = (uint32_t)(wide >> bits) & 1u;
        if (op == 2) of = ((result & sign) != 0) ^ cf;
        rotation = 1;
        break;
    }
    case 4: /* shl */
        cf = count <= bits ? (uint32_t)(((uint64_t)value << count) >> bits) & 1u : 0;
        result = (uint32_t)((uint64_t)value << count) & mask;
        of = ((result & sign) != 0) ^ cf;
        break;
    case 5: /* shr */
        cf = count <= bits ? (value >> (count - 1)) & 1u : 0;
        result = count < bits ? value >> count : 0;
        of = (value & sign) != 0;
        break;
    case 7: { /* sar */
        const int64_t signed_value = (value & sign) ? (int64_t)value - ((int64_t)1 << bits) : (int64_t)value;
        cf = (uint32_t)(signed_value >> (count - 1)) & 1u;
        result = (uint32_t)(signed_value >> count) & mask;
        of = 0;
        break;
    }
    case 8: { /* shld: value:other to the left (a count above the size: as the size) */
        const uint64_t wide = ((uint64_t)value << bits) | other;
        const unsigned int c = count <= bits ? count : bits;
        result = (uint32_t)((wide << c) >> bits) & mask;
        cf = (uint32_t)(wide >> (2 * bits - c)) & 1u;
        of = ((result ^ value) & sign) != 0;
        break;
    }
    case 9: { /* shrd: other:value to the right */
        const uint64_t wide = ((uint64_t)other << bits) | value;
        const unsigned int c = count <= bits ? count : bits;
        result = (uint32_t)(wide >> c) & mask;
        cf = (uint32_t)(wide >> (c - 1)) & 1u;
        of = ((result ^ value) & sign) != 0;
        break;
    }
    default:
        return value;
    }
    flags &= ~(FLAG_CF | FLAG_OF);
    flags |= (cf ? FLAG_CF : 0) | (of ? FLAG_OF : 0);
    if (!rotation) {
        uint32_t parity = result & 0xffu;
        parity ^= parity >> 4; parity ^= parity >> 2; parity ^= parity >> 1;
        flags &= ~(FLAG_PF | FLAG_ZF | FLAG_SF);
        flags |= ((parity & 1u) ? 0 : FLAG_PF) | (result == 0 ? FLAG_ZF : 0) | ((result & sign) ? FLAG_SF : 0);
    }
    cpu->_eflags = flags;
    return result;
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

/* the segment registers (bases and selectors, and which ones hold a value of
 * the unreal mode), kept around a nested run */
struct seg_state { uint32_t base[6], selector[6], unreal_base[6], unreal_loaded; };

static void seg_save(struct seg_state *state)
{
    state->base[0] = x86_es; state->base[1] = x86_cs; state->base[2] = x86_ss;
    state->base[3] = x86_ds; state->base[4] = x86_fs; state->base[5] = x86_gs;
    state->selector[0] = x86_es_sel; state->selector[1] = x86_cs_sel; state->selector[2] = x86_ss_sel;
    state->selector[3] = x86_ds_sel; state->selector[4] = x86_fs_sel; state->selector[5] = x86_gs_sel;
    memcpy(state->unreal_base, unreal_loaded_base, sizeof(unreal_loaded_base));
    state->unreal_loaded = unreal_loaded;
}

static void seg_restore(const struct seg_state *state)
{
    x86_es = state->base[0]; x86_cs = state->base[1]; x86_ss = state->base[2];
    x86_ds = state->base[3]; x86_fs = state->base[4]; x86_gs = state->base[5];
    x86_es_sel = state->selector[0]; x86_cs_sel = state->selector[1]; x86_ss_sel = state->selector[2];
    x86_ds_sel = state->selector[3]; x86_fs_sel = state->selector[4]; x86_gs_sel = state->selector[5];
    memcpy(unreal_loaded_base, state->unreal_base, sizeof(unreal_loaded_base));
    unreal_loaded = state->unreal_loaded;
}

/* the program's handler of a vector: CS gets its segment (its selector), and
 * the linear address of its code; real mode: the IVT, an NE: the vectors of
 * protected mode */
static uint32_t vector_enter(_cpu *cpu, uint8_t vector)
{
#ifdef GAME_DOS_NE16
    x86_segment16(cpu, 1, ne_vectors[vector].selector);
    return x86_cs + ne_vectors[vector].offset;
#else
    (void)cpu;
    x86_cs = (uint32_t)rd16(vector * 4u + 2) << 4;
    unreal_forget(1);
    return x86_cs + rd16(vector * 4u);
#endif
}

static int vector_is_bios(uint8_t vector)
{
#ifdef GAME_DOS_NE16
    return ne_vectors[vector].selector == NE_SELECTOR(NE_BIOS_INDEX);
#else
    return rd16(vector * 4u + 2) == BIOS_SEGMENT;
#endif
}

/* Runs the program's handler of a vector as an interrupt: FLAGS, CS and IP
 * (0000:0000, back to the host) on the program's stack.  The state of the
 * code it interrupts is kept. */
static int run_handler(uint8_t vector)
{
    _cpu *cpu = x86_initialize_cpu();
    const _cpu saved = *cpu;
    struct seg_state segments;
    const uint32_t saved_flag = X86_InterruptFlag;
    uint32_t proc;

    seg_save(&segments);
    push16(cpu, (uint16_t)(cpu->_eflags | 0x0202u));
    push16(cpu, 0);
    push16(cpu, 0);
    proc = x86_dispatch16(cpu, vector_enter(cpu, vector));
    if (proc != 0) {
        isr_running++;
        X86_InterruptFlag = 0;
        run_proc(cpu, proc);
        isr_running--;
    }
    *cpu = saved;
    seg_restore(&segments);
    X86_InterruptFlag = saved_flag;
    return proc != 0;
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

static int dos21(Game_DosRegs *regs, uint32_t ds_base, uint16_t *es)
{
    const uint8_t function = Game_DosAH(regs);

    switch (function) {
    case 0x09: {
        const char *text = (const char *)mem(ds_base + Game_DosDX(regs));
        for (; *text != '$'; text++) fputc(*text, stdout);
        fflush(stdout);
        Game_DosSetCarry(regs, 0);
        return 1;
    }
    case 0x1a: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x3f: case 0x40:
    case 0x41: case 0x43: case 0x4e: {
        /* DS:DX, a linear address for Game_dosfile.c; the count is CX (the
         * high half of ECX is the program's, as is that of EAX) */
        const uint32_t eax = regs->eax, ecx = regs->ecx, edx = regs->edx;
        int done;
        regs->ecx = ecx & 0xffffu;
        regs->edx = ds_base + Game_DosDX(regs);
        done = Game_DosFileCall(regs, linear_pointer);
        regs->eax = (eax & 0xffff0000u) | (regs->eax & 0xffffu);
        regs->ecx = (ecx & 0xffff0000u) | (regs->ecx & 0xffffu);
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
        if (trace16()) fprintf(stderr, "real16: set vector %02x = %04X:%04X\n", vector, ds_base >> 4, Game_DosDX(regs));
        wr16(vector * 4u, Game_DosDX(regs));
        wr16(vector * 4u + 2, (uint16_t)(ds_base >> 4));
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
        mem(ds_base + (uint16_t)regs->esi)[0] = 0;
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
        const char *program = (const char *)mem(ds_base + Game_DosDX(regs));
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

#ifdef GAME_DOS_NE16
/* ---- an NE: the services of the DOS extender (KERNEL, RTM, DPMI) ---- */

static void ne_set(uint32_t index, uint32_t base, uint32_t limit, uint16_t kind)
{
    ne_ldt[index].base = base;
    ne_ldt[index].limit = limit;
    ne_ldt[index].kind = kind;
    ne_ldt[index].present = 1;
}

/* count free descriptors in a row; the first index, 0 if there are none */
static uint32_t ne_selectors_alloc(uint32_t count)
{
    uint32_t run = 0;
    if (count == 0) count = 1;
    for (uint32_t index = NE_ENV_INDEX + 1; index < NE_SELECTORS; index++) {
        run = ne_ldt[index].present ? 0 : run + 1;
        if (run == count) {
            for (uint32_t first = index + 1 - count; first <= index; first++) ne_set(first, 0, 0, NE_KIND_DATA);
            return index + 1 - count;
        }
    }
    return 0;
}

static int ne_selector_free(uint16_t selector)
{
    const uint32_t index = selector >> 3;
    if (index <= NE_ENV_INDEX || index >= NE_SELECTORS || !ne_ldt[index].present) return 0;
    ne_ldt[index].present = 0;
    return 1;
}

/* the largest gap of the linear memory */
static uint32_t ne_largest_free(void)
{
    uint32_t largest = 0, from = ne_heap_base;
    for (unsigned int index = 0; index <= ne_block_count; index++) {
        const uint32_t to = index < ne_block_count ? ne_blocks[index].base : GAME_DOS_NE16_MEMORY;
        if (to - from > largest) largest = to - from;
        if (index < ne_block_count) from = ne_blocks[index].base + ne_blocks[index].size;
    }
    return largest;
}

static uint32_t ne_free_total(void)
{
    uint32_t used = 0;
    for (unsigned int index = 0; index < ne_block_count; index++) used += ne_blocks[index].size;
    return GAME_DOS_NE16_MEMORY - ne_heap_base - used;
}

/* a block of size bytes (zeros), first fit; with selectors (tiles > 0) or
 * not (DPMI 0501h); its entry, NULL if there is no room */
static struct ne_block *ne_block_alloc(uint32_t size, int selectors)
{
    uint32_t from = ne_heap_base, tiles = 0, index = 0;
    unsigned int at;

    if (size == 0) size = 1;
    if (size > GAME_DOS_NE16_MEMORY || ne_block_count == NE_MAX_BLOCKS) return NULL;
    size = (size + 15u) & ~15u;
    for (at = 0; at <= ne_block_count; at++) {
        const uint32_t to = at < ne_block_count ? ne_blocks[at].base : GAME_DOS_NE16_MEMORY;
        if (to - from >= size) break;
        if (at < ne_block_count) from = ne_blocks[at].base + ne_blocks[at].size;
    }
    if (at > ne_block_count) return NULL;
    if (selectors) {
        tiles = (size + 0xffffu) >> 16;
        index = ne_selectors_alloc(tiles);
        if (index == 0) return NULL;
        for (uint32_t tile = 0; tile < tiles; tile++)
            ne_set(index + tile, from + (tile << 16), size - (tile << 16) - 1, NE_KIND_DATA);
    }
    memmove(&ne_blocks[at + 1], &ne_blocks[at], (ne_block_count - at) * sizeof(ne_blocks[0]));
    ne_block_count++;
    ne_blocks[at].base = from;
    ne_blocks[at].size = size;
    ne_blocks[at].index = (uint16_t)index;
    ne_blocks[at].tiles = (uint16_t)tiles;
    memset(mem(from), 0, size);
    return &ne_blocks[at];
}

static struct ne_block *ne_block_of(uint16_t selector)
{
    for (unsigned int index = 0; index < ne_block_count; index++)
        if (ne_blocks[index].tiles != 0 && ne_blocks[index].index == (selector >> 3)) return &ne_blocks[index];
    return NULL;
}

static void ne_block_free(struct ne_block *block)
{
    for (uint32_t tile = 0; tile < block->tiles; tile++) ne_ldt[block->index + tile].present = 0;
    ne_block_count--;
    memmove(block, block + 1, (size_t)(&ne_blocks[ne_block_count] - block) * sizeof(ne_blocks[0]));
}

/* DOS memory with a selector: the selector, the segment in *segment; 0 if
 * there is no room (the largest block, in paragraphs, in *segment) */
static uint16_t ne_dos_alloc(uint32_t paragraphs, uint16_t *segment)
{
    Game_DosRegs regs;
    uint32_t index;

    memset(&regs, 0, sizeof(regs));
    Game_DosSetBX(&regs, (uint16_t)(paragraphs > 0xffffu ? 0xffffu : paragraphs));
    if (paragraphs > 0xffffu || ne_dos_count == NE_MAX_DOS || (mem_alloc(&regs), (regs.eflags & FLAG_CF) != 0)) {
        *segment = Game_DosBX(&regs);
        return 0;
    }
    *segment = Game_DosAX(&regs);
    index = ne_selectors_alloc(1);
    if (index == 0) {
        mem_free(&regs, *segment);
        return 0;
    }
    ne_set(index, (uint32_t)*segment << 4, (paragraphs << 4) - 1, NE_KIND_DATA);
    memset(mem((uint32_t)*segment << 4), 0, paragraphs << 4);
    ne_dos[ne_dos_count].index = (uint16_t)index;
    ne_dos[ne_dos_count].segment = *segment;
    ne_dos_count++;
    return NE_SELECTOR(index);
}

static int ne_dos_free(uint16_t selector)
{
    for (unsigned int index = 0; index < ne_dos_count; index++) {
        if (ne_dos[index].index == (selector >> 3)) {
            Game_DosRegs regs;
            memset(&regs, 0, sizeof(regs));
            mem_free(&regs, ne_dos[index].segment);
            ne_ldt[ne_dos[index].index].present = 0;
            ne_dos[index] = ne_dos[--ne_dos_count];
            return 1;
        }
    }
    return 0;
}

/* a new selector for the descriptor of another (AllocSelector,
 * AllocDStoCSAlias, DPMI 000Ah), of code or of data; 0 if there is none */
static uint16_t ne_alias(uint16_t selector, uint16_t kind)
{
    const struct ne_descriptor *source = &ne_ldt[selector >> 3];
    const uint32_t index = ne_selectors_alloc(1);
    if (index == 0) return 0;
    if (source->present) ne_set(index, source->base, source->limit, kind);
    return NE_SELECTOR(index);
}

static inline uint16_t ne_arg(const _cpu *cpu, unsigned int offset)
{
    /* the arguments of a far procedure of Pascal: the last at SS:SP+4 */
    return rd16(x86_ss + ((cpu->_esp + 4u + offset) & 0xffffu));
}

static inline void ne_set_ax(_cpu *cpu, uint32_t value) { cpu->_eax = (cpu->_eax & 0xffff0000u) | (value & 0xffffu); }
static inline void ne_set_dx(_cpu *cpu, uint32_t value) { cpu->_edx = (cpu->_edx & 0xffff0000u) | (value & 0xffffu); }

/* KERNEL (Windows 3's, as Borland's RTM has it): the bytes of the
 * arguments, -1 for a function that is not here */
static int ne_kernel(_cpu *cpu, unsigned int ordinal)
{
    switch (ordinal) {
    case 91: {
        /* InitTask: the PSP in ES, the instance (DS) in DI, the command
         * line at ES:BX, the stack in CX */
        ne_set_ax(cpu, 1);
        cpu->_ebx = (cpu->_ebx & 0xffff0000u) | 0x81u;
        cpu->_ecx = (cpu->_ecx & 0xffff0000u) | ((cpu->_esp + 4u) & 0xffffu);
        ne_set_dx(cpu, 1);
        cpu->_esi &= 0xffff0000u;
        cpu->_edi = (cpu->_edi & 0xffff0000u) | x86_ds_sel;
        x86_segment16(cpu, 0, NE_SELECTOR(NE_PSP_INDEX));
        return 0;
    }
    case 132:
        /* GetWinFlags: protected mode, a 486 (no coprocessor), standard
         * mode; 8000h in DX: under DOS (RTM), not Windows */
        ne_set_ax(cpu, 0x0019u);
        ne_set_dx(cpu, 0x8000u);
        return 0;
    case 15: {
        /* GlobalAlloc(flags, bytes): the handle is the first selector */
        const struct ne_block *block = ne_block_alloc(ne_arg(cpu, 0) | ((uint32_t)ne_arg(cpu, 2) << 16), 1);
        ne_set_ax(cpu, block != NULL ? NE_SELECTOR(block->index) : 0);
        return 6;
    }
    case 17: {
        /* GlobalFree(handle): 0 if it is freed */
        struct ne_block *block = ne_block_of(ne_arg(cpu, 0));
        if (block != NULL) ne_block_free(block);
        ne_set_ax(cpu, block != NULL ? 0 : ne_arg(cpu, 0));
        return 2;
    }
    case 18:
        /* GlobalLock(handle): the far pointer */
        ne_set_ax(cpu, 0);
        ne_set_dx(cpu, ne_block_of(ne_arg(cpu, 0)) != NULL ? ne_arg(cpu, 0) : 0);
        return 2;
    case 19:
        /* GlobalUnlock */
        ne_set_ax(cpu, 0);
        return 2;
    case 21: {
        /* GlobalHandle(selector): the handle, the selector */
        const uint16_t selector = ne_arg(cpu, 0);
        const int known = ne_block_of(selector) != NULL;
        ne_set_ax(cpu, known ? selector : 0);
        ne_set_dx(cpu, known ? selector : 0);
        return 2;
    }
    case 171:
        /* AllocDStoCSAlias */
        ne_set_ax(cpu, ne_alias(ne_arg(cpu, 0), NE_KIND_SEGMENT));
        return 2;
    case 175: {
        /* AllocSelector: as many as the segment needs (tiles) */
        const uint16_t selector = ne_arg(cpu, 0);
        const struct ne_descriptor *source = &ne_ldt[selector >> 3];
        const uint32_t tiles = (selector != 0 && source->present) ? (source->limit >> 16) + 1 : 1;
        const uint32_t index = ne_selectors_alloc(tiles);
        if (index != 0 && selector != 0 && source->present)
            for (uint32_t tile = 0; tile < tiles; tile++)
                ne_set(index + tile, source->base + (tile << 16), source->limit - (tile << 16), source->kind);
        ne_set_ax(cpu, index != 0 ? NE_SELECTOR(index) : 0);
        return 2;
    }
    case 176:
        /* FreeSelector: 0 if it is freed */
        ne_set_ax(cpu, ne_selector_free(ne_arg(cpu, 0)) ? 0 : ne_arg(cpu, 0));
        return 2;
    case 177: {
        /* PrestoChangoSelector(source, destination): the destination gets
         * the source's base and limit, code for data and data for code */
        const struct ne_descriptor *source = &ne_ldt[ne_arg(cpu, 2) >> 3];
        const uint16_t destination = ne_arg(cpu, 0);
        if (source->present && (destination >> 3) > NE_ENV_INDEX)
            ne_set(destination >> 3, source->base, source->limit, (uint16_t)(source->kind ^ NE_KIND_DATA));
        ne_set_ax(cpu, destination);
        return 4;
    }
    case 184: {
        /* GlobalDosAlloc(bytes): the segment in DX, the selector in AX */
        const uint32_t bytes = ne_arg(cpu, 0) | ((uint32_t)ne_arg(cpu, 2) << 16);
        uint16_t segment;
        const uint16_t selector = ne_dos_alloc((bytes + 15u) >> 4, &segment);
        ne_set_ax(cpu, selector);
        ne_set_dx(cpu, selector != 0 ? segment : 0);
        return 4;
    }
    case 185:
        /* GlobalDosFree: 0 if it is freed */
        ne_set_ax(cpu, ne_dos_free(ne_arg(cpu, 0)) ? 0 : ne_arg(cpu, 0));
        return 2;
    default:
        return -1;
    }
}

/* RTM's memory manager (the heap of Borland Pascal's System) */
static int ne_rtm(_cpu *cpu, unsigned int ordinal)
{
    switch (ordinal) {
    case 5: {
        /* MemAllocateBlock(size, attributes, event, var selector): 0 if it
         * is allocated */
        const uint32_t size = ne_arg(cpu, 10) | ((uint32_t)ne_arg(cpu, 12) << 16);
        const struct ne_block *block = ne_block_alloc(size, 1);
        const uint32_t result = ne_ldt[ne_arg(cpu, 2) >> 3].base + ne_arg(cpu, 0);
        if (block != NULL) wr16(result, NE_SELECTOR(block->index));
        ne_set_ax(cpu, block != NULL ? 0 : 8);
        return 14;
    }
    case 6: {
        /* MemFreeBlock(selector) */
        struct ne_block *block = ne_block_of(ne_arg(cpu, 0));
        if (block != NULL) ne_block_free(block);
        ne_set_ax(cpu, block != NULL ? 0 : 9);
        return 2;
    }
    case 21: {
        /* the free memory (the heap, the attributes): MemAvail, MaxAvail */
        const uint32_t free_bytes = ne_largest_free();
        ne_set_ax(cpu, free_bytes);
        ne_set_dx(cpu, free_bytes >> 16);
        return 4;
    }
    default:
        return -1;
    }
}

/* A module of MASI (Epic's sound system: a card's driver, the PSM player) the
 * program loaded into a block of its memory: the file as it is, from the
 * signature "\xfePMOD16\xfe".  Its code is not run: the runtime answers its
 * calls on the host (Game_dosmasi.c with GAME_DOS_MASI; silence without it).
 * The block of a linear address, if it holds a module: its base, 0 if none. */
static uint32_t ne_masi_module(uint32_t linear)
{
    static const uint8_t signature[8] = { 0xfe, 'P', 'M', 'O', 'D', '1', '6', 0xfe };
    for (unsigned int index = 0; index < ne_dos_count; index++) {
        const struct ne_descriptor *descriptor = &ne_ldt[ne_dos[index].index];
        if (linear >= descriptor->base && linear - descriptor->base <= descriptor->limit &&
            memcmp(mem(descriptor->base), signature, sizeof(signature)) == 0) return descriptor->base;
    }
    for (unsigned int index = 0; index < ne_block_count; index++) {
        const struct ne_block *block = &ne_blocks[index];
        if (linear >= block->base && linear - block->base < block->size &&
            memcmp(mem(block->base), signature, sizeof(signature)) == 0) return block->base;
    }
    return 0;
}

#ifdef GAME_DOS_MASI
extern "C" uint32_t Game_Dos16FarLinear(uint32_t far_pointer)
{
    return ne_ldt[(far_pointer >> 16) >> 3].base + (far_pointer & 0xffffu);
}
#endif

/* a far call into a module: where the code goes on (its retf) */
static uint32_t ne_masi_call(_cpu *cpu, uint32_t base, uint32_t linear)
{
    char name[13];
    uint16_t ip, cs;

    memcpy(name, mem(base + 8), 12);
    name[12] = 0;
    if (trace16() || getenv(GAME_ENV("TRACE_MASI")) != NULL)
        fprintf(stderr, "masi: %.12s +%04X bx=%04x eax=%08x ecx=%08x edx=%08x esi=%08x edi=%08x ds=%04x es=%04x\n", name,
                linear - base, cpu->_ebx & 0xffffu, cpu->_eax, cpu->_ecx, cpu->_edx, cpu->_esi, cpu->_edi, x86_ds_sel, x86_es_sel);
#ifdef GAME_DOS_MASI
    {
        Game_MasiRegs regs = { cpu->_eax, cpu->_ebx, cpu->_ecx, cpu->_edx, cpu->_esi, cpu->_edi };
        if (Game_DosMasiCall(base, linear - base, &regs)) {
            cpu->_eax = regs.eax;
            cpu->_ebx = regs.ebx;
            cpu->_ecx = regs.ecx;
            cpu->_edx = regs.edx;
            cpu->_esi = regs.esi;
            cpu->_edi = regs.edi;
        }
    }
#endif
    cpu->_eflags &= ~FLAG_CF;
    ip = pop16(cpu);
    cs = pop16(cpu);
    x86_segment16(cpu, 1, cs);
    return x86_cs + ip;
}

#endif /* GAME_DOS_NE16 */

#if defined(GAME_DOS_NE16) || defined(GAME_DOS_REAL16_INTERPRETER)
/* ---- an interpreter of code SR did not translate ----
 * the parts both kinds of programs use; then the loop of a real-mode program
 * (rm_run_code) and the one of an NE (ne_run_code) */

/* ---- code the program made in a block of its memory ----
 *
 * A program may write code into a block it allocated and call it through a
 * selector of the block: a game may compile its sprites and the tiles of
 * a level into straight runs of 8086 code (mov to [si+d], movsb through the
 * VGA's latches, OUT to the Map Mask) that end with a retf.  SR has no
 * translation of it; the runtime runs it here, an interpreter of the 8086's
 * integer instructions (with the 80186's shifts by an immediate and push of
 * an immediate) over the registers of the translated code and the bases of
 * its selectors.  The VGA window (A0000h) in a planar mode goes to the planes
 * themselves (Game_DosVgaPlanarRead/Write: the latches, write mode 1), as the
 * card would take it.  The run ends when the code leaves the block (a retf,
 * a jump); an opcode it does not know ends it with a message, as a miss. */
#define NE_RUN_LIMIT 50000000u

struct ne_run {
    _cpu *cpu;
    uint32_t ip, start, end;
    int vga;                    /* 0 not yet asked, 1 the planes taken, -1 no planes */
    int segment;                /* the override prefix (as x86_segment16), -1 none */
};

static uint32_t *ne_seg_base(int segment)
{
    static uint32_t * const bases[6] = { &x86_es, &x86_cs, &x86_ss, &x86_ds, &x86_fs, &x86_gs };
    return bases[segment];
}

static uint8_t ne_fetch8(struct ne_run *run)
{
    const uint8_t value = *mem(x86_cs + (run->ip & 0xffffu));
    run->ip = (run->ip + 1) & 0xffffu;
    return value;
}

static uint16_t ne_fetch16(struct ne_run *run)
{
    const uint16_t low = ne_fetch8(run);
    return (uint16_t)(low | (ne_fetch8(run) << 8));
}

static uint8_t ne_rd8(struct ne_run *run, uint32_t linear)
{
    return guest_read8(&run->vga, linear);
}

static void ne_wr8(struct ne_run *run, uint32_t linear, uint8_t value)
{
    guest_write8(&run->vga, linear, value);
}

/* an operand of ModR/M: a register (reg >= 0) or memory (linear) */
struct ne_operand { int reg; uint32_t linear; };

static void ne_modrm(struct ne_run *run, uint8_t modrm, struct ne_operand *operand)
{
    _cpu *cpu = run->cpu;
    const unsigned int mod = modrm >> 6, rm = modrm & 7u;
    uint16_t offset = 0;
    int segment = 3;

    if (mod == 3) {
        operand->reg = (int)rm;
        return;
    }
    operand->reg = -1;
    switch (rm) {
    case 0: offset = (uint16_t)(cpu->_ebx + cpu->_esi); break;
    case 1: offset = (uint16_t)(cpu->_ebx + cpu->_edi); break;
    case 2: offset = (uint16_t)(cpu->_ebp + cpu->_esi); segment = 2; break;
    case 3: offset = (uint16_t)(cpu->_ebp + cpu->_edi); segment = 2; break;
    case 4: offset = (uint16_t)cpu->_esi; break;
    case 5: offset = (uint16_t)cpu->_edi; break;
    case 6:
        if (mod == 0) offset = ne_fetch16(run);
        else { offset = (uint16_t)cpu->_ebp; segment = 2; }
        break;
    default: offset = (uint16_t)cpu->_ebx; break;
    }
    if (mod == 1) offset = (uint16_t)(offset + (int8_t)ne_fetch8(run));
    else if (mod == 2) offset = (uint16_t)(offset + ne_fetch16(run));
    if (run->segment >= 0) segment = run->segment;
    operand->linear = *ne_seg_base(segment) + offset;
}

static uint32_t ne_get(struct ne_run *run, const struct ne_operand *operand, unsigned int size)
{
    uint32_t *regs = &run->cpu->_eax;
    if (operand->reg >= 0) {
        if (size == 4) return regs[operand->reg];
        if (size == 2) return regs[operand->reg] & 0xffffu;
        return operand->reg < 4 ? regs[operand->reg] & 0xffu : (regs[operand->reg - 4] >> 8) & 0xffu;
    }
    if (size == 4) return ne_rd8(run, operand->linear) | ((uint32_t)ne_rd8(run, operand->linear + 1) << 8) |
                          ((uint32_t)ne_rd8(run, operand->linear + 2) << 16) | ((uint32_t)ne_rd8(run, operand->linear + 3) << 24);
    if (size == 2) return ne_rd8(run, operand->linear) | ((uint32_t)ne_rd8(run, operand->linear + 1) << 8);
    return ne_rd8(run, operand->linear);
}

static void ne_put(struct ne_run *run, const struct ne_operand *operand, unsigned int size, uint32_t value)
{
    uint32_t *regs = &run->cpu->_eax;
    if (operand->reg >= 0) {
        if (size == 4) regs[operand->reg] = value;
        else if (size == 2) regs[operand->reg] = (regs[operand->reg] & 0xffff0000u) | (value & 0xffffu);
        else if (operand->reg < 4) regs[operand->reg] = (regs[operand->reg] & ~0xffu) | (value & 0xffu);
        else regs[operand->reg - 4] = (regs[operand->reg - 4] & ~0xff00u) | ((value & 0xffu) << 8);
        return;
    }
    ne_wr8(run, operand->linear, (uint8_t)value);
    if (size >= 2) ne_wr8(run, operand->linear + 1, (uint8_t)(value >> 8));
    if (size == 4) { ne_wr8(run, operand->linear + 2, (uint8_t)(value >> 16)); ne_wr8(run, operand->linear + 3, (uint8_t)(value >> 24)); }
}

static void ne_logic_flags(_cpu *cpu, uint32_t result, unsigned int size)
{
    set_sub_flags(cpu, result, 0, size);    /* ZF, SF, PF of the result; CF, OF clear */
    cpu->_eflags &= ~FLAG_AF;
}

/* add, or, adc, sbb, and, sub, xor, cmp (op 0-7) with the flags */
static uint32_t ne_alu(_cpu *cpu, unsigned int op, uint32_t a, uint32_t b, unsigned int size)
{
    const uint32_t mask = size == 1 ? 0xffu : (size == 2 ? 0xffffu : 0xffffffffu), sign = size == 1 ? 0x80u : (size == 2 ? 0x8000u : 0x80000000u);
    const uint32_t carry = (cpu->_eflags & FLAG_CF) ? 1u : 0u;
    uint32_t result;

    a &= mask;
    b &= mask;
    switch (op) {
    case 0: case 2: {
        const uint32_t c = op == 2 ? carry : 0u;
        const uint64_t wide = (uint64_t)a + b + c;
        result = (uint32_t)wide & mask;
        set_sub_flags(cpu, result, 0, size);
        if (wide > mask) cpu->_eflags |= FLAG_CF;
        if ((~(a ^ b) & (a ^ result)) & sign) cpu->_eflags |= FLAG_OF;
        if ((a ^ b ^ result) & 0x10u) cpu->_eflags |= FLAG_AF; else cpu->_eflags &= ~FLAG_AF;
        return result & mask;
    }
    case 3: {
        result = (a - b - carry) & mask;
        set_sub_flags(cpu, a, (b + carry) & mask, size);
        if ((uint64_t)b + carry > a) cpu->_eflags |= FLAG_CF;
        if (((a ^ b) & (a ^ result)) & sign) cpu->_eflags |= FLAG_OF; else cpu->_eflags &= ~FLAG_OF;
        return result;
    }
    case 5: case 7:
        set_sub_flags(cpu, a, b, size);
        return op == 7 ? a : (a - b) & mask;
    case 1: result = a | b; break;
    case 4: result = a & b; break;
    default: result = a ^ b; break;
    }
    ne_logic_flags(cpu, result, size);
    return result;
}

/* rol, ror, rcl, rcr, shl, shr, sal, sar (op 0-7) by count */
static uint32_t ne_shift(_cpu *cpu, unsigned int op, uint32_t value, unsigned int count, unsigned int size)
{
    const unsigned int bits = size * 8u;
    const uint32_t mask = size == 1 ? 0xffu : (size == 2 ? 0xffffu : 0xffffffffu), sign = size == 1 ? 0x80u : (size == 2 ? 0x8000u : 0x80000000u);
    uint32_t cf = (cpu->_eflags & FLAG_CF) ? 1u : 0u;

    count &= 0x1fu;
    if (count == 0) return value & mask;
    value &= mask;
    for (unsigned int step = 0; step < count; step++) {
        switch (op) {
        case 0: cf = (value & sign) ? 1u : 0u; value = ((value << 1) | cf) & mask; break;
        case 1: cf = value & 1u; value = (value >> 1) | (cf ? sign : 0u); break;
        case 2: { const uint32_t out = (value & sign) ? 1u : 0u; value = ((value << 1) | cf) & mask; cf = out; break; }
        case 3: { const uint32_t out = value & 1u; value = (value >> 1) | (cf ? sign : 0u); cf = out; break; }
        case 4: case 6: cf = (value & sign) ? 1u : 0u; value = (value << 1) & mask; break;
        case 5: cf = value & 1u; value >>= 1; break;
        default: cf = value & 1u; value = (value >> 1) | (value & sign); break;
        }
    }
    if (op >= 4) ne_logic_flags(cpu, value, size);
    cpu->_eflags = (cpu->_eflags & ~(FLAG_CF | FLAG_OF)) | (cf ? FLAG_CF : 0u);
    if (count == 1) {
        uint32_t of = 0;
        if (op == 0 || op == 2 || op == 4 || op == 6) of = ((value & sign) ? 1u : 0u) ^ cf;
        else if (op == 1 || op == 3) of = ((value ^ (value << 1)) & sign) ? 1u : 0u;
        if (of) cpu->_eflags |= FLAG_OF;
    }
    (void)bits;
    return value;
}

static int ne_condition(_cpu *cpu, unsigned int code)
{
    const uint32_t f = cpu->_eflags;
    const int cf = (f & FLAG_CF) != 0, zf = (f & FLAG_ZF) != 0, sf = (f & FLAG_SF) != 0, of = (f & FLAG_OF) != 0,
              pf = (f & FLAG_PF) != 0;
    int result;
    switch (code >> 1) {
    case 0: result = of; break;
    case 1: result = cf; break;
    case 2: result = zf; break;
    case 3: result = cf || zf; break;
    case 4: result = sf; break;
    case 5: result = pf; break;
    case 6: result = sf != of; break;
    default: result = zf || sf != of; break;
    }
    return (code & 1u) ? !result : result;
}

static void ne_run_unknown(struct ne_run *run, uint32_t at)
{
    static uint32_t reported[16];
    static unsigned int count;
    for (unsigned int index = 0; index < count; index++) if (reported[index] == at) return;
    if (count < sizeof(reported) / sizeof(reported[0])) reported[count++] = at;
#ifdef GAME_DOS_NE16
    fprintf(stderr, GAME_NAME ": code in a block of the program at %05X (%04X:%04X): an instruction the runtime does not run:",
            at, x86_cs_sel, at - x86_cs);
#else
    fprintf(stderr, GAME_NAME ": code SR did not translate at %05X (%04X:%04X): an instruction the interpreter does not run:",
            at, x86_cs >> 4, at - x86_cs);
#endif
    for (unsigned int index = 0; index < 8; index++) fprintf(stderr, " %02x", *mem(at + index));
    fprintf(stderr, "\n");
    (void)run;
}

#ifndef GAME_DOS_NE16
/* The real-mode interpreter: code SR did not translate, run on this CPU and
 * the guest memory (the registers, the bases x86_cs..x86_gs, the ports, the
 * planar VGA window) until the next instruction is one SR did translate
 * (its linear address is in the table), then that address back to
 * x86_dispatch16.  The analogue of ne_run_code, with the translation table
 * as the bound instead of a block of an NE.  Returns 1 at a translated
 * instruction or an address the runtime answers (in *linear), -1 at an
 * instruction this interpreter does not run (int, 32-bit addresses) or a
 * division the CPU would raise INT 0 for. */

static uint32_t rm_fetchsz(struct ne_run *run, unsigned int size)
{
    if (size == 4) {
        const uint32_t low = ne_fetch16(run);
        return low | ((uint32_t)ne_fetch16(run) << 16);
    }
    if (size == 2) return ne_fetch16(run);
    return ne_fetch8(run);
}

static uint32_t rm_rd(struct ne_run *run, uint32_t linear, unsigned int size)
{
    uint32_t value = 0;
    for (unsigned int index = 0; index < size; index++) value |= (uint32_t)ne_rd8(run, linear + index) << (8 * index);
    return value;
}

static void rm_wr(struct ne_run *run, uint32_t linear, uint32_t value, unsigned int size)
{
    for (unsigned int index = 0; index < size; index++) ne_wr8(run, linear + index, (uint8_t)(value >> (8 * index)));
}

static void rm_push(_cpu *cpu, unsigned int size, uint32_t value)
{
    cpu->_esp = (cpu->_esp - size) & 0xffffu;
    wr16(x86_ss + cpu->_esp, (uint16_t)value);
    if (size == 4) wr16(x86_ss + ((cpu->_esp + 2) & 0xffffu), (uint16_t)(value >> 16));
}

static uint32_t rm_pop(_cpu *cpu, unsigned int size)
{
    uint32_t value = rd16(x86_ss + cpu->_esp);
    if (size == 4) value |= (uint32_t)rd16(x86_ss + ((cpu->_esp + 2) & 0xffffu)) << 16;
    cpu->_esp = (cpu->_esp + size) & 0xffffu;
    return value;
}

/* Where the runtime itself answers (x86_dispatch16), not code */
static int rm_is_host(uint32_t linear)
{
#ifdef GAME_DOS_XMS
    if (linear == XMS_ENTRY_LINEAR) return 1;
#endif
    return (linear >> 4) >= BIOS_SEGMENT && linear < 0x100000u;
}

/* One line in the log for each address the interpreter starts at: what the
 * program's SR input lacks */
static void rm_report_entry(uint32_t linear)
{
    static uint32_t seen[256];
    static unsigned int count;

    for (unsigned int index = 0; index < count; index++) if (seen[index] == linear) return;
    if (count == sizeof(seen) / sizeof(seen[0])) return;
    seen[count++] = linear;
    fprintf(stderr, GAME_NAME ": no translated code at %05X (%04X:%04X): interpreted; an entry for code_entry_points.sci%s\n",
            linear, x86_cs >> 4, (linear - x86_cs) & 0xffffu,
            count == sizeof(seen) / sizeof(seen[0]) ? " (no more of these are shown)" : "");
}

/* div, idiv of AX, DX:AX or EDX:EAX (size 1, 2, 4): 0 for a zero divisor or
 * a quotient that does not fit, where the CPU raises INT 0 */
static int rm_divide(uint32_t *regs, uint32_t divisor, unsigned int size, int is_signed)
{
    const uint32_t mask = size == 1 ? 0xffu : size == 2 ? 0xffffu : 0xffffffffu;
    const uint64_t dividend = size == 1 ? (regs[0] & 0xffffu)
                            : size == 2 ? ((regs[2] & 0xffffu) << 16) | (regs[0] & 0xffffu)
                            : ((uint64_t)regs[2] << 32) | regs[0];
    uint32_t quotient, remainder;

    divisor &= mask;
    if (divisor == 0) return 0;
    if (is_signed) {
        const int64_t limit = (int64_t)(mask >> 1);
        const int64_t a = size == 1 ? (int16_t)dividend : size == 2 ? (int32_t)dividend : (int64_t)dividend;
        const int64_t b = size == 1 ? (int8_t)divisor : size == 2 ? (int16_t)divisor : (int32_t)divisor;
        if (a == INT64_MIN && b == -1) return 0;
        if (a / b > limit || a / b < -limit - 1) return 0;
        quotient = (uint32_t)(a / b) & mask;
        remainder = (uint32_t)(a % b) & mask;
    } else {
        if (dividend / divisor > mask) return 0;
        quotient = (uint32_t)(dividend / divisor);
        remainder = (uint32_t)(dividend % divisor);
    }
    if (size == 1) regs[0] = (regs[0] & 0xffff0000u) | quotient | (remainder << 8);
    else {
        regs[0] = (regs[0] & ~mask) | quotient;
        regs[2] = (regs[2] & ~mask) | remainder;
    }
    return 1;
}

static int rm_run_code(_cpu *cpu, uint32_t *linear)
{
    struct ne_run run;
    uint32_t *regs = &cpu->_eax;
    uint32_t steps = 0;
    int result = 1;

    rm_report_entry(*linear);
    run.cpu = cpu;
    run.ip = (*linear - x86_cs) & 0xffffu;
    run.vga = 0;
    for (;;) {
        const uint32_t at = x86_cs + run.ip;
        unsigned int rep = 0, op, size;
        struct ne_operand operand;

        if (lookup(at) != 0 || rm_is_host(at)) { *linear = at; break; }
        if (++steps > NE_RUN_LIMIT) {
            fprintf(stderr, GAME_NAME ": code at %05X still runs after %u instructions\n", at, steps - 1);
            result = -1;
            break;
        }
        run.segment = -1;
        size = 2;
        for (;;) {
            op = ne_fetch8(&run);
            if (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) run.segment = (int)((op >> 3) & 3u);
            else if (op == 0x64) run.segment = 4;
            else if (op == 0x65) run.segment = 5;
            else if (op == 0xf2 || op == 0xf3) rep = op;
            else if (op == 0x66) size = 4;
            else if (op == 0x67) { ne_run_unknown(&run, at); result = -1; goto done; }
            else break;
        }

        if (op < 0x40 && (op & 7u) < 6) {
            const unsigned int alu = op >> 3, osize = (op & 1u) ? size : 1u;
            struct ne_operand reg;
            uint32_t value;
            switch (op & 7u) {
            case 0: case 1: case 2: case 3: {
                const uint8_t modrm = ne_fetch8(&run);
                ne_modrm(&run, modrm, &operand);
                reg.reg = (modrm >> 3) & 7;
                if (op & 2u) {
                    value = ne_alu(cpu, alu, ne_get(&run, &reg, osize), ne_get(&run, &operand, osize), osize);
                    if (alu != 7) ne_put(&run, &reg, osize, value);
                } else {
                    value = ne_alu(cpu, alu, ne_get(&run, &operand, osize), ne_get(&run, &reg, osize), osize);
                    if (alu != 7) ne_put(&run, &operand, osize, value);
                }
                break;
            }
            default:
                reg.reg = 0;
                value = rm_fetchsz(&run, osize);
                value = ne_alu(cpu, alu, ne_get(&run, &reg, osize), value, osize);
                if (alu != 7) ne_put(&run, &reg, osize, value);
                break;
            }
            continue;
        }

        switch (op) {
        case 0x06: case 0x0e: case 0x16: case 0x1e:     /* push sreg */
            rm_push(cpu, 2, (uint16_t)(op == 0x06 ? x86_es >> 4 : op == 0x0e ? x86_cs >> 4 : op == 0x16 ? x86_ss >> 4 : x86_ds >> 4));
            break;
        case 0x07: *ne_seg_base(0) = (uint32_t)(rm_pop(cpu, 2) & 0xffffu) << 4; break;
        case 0x17: *ne_seg_base(2) = (uint32_t)(rm_pop(cpu, 2) & 0xffffu) << 4; break;
        case 0x1f: *ne_seg_base(3) = (uint32_t)(rm_pop(cpu, 2) & 0xffffu) << 4; break;
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f: {
            const uint32_t cf = cpu->_eflags & FLAG_CF;
            const unsigned int osize = size;
            operand.reg = (int)(op & 7u);
            ne_put(&run, &operand, osize, ne_alu(cpu, op < 0x48 ? 0u : 5u, ne_get(&run, &operand, osize), 1, osize));
            cpu->_eflags = (cpu->_eflags & ~FLAG_CF) | cf;
            break;
        }
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            rm_push(cpu, size, regs[op & 7u]);
            break;
        case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f: {
            const uint32_t value = rm_pop(cpu, size);
            regs[op & 7u] = size == 4 ? value : (regs[op & 7u] & 0xffff0000u) | (value & 0xffffu);
            break;
        }
        case 0x60: {   /* pusha */
            const uint16_t sp = (uint16_t)cpu->_esp;
            for (unsigned int index = 0; index < 8; index++) rm_push(cpu, 2, index == 4 ? sp : (uint16_t)regs[index]);
            break;
        }
        case 0x61: {   /* popa */
            for (int index = 7; index >= 0; index--) {
                const uint16_t value = (uint16_t)rm_pop(cpu, 2);
                if (index != 4) regs[index] = (regs[index] & 0xffff0000u) | value;
            }
            break;
        }
        case 0x68: rm_push(cpu, size, rm_fetchsz(&run, size)); break;
        case 0x6a: rm_push(cpu, size, (uint32_t)(int32_t)(int8_t)ne_fetch8(&run)); break;
        case 0x69: case 0x6b: {   /* imul reg, r/m, imm */
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            uint32_t imm, a;
            int64_t product;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            imm = op == 0x69 ? rm_fetchsz(&run, size) : (uint32_t)(int32_t)(int8_t)ne_fetch8(&run);
            a = ne_get(&run, &operand, size);
            product = size == 4 ? (int64_t)(int32_t)a * (int32_t)imm : (int64_t)(int16_t)a * (int16_t)imm;
            ne_put(&run, &reg, size, (uint32_t)product);
            cpu->_eflags &= ~(FLAG_CF | FLAG_OF);
            if ((size == 4 ? (int64_t)(int32_t)(uint32_t)product : (int64_t)(int16_t)(uint16_t)product) != product)
                cpu->_eflags |= FLAG_CF | FLAG_OF;
            break;
        }
        case 0x0f: {   /* two bytes (386) */
            const unsigned int op2 = ne_fetch8(&run);
            if (op2 >= 0x80 && op2 <= 0x8f) {
                const int32_t displacement = (int32_t)rm_fetchsz(&run, size);
                if (ne_condition(cpu, op2 & 0x0fu)) run.ip = (run.ip + (uint32_t)displacement) & 0xffffu;
            } else if (op2 >= 0x90 && op2 <= 0x9f) {
                ne_modrm(&run, ne_fetch8(&run), &operand);
                ne_put(&run, &operand, 1, ne_condition(cpu, op2 & 0x0fu) ? 1u : 0u);
            } else if (op2 == 0xb6 || op2 == 0xb7) {   /* movzx */
                const uint8_t modrm = ne_fetch8(&run);
                struct ne_operand reg;
                ne_modrm(&run, modrm, &operand);
                reg.reg = (modrm >> 3) & 7;
                ne_put(&run, &reg, size, ne_get(&run, &operand, op2 == 0xb6 ? 1u : 2u));
            } else if (op2 == 0xbe || op2 == 0xbf) {   /* movsx */
                const uint8_t modrm = ne_fetch8(&run);
                struct ne_operand reg;
                uint32_t value;
                ne_modrm(&run, modrm, &operand);
                reg.reg = (modrm >> 3) & 7;
                value = ne_get(&run, &operand, op2 == 0xbe ? 1u : 2u);
                value = op2 == 0xbe ? (uint32_t)(int32_t)(int8_t)value : (uint32_t)(int32_t)(int16_t)value;
                ne_put(&run, &reg, size, value);
            } else if (op2 == 0xaf) {   /* imul reg, r/m */
                const uint8_t modrm = ne_fetch8(&run);
                struct ne_operand reg;
                uint32_t a, b;
                int64_t product;
                ne_modrm(&run, modrm, &operand);
                reg.reg = (modrm >> 3) & 7;
                a = ne_get(&run, &reg, size);
                b = ne_get(&run, &operand, size);
                product = size == 4 ? (int64_t)(int32_t)a * (int32_t)b : (int64_t)(int16_t)a * (int16_t)b;
                ne_put(&run, &reg, size, (uint32_t)product);
                cpu->_eflags &= ~(FLAG_CF | FLAG_OF);
                if ((size == 4 ? (int64_t)(int32_t)(uint32_t)product : (int64_t)(int16_t)(uint16_t)product) != product)
                    cpu->_eflags |= FLAG_CF | FLAG_OF;
            } else if (op2 == 0xa0) rm_push(cpu, 2, (uint16_t)(x86_fs >> 4));
            else if (op2 == 0xa1) *ne_seg_base(4) = (uint32_t)(rm_pop(cpu, 2) & 0xffffu) << 4;
            else if (op2 == 0xa8) rm_push(cpu, 2, (uint16_t)(x86_gs >> 4));
            else if (op2 == 0xa9) *ne_seg_base(5) = (uint32_t)(rm_pop(cpu, 2) & 0xffffu) << 4;
            else { ne_run_unknown(&run, at); result = -1; goto done; }
            break;
        }
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f: {
            const int8_t displacement = (int8_t)ne_fetch8(&run);
            if (ne_condition(cpu, op & 0x0fu)) run.ip = (run.ip + (uint32_t)(int32_t)displacement) & 0xffffu;
            break;
        }
        case 0x80: case 0x81: case 0x83: {
            const unsigned int osize = op == 0x80 ? 1u : size;
            const uint8_t modrm = ne_fetch8(&run);
            uint32_t value;
            ne_modrm(&run, modrm, &operand);
            value = op == 0x83 ? (uint32_t)(int32_t)(int8_t)ne_fetch8(&run) : rm_fetchsz(&run, osize);
            value = ne_alu(cpu, (modrm >> 3) & 7u, ne_get(&run, &operand, osize), value, osize);
            if (((modrm >> 3) & 7u) != 7) ne_put(&run, &operand, osize, value);
            break;
        }
        case 0x84: case 0x85: {
            const unsigned int osize = op == 0x84 ? 1u : size;
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            ne_alu(cpu, 4, ne_get(&run, &operand, osize), ne_get(&run, &reg, osize), osize);
            break;
        }
        case 0x86: case 0x87: {
            const unsigned int osize = op == 0x86 ? 1u : size;
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            uint32_t value;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            value = ne_get(&run, &operand, osize);
            ne_put(&run, &operand, osize, ne_get(&run, &reg, osize));
            ne_put(&run, &reg, osize, value);
            break;
        }
        case 0x88: case 0x89: case 0x8a: case 0x8b: {
            const unsigned int osize = (op & 1u) ? size : 1u;
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            if (op & 2u) ne_put(&run, &reg, osize, ne_get(&run, &operand, osize));
            else ne_put(&run, &operand, osize, ne_get(&run, &reg, osize));
            break;
        }
        case 0x8c: {   /* mov r/m, sreg */
            const uint8_t modrm = ne_fetch8(&run);
            ne_modrm(&run, modrm, &operand);
            ne_put(&run, &operand, 2, (uint16_t)(*ne_seg_base((int)(((modrm >> 3) & 7u) % 6u)) >> 4));
            break;
        }
        case 0x8d: {   /* lea: the offset of a memory operand, into a register */
            const uint8_t modrm = ne_fetch8(&run);
            const int segment = run.segment;
            struct ne_operand reg;
            run.segment = 3;
            ne_modrm(&run, modrm, &operand);
            run.segment = segment;
            if (operand.reg >= 0) { ne_run_unknown(&run, at); result = -1; goto done; }
            reg.reg = (modrm >> 3) & 7;
            ne_put(&run, &reg, size, (uint32_t)((operand.linear - x86_ds) & (size == 4 ? 0xffffffffu : 0xffffu)));
            break;
        }
        case 0x8e: {   /* mov sreg, r/m */
            const uint8_t modrm = ne_fetch8(&run);
            const unsigned int segment = ((modrm >> 3) & 7u) % 6u;
            if (segment == 1) { ne_run_unknown(&run, at); result = -1; goto done; }
            ne_modrm(&run, modrm, &operand);
            *ne_seg_base((int)segment) = (uint32_t)(ne_get(&run, &operand, 2) & 0xffffu) << 4;
            break;
        }
        case 0x90: break;
        case 0x98:
            if (size == 4) regs[0] = (uint32_t)(int32_t)(int16_t)regs[0];
            else regs[0] = (regs[0] & 0xffff0000u) | (uint16_t)(int8_t)regs[0];
            break;
        case 0x99:
            if (size == 4) regs[2] = (regs[0] & 0x80000000u) ? 0xffffffffu : 0u;
            else regs[2] = (regs[2] & 0xffff0000u) | ((regs[0] & 0x8000u) ? 0xffffu : 0u);
            break;
        case 0x9a: {   /* call far ptr16:16 */
            const uint32_t offset = rm_fetchsz(&run, size);
            const uint16_t segment = ne_fetch16(&run);
            rm_push(cpu, 2, x86_cs >> 4);
            rm_push(cpu, 2, run.ip);
            x86_cs = (uint32_t)segment << 4;
            run.ip = offset & 0xffffu;
            break;
        }
        case 0x9c: rm_push(cpu, 2, (uint16_t)cpu->_eflags); break;
        case 0x9d: cpu->_eflags = (cpu->_eflags & ~0x0dd5u) | (rm_pop(cpu, 2) & 0x0dd5u); break;
        case 0x9b: break;
        case 0xa0: {   /* mov al, moffs */
            const uint16_t offset = ne_fetch16(&run);
            regs[0] = (regs[0] & 0xffffff00u) | ne_rd8(&run, *ne_seg_base(run.segment >= 0 ? run.segment : 3) + offset);
            break;
        }
        case 0xa1: {
            const uint16_t offset = ne_fetch16(&run);
            const uint32_t value = rm_rd(&run, *ne_seg_base(run.segment >= 0 ? run.segment : 3) + offset, size);
            regs[0] = size == 4 ? value : (regs[0] & 0xffff0000u) | (value & 0xffffu);
            break;
        }
        case 0xa2: {
            const uint16_t offset = ne_fetch16(&run);
            ne_wr8(&run, *ne_seg_base(run.segment >= 0 ? run.segment : 3) + offset, (uint8_t)regs[0]);
            break;
        }
        case 0xa3: {
            const uint16_t offset = ne_fetch16(&run);
            rm_wr(&run, *ne_seg_base(run.segment >= 0 ? run.segment : 3) + offset, regs[0], size);
            break;
        }
        case 0x9e: cpu->_eflags = (cpu->_eflags & ~0x00d5u) | ((regs[0] >> 8) & 0xd5u); break;   /* sahf */
        case 0x9f: regs[0] = (regs[0] & 0xffff00ffu) | (((cpu->_eflags & 0xd5u) | 0x02u) << 8); break;   /* lahf */
        case 0xcf: {   /* iret */
            const uint16_t ip = pop16(cpu);
            const uint16_t cs = pop16(cpu);
            const uint16_t flags = pop16(cpu);
            cpu->_eflags = (cpu->_eflags & ~0x0dd5u) | (flags & 0x0dd5u);
            x86_cs = (uint32_t)cs << 4;
            run.ip = ip;
            break;
        }
        case 0xd4: {   /* aam */
            const uint8_t base = ne_fetch8(&run);
            if (base == 0) { fprintf(stderr, GAME_NAME ": division by zero at %05X\n", at); result = -1; goto done; }
            const uint8_t al = (uint8_t)regs[0];
            regs[0] = (regs[0] & 0xffff0000u) | ((uint32_t)(al / base) << 8) | (al % base);
            ne_logic_flags(cpu, regs[0] & 0xffu, 1);
            break;
        }
        case 0xd5: {   /* aad */
            const uint8_t base = ne_fetch8(&run);
            const uint32_t al = ((regs[0] & 0xffu) + (((regs[0] >> 8) & 0xffu) * base)) & 0xffu;
            regs[0] = (regs[0] & 0xffff0000u) | al;
            ne_logic_flags(cpu, al, 1);
            break;
        }
        case 0xd7: {   /* xlat */
            const uint32_t base = *ne_seg_base(run.segment >= 0 ? run.segment : 3);
            const uint16_t offset = (uint16_t)(regs[3] + (regs[0] & 0xffu));
            regs[0] = (regs[0] & 0xffffff00u) | ne_rd8(&run, base + offset);
            break;
        }
        case 0xa4: case 0xa5: case 0xa6: case 0xa7:
        case 0xaa: case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf: {
            const unsigned int osize = (op & 1u) ? size : 1u;
            const uint32_t source = *ne_seg_base(run.segment >= 0 ? run.segment : 3);
            const int step = (cpu->_eflags & FLAG_DF) ? -(int)osize : (int)osize;
            for (;;) {
                uint16_t si = (uint16_t)regs[6], di = (uint16_t)regs[7];
                if (rep && (regs[1] & 0xffffu) == 0) break;
                if (op == 0xa4 || op == 0xa5) {
                    rm_wr(&run, x86_es + di, rm_rd(&run, source + si, osize), osize);
                    si = (uint16_t)(si + step); di = (uint16_t)(di + step);
                } else if (op == 0xa6 || op == 0xa7) {
                    ne_alu(cpu, 7, rm_rd(&run, source + si, osize), rm_rd(&run, x86_es + di, osize), osize);
                    si = (uint16_t)(si + step); di = (uint16_t)(di + step);
                } else if (op == 0xaa || op == 0xab) {
                    rm_wr(&run, x86_es + di, regs[0], osize);
                    di = (uint16_t)(di + step);
                } else if (op == 0xac || op == 0xad) {
                    const uint32_t value = rm_rd(&run, source + si, osize);
                    regs[0] = osize == 4 ? value : (regs[0] & (osize == 2 ? 0xffff0000u : 0xffffff00u)) | (value & (osize == 2 ? 0xffffu : 0xffu));
                    si = (uint16_t)(si + step);
                } else {
                    const uint32_t value = regs[0] & (osize == 4 ? 0xffffffffu : osize == 2 ? 0xffffu : 0xffu);
                    ne_alu(cpu, 7, value, rm_rd(&run, x86_es + di, osize), osize);
                    di = (uint16_t)(di + step);
                }
                regs[6] = (regs[6] & 0xffff0000u) | si;
                regs[7] = (regs[7] & 0xffff0000u) | di;
                if (!rep) break;
                regs[1] = (regs[1] & 0xffff0000u) | ((regs[1] - 1) & 0xffffu);
                if (op == 0xa6 || op == 0xa7 || op == 0xae || op == 0xaf) {
                    if (rep == 0xf3 && !(cpu->_eflags & FLAG_ZF)) break;
                    if (rep == 0xf2 && (cpu->_eflags & FLAG_ZF)) break;
                }
            }
            break;
        }
        case 0xa8: operand.reg = 0; ne_alu(cpu, 4, ne_get(&run, &operand, 1), ne_fetch8(&run), 1); break;
        case 0xa9: operand.reg = 0; ne_alu(cpu, 4, ne_get(&run, &operand, size), rm_fetchsz(&run, size), size); break;
        case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
            operand.reg = (int)(op & 7u);
            ne_put(&run, &operand, 1, ne_fetch8(&run));
            break;
        case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf: {
            const uint32_t value = rm_fetchsz(&run, size);
            regs[op & 7u] = size == 4 ? value : (regs[op & 7u] & 0xffff0000u) | (value & 0xffffu);
            break;
        }
        case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
            const unsigned int osize = (op & 1u) ? size : 1u;
            const uint8_t modrm = ne_fetch8(&run);
            unsigned int count;
            ne_modrm(&run, modrm, &operand);
            count = op <= 0xc1 ? ne_fetch8(&run) : op <= 0xd1 ? 1u : (regs[1] & 0xffu);
            ne_put(&run, &operand, osize, ne_shift(cpu, (modrm >> 3) & 7u, ne_get(&run, &operand, osize), count, osize));
            break;
        }
        case 0xc2: case 0xc3: {
            const uint16_t ip = pop16(cpu);
            if (op == 0xc2) cpu->_esp = (cpu->_esp + ne_fetch16(&run)) & 0xffffu;
            run.ip = ip;
            break;
        }
        case 0xc4: case 0xc5: {   /* les, lds */
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            uint32_t offset, segment;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            if (operand.reg >= 0) { ne_run_unknown(&run, at); result = -1; goto done; }
            offset = rm_rd(&run, operand.linear, size);
            segment = rm_rd(&run, operand.linear + size, 2);
            ne_put(&run, &reg, size, offset);
            *ne_seg_base(op == 0xc4 ? 0 : 3) = (segment & 0xffffu) << 4;
            break;
        }
        case 0xc6: case 0xc7: {
            const unsigned int osize = op == 0xc6 ? 1u : size;
            ne_modrm(&run, ne_fetch8(&run), &operand);
            ne_put(&run, &operand, osize, rm_fetchsz(&run, osize));
            break;
        }
        case 0xc8: {   /* enter */
            const uint16_t alloc = ne_fetch16(&run);
            if (ne_fetch8(&run) != 0) { ne_run_unknown(&run, at); result = -1; goto done; }   /* nested frames */
            rm_push(cpu, 2, (uint16_t)regs[5]);
            regs[5] = (regs[5] & 0xffff0000u) | ((cpu->_esp) & 0xffffu);
            cpu->_esp = (cpu->_esp - alloc) & 0xffffu;
            break;
        }
        case 0xc9:   /* leave */
            cpu->_esp = regs[5] & 0xffffu;
            regs[5] = (regs[5] & 0xffff0000u) | pop16(cpu);
            break;
        case 0xca: case 0xcb: {
            const uint16_t arguments = op == 0xca ? ne_fetch16(&run) : 0;
            const uint16_t ip = pop16(cpu);
            const uint16_t segment = pop16(cpu);
            cpu->_esp = (cpu->_esp + arguments) & 0xffffu;
            x86_cs = (uint32_t)segment << 4;
            run.ip = ip;
            break;
        }
        case 0xcd: case 0xcc: {   /* int */
            ne_run_unknown(&run, at);
            result = -1;
            goto done;
        }
        case 0xe0: case 0xe1: case 0xe2: case 0xe3: {
            const int8_t displacement = (int8_t)ne_fetch8(&run);
            int jump;
            if (op == 0xe0 || op == 0xe1) {
                regs[1] = (regs[1] & 0xffff0000u) | ((regs[1] - 1) & 0xffffu);
                jump = (regs[1] & 0xffffu) != 0;
                if (op == 0xe0) jump = jump && !(cpu->_eflags & FLAG_ZF);
                else jump = jump && (cpu->_eflags & FLAG_ZF);
            } else if (op == 0xe2) {
                regs[1] = (regs[1] & 0xffff0000u) | ((regs[1] - 1) & 0xffffu);
                jump = (regs[1] & 0xffffu) != 0;
            } else jump = (regs[1] & 0xffffu) == 0;
            if (jump) run.ip = (run.ip + (uint32_t)(int32_t)displacement) & 0xffffu;
            break;
        }
        case 0xe4: case 0xe5: {
            const unsigned int psize = op == 0xe4 ? 1u : 2u;
            const uint32_t value = X86_InPortProcedure(ne_fetch8(&run), psize);
            regs[0] = (regs[0] & (psize == 2 ? 0xffff0000u : 0xffffff00u)) | (value & (psize == 2 ? 0xffffu : 0xffu));
            break;
        }
        case 0xe6: case 0xe7: {
            const uint8_t port = ne_fetch8(&run);
            X86_OutPortProcedure(port, op == 0xe6 ? 1u : 2u, regs[0] & (op == 0xe6 ? 0xffu : 0xffffu));
            break;
        }
        case 0xe8: {
            const uint32_t displacement = rm_fetchsz(&run, size);
            rm_push(cpu, size, run.ip);
            run.ip = (run.ip + displacement) & 0xffffu;
            break;
        }
        case 0xe9: { const uint32_t displacement = rm_fetchsz(&run, size); run.ip = (run.ip + displacement) & 0xffffu; break; }
        case 0xea: {   /* jmp far ptr16:16 */
            const uint32_t offset = rm_fetchsz(&run, size);
            const uint16_t segment = ne_fetch16(&run);
            x86_cs = (uint32_t)segment << 4;
            run.ip = offset & 0xffffu;
            break;
        }
        case 0xeb: { const int8_t displacement = (int8_t)ne_fetch8(&run); run.ip = (run.ip + (uint32_t)(int32_t)displacement) & 0xffffu; break; }
        case 0xec: case 0xed: {
            const unsigned int psize = op == 0xec ? 1u : 2u;
            const uint32_t value = X86_InPortProcedure((uint16_t)regs[2], psize);
            regs[0] = (regs[0] & (psize == 2 ? 0xffff0000u : 0xffffff00u)) | (value & (psize == 2 ? 0xffffu : 0xffu));
            break;
        }
        case 0xee: X86_OutPortProcedure((uint16_t)regs[2], 1, regs[0] & 0xffu); break;
        case 0xef: X86_OutPortProcedure((uint16_t)regs[2], 2, regs[0] & 0xffffu); break;
        case 0xf6: case 0xf7: {   /* test/not/neg/mul/imul/div/idiv r/m */
            const unsigned int osize = op == 0xf6 ? 1u : size;
            const uint32_t mask = osize == 4 ? 0xffffffffu : osize == 2 ? 0xffffu : 0xffu;
            const uint8_t modrm = ne_fetch8(&run);
            const unsigned int kind = (modrm >> 3) & 7u;
            ne_modrm(&run, modrm, &operand);
            if (kind == 0) {
                const uint32_t value = ne_get(&run, &operand, osize);
                ne_alu(cpu, 4, value, rm_fetchsz(&run, osize), osize);
            } else if (kind == 2) {
                ne_put(&run, &operand, osize, ~ne_get(&run, &operand, osize) & mask);
            } else if (kind == 3) {
                const uint32_t value = ne_get(&run, &operand, osize);
                ne_put(&run, &operand, osize, ne_alu(cpu, 5, 0, value, osize));
            } else if (kind == 4 || kind == 5) {
                const uint32_t b = ne_get(&run, &operand, osize);
                if (osize == 1) {
                    if (kind == 4) { const uint32_t p = (regs[0] & 0xffu) * (b & 0xffu); regs[0] = (regs[0] & 0xffff0000u) | (p & 0xffffu); cpu->_eflags &= ~(FLAG_CF | FLAG_OF); if (p & 0xff00u) cpu->_eflags |= FLAG_CF | FLAG_OF; }
                    else { const int32_t p = (int32_t)(int8_t)regs[0] * (int32_t)(int8_t)b; regs[0] = (regs[0] & 0xffff0000u) | ((uint32_t)p & 0xffffu); cpu->_eflags &= ~(FLAG_CF | FLAG_OF); if (p != (int32_t)(int8_t)p) cpu->_eflags |= FLAG_CF | FLAG_OF; }
                } else if (osize == 2) {
                    if (kind == 4) { const uint32_t p = (regs[0] & 0xffffu) * (b & 0xffffu); regs[0] = (regs[0] & 0xffff0000u) | (p & 0xffffu); regs[2] = (regs[2] & 0xffff0000u) | ((p >> 16) & 0xffffu); cpu->_eflags &= ~(FLAG_CF | FLAG_OF); if (p >> 16) cpu->_eflags |= FLAG_CF | FLAG_OF; }
                    else { const int32_t p = (int32_t)(int16_t)regs[0] * (int32_t)(int16_t)b; regs[0] = (regs[0] & 0xffff0000u) | ((uint32_t)p & 0xffffu); regs[2] = (regs[2] & 0xffff0000u) | (((uint32_t)p >> 16) & 0xffffu); cpu->_eflags &= ~(FLAG_CF | FLAG_OF); if (p != (int32_t)(int16_t)p) cpu->_eflags |= FLAG_CF | FLAG_OF; }
                } else {
                    if (kind == 4) { const uint64_t p = (uint64_t)regs[0] * (uint64_t)b; regs[0] = (uint32_t)p; regs[2] = (uint32_t)(p >> 32); cpu->_eflags &= ~(FLAG_CF | FLAG_OF); if (p >> 32) cpu->_eflags |= FLAG_CF | FLAG_OF; }
                    else { const int64_t p = (int64_t)(int32_t)regs[0] * (int64_t)(int32_t)b; regs[0] = (uint32_t)p; regs[2] = (uint32_t)((uint64_t)p >> 32); cpu->_eflags &= ~(FLAG_CF | FLAG_OF); if (p != (int64_t)(int32_t)p) cpu->_eflags |= FLAG_CF | FLAG_OF; }
                }
            } else if (kind == 6 || kind == 7) {
                if (!rm_divide(regs, ne_get(&run, &operand, osize), osize, kind == 7)) {
                    fprintf(stderr, GAME_NAME ": division by zero or overflow at %05X\n", at);
                    result = -1;
                    goto done;
                }
            } else {
                ne_run_unknown(&run, at);
                result = -1;
                goto done;
            }
            break;
        }
        case 0xf5: cpu->_eflags ^= FLAG_CF; break;
        case 0xf8: cpu->_eflags &= ~FLAG_CF; break;
        case 0xf9: cpu->_eflags |= FLAG_CF; break;
        case 0xfc: cpu->_eflags &= ~FLAG_DF; break;
        case 0xfd: cpu->_eflags |= FLAG_DF; break;
        case 0xfe: case 0xff: {
            const unsigned int osize = op == 0xfe ? 1u : size;
            const uint8_t modrm = ne_fetch8(&run);
            const unsigned int kind = (modrm >> 3) & 7u;
            ne_modrm(&run, modrm, &operand);
            if (kind <= 1) {
                const uint32_t cf = cpu->_eflags & FLAG_CF;
                ne_put(&run, &operand, osize, ne_alu(cpu, kind == 0 ? 0u : 5u, ne_get(&run, &operand, osize), 1, osize));
                cpu->_eflags = (cpu->_eflags & ~FLAG_CF) | cf;
            } else if (kind == 6) {
                rm_push(cpu, size, ne_get(&run, &operand, size));
            } else if (kind == 2) {   /* call near r/m */
                const uint32_t target = ne_get(&run, &operand, size);
                rm_push(cpu, size, run.ip);
                run.ip = target & 0xffffu;
            } else if (kind == 4) {   /* jmp near r/m */
                run.ip = ne_get(&run, &operand, size) & 0xffffu;
            } else if (kind == 3 || kind == 5) {   /* call/jmp far m16:16 */
                if (operand.reg >= 0) { ne_run_unknown(&run, at); result = -1; goto done; }
                const uint32_t offset = rm_rd(&run, operand.linear, size);
                const uint16_t segment = (uint16_t)rm_rd(&run, operand.linear + size, 2);
                if (kind == 3) { rm_push(cpu, 2, x86_cs >> 4); rm_push(cpu, 2, run.ip); }
                x86_cs = (uint32_t)segment << 4;
                run.ip = offset & 0xffffu;
            } else {
                ne_run_unknown(&run, at);
                result = -1;
                goto done;
            }
            break;
        }
        default:
            ne_run_unknown(&run, at);
            result = -1;
            goto done;
        }
    }
done:
    if (run.vga > 0) Game_DosVgaPlanarEnd();
    return result;
}
#endif /* GAME_DOS_NE16 (the real-mode interpreter) */
#endif /* GAME_DOS_NE16 || GAME_DOS_REAL16_INTERPRETER */

#ifdef GAME_DOS_NE16
/* The block of a linear address: 1 and its bounds */
static int ne_block_at(uint32_t linear, uint32_t *start, uint32_t *end)
{
    for (unsigned int index = 0; index < ne_block_count; index++) {
        const struct ne_block *block = &ne_blocks[index];
        if (linear >= block->base && linear - block->base < block->size) {
            *start = block->base;
            *end = block->base + block->size;
            return 1;
        }
    }
    return 0;
}

/* Runs the code at *linear if it is in a block of the program: 0 if not, 1
 * and *linear where the code goes on, -1 at an instruction it does not run */
static int ne_run_code(_cpu *cpu, uint32_t *linear)
{
    struct ne_run run;
    uint32_t *regs = &cpu->_eax;
    uint32_t steps = 0;
    int result = 1;

    if (!ne_block_at(*linear, &run.start, &run.end)) return 0;
    run.cpu = cpu;
    run.ip = (*linear - x86_cs) & 0xffffu;
    run.vga = 0;
    for (;;) {
        const uint32_t at = x86_cs + run.ip;
        unsigned int rep = 0, op;
        struct ne_operand operand;

        if (at < run.start || at >= run.end) {
            *linear = at;
            break;
        }
        if (++steps > NE_RUN_LIMIT) {
            fprintf(stderr, GAME_NAME ": code in a block of the program at %05X still runs after %u instructions\n", at, steps - 1);
            result = -1;
            break;
        }
        run.segment = -1;
        for (;;) {
            op = ne_fetch8(&run);
            if (op == 0x26 || op == 0x2e || op == 0x36 || op == 0x3e) run.segment = (int)((op >> 3) & 3u);
            else if (op == 0xf2 || op == 0xf3) rep = op;
            else break;
        }

        if (op < 0x40 && (op & 7u) < 6) {
            /* the ALU: Eb,Gb  Ev,Gv  Gb,Eb  Gv,Ev  AL,Ib  AX,Iv */
            const unsigned int alu = op >> 3, size = (op & 1u) ? 2u : 1u;
            struct ne_operand reg;
            uint32_t value;
            switch (op & 7u) {
            case 0: case 1: case 2: case 3: {
                const uint8_t modrm = ne_fetch8(&run);
                ne_modrm(&run, modrm, &operand);
                reg.reg = (modrm >> 3) & 7;
                if (op & 2u) {
                    value = ne_alu(cpu, alu, ne_get(&run, &reg, size), ne_get(&run, &operand, size), size);
                    if (alu != 7) ne_put(&run, &reg, size, value);
                } else {
                    value = ne_alu(cpu, alu, ne_get(&run, &operand, size), ne_get(&run, &reg, size), size);
                    if (alu != 7) ne_put(&run, &operand, size, value);
                }
                break;
            }
            default:
                reg.reg = 0;
                value = size == 2 ? ne_fetch16(&run) : ne_fetch8(&run);
                value = ne_alu(cpu, alu, ne_get(&run, &reg, size), value, size);
                if (alu != 7) ne_put(&run, &reg, size, value);
                break;
            }
            continue;
        }
        switch (op) {
        case 0x06: case 0x0e: case 0x16: case 0x1e:     /* push sreg */
            push16(cpu, (uint16_t)(op == 0x06 ? x86_es_sel : op == 0x0e ? x86_cs_sel : op == 0x16 ? x86_ss_sel : x86_ds_sel));
            break;
        case 0x07: x86_segment16(cpu, 0, pop16(cpu)); break;
        case 0x17: x86_segment16(cpu, 2, pop16(cpu)); break;
        case 0x1f: x86_segment16(cpu, 3, pop16(cpu)); break;
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
        case 0x48: case 0x49: case 0x4a: case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f: {
            const uint32_t cf = cpu->_eflags & FLAG_CF;
            operand.reg = (int)(op & 7u);
            ne_put(&run, &operand, 2, ne_alu(cpu, op < 0x48 ? 0u : 5u, ne_get(&run, &operand, 2), 1, 2));
            cpu->_eflags = (cpu->_eflags & ~FLAG_CF) | cf;
            break;
        }
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            push16(cpu, (uint16_t)regs[op & 7u]);
            break;
        case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f: {
            const uint16_t value = pop16(cpu);
            regs[op & 7u] = (regs[op & 7u] & 0xffff0000u) | value;
            break;
        }
        case 0x68: push16(cpu, ne_fetch16(&run)); break;
        case 0x6a: push16(cpu, (uint16_t)(int8_t)ne_fetch8(&run)); break;
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7a: case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f: {
            const int8_t displacement = (int8_t)ne_fetch8(&run);
            if (ne_condition(cpu, op & 0x0fu)) run.ip = (run.ip + (uint32_t)(int32_t)displacement) & 0xffffu;
            break;
        }
        case 0x80: case 0x81: case 0x83: {
            const unsigned int size = op == 0x80 ? 1u : 2u;
            const uint8_t modrm = ne_fetch8(&run);
            uint32_t value;
            ne_modrm(&run, modrm, &operand);
            value = op == 0x81 ? ne_fetch16(&run) : op == 0x83 ? (uint16_t)(int8_t)ne_fetch8(&run) : ne_fetch8(&run);
            value = ne_alu(cpu, (modrm >> 3) & 7u, ne_get(&run, &operand, size), value, size);
            if (((modrm >> 3) & 7u) != 7) ne_put(&run, &operand, size, value);
            break;
        }
        case 0x84: case 0x85: {
            const unsigned int size = op == 0x84 ? 1u : 2u;
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            ne_alu(cpu, 4, ne_get(&run, &operand, size), ne_get(&run, &reg, size), size);
            break;
        }
        case 0x86: case 0x87: {
            const unsigned int size = op == 0x86 ? 1u : 2u;
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            uint32_t value;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            value = ne_get(&run, &operand, size);
            ne_put(&run, &operand, size, ne_get(&run, &reg, size));
            ne_put(&run, &reg, size, value);
            break;
        }
        case 0x88: case 0x89: case 0x8a: case 0x8b: {
            const unsigned int size = (op & 1u) ? 2u : 1u;
            const uint8_t modrm = ne_fetch8(&run);
            struct ne_operand reg;
            ne_modrm(&run, modrm, &operand);
            reg.reg = (modrm >> 3) & 7;
            if (op & 2u) ne_put(&run, &reg, size, ne_get(&run, &operand, size));
            else ne_put(&run, &operand, size, ne_get(&run, &reg, size));
            break;
        }
        case 0x8c: {
            static uint32_t * const selectors[6] = { &x86_es_sel, &x86_cs_sel, &x86_ss_sel, &x86_ds_sel, &x86_fs_sel, &x86_gs_sel };
            const uint8_t modrm = ne_fetch8(&run);
            ne_modrm(&run, modrm, &operand);
            ne_put(&run, &operand, 2, *selectors[((modrm >> 3) & 7u) % 6u]);
            break;
        }
        case 0x8d: {
            const uint8_t modrm = ne_fetch8(&run);
            const int segment = run.segment;
            run.segment = 3;
            ne_modrm(&run, modrm, &operand);
            run.segment = segment;
            if (operand.reg >= 0) { ne_run_unknown(&run, at); result = -1; goto done; }
            regs[(modrm >> 3) & 7u] = (regs[(modrm >> 3) & 7u] & 0xffff0000u) | ((operand.linear - x86_ds) & 0xffffu);
            break;
        }
        case 0x8e: {
            const uint8_t modrm = ne_fetch8(&run);
            ne_modrm(&run, modrm, &operand);
            if (((modrm >> 3) & 7u) == 1) { ne_run_unknown(&run, at); result = -1; goto done; }
            x86_segment16(cpu, (modrm >> 3) & 7u, ne_get(&run, &operand, 2));
            break;
        }
        case 0x90: break;
        case 0x98: regs[0] = (regs[0] & 0xffff0000u) | (uint16_t)(int8_t)regs[0]; break;
        case 0x99: regs[2] = (regs[2] & 0xffff0000u) | ((regs[0] & 0x8000u) ? 0xffffu : 0u); break;
        case 0x9c: push16(cpu, (uint16_t)cpu->_eflags); break;
        case 0x9d: cpu->_eflags = (cpu->_eflags & ~0x0dd5u) | (pop16(cpu) & 0x0dd5u); break;
        case 0xa4: case 0xa5: case 0xaa: case 0xab: case 0xac: case 0xad: {
            const unsigned int size = (op & 1u) ? 2u : 1u;
            const uint32_t source = *ne_seg_base(run.segment >= 0 ? run.segment : 3);
            const int step = (cpu->_eflags & FLAG_DF) ? -(int)size : (int)size;
            for (;;) {
                uint16_t si = (uint16_t)regs[6], di = (uint16_t)regs[7];
                if (rep && (regs[1] & 0xffffu) == 0) break;
                if (op <= 0xa5) {
                    ne_wr8(&run, x86_es + di, ne_rd8(&run, source + si));
                    if (size == 2) ne_wr8(&run, x86_es + (uint16_t)(di + 1), ne_rd8(&run, source + (uint16_t)(si + 1)));
                    si = (uint16_t)(si + step); di = (uint16_t)(di + step);
                } else if (op <= 0xab) {
                    ne_wr8(&run, x86_es + di, (uint8_t)regs[0]);
                    if (size == 2) ne_wr8(&run, x86_es + (uint16_t)(di + 1), (uint8_t)(regs[0] >> 8));
                    di = (uint16_t)(di + step);
                } else {
                    operand.reg = -1;
                    operand.linear = source + si;
                    regs[0] = (regs[0] & (size == 2 ? 0xffff0000u : 0xffffff00u)) | ne_get(&run, &operand, size);
                    si = (uint16_t)(si + step);
                }
                regs[6] = (regs[6] & 0xffff0000u) | si;
                regs[7] = (regs[7] & 0xffff0000u) | di;
                if (!rep) break;
                regs[1] = (regs[1] & 0xffff0000u) | ((regs[1] - 1) & 0xffffu);
            }
            break;
        }
        case 0xa8: operand.reg = 0; ne_alu(cpu, 4, ne_get(&run, &operand, 1), ne_fetch8(&run), 1); break;
        case 0xa9: operand.reg = 0; ne_alu(cpu, 4, ne_get(&run, &operand, 2), ne_fetch16(&run), 2); break;
        case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4: case 0xb5: case 0xb6: case 0xb7:
            operand.reg = (int)(op & 7u);
            ne_put(&run, &operand, 1, ne_fetch8(&run));
            break;
        case 0xb8: case 0xb9: case 0xba: case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
            regs[op & 7u] = (regs[op & 7u] & 0xffff0000u) | ne_fetch16(&run);
            break;
        case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
            const unsigned int size = (op & 1u) ? 2u : 1u;
            const uint8_t modrm = ne_fetch8(&run);
            unsigned int count;
            ne_modrm(&run, modrm, &operand);
            count = op <= 0xc1 ? ne_fetch8(&run) : op <= 0xd1 ? 1u : (regs[1] & 0xffu);
            ne_put(&run, &operand, size, ne_shift(cpu, (modrm >> 3) & 7u, ne_get(&run, &operand, size), count, size));
            break;
        }
        case 0xc2: case 0xc3: {
            const uint16_t ip = pop16(cpu);
            if (op == 0xc2) cpu->_esp = (cpu->_esp + ne_fetch16(&run)) & 0xffffu;
            run.ip = ip;
            break;
        }
        case 0xc6: case 0xc7: {
            const unsigned int size = op == 0xc6 ? 1u : 2u;
            ne_modrm(&run, ne_fetch8(&run), &operand);
            ne_put(&run, &operand, size, size == 2 ? ne_fetch16(&run) : ne_fetch8(&run));
            break;
        }
        case 0xca: case 0xcb: {
            const uint16_t arguments = op == 0xca ? ne_fetch16(&run) : 0;
            const uint16_t ip = pop16(cpu);
            const uint16_t cs = pop16(cpu);
            cpu->_esp = (cpu->_esp + arguments) & 0xffffu;
            x86_segment16(cpu, 1, cs);
            run.ip = ip;
            break;
        }
        case 0xe2: case 0xe3: {
            const int8_t displacement = (int8_t)ne_fetch8(&run);
            int jump;
            if (op == 0xe2) {
                regs[1] = (regs[1] & 0xffff0000u) | ((regs[1] - 1) & 0xffffu);
                jump = (regs[1] & 0xffffu) != 0;
            } else jump = (regs[1] & 0xffffu) == 0;
            if (jump) run.ip = (run.ip + (uint32_t)(int32_t)displacement) & 0xffffu;
            break;
        }
        case 0xe4: case 0xe5: {
            const unsigned int size = op == 0xe4 ? 1u : 2u;
            const uint32_t value = X86_InPortProcedure(ne_fetch8(&run), size);
            regs[0] = (regs[0] & (size == 2 ? 0xffff0000u : 0xffffff00u)) | (value & (size == 2 ? 0xffffu : 0xffu));
            break;
        }
        case 0xe6: case 0xe7: {
            const uint8_t port = ne_fetch8(&run);
            X86_OutPortProcedure(port, op == 0xe6 ? 1u : 2u, regs[0] & (op == 0xe6 ? 0xffu : 0xffffu));
            break;
        }
        case 0xe8: {
            const uint16_t displacement = ne_fetch16(&run);
            push16(cpu, (uint16_t)run.ip);
            run.ip = (run.ip + displacement) & 0xffffu;
            break;
        }
        case 0xe9: { const uint16_t displacement = ne_fetch16(&run); run.ip = (run.ip + displacement) & 0xffffu; break; }
        case 0xeb: { const int8_t displacement = (int8_t)ne_fetch8(&run); run.ip = (run.ip + (uint32_t)(int32_t)displacement) & 0xffffu; break; }
        case 0xec: case 0xed: {
            const unsigned int size = op == 0xec ? 1u : 2u;
            const uint32_t value = X86_InPortProcedure((uint16_t)regs[2], size);
            regs[0] = (regs[0] & (size == 2 ? 0xffff0000u : 0xffffff00u)) | (value & (size == 2 ? 0xffffu : 0xffu));
            break;
        }
        case 0xee: X86_OutPortProcedure((uint16_t)regs[2], 1, regs[0] & 0xffu); break;
        case 0xef: X86_OutPortProcedure((uint16_t)regs[2], 2, regs[0] & 0xffffu); break;
        case 0xf5: cpu->_eflags ^= FLAG_CF; break;
        case 0xf8: cpu->_eflags &= ~FLAG_CF; break;
        case 0xf9: cpu->_eflags |= FLAG_CF; break;
        case 0xfc: cpu->_eflags &= ~FLAG_DF; break;
        case 0xfd: cpu->_eflags |= FLAG_DF; break;
        case 0xfe: case 0xff: {
            const unsigned int size = op == 0xfe ? 1u : 2u;
            const uint8_t modrm = ne_fetch8(&run);
            const unsigned int kind = (modrm >> 3) & 7u;
            ne_modrm(&run, modrm, &operand);
            if (kind <= 1) {
                const uint32_t cf = cpu->_eflags & FLAG_CF;
                ne_put(&run, &operand, size, ne_alu(cpu, kind == 0 ? 0u : 5u, ne_get(&run, &operand, size), 1, size));
                cpu->_eflags = (cpu->_eflags & ~FLAG_CF) | cf;
            } else if (size == 2 && kind == 6) push16(cpu, (uint16_t)ne_get(&run, &operand, 2));
            else { ne_run_unknown(&run, at); result = -1; goto done; }
            break;
        }
        default:
            ne_run_unknown(&run, at);
            result = -1;
            goto done;
        }
    }
done:
    if (run.vga > 0) Game_DosVgaPlanarEnd();
    return result;
}

/* a function of an imported module (a far call to its thunk), and the
 * return from it (the callee pops the arguments, as Pascal's do): where the
 * code goes on */
static uint32_t ne_import(_cpu *cpu, uint32_t linear)
{
    const unsigned int module = (linear - NE_THUNK_BASE) >> 16, ordinal = linear & 0xffffu;
    const char *name = ne_module_name(module);
    int arguments = -1;
    uint16_t ip, cs;

    if (strcmp(name, "KERNEL") == 0) arguments = ne_kernel(cpu, ordinal);
    else if (strcmp(name, "RTM") == 0) arguments = ne_rtm(cpu, ordinal);
    if (trace16()) fprintf(stderr, "real16: %s.%u -> ax=%04x dx=%04x\n", name, ordinal, cpu->_eax & 0xffffu, cpu->_edx & 0xffffu);
    if (arguments < 0) {
        fprintf(stderr, GAME_NAME ": %s.%u is not implemented (ax=%04x bx=%04x cx=%04x dx=%04x ds=%04x es=%04x ss:sp=%04x:%04x)\n",
                name, ordinal, cpu->_eax & 0xffffu, cpu->_ebx & 0xffffu, cpu->_ecx & 0xffffu,
                cpu->_edx & 0xffffu, x86_ds_sel, x86_es_sel, x86_ss_sel, cpu->_esp & 0xffffu);
        Game_ExitMain_Asm(255);
        return 0;
    }
    ip = pop16(cpu);
    cs = pop16(cpu);
    cpu->_esp = (cpu->_esp + (uint32_t)arguments) & 0xffffu;
    x86_segment16(cpu, 1, cs);
    return x86_cs + ip;
}

/* DPMI 0300h: a real-mode interrupt with the registers of ES:DI */
static void ne_real_interrupt(Game_DosRegs *regs, uint32_t block)
{
    Game_DosRegs real;
    uint16_t es = rd16(block + 0x22);
    const uint16_t ds = rd16(block + 0x24);
    const uint8_t vector = (uint8_t)regs->ebx;

    memcpy(&real.edi, mem(block + 0x00), 4);
    memcpy(&real.esi, mem(block + 0x04), 4);
    memcpy(&real.ebp, mem(block + 0x08), 4);
    memcpy(&real.ebx, mem(block + 0x10), 4);
    memcpy(&real.edx, mem(block + 0x14), 4);
    memcpy(&real.ecx, mem(block + 0x18), 4);
    memcpy(&real.eax, mem(block + 0x1c), 4);
    real.eflags = rd16(block + 0x20);
    real.ignored_esp = 0;
    if (vector == 0x21 && dos21(&real, (uint32_t)ds << 4, &es)) {
    } else {
        Game_DosIntSetRealModeEs(es);
        Game_DosDispatch(vector, &real);
        Game_DosIntSetRealModeEs(-1);
    }
    memcpy(mem(block + 0x00), &real.edi, 4);
    memcpy(mem(block + 0x04), &real.esi, 4);
    memcpy(mem(block + 0x08), &real.ebp, 4);
    memcpy(mem(block + 0x10), &real.ebx, 4);
    memcpy(mem(block + 0x14), &real.edx, 4);
    memcpy(mem(block + 0x18), &real.ecx, 4);
    memcpy(mem(block + 0x1c), &real.eax, 4);
    wr16(block + 0x20, (uint16_t)real.eflags);
    wr16(block + 0x22, es);
}

/* INT 31h: the part of DPMI 0.9 a 16-bit program uses */
static void ne_dpmi(Game_DosRegs *regs, uint16_t *es)
{
    const uint16_t function = Game_DosAX(regs), bx = Game_DosBX(regs);
    const uint32_t es_base = ne_ldt[*es >> 3].base, di = regs->edi & 0xffffu;
    struct ne_descriptor *descriptor = &ne_ldt[bx >> 3];
    int ok = 1;

    switch (function) {
    case 0x0000: {
        /* allocate CX descriptors */
        const uint32_t index = ne_selectors_alloc(Game_DosCX(regs));
        if (index != 0) Game_DosSetAX(regs, NE_SELECTOR(index));
        else ok = 0;
        break;
    }
    case 0x0001:
        ok = ne_selector_free(bx);
        break;
    case 0x0002: {
        /* a descriptor of a real-mode segment */
        uint32_t index;
        for (index = NE_ENV_INDEX + 1; index < NE_SELECTORS; index++)
            if (ne_ldt[index].present && ne_ldt[index].kind == (NE_KIND_DATA | 0x200u) && ne_ldt[index].base == ((uint32_t)bx << 4)) break;
        if (index == NE_SELECTORS) {
            index = ne_selectors_alloc(1);
            if (index != 0) ne_set(index, (uint32_t)bx << 4, 0xffffu, NE_KIND_DATA | 0x200u);
        }
        if (index != 0) Game_DosSetAX(regs, NE_SELECTOR(index));
        else ok = 0;
        break;
    }
    case 0x0003:
        Game_DosSetAX(regs, 8);
        break;
    case 0x0006:
        Game_DosSetCX(regs, (uint16_t)(descriptor->base >> 16));
        Game_DosSetDX(regs, (uint16_t)descriptor->base);
        ok = descriptor->present;
        break;
    case 0x0007:
        descriptor->base = ((uint32_t)Game_DosCX(regs) << 16) | Game_DosDX(regs);
        ok = descriptor->present;
        break;
    case 0x0008:
        descriptor->limit = ((uint32_t)Game_DosCX(regs) << 16) | Game_DosDX(regs);
        ok = descriptor->present;
        break;
    case 0x0009:
        /* the access rights: code or data */
        if (descriptor->present) descriptor->kind = (uint16_t)((descriptor->kind & ~NE_KIND_DATA) | ((Game_DosCX(regs) & 0x08u) ? 0 : NE_KIND_DATA));
        ok = descriptor->present;
        break;
    case 0x000a: {
        const uint16_t alias = ne_alias(bx, NE_KIND_DATA);
        if (alias != 0) Game_DosSetAX(regs, alias);
        else ok = 0;
        break;
    }
    case 0x000b: {
        /* the descriptor at ES:DI, as the CPU has it */
        uint8_t *out = mem(es_base + di);
        const uint32_t limit = descriptor->limit > 0xfffffu ? descriptor->limit >> 12 : descriptor->limit;
        out[0] = (uint8_t)limit; out[1] = (uint8_t)(limit >> 8);
        out[2] = (uint8_t)descriptor->base; out[3] = (uint8_t)(descriptor->base >> 8); out[4] = (uint8_t)(descriptor->base >> 16);
        out[5] = (descriptor->kind & NE_KIND_DATA) ? 0xf2u : 0xfau;
        out[6] = (uint8_t)(((limit >> 16) & 0x0fu) | (descriptor->limit > 0xfffffu ? 0x80u : 0));
        out[7] = (uint8_t)(descriptor->base >> 24);
        ok = descriptor->present;
        break;
    }
    case 0x000c: {
        const uint8_t *in = mem(es_base + di);
        uint32_t limit = in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)(in[6] & 0x0fu) << 16);
        if (in[6] & 0x80u) limit = (limit << 12) | 0xfffu;
        if ((bx >> 3) > NE_ENV_INDEX && (bx >> 3) < NE_SELECTORS)
            ne_set(bx >> 3, in[2] | ((uint32_t)in[3] << 8) | ((uint32_t)in[4] << 16) | ((uint32_t)in[7] << 24), limit,
                   (in[5] & 0x08u) ? NE_KIND_SEGMENT : NE_KIND_DATA);
        else ok = 0;
        break;
    }
    case 0x0100: {
        /* DOS memory: BX paragraphs; the segment in AX, the selector in DX */
        uint16_t segment;
        const uint16_t selector = ne_dos_alloc(bx, &segment);
        if (selector != 0) { Game_DosSetAX(regs, segment); Game_DosSetDX(regs, selector); }
        else { Game_DosSetAX(regs, 8); Game_DosSetBX(regs, segment); ok = 0; }
        break;
    }
    case 0x0101:
        ok = ne_dos_free(Game_DosDX(regs));
        break;
    case 0x0200:
        Game_DosSetCX(regs, rd16((uint8_t)bx * 4u + 2));
        Game_DosSetDX(regs, rd16((uint8_t)bx * 4u));
        break;
    case 0x0201:
        wr16((uint8_t)bx * 4u, Game_DosDX(regs));
        wr16((uint8_t)bx * 4u + 2, Game_DosCX(regs));
        break;
    case 0x0202:
        Game_DosSetCX(regs, ne_exceptions[bx & 0x1fu].selector);
        Game_DosSetDX(regs, ne_exceptions[bx & 0x1fu].offset);
        break;
    case 0x0203:
        ne_exceptions[bx & 0x1fu].selector = Game_DosCX(regs);
        ne_exceptions[bx & 0x1fu].offset = Game_DosDX(regs);
        break;
    case 0x0204:
        Game_DosSetCX(regs, ne_vectors[(uint8_t)bx].selector);
        Game_DosSetDX(regs, ne_vectors[(uint8_t)bx].offset);
        break;
    case 0x0205:
        if (trace16()) fprintf(stderr, "real16: protected-mode vector %02x = %04X:%04X\n", bx & 0xffu, Game_DosCX(regs), Game_DosDX(regs));
        ne_vectors[(uint8_t)bx].selector = Game_DosCX(regs);
        ne_vectors[(uint8_t)bx].offset = Game_DosDX(regs);
        break;
    case 0x0300:
    case 0x0301:
    case 0x0302:
        ne_real_interrupt(regs, es_base + di);
        break;
    case 0x0303:
        /* a real-mode callback (Ctrl-Break, the critical error): never
         * called; a BIOS address */
        Game_DosSetCX(regs, BIOS_SEGMENT);
        Game_DosSetDX(regs, BIOS_VECTOR_OFFSET);
        break;
    case 0x0304:
        break;
    case 0x0400:
        /* DPMI 0.90, 32-bit programs, a 386; the PICs at 08h and 70h */
        Game_DosSetAX(regs, 0x005a);
        Game_DosSetBX(regs, 0x0005);
        regs->ecx = (regs->ecx & 0xffffff00u) | 3u;
        Game_DosSetDX(regs, 0x0870);
        break;
    case 0x0500: {
        /* the free memory: the largest block, the rest unknown (-1) */
        uint8_t *out = mem(es_base + di);
        const uint32_t largest = ne_largest_free(), pages = ne_free_total() >> 12;
        memset(out, 0xff, 0x30);
        memcpy(out, &largest, 4);
        memcpy(out + 4, &pages, 4);
        memcpy(out + 8, &pages, 4);
        break;
    }
    case 0x0501: {
        /* BX:CX bytes; the linear address in BX:CX, the handle (the same)
         * in SI:DI */
        const struct ne_block *block = ne_block_alloc(((uint32_t)bx << 16) | Game_DosCX(regs), 0);
        if (block != NULL) {
            Game_DosSetBX(regs, (uint16_t)(block->base >> 16));
            Game_DosSetCX(regs, (uint16_t)block->base);
            regs->esi = (regs->esi & 0xffff0000u) | (block->base >> 16);
            regs->edi = (regs->edi & 0xffff0000u) | (block->base & 0xffffu);
        } else {
            Game_DosSetAX(regs, 0x8013);
            ok = 0;
        }
        break;
    }
    case 0x0502: {
        const uint32_t base = ((regs->esi & 0xffffu) << 16) | (regs->edi & 0xffffu);
        unsigned int index;
        for (index = 0; index < ne_block_count && !(ne_blocks[index].base == base && ne_blocks[index].tiles == 0); index++) {}
        if (index < ne_block_count) ne_block_free(&ne_blocks[index]);
        else ok = 0;
        break;
    }
    case 0x0600: case 0x0601: case 0x0602: case 0x0603: case 0x0702: case 0x0703:
        /* (un)locking, paging: nothing to do */
        break;
    case 0x0604:
        Game_DosSetBX(regs, 0);
        Game_DosSetCX(regs, 4096);
        break;
    case 0x0900: case 0x0901: case 0x0902: {
        /* the virtual interrupt flag: the old state in AL */
        const uint8_t old = X86_InterruptFlag ? 1 : 0;
        if (function != 0x0902) X86_InterruptFlag = function == 0x0901;
        regs->eax = (regs->eax & 0xffffff00u) | old;
        break;
    }
    default: {
        static uint16_t reported[16];
        static unsigned int count;
        unsigned int index;
        for (index = 0; index < count && reported[index] != function; index++) {}
        if (index == count) {
            if (count < sizeof(reported) / sizeof(reported[0])) reported[count++] = function;
            fprintf(stderr, GAME_NAME ": DPMI function %04X is not implemented\n", function);
        }
        Game_DosSetAX(regs, 0x8001);
        ok = 0;
        break;
    }
    }
    Game_DosSetCarry(regs, !ok);
}

/* INT 21h of protected mode: the functions that give or take a selector;
 * the others are dos21's with the base of DS */
static int ne_dos21(Game_DosRegs *regs, uint16_t *es)
{
    switch (Game_DosAH(regs)) {
    case 0x1a:
        ne_dta_selector = (uint16_t)x86_ds_sel;
        ne_dta_offset = Game_DosDX(regs);
        return 0;
    case 0x2f:
        *es = ne_dta_selector;
        Game_DosSetBX(regs, ne_dta_offset);
        return 1;
    case 0x25:
        if (trace16()) fprintf(stderr, "real16: protected-mode vector %02x = %04X:%04X\n", Game_DosAL(regs), x86_ds_sel, Game_DosDX(regs));
        ne_vectors[Game_DosAL(regs)].selector = (uint16_t)x86_ds_sel;
        ne_vectors[Game_DosAL(regs)].offset = Game_DosDX(regs);
        return 1;
    case 0x35:
        *es = ne_vectors[Game_DosAL(regs)].selector;
        Game_DosSetBX(regs, ne_vectors[Game_DosAL(regs)].offset);
        return 1;
    case 0x48: case 0x49: case 0x4a:
        /* (the program's memory is KERNEL's and DPMI's) */
        Game_DosSetBX(regs, 0);
        Game_DosError(regs, 8);
        return 1;
    case 0x4b:
        Game_DosError(regs, 2);
        return 1;
    case 0x51:
    case 0x62:
        Game_DosSetBX(regs, NE_SELECTOR(NE_PSP_INDEX));
        return 1;
    default:
        return 0;
    }
}

/* INT n of protected mode (the runtime's): DPMI, DOS, the BIOS */
static void ne_interrupt(_cpu *cpu, uint8_t number)
{
    Game_DosRegs regs;
    uint16_t es = (uint16_t)x86_es_sel;
    int done = 0;

    regs.eax = cpu->_eax; regs.ebx = cpu->_ebx; regs.ecx = cpu->_ecx; regs.edx = cpu->_edx;
    regs.esi = cpu->_esi; regs.edi = cpu->_edi; regs.ebp = cpu->_ebp; regs.ignored_esp = cpu->_esp;
    regs.eflags = cpu->_eflags;

    if (trace16()) fprintf(stderr, "real16: int %02x ax=%04x bx=%04x cx=%04x dx=%04x ds=%04x es=%04x\n",
                           number, Game_DosAX(&regs), Game_DosBX(&regs), Game_DosCX(&regs), Game_DosDX(&regs), x86_ds_sel, es);

    switch (number) {
    case 0x31:
        ne_dpmi(&regs, &es);
        done = 1;
        break;
    case 0x21:
        done = ne_dos21(&regs, &es);
        if (!done) {
            uint16_t unused = 0;
            done = dos21(&regs, x86_ds, &unused);
        }
        break;
    case 0x2f:
        /* no multiplex services (Borland's, a CD driver) */
        done = 1;
        break;
    default:
        break;
    }
    if (!done) {
        /* INT 10h AX=1002h/1012h/1017h take their table at ES:DX: the
         * base of a selector of the runtime is a paragraph's */
        Game_DosIntSetRealModeEs((x86_es & 0xfu) == 0 ? (int)(x86_es >> 4) : -1);
        Game_DosDispatch(number, &regs);
        Game_DosIntSetRealModeEs(-1);
    }

    if (trace16()) fprintf(stderr, "real16:   -> ax=%04x bx=%04x cx=%04x dx=%04x es=%04x cf=%u\n",
                           Game_DosAX(&regs), Game_DosBX(&regs), Game_DosCX(&regs), Game_DosDX(&regs), es, regs.eflags & FLAG_CF);

    cpu->_eax = regs.eax; cpu->_ebx = regs.ebx; cpu->_ecx = regs.ecx; cpu->_edx = regs.edx;
    cpu->_esi = regs.esi; cpu->_edi = regs.edi; cpu->_ebp = regs.ebp;
    cpu->_eflags = (cpu->_eflags & ~(FLAG_CF | FLAG_ZF)) | (regs.eflags & (FLAG_CF | FLAG_ZF));
    if (es != x86_es_sel) x86_segment16(cpu, 0, es);
}
#endif

#if defined(GAME_DOS_EMS) && !defined(GAME_DOS_NE16)
/* ---- EMS (INT 67h) ----
 * The part of LIM EMS 4.0 below: status, page frame, free pages, allocate,
 * map, free, version, save and restore the map (47h, 48h and 4Eh), move or
 * exchange a region (57h).  A program finds the driver by the device
 * EMMXXXX0 (Game_dosfile.c) or by that name at 000Ah of the segment of
 * INT 67h's vector (bios_init).  The page frame is plain guest memory; a map
 * writes the page that was there back to its EMS page and reads the new one
 * into the frame.  The pages of a handle are one run of the store, so an
 * allocation may find no room (88h) with enough pages free. */
#define EMS_PAGE_SIZE 0x4000u
#define EMS_TOTAL_PAGES 160u
#define EMS_FRAME_SEGMENT 0xe000u
#define EMS_HANDLES 16u
static uint8_t *ems_memory;
static unsigned char ems_page_used[EMS_TOTAL_PAGES];
static struct {
    unsigned int base, pages;
    int used;
    int saved, saved_map[4];    /* 47h, 48h */
} ems_handle[EMS_HANDLES];
static int ems_physical[4] = { -1, -1, -1, -1 };

static uint8_t *ems_mem(void)
{
    if (ems_memory == NULL) ems_memory = (uint8_t *)calloc(EMS_TOTAL_PAGES, EMS_PAGE_SIZE);
    return ems_memory;
}

/* The frame's pages are copies of the backing store's.  A logical page may be
 * in two physical pages at once (a loader that reads across a page boundary
 * through pages n and n + 1, then moves on with n + 1 in both): on the card it
 * is the same memory.  Here each physical page keeps the copy it was loaded
 * with, and a save writes back only the bytes changed since; a page loaded
 * while another physical page holds it takes that one's changes first. */
static uint8_t ems_loaded[4][EMS_PAGE_SIZE];

static uint8_t *ems_frame(int physical)
{
    return mem((EMS_FRAME_SEGMENT << 4) + (uint32_t)physical * EMS_PAGE_SIZE);
}

static void ems_save(int physical)
{
    uint8_t *frame, *store, *loaded;
    unsigned int index;

    if (physical < 0 || physical > 3 || ems_physical[physical] < 0) return;
    frame = ems_frame(physical);
    store = ems_mem() + (size_t)ems_physical[physical] * EMS_PAGE_SIZE;
    loaded = ems_loaded[physical];
    for (index = 0; index < EMS_PAGE_SIZE; index++) {
        if (frame[index] != loaded[index]) store[index] = loaded[index] = frame[index];
    }
}

static void ems_load(int physical, int page)
{
    int other;

    ems_physical[physical] = page;
    if (page < 0) memset(ems_frame(physical), 0, EMS_PAGE_SIZE);
    else {
        for (other = 0; other < 4; other++) if (other != physical && ems_physical[other] == page) ems_save(other);
        memcpy(ems_frame(physical), ems_mem() + (size_t)page * EMS_PAGE_SIZE, EMS_PAGE_SIZE);
    }
    memcpy(ems_loaded[physical], ems_frame(physical), EMS_PAGE_SIZE);
}

static void ems_map(int physical, int page)
{
    if (ems_physical[physical] == page) return;
    ems_save(physical);
    ems_load(physical, page);
}

static void ems_call(Game_DosRegs *regs)
{
    const unsigned int function = Game_DosAH(regs);
    (void)ems_mem();
    switch (function) {
    case 0x40: /* status */
        Game_DosSetAX(regs, 0x0000);
        return;
    case 0x41: /* page frame segment */
        Game_DosSetBX(regs, (uint16_t)EMS_FRAME_SEGMENT);
        Game_DosSetAX(regs, 0x0000);
        return;
    case 0x42: { /* pages: BX free, DX in all */
        unsigned int free_pages = 0, index;
        for (index = 0; index < EMS_TOTAL_PAGES; index++) if (!ems_page_used[index]) free_pages++;
        Game_DosSetBX(regs, (uint16_t)free_pages);
        Game_DosSetDX(regs, (uint16_t)EMS_TOTAL_PAGES);
        Game_DosSetAX(regs, 0x0000);
        return;
    }
    case 0x43: { /* allocate BX pages */
        const unsigned int wanted = Game_DosBX(regs);
        unsigned int start = 0, run = 0, index;
        int handle = -1;
        for (index = 0; index < EMS_HANDLES; index++) if (!ems_handle[index].used) { handle = (int)index; break; }
        if (handle < 0) { Game_DosSetAX(regs, 0x8500u); return; }
        if (wanted == 0) { Game_DosSetAX(regs, 0x8900u); return; }
        if (wanted > EMS_TOTAL_PAGES) { Game_DosSetAX(regs, 0x8700u); return; }
        for (index = 0; index < EMS_TOTAL_PAGES; index++) {
            if (!ems_page_used[index]) { if (run == 0) start = index; if (++run == wanted) break; }
            else run = 0;
        }
        if (run < wanted) { Game_DosSetAX(regs, 0x8800u); return; }
        for (index = start; index < start + wanted; index++) ems_page_used[index] = 1;
        ems_handle[handle].used = 1; ems_handle[handle].base = start; ems_handle[handle].pages = wanted;
        ems_handle[handle].saved = 0;
        Game_DosSetDX(regs, (uint16_t)(handle + 1));
        Game_DosSetAX(regs, 0x0000);
        return;
    }
    case 0x44: { /* map page: AL physical, BX logical (0xFFFF unmaps), DX handle */
        const unsigned int physical = Game_DosAL(regs);
        const unsigned int logical = Game_DosBX(regs);
        const unsigned int handle = Game_DosDX(regs);
        if (physical > 3) { Game_DosSetAX(regs, 0x8b00u); return; }
        if (logical == 0xffff) { ems_save((int)physical); ems_load((int)physical, -1); Game_DosSetAX(regs, 0x0000); return; }
        if (handle == 0 || handle > EMS_HANDLES || !ems_handle[handle - 1].used) { Game_DosSetAX(regs, 0x8300u); return; }
        if (logical >= ems_handle[handle - 1].pages) { Game_DosSetAX(regs, 0x8a00u); return; }
        ems_save((int)physical);
        ems_load((int)physical, (int)(ems_handle[handle - 1].base + logical));
        Game_DosSetAX(regs, 0x0000);
        return;
    }
    case 0x45: { /* deallocate DX handle */
        const unsigned int handle = Game_DosDX(regs);
        unsigned int index, physical;
        if (handle == 0 || handle > EMS_HANDLES || !ems_handle[handle - 1].used) { Game_DosSetAX(regs, 0x8300u); return; }
        for (index = ems_handle[handle - 1].base; index < ems_handle[handle - 1].base + ems_handle[handle - 1].pages; index++)
            ems_page_used[index] = 0;
        for (physical = 0; physical < 4; physical++) {
            if (ems_physical[physical] >= (int)ems_handle[handle - 1].base &&
                ems_physical[physical] < (int)(ems_handle[handle - 1].base + ems_handle[handle - 1].pages)) {
                ems_save((int)physical); ems_load((int)physical, -1);
            }
        }
        ems_handle[handle - 1].used = 0;
        Game_DosSetAX(regs, 0x0000);
        return;
    }
    case 0x46: /* version: AH = 0 (no error), AL = 4.0 in BCD */
        Game_DosSetAX(regs, 0x0040);
        return;
    case 0x47: case 0x48: { /* save / restore the page map of the 4 physical pages for DX handle: an
                             * interrupt handler maps its own pages in between */
        const unsigned int handle = Game_DosDX(regs);
        int physical;
        if (handle == 0 || handle > EMS_HANDLES || !ems_handle[handle - 1].used) { Game_DosSetAX(regs, 0x8300u); return; }
        if (function == 0x47) {
            if (ems_handle[handle - 1].saved) { Game_DosSetAX(regs, 0x8d00u); return; }
            for (physical = 0; physical < 4; physical++) ems_handle[handle - 1].saved_map[physical] = ems_physical[physical];
            ems_handle[handle - 1].saved = 1;
        } else {
            if (!ems_handle[handle - 1].saved) { Game_DosSetAX(regs, 0x8e00u); return; }
            for (physical = 0; physical < 4; physical++) ems_map(physical, ems_handle[handle - 1].saved_map[physical]);
            ems_handle[handle - 1].saved = 0;
        }
        Game_DosSetAX(regs, 0x0000);
        return;
    }
    case 0x57: { /* move (AL 0) or exchange (AL 1) a region; DS:SI: dword length, then the source
                  * and the destination, each a byte type (0 conventional, 1 expanded), a word
                  * handle, a word offset and a word segment (conventional) or logical page */
        const uint32_t desc = x86_ds + (regs->esi & 0xffffu);
        const uint32_t length = rd16(desc) | ((uint32_t)rd16(desc + 2) << 16);
        uint8_t *side[2];
        unsigned int index, physical;
        if (Game_DosAL(regs) > 1) { Game_DosSetAX(regs, 0x8f00u); return; }
        if (length > 0x100000u) { Game_DosSetAX(regs, 0x9600u); return; }
        /* the backing store gets the frame's pages first: they may be a side of the move */
        for (physical = 0; physical < 4; physical++) ems_save((int)physical);
        for (index = 0; index < 2; index++) {
            const uint32_t at = desc + 4 + 7 * index;
            const unsigned int handle = rd16(at + 1), offset = rd16(at + 3), segment = rd16(at + 5);
            if (mem(at)[0] == 0) {
                if (((uint32_t)segment << 4) + offset + length > 0x100000u) { Game_DosSetAX(regs, 0xa200u); return; }
                side[index] = mem(((uint32_t)segment << 4) + offset);
            }
            else {
                if (handle == 0 || handle > EMS_HANDLES || !ems_handle[handle - 1].used) { Game_DosSetAX(regs, 0x8300u); return; }
                if (offset >= EMS_PAGE_SIZE) { Game_DosSetAX(regs, 0x9500u); return; }
                if ((uint32_t)segment * EMS_PAGE_SIZE + offset + length > ems_handle[handle - 1].pages * EMS_PAGE_SIZE) {
                    Game_DosSetAX(regs, 0x9300u);
                    return;
                }
                side[index] = ems_mem() + (size_t)(ems_handle[handle - 1].base + segment) * EMS_PAGE_SIZE + offset;
            }
        }
        if (Game_DosAL(regs) == 0) memmove(side[1], side[0], length);
        else for (index = 0; index < length; index++) { const uint8_t b = side[0][index]; side[0][index] = side[1][index]; side[1][index] = b; }
        /* a side in the frame goes to its pages, then the frame gets what the
         * move wrote to a mapped page */
        for (physical = 0; physical < 4; physical++) ems_save((int)physical);
        for (physical = 0; physical < 4; physical++) if (ems_physical[physical] >= 0) ems_load((int)physical, ems_physical[physical]);
        Game_DosSetAX(regs, 0x0000);
        return;
    }
    case 0x4e: { /* the page map as the program keeps it: AL = 0 to ES:DI, 1 from DS:SI, 2 both,
                  * 3 AL = its size.  Here a word for each physical page, the page of the store
                  * or 0xFFFF */
        const unsigned int subfunction = Game_DosAL(regs);
        const uint32_t from = x86_ds + (regs->esi & 0xffffu), to = x86_es + (regs->edi & 0xffffu);
        uint16_t map[4];
        int physical;
        if (subfunction > 3) { Game_DosSetAX(regs, 0x8f00u); return; }
        if (subfunction == 3) { Game_DosSetAX(regs, (uint16_t)sizeof(map)); return; }
        if (subfunction != 0) {
            for (physical = 0; physical < 4; physical++) {
                map[physical] = rd16(from + 2u * (unsigned int)physical);
                if (map[physical] != 0xffffu && map[physical] >= EMS_TOTAL_PAGES) { Game_DosSetAX(regs, 0xa300u); return; }
            }
        }
        if (subfunction != 1)
            for (physical = 0; physical < 4; physical++) wr16(to + 2u * (unsigned int)physical, (uint16_t)ems_physical[physical]);
        if (subfunction != 0)
            for (physical = 0; physical < 4; physical++) ems_map(physical, map[physical] == 0xffffu ? -1 : (int)map[physical]);
        Game_DosSetAX(regs, 0x0000);
        return;
    }
    default:
        Game_DosSetAX(regs, 0x8400u); /* function not supported */
        return;
    }
}

#endif /* GAME_DOS_EMS */

#if defined(GAME_DOS_XMS) && !defined(GAME_DOS_NE16)
/* ---- XMS (extended memory) ----
 * The part of XMS 3.0 below: version, free memory, allocate, free, move, lock,
 * information of a handle, and the state of A20 (the guest memory always has
 * the 64 KiB above the megabyte).  No HMA, no upper memory blocks.  The program
 * calls it through the entry point INT 2Fh AX=4310h gives: a far address in
 * the upper memory area that x86_dispatch16 serves (xms_call, a far return).
 * The blocks are memory of the host: a program reaches them by the move only,
 * not at the linear address a lock gives. */
#define XMS_TOTAL_KB 8192u
#define XMS_PAD 0x10000u   /* zeroed bytes before the block space (a wrapped offset can reach here) */
#define XMS_HANDLES 64u
static uint8_t *xms_memory;
static struct { unsigned int offset_kb, size_kb, locks; int used; } xms_handle[XMS_HANDLES];
static unsigned int xms_a20_global, xms_a20_local;

static uint8_t *xms_mem(void)
{
    if (xms_memory == NULL)
        xms_memory = (uint8_t *)calloc((size_t)XMS_TOTAL_KB * 1024u + 2u * (size_t)XMS_PAD, 1);
    return xms_memory != NULL ? xms_memory + XMS_PAD : NULL;
}

/* The gaps between the blocks: the offset of the first that holds want KB, or
 * XMS_TOTAL_KB; *largest and *total (KB) of all of them */
static unsigned int xms_find(unsigned int want, unsigned int *largest, unsigned int *total)
{
    unsigned int at = 0, found = XMS_TOTAL_KB;

    *largest = *total = 0;
    while (at < XMS_TOTAL_KB) {
        unsigned int next = XMS_TOTAL_KB, after = XMS_TOTAL_KB, index;
        for (index = 0; index < XMS_HANDLES; index++) {
            if (!xms_handle[index].used || xms_handle[index].offset_kb < at || xms_handle[index].offset_kb >= next) continue;
            next = xms_handle[index].offset_kb;
            after = next + xms_handle[index].size_kb;
        }
        if (next - at > *largest) *largest = next - at;
        *total += next - at;
        if (found == XMS_TOTAL_KB && next > at && next - at >= want) found = at;
        at = after;
    }
    return found;
}

static int xms_valid(unsigned int handle)
{
    return handle != 0 && handle <= XMS_HANDLES && xms_handle[handle - 1].used;
}

static void xms_done(_cpu *cpu)
{
    cpu->_eax = (cpu->_eax & 0xffff0000u) | 1u;
}

static void xms_error(_cpu *cpu, unsigned int code)
{
    cpu->_eax &= 0xffff0000u;
    cpu->_ebx = (cpu->_ebx & 0xffffff00u) | code;
}

static uint32_t xms_rd32(uint32_t address)
{
    return (uint32_t)rd16(address) | ((uint32_t)rd16(address + 2) << 16);
}

static uint8_t *xms_block_ptr(unsigned int handle, uint32_t offs16, uint32_t count)
{
    if (handle == 0) {
        const uint32_t linear = ((offs16 >> 16) << 4) + (offs16 & 0xffffu);
        return (uint64_t)linear + count > REAL_MEMORY_END ? NULL : mem(linear);
    }
    if (!xms_valid(handle)) return NULL;
    {
        /* A real XMS driver adds the offset to the block's 32-bit linear
         * address; a negative offset such as 0xFFFFFFD2 therefore reaches a
         * few bytes before the block, not 4 GB ahead.  Extended memory begins
         * at 0x100000 here, and xms_mem() points at that address. */
        const uint32_t base = 0x100000u + xms_handle[handle - 1].offset_kb * 1024u;
        const int64_t diff = (int64_t)(uint32_t)(base + offs16) - 0x100000;
        uint8_t *m = xms_mem();
        if (m == NULL) return NULL;
        if (diff < -(int64_t)XMS_PAD) return NULL;
        if (diff + (int64_t)count > (int64_t)XMS_TOTAL_KB * 1024) return NULL;
        return m + diff;
    }
}

static void xms_call(_cpu *cpu)
{
    const unsigned int handle = cpu->_edx & 0xffffu;
    unsigned int largest, total;

    switch ((cpu->_eax >> 8) & 0xffu) {
    case 0x00: /* version: AX of XMS, BX of the driver, DX = 0: no HMA */
        cpu->_eax = (cpu->_eax & 0xffff0000u) | 0x0300u;
        cpu->_ebx = (cpu->_ebx & 0xffff0000u) | 0x0300u;
        cpu->_edx &= 0xffff0000u;
        return;
    case 0x01: case 0x02: /* the HMA: there is none */
        xms_error(cpu, 0x90);
        return;
    case 0x03: xms_a20_global = 1; xms_done(cpu); return;
    case 0x04: xms_a20_global = 0; xms_done(cpu); return;
    case 0x05: xms_a20_local++; xms_done(cpu); return;
    case 0x06: if (xms_a20_local != 0) xms_a20_local--; xms_done(cpu); return;
    case 0x07: /* A20: AX = its state */
        cpu->_eax = (cpu->_eax & 0xffff0000u) | (xms_a20_global || xms_a20_local != 0 ? 1u : 0u);
        cpu->_ebx &= 0xffffff00u;
        return;
    case 0x08: /* free memory: AX the largest block, DX all of it (KB) */
        xms_find(1, &largest, &total);
        cpu->_eax = (cpu->_eax & 0xffff0000u) | largest;
        cpu->_edx = (cpu->_edx & 0xffff0000u) | total;
        cpu->_ebx = (cpu->_ebx & 0xffffff00u) | (total == 0 ? 0xa0u : 0u);
        return;
    case 0x09: { /* allocate DX KB */
        const unsigned int kb = cpu->_edx & 0xffffu;
        const unsigned int offset = kb != 0 ? xms_find(kb, &largest, &total) : XMS_TOTAL_KB;
        unsigned int index;
        if (offset == XMS_TOTAL_KB || xms_mem() == NULL) { xms_error(cpu, 0xa0); return; }
        for (index = 0; index < XMS_HANDLES && xms_handle[index].used; index++) {}
        if (index == XMS_HANDLES) { xms_error(cpu, 0xa1); return; }
        xms_handle[index].used = 1;
        xms_handle[index].offset_kb = offset;
        xms_handle[index].size_kb = kb;
        xms_handle[index].locks = 0;
        cpu->_edx = (cpu->_edx & 0xffff0000u) | (index + 1);
        xms_done(cpu);
        return;
    }
    case 0x0a: /* free the block of DX */
        if (!xms_valid(handle)) { xms_error(cpu, 0xa2); return; }
        if (xms_handle[handle - 1].locks != 0) { xms_error(cpu, 0xab); return; }
        xms_handle[handle - 1].used = 0;
        xms_done(cpu);
        return;
    case 0x0b: { /* move: DS:SI: dword length, then the source and the destination, each a word
                  * handle (0: conventional memory) and a dword offset (or offset, segment) */
        const uint32_t block = x86_ds + (cpu->_esi & 0xffffu);
        const uint32_t count = xms_rd32(block);
        uint8_t *source, *destination;
        if (count == 0) { xms_done(cpu); return; }
        source = xms_block_ptr(rd16(block + 4), xms_rd32(block + 6), count);
        destination = xms_block_ptr(rd16(block + 10), xms_rd32(block + 12), count);
        if (source == NULL) { xms_error(cpu, 0xa3); return; }
        if (destination == NULL) { xms_error(cpu, 0xa5); return; }
        memmove(destination, source, count);
        xms_done(cpu);
        return;
    }
    case 0x0c: /* lock: DX:BX = the linear address of the block */
        if (!xms_valid(handle)) { xms_error(cpu, 0xa2); return; }
        {
            const uint32_t address = 0x100000u + xms_handle[handle - 1].offset_kb * 1024u;
            xms_handle[handle - 1].locks++;
            cpu->_ebx = (cpu->_ebx & 0xffff0000u) | (address & 0xffffu);
            cpu->_edx = (cpu->_edx & 0xffff0000u) | (address >> 16);
        }
        xms_done(cpu);
        return;
    case 0x0d: /* unlock */
        if (!xms_valid(handle)) { xms_error(cpu, 0xa2); return; }
        if (xms_handle[handle - 1].locks == 0) { xms_error(cpu, 0xaa); return; }
        xms_handle[handle - 1].locks--;
        xms_done(cpu);
        return;
    case 0x0e: { /* the block of DX: BH its locks, BL the free handles, DX its size (KB) */
        unsigned int unused = 0;
        if (!xms_valid(handle)) { xms_error(cpu, 0xa2); return; }
        for (unsigned int index = 0; index < XMS_HANDLES; index++) if (!xms_handle[index].used) unused++;
        cpu->_ebx = (cpu->_ebx & 0xffff0000u) | ((xms_handle[handle - 1].locks & 0xffu) << 8) | unused;
        cpu->_edx = (cpu->_edx & 0xffff0000u) | xms_handle[handle - 1].size_kb;
        xms_done(cpu);
        return;
    }
    default:
        xms_error(cpu, 0x80);
        return;
    }
}
#endif /* GAME_DOS_XMS */

/* ---- INT n ---- */

#ifndef GAME_DOS_NE16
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

    {
        /* a BIOS vector the program moved (a timer handler that speeds the
         * PIT up keeps the old INT 8 at another vector and calls it at the
         * BIOS's own rate): the service of the vector it came from.  The
         * BIOS's tick is the runtime's (Game_Dos16CallInterrupt): the old
         * INT 8 has nothing left to do. */
        const unsigned int moved = (unsigned int)rd16(number * 4u) - BIOS_VECTOR_OFFSET;
        if (moved < 256u && moved != number) {
            if (moved == 0x08) return;
            number = (uint8_t)moved;
        }
    }

    switch (number) {
    case 0x21:
        done = dos21(&regs, (uint32_t)ds << 4, &es);
        break;
    case 0x2f:
#ifdef GAME_DOS_XMS
        if (Game_DosAX(&regs) == 0x4300) {   /* an XMS driver is there */
            Game_DosSetAL(&regs, 0x80);
            done = 1;
            break;
        }
        if (Game_DosAX(&regs) == 0x4310) {   /* ES:BX its entry point */
            Game_DosSetBX(&regs, 0x0000);
            es = XMS_ENTRY_SEGMENT;
            done = 1;
            break;
        }
#endif
        done = Game_DosCdCall(&regs, es);
        if (!done) { Game_DosSetAL(&regs, 0); done = 1; }
        break;
    case 0x67:
#ifdef GAME_DOS_EMS
        ems_call(&regs);
#else
        /* no EMS */
        regs.eax = (regs.eax & 0xffff00ffu) | 0x8400u;
#endif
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
    unreal_forget(0);
}
#endif

/* real_mode_vga (SR.cfg): a load or store of the translated code in the VGA
 * window goes through the planes (Game_DosVgaPlanarRead/Write: the latches,
 * the Map Mask, the write mode), as on the card.  A read leaves its value in
 * x86_vga16_value, which the load then reads; a write's store goes there too. */
extern "C" uint32_t x86_vga16_value;
uint32_t x86_vga16_value;

extern "C" void CCALL x86_vga16_read(CPU, uint32_t linear, uint32_t size)
{
    int vga = 0;
    (void)cpu;
    x86_vga16_value = read_size(&vga, linear, size);
    if (vga > 0) Game_DosVgaPlanarEnd();
}

extern "C" void CCALL x86_vga16_write(CPU, uint32_t linear, uint32_t value, uint32_t size)
{
    int vga = 0;
    (void)cpu;
    write_size(&vga, linear, value, size);
    if (vga > 0) Game_DosVgaPlanarEnd();
}

/* `int n` of the translated code (SR: call x86_int16 $, n) */
extern "C" void CCALL x86_int16(CPU, uint32_t number)
{
    number &= 0xffu;
#ifdef GAME_DOS_NE16
    /* the program's handlers of DOS and DPMI (Ctrl-Break) are not run: the
     * runtime is DOS */
    if (number != 0x21 && number != 0x31 && !vector_is_bios((uint8_t)number)) {
#else
    if (!vector_is_bios((uint8_t)number)) {
#endif
        /* the program's own handler: a nested run, as the CPU would push
         * the flags and the return address */
        const _cpu saved = *cpu;
        struct seg_state segments;
        uint32_t proc;
        seg_save(&segments);
        push16(cpu, (uint16_t)(cpu->_eflags | 0x0002u));
        push16(cpu, 0);
        push16(cpu, 0);
        proc = x86_dispatch16(cpu, vector_enter(cpu, (uint8_t)number));
        if (proc != 0) {
            /* the handler's registers and flags are its results; its iret
             * popped what was pushed (and set CS to 0000, the host's) */
            run_proc(cpu, proc);
            x86_cs = segments.base[1];
            x86_cs_sel = segments.selector[1];
            unreal_loaded_base[1] = segments.unreal_base[1];
            unreal_loaded = (unreal_loaded & ~2u) | (segments.unreal_loaded & 2u);
            return;
        }
        *cpu = saved;
        seg_restore(&segments);
    }
#ifdef GAME_DOS_NE16
    ne_interrupt(cpu, (uint8_t)number);
#else
    interrupt16(cpu, (uint8_t)number);
#endif
}

/* ---- the start ---- */

static void bios_init(void)
{
    /* the interrupt vectors: the BIOS's; the BIOS data */
    for (unsigned int vector = 0; vector < 256; vector++) {
        wr16(vector * 4u, (uint16_t)(BIOS_VECTOR_OFFSET + vector));
        wr16(vector * 4u + 2, BIOS_SEGMENT);
    }
#ifdef GAME_DOS_EMS
    /* the name of the EMS driver, in the segment of INT 67h's vector */
    memcpy(mem((BIOS_SEGMENT << 4) + 0x0a), "EMMXXXX0", 8);
#endif
    memset(mem(0x400), 0, 0x100);
    wr16(0x410, 0x0021);        /* equipment */
    wr16(0x413, 640);           /* memory in KiB */
    mem(0x449)[0] = 3;          /* video mode */
    wr16(0x44a, 80);            /* columns */
    mem(0x484)[0] = 24;         /* rows - 1 */
}

#ifdef GAME_DOS_NE16
/* A protected-mode program (an NE, SR's frontends/ne): SR has loaded and
 * relocated its image (real16_ne_header) and made its descriptors; the
 * segments go to their bases, CS:IP, SS:SP and DS are the NE's, ES is the
 * PSP's selector, as a DOS extender starts it. */
uint32_t Game_Dos16Start(void *cpu_pointer)
{
    _cpu *cpu = (_cpu *)cpu_pointer;
    const uint8_t *header = real16_ne_header;
    const uint8_t *image;
    uint32_t count, dynamic;

    if (commit_guest_low(GAME_DOS_NE16_MEMORY) != 0) {
        fprintf(stderr, GAME_NAME ": no guest memory for the protected-mode program (%u MiB; GAME_GUEST_LOW_MEMORY)\n",
                GAME_DOS_NE16_MEMORY >> 20);
        return 0;
    }
    bios_init();
    /* daddr: the guest address of real16_ne_image */
    image = (const uint8_t *)GAME_GUEST32_TO_PTR(ne_u32(header));
    header += 4;
    count = ne_u16(header + 10);
    dynamic = ne_u16(header + 12);

    memset(ne_ldt, 0, sizeof(ne_ldt));
    for (uint32_t index = 0; index < count; index++) {
        const uint8_t *entry = real16_ne_ldt + 16 * index;
        const uint32_t selector = ne_u16(entry), kind = ne_u16(entry + 2), base = ne_u32(entry + 4);
        const uint32_t limit = ne_u32(entry + 8), extra = ne_u32(entry + 12);
        struct ne_descriptor *descriptor = &ne_ldt[selector >> 3];

        descriptor->base = base;
        descriptor->limit = limit;
        descriptor->kind = (uint16_t)kind;
        descriptor->present = 1;
        if ((kind & 0xffu) == NE_KIND_SEGMENT) {
            if (base + limit + 1 > GAME_DOS_NE16_MEMORY || extra > limit + 1) {
                fprintf(stderr, GAME_NAME ": segment %04X (%08X, %X bytes) is out of the guest memory\n", selector, base, limit + 1);
                return 0;
            }
            /* the segment's bytes of the file (the next of the image), zeros
             * behind them */
            memcpy(mem(base), image, extra);
            image += extra;
            memset(mem(base + extra), 0, limit + 1 - extra);
        }
    }
    /* the runtime's selectors: the PSP, the BIOS's handlers, the
     * environment (the PSP has its selector at 2Ch, as a DOS extender
     * gives it) */
    ne_dynamic = dynamic;
    ne_set(NE_PSP_INDEX, DOS_PSP_ADDRESS, 0xffu, NE_KIND_DATA);
    ne_set(NE_BIOS_INDEX, NE_BIOS_BASE, 0xffu, NE_KIND_SEGMENT);
    ne_set(NE_ENV_INDEX, (uint32_t)rd16(DOS_PSP_ADDRESS + 0x2c) << 4, 0xffu, NE_KIND_DATA);
    wr16(DOS_PSP_ADDRESS + 0x2c, NE_SELECTOR(NE_ENV_INDEX));
    for (unsigned int vector = 0; vector < 256; vector++) {
        ne_vectors[vector].selector = NE_SELECTOR(NE_BIOS_INDEX);
        ne_vectors[vector].offset = (uint16_t)vector;
    }
    memset(ne_exceptions, 0, sizeof(ne_exceptions));
    /* the blocks: above the last of SR's segments, at 64 KiB */
    ne_heap_base = 0;
    for (uint32_t index = 0; index < NE_SELECTORS; index++)
        if (ne_ldt[index].present && (ne_ldt[index].kind & 0xffu) == NE_KIND_SEGMENT && ne_ldt[index].base < NE_BIOS_BASE &&
            ne_ldt[index].base + ne_ldt[index].limit + 1 > ne_heap_base)
            ne_heap_base = ne_ldt[index].base + ne_ldt[index].limit + 1;
    ne_heap_base = (ne_heap_base + 0xffffu) & ~0xffffu;
    ne_block_count = 0;
    ne_dos_count = 0;

    x86_segment16(cpu, 1, ne_u16(header));
    x86_segment16(cpu, 2, ne_u16(header + 4));
    x86_segment16(cpu, 3, ne_u16(header + 8));
    x86_segment16(cpu, 0, (dynamic << 3) | 7u);
    x86_segment16(cpu, 4, 0);
    x86_segment16(cpu, 5, 0);
    /* the wrapper of the entry (c_start_) takes 4 from esp (run_proc) */
    cpu->_esp = ne_u16(header + 6) + 4;
    /* the DOS memory above the PSP and its environment is free */
    psp_end = (uint16_t)(PSP_SEGMENT + 0x20u);
    block_count = 0;

    if (trace16()) fprintf(stderr, "real16: NE, %u descriptors, CS:IP %04X:%04X, SS:SP %04X:%04X, DS %04X, blocks from %08X\n", count,
                           x86_cs_sel, ne_u16(header + 2), x86_ss_sel, cpu->_esp - 4, x86_ds_sel, ne_heap_base);
    return cpu->_esp;
}
#else
uint32_t Game_Dos16Start(void *cpu_pointer)
{
    _cpu *cpu = (_cpu *)cpu_pointer;
    char path[1024];
    FILE *file;
    long size;
    uint8_t *data;
    uint32_t header, image, relocs, count, base = GAME_DOS_REAL16_SEGMENT;

    if (commit_guest_low(GAME_DOS_REAL16_MEMORY) != 0) {
        fprintf(stderr, GAME_NAME ": no guest memory for the real-mode program (%u KiB; GAME_GUEST_LOW_MEMORY)\n",
                GAME_DOS_REAL16_MEMORY >> 10);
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

    /* the interrupt vectors, the BIOS data; the program */
    bios_init();
    memcpy(mem(base << 4), data + header, image);
    for (uint32_t index = 0; index < count; index++) {
        const uint32_t site = (base << 4) + (W(relocs + 4 * index + 2) << 4) + W(relocs + 4 * index);
        wr16(site, (uint16_t)(rd16(site) + base));
    }
    /* the PSP, just below the image (DOS_PSP_ADDRESS of Game_dosmem.h): INT 20h,
     * the top of the memory given to the program, and no environment.  Only when
     * the image reaches the environment behind the PSP (a program loaded right
     * above it): a program loaded higher keeps the PSP and the environment
     * Game_dosmain.c made, whose pointer its start-up may read. */
    if ((base << 4) < DOS_PSP_ADDRESS + 0x200u) {
        memset(mem(DOS_PSP_ADDRESS), 0, 0x100u);
        wr16(DOS_PSP_ADDRESS + 0x00, 0x20cdu);
        wr16(DOS_PSP_ADDRESS + 0x02, (uint16_t)TOP_SEGMENT);
        wr16(DOS_PSP_ADDRESS + 0x2c, 0x0000u);
    }

    /* DS = ES = the PSP; SS:SP; the PSP's block is all the memory */
    x86_ds = x86_es = DOS_PSP_ADDRESS;
    x86_ss = ((W(0x0e) + base) & 0xffffu) << 4;
    x86_cs = ((W(0x16) + base) & 0xffffu) << 4;
    unreal_loaded = 0;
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

#endif
