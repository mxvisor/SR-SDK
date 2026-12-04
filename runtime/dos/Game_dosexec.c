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

/* INT 21h AH=4Bh: the other programs of a DOS game.  A program the game runs
 * (its intro, say) is recompiled into the same binary as a module of its own
 * (exe_modules= of game.cfg: its global names have the prefix <module>_, the
 * build lists them in exe_modules.h), and runs here as DOS would run it: on
 * the CPU of the game, with a PSP of its own (its command tail, a copy of the
 * environment), a program block of its own above the game's, from its entry
 * point; its INT 21h AH=4Ch comes back here.  Then the game's registers, its
 * block, its PSP and the interrupt vectors are back as they were, and AH=4Dh
 * gives the exit code.
 *
 * The program is found by its path from the current directory of C:
 * (Game_dosfile.c): a module with exe_path_<NAME>= of game.cfg is that file of
 * the game directory (two programs of one name in two directories), any other
 * by its name without the extension, in any directory.  Also behind
 * COMMAND.COM: "/C NAME args" runs NAME (WATCOM's system()); redirections
 * (>nul:) are dropped; "/C CD DIR" changes the current directory (DOS has one
 * for the whole machine, so the game's next "/C NAME" runs from there).  A
 * program that is not a module is not found (error 2), as on a disk without
 * it. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <ctype.h>

#include "Game_defs.h"
#include "Game_memory.h"
#include "Game_dosmem.h"
#include "Game_dosint.h"
#include "Game_dosregs.h"
#include "Game_dosexec.h"
#include "Game_dosfile.h"
#include "Game_dosail2.h"
#include "Game_hooks.h"
#include "llasm_cpu.h"
/* the CPU is reached by its fields here: Game_DosRegs has the same names */
#undef eax
#undef ebx
#undef ecx
#undef edx
#undef esi
#undef edi
#undef ebp
#undef esp
#undef eflags
#ifdef GAME_HAVE_EXE_MODULES
#include "exe_modules.h"
#endif

#ifndef GAME_DOS_EXEC_MEMORY
#define GAME_DOS_EXEC_MEMORY (16u << 20)
#endif
#ifndef GAME_DOS_EXEC_STACK
#define GAME_DOS_EXEC_STACK (256u << 10)
#endif

extern "C" _cpu *x86_current_cpu(void);

#ifdef GAME_EXE_MODULES
#define EXE_MODULE_EXTERN(NAME, prefix, path) \
    extern "C" void CCALL c_##prefix##_start_(CPU); \
    extern "C" unsigned char prefix##_stack_start;
GAME_EXE_MODULES(EXE_MODULE_EXTERN)

/* path: DIR/NAME.EXE of the game directory (exe_path_<NAME>=), "" for any */
struct exe_module { const char *name; const char *path; void (CCALL *entry)(CPU); unsigned char *stack_start; };
#define EXE_MODULE_ENTRY(NAME, prefix, path) { #NAME, path, &c_##prefix##_start_, &prefix##_stack_start },
static const struct exe_module modules[] = { GAME_EXE_MODULES(EXE_MODULE_ENTRY) };
#endif

/* The program running, its way back and its exit code.  A program may run
 * another one (the game's system(), INT 21h AH=4Bh): each one has a level of
 * its own, from the first (0) to GAME_DOS_PROGRAM_DEPTH - 1. */
#if defined(__GNUC__) && defined(_WIN64)
static intptr_t exec_env[GAME_DOS_PROGRAM_DEPTH][5];
#else
static jmp_buf exec_env[GAME_DOS_PROGRAM_DEPTH];
#endif
static int exec_depth;
static int exec_status[GAME_DOS_PROGRAM_DEPTH];
/* exec_code[n]: the exit code of the program the one at depth n ran last; the
 * deepest program (depth GAME_DOS_PROGRAM_DEPTH) can ask for it too */
static uint8_t exec_code[GAME_DOS_PROGRAM_DEPTH + 1];

#ifdef GAME_EXE_MODULES
static int trace_exec(void)
{
    static int enabled = -1;
    if (enabled < 0) enabled = getenv(GAME_ENV("TRACE_INT")) != NULL;
    return enabled;
}

/* strncasecmp of the C library is not on every host */
static int names_differ(const char *a, const char *b, size_t length)
{
    size_t index;
    for (index = 0; index < length; index++)
        if (toupper((unsigned char)a[index]) != toupper((unsigned char)b[index])) return 1;
    return 0;
}
#endif

#ifdef GAME_EXE_MODULES
/* the module of a program (NAME, DIR\NAME.EXE, C:\DIR\NAME.EXE; a relative one
 * from the current directory), NULL for none; `full` gets its DOS path,
 * C:\DIR\NAME.EXE, upper case */
static const struct exe_module *module_of(const char *program, size_t length, char *full, size_t size)
{
    char given[128], joined[260];
    const char *path, *name;
    size_t index, name_length;

    if (length >= sizeof(given)) return NULL;
    memcpy(given, program, length);
    given[length] = 0;
    path = Game_DosFullPath(given, joined, sizeof(joined));
    if (path[0] != 0 && path[1] == ':') path += 2;
    while (*path == '\\' || *path == '/') path++;
    name = path;
    for (index = 0; path[index] != 0; index++) if (path[index] == '\\' || path[index] == '/') name = path + index + 1;
    for (name_length = 0; name[name_length] != 0 && name[name_length] != '.'; name_length++) {}
    if (snprintf(full, size, "C:\\%s%s", path, name[name_length] == 0 ? ".EXE" : "") >= (int)size) return NULL;
    for (index = 0; full[index] != 0; index++)
        full[index] = full[index] == '/' ? '\\' : (char)toupper((unsigned char)full[index]);

    for (index = 0; index < sizeof(modules) / sizeof(modules[0]); index++) {
        const char *at = modules[index].path, *in = full + 3;
        if (at[0] == 0) continue;
        while (*at != 0 && *in != 0 && (*at == '/' ? '\\' : toupper((unsigned char)*at)) == *in) { at++; in++; }
        if (*at == 0 && *in == 0) return &modules[index];
    }
    for (index = 0; index < sizeof(modules) / sizeof(modules[0]); index++)
        if (modules[index].path[0] == 0 && strlen(modules[index].name) == name_length &&
            !names_differ(modules[index].name, name, name_length)) return &modules[index];
    return NULL;
}

/* COMMAND.COM's CD (CHDIR) of "/C CD DIR" (also "CD..", "CD\DIR"): 1 when
 * `command` is one, done */
static int internal_cd(const char *command)
{
    const char *p = command;
    size_t length;
    char dir[128];

    if (toupper((unsigned char)p[0]) == 'C' && toupper((unsigned char)p[1]) == 'D') p += 2;
    else if (strlen(p) >= 5 && !names_differ(p, "CHDIR", 5)) p += 5;
    else return 0;
    if (*p != 0 && *p != ' ' && *p != '.' && *p != '\\' && *p != '/') return 0;
    while (*p == ' ') p++;
    for (length = 0; p[length] != 0 && p[length] != ' ' && p[length] != '>' && p[length] != '<' && length < sizeof(dir) - 1; length++)
        dir[length] = p[length];
    dir[length] = 0;
    if (dir[0] != 0 && Game_DosChangeDir(dir) != 0) fprintf(stderr, GAME_NAME ": CD %s: invalid directory\n", dir);
    if (trace_exec()) fprintf(stderr, "exec CD %s: C:\\%s\n", dir, Game_DosCurrentDir());
    return 1;
}

/* The PSP of the program in a DOS block: the command tail (the args, the
 * redirections dropped), the environment of the game after it, then the
 * program's name. */
static uint32_t make_psp(const char *full, const char *args)
{
    const uint8_t *parent = Game_DosMemBase();
    uint16_t segment, env_segment;
    uint32_t address, used = 0, length = 0;
    uint8_t *psp, *env;
    const uint8_t *parent_env;
    const char *arg = args;

    address = Game_DosMemAlloc(0x400u / 16u, &segment);
    if (address == 0) return 0;
    psp = (uint8_t *)GAME_GUEST32_TO_PTR(address);
    memcpy(psp, parent, 0x80);
    while (*arg != 0 && length < 126) {
        while (*arg == ' ') arg++;
        if (*arg == 0) break;
        const char *end = arg;
        while (*end != 0 && *end != ' ') end++;
        if (*arg != '>' && *arg != '<') {
            if (length != 0) psp[0x81 + length++] = ' ';
            while (arg < end && length < 126) psp[0x81 + length++] = (uint8_t)*arg++;
        }
        arg = end;
    }
    psp[0x80] = (uint8_t)length;
    psp[0x81 + length] = 0x0d;

    /* the environment: the game's variables, the count 1, the name */
    env = psp + 0x100;
    env_segment = (uint16_t)(segment + 0x10);
    memcpy(psp + 0x2c, &env_segment, sizeof(env_segment));
    {
        uint16_t parent_segment;
        memcpy(&parent_segment, parent + 0x2c, sizeof(parent_segment));
        parent_env = (const uint8_t *)GAME_GUEST32_TO_PTR((uint32_t)parent_segment << 4);
    }
    while (used < 0x200 && parent_env[used] != 0) {
        while (used < 0x200 && parent_env[used] != 0) used++;
        used++;
    }
    if (used > 0x200) used = 0x200;
    memcpy(env, parent_env, used);
    if (used == 0) env[used++] = 0;
    env[used++] = 0;
    env[used++] = 1;
    env[used++] = 0;
    snprintf((char *)env + used, 0x300 - used, "%s", full);
    return address;
}
#endif

int Game_DosExec(Game_DosRegs *regs)
{
#ifdef GAME_EXE_MODULES
    const char *path = (const char *)GAME_GUEST32_TO_PTR(regs->edx);
    const uint8_t *block = (const uint8_t *)GAME_GUEST32_TO_PTR(regs->ebx);
    const struct exe_module *module;
    char tail[128], program[128], full[260];
    const char *args;
    uint32_t tail_address, psp, parent_psp, esp_child;
    const uint8_t *tail_data;
    size_t length;
    _cpu *cpu = x86_current_cpu(), saved_cpu;
    uint32_t vectors[256];
    int level;

    level = exec_depth;
    if ((uint8_t)regs->eax != 0 || level >= GAME_DOS_PROGRAM_DEPTH) {
        if (trace_exec()) {
            if ((uint8_t)regs->eax != 0)
                fprintf(stderr, GAME_NAME ": exec %s: overlay (AL=%u) is not supported\n", path, (unsigned)regs->eax & 0xffu);
            else
                fprintf(stderr, GAME_NAME ": exec %s: too many programs one inside another (depth %d)\n", path, level);
        }
        Game_DosError(regs, 1);
        return 1;
    }
    /* the parameter block of a 32-bit extender: the environment (offset,
     * selector), the command tail (offset, selector) */
    memcpy(&tail_address, block + 6, 4);
    tail_data = (const uint8_t *)GAME_GUEST32_TO_PTR(tail_address);
    length = tail_data[0] < sizeof(tail) - 1 ? tail_data[0] : sizeof(tail) - 1;
    memcpy(tail, tail_data + 1, length);
    tail[length] = 0;
    if (trace_exec()) fprintf(stderr, "exec depth %d: %s [%s]\n", level, path, tail);

    module = module_of(path, strlen(path), full, sizeof(full));
    args = tail;
    if (module == NULL) {
        /* COMMAND.COM /C NAME args */
        const char *name = path, *end;
        for (const char *p = path; *p != 0; p++) if (*p == '\\' || *p == '/' || *p == ':') name = p + 1;
        if (strlen(name) >= 7 && !names_differ(name, "COMMAND", 7)) {
            const char *p = tail;
            while (*p == ' ') p++;
            if ((p[0] == '/' || p[0] == '-') && toupper((unsigned char)p[1]) == 'C') {
                p += 2;
                while (*p == ' ') p++;
                if (internal_cd(p)) {
                    exec_code[exec_depth] = 0;
                    regs->eax &= 0xffff0000u;
                    Game_DosSetCarry(regs, 0);
                    return 1;
                }
                for (end = p; *end != 0 && *end != ' ' && *end != '>' && *end != '<'; end++) {}
                length = (size_t)(end - p) < sizeof(program) - 1 ? (size_t)(end - p) : sizeof(program) - 1;
                memcpy(program, p, length);
                program[length] = 0;
                module = module_of(program, length, full, sizeof(full));
                args = end;
            }
        }
    }
    if (module == NULL) {
        fprintf(stderr, GAME_NAME ": exec %s [%s]: not a program of the game\n", path, tail);
        Game_DosError(regs, 2);
        return 1;
    }

    psp = make_psp(full, args);
    if (psp == 0) {
        Game_DosError(regs, 8);
        return 1;
    }
    memcpy(&saved_cpu, cpu, sizeof(saved_cpu));
    Game_DosVectors(vectors, 0);
    parent_psp = Game_DosPsp();
    Game_DosProgramPush();
    esp_child = Game_DosProgramInit(GAME_DOS_EXEC_MEMORY, GAME_DOS_EXEC_STACK, PTR2REG(module->stack_start));
    if (esp_child == 0) {
        Game_DosProgramPop();
        Game_DosMemFree((uint16_t)(psp >> 4));
        Game_DosError(regs, 8);
        return 1;
    }
    Game_DosSetPsp(psp);
    exec_status[level] = 0;
    exec_depth = level + 1;
#if defined(__GNUC__) && defined(_WIN64)
    if (__builtin_setjmp(exec_env[level]) == 0)
#else
    if (setjmp(exec_env[level]) == 0)
#endif
    {
        cpu->_esp = esp_child;
        cpu->_eflags = 0x202u;
        module->entry(cpu);
    }
    /* what the program left running goes with its memory */
    Game_AIL2_ProgramEnded(level + 1);
    exec_depth = level;

    memcpy(cpu, &saved_cpu, sizeof(saved_cpu));
    Game_DosProgramPop();
    Game_DosSetPsp(parent_psp);
    Game_DosVectors(vectors, 1);
    Game_DosMemFree((uint16_t)(psp >> 4));
    exec_code[level] = (uint8_t)exec_status[level];
    if (trace_exec()) fprintf(stderr, "exec depth %d: %s: exit %u\n", level, module->name, exec_code[level]);
    regs->eax &= 0xffff0000u;
    Game_DosSetCarry(regs, 0);
    return 1;
#else
    fprintf(stderr, GAME_NAME ": exec %s: the game has no other programs\n", (const char *)GAME_GUEST32_TO_PTR(regs->edx));
    Game_DosError(regs, 2);
    return 1;
#endif
}

void Game_DosExecExit(uint8_t status)
{
    if (exec_depth <= 0) return;
    exec_status[exec_depth - 1] = status;
#if defined(__GNUC__) && defined(_WIN64)
    __builtin_longjmp(exec_env[exec_depth - 1], 1);
#else
    longjmp(exec_env[exec_depth - 1], 1);
#endif
}

int Game_DosExecDepth(void)
{
    return exec_depth;
}

uint8_t Game_DosExecCode(void)
{
    return exec_code[exec_depth];
}
