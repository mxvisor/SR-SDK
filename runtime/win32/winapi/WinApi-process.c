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

/* The kernel32 functions that a Win32 program's startup (the CRT, the first
 * checks) and its memory, locale and time calls need, as the layer answers them:
 * the process, the heap (Heap*, Global*, Local*, Virtual*), code page and locale,
 * the standard handles, the environment, time, wide characters.  A game says
 * what is its own in Game_hooks.h:
 *
 *   GAME_MAIN_FILENAME      the original's file name (module file name, command line)
 *   GAME_MODULE_PATH_SEP    optional: "\\" or "/" (default) between the working
 *                           directory and the file name of GetModuleFileNameA
 *   GAME_EXTRA_PROCS(X)     optional: X(name) for each export besides the layer's own
 *                           that GetProcAddress hands out (name_asm2c must exist)
 *   GAME_PROC_LOOKUP(name)  optional: the guest address of an export whose name is no
 *                           C identifier (a decorated one, "_Driver_init@0"), or 0;
 *                           asked before the table
 *
 * The program's arguments come from Winapi_SetCommandLine (WinApi.h), which the
 * port's main() calls.  Guest pointers: the recompiled code stores 32-bit
 * addresses (host value minus pointer_offset); arguments arrive as raw uint32_t. */

#include "WinApi.h"
#include "Game_memory.h"
#include "CLIB.h"
#include "Game_hooks.h"
#include "WinApi-d3d.h"
#include "WinApi-dsound.h"
#include "Game_gl.h"
#ifdef GAME_GLIDE
#include "Glide2x.h"
#endif
#ifdef GAME_WINDIRECT
#include "WinDirect.h"
#endif

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#ifndef WINAPI_MODULE_PATH_SEP
#ifdef GAME_MODULE_PATH_SEP
#define WINAPI_MODULE_PATH_SEP GAME_MODULE_PATH_SEP
#else
#define WINAPI_MODULE_PATH_SEP "/"
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- version */

uint32_t CCALL GetVersion_c(void)
{
    /* Windows 95, version 4.0; the high bit marks 9x for IsWin9x checks. */
    return 0x80000004u;
}

uint32_t CCALL GetVersionExA_c(uint32_t a0)
{
    uint32_t *info;

    if (a0 == 0) return 0;
    info = (uint32_t *)GUEST_MEM(a0);
    /* OSVERSIONINFOA: Windows 95 (4.0, build 950, VER_PLATFORM_WIN32_WINDOWS) */
    if (info[0] < 20) return 0;
    info[1] = 4;
    info[2] = 0;
    info[3] = 950;
    info[4] = 1;
    if (info[0] >= 24) ((char *)info)[20] = 0;
    return 1;
}

/* -------------------------------------------------------- module / process */

uint32_t CCALL GetModuleHandleA_c(uint32_t a0)
{
    (void)a0;
    /* The original ImageBase; only ever compared for equality/passed to the
     * window class, so any stable non-null value works. */
    return 0x00400000u;
}

uint32_t CCALL GetModuleFileNameA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    char path[4096];
    char *dst;
    size_t length;

    (void)a0;
    if (a1 == 0 || a2 == 0) return 0;
    if (getcwd(path, sizeof(path)) != NULL)
    {
        size_t used = strlen(path);
        /* the program cuts the file name off at the last separator */
        if (used + sizeof(GAME_MAIN_FILENAME) + 2 < sizeof(path)) strcat(path, WINAPI_MODULE_PATH_SEP GAME_MAIN_FILENAME);
    }
    else
    {
        strcpy(path, GAME_MAIN_FILENAME);
    }
    dst = (char *)GUEST_MEM(a1);
    length = strlen(path);
    if (length >= a2) length = a2 - 1;
    memcpy(dst, path, length);
    dst[length] = 0;
    return (uint32_t)length;
}

static char *winapi_command_line;
static int winapi_argc;
static char **winapi_argv;

/* main.c hands over the port's arguments (its own options already taken out);
 * the program reads its switches from the command line the CRT gets here. */
void Winapi_SetCommandLine(int argc, char *argv[])
{
    winapi_argc = argc;
    winapi_argv = argv;
}

uint32_t CCALL GetCommandLineA_c(void)
{
    if (winapi_command_line == NULL)
    {
        static const char program[] = "\"" GAME_MAIN_FILENAME "\"";
        size_t length = sizeof(program);
        int index;
        char *text;

        for (index = 1; index < winapi_argc; index++) length += strlen(winapi_argv[index]) + 3;
#ifdef GAME_COMMAND_LINE_ARGS
        length += sizeof(GAME_COMMAND_LINE_ARGS) + 1;
#endif
#ifdef GAME_DIRECT3D_ARG
        length += sizeof(GAME_DIRECT3D_ARG) + 1;
#endif
#ifdef GAME_DIRECT3D_ANTIALIAS_ARG
        length += sizeof(GAME_DIRECT3D_ANTIALIAS_ARG) + 1;
#endif
        winapi_command_line = (char *)x86_malloc((unsigned int)length);
        if (winapi_command_line == NULL) return 0;

        text = winapi_command_line;
        strcpy(text, program);
#ifdef GAME_COMMAND_LINE_ARGS
        /* the game's own switches the port always gives, first (a game may read
         * only the first character of its command line) */
        strcat(text, " " GAME_COMMAND_LINE_ARGS);
#endif
        for (index = 1; index < winapi_argc; index++)
        {
            /* the CRT splits at blanks; quote an argument that has one */
            int quote = (strchr(winapi_argv[index], ' ') != NULL) || (strchr(winapi_argv[index], '\t') != NULL);
            text += strlen(text);
            sprintf(text, quote ? " \"%s\"" : " %s", winapi_argv[index]);
        }
#ifdef GAME_DIRECT3D_ARG
        /* the switch with which the game takes its Direct3D device */
        if (Winapi_Direct3DEnabled()) strcat(text, " " GAME_DIRECT3D_ARG);
#endif
#ifdef GAME_DIRECT3D_ANTIALIAS_ARG
        /* the game's own switch of the antialiasing (D3DRENDERSTATE_ANTIALIAS),
         * given with Display_Antialiasing on */
        if (Winapi_Direct3DEnabled() && (Game_GlAntialiasing() != 0)) strcat(text, " " GAME_DIRECT3D_ANTIALIAS_ARG);
#endif
    }
    return GUEST_ADDR(winapi_command_line);
}

uint32_t CCALL GetStartupInfoA_c(uint32_t a0)
{
    if (a0 != 0)
    {
        /* STARTUPINFOA is 68 bytes on Win32; cb must be its size. */
        memset(GUEST_MEM(a0), 0, 68);
        *(uint32_t *)GUEST_MEM(a0) = 68;
    }
    return 0;
}

/* ------------------------------------------------------------ library load */

/* The DLLs of the original that the build recompiled as modules (dll_modules= of
 * game.cfg; the build defines GAME_DLL_MODULES(X) as X(name)...): LoadLibrary
 * hands out the module, GetProcAddress finds its exports by the name in its
 * table (<name>_dll of tools/dll_exports.py) and the entry point is run as
 * DllMain.  A library the build knows nothing of gets a pseudo handle. */
#include "WinApi-guest.h"
#ifdef GAME_HAVE_DLL_MODULES
#include "dll_modules.h"
#endif

#ifdef GAME_DLL_MODULES
#define DLL_MODULE_EXTERN(name) extern uint32_t name##_dll[];
GAME_DLL_MODULES(DLL_MODULE_EXTERN)

struct dll_module { const char *name; const uint32_t *table; int loaded; };
#define DLL_MODULE_ENTRY(name) { #name, name##_dll, 0 },
static struct dll_module dll_modules[] = { GAME_DLL_MODULES(DLL_MODULE_ENTRY) };
#define DLL_MODULE_COUNT (sizeof(dll_modules) / sizeof(dll_modules[0]))
#define DLL_MODULE_HANDLE_BASE 0x00070000u

static struct dll_module *dll_module_by_handle(uint32_t handle)
{
    if (handle < DLL_MODULE_HANDLE_BASE) return NULL;
    handle -= DLL_MODULE_HANDLE_BASE;
    if ((handle & 0xFFFFu) != 0 || (handle >> 16) >= DLL_MODULE_COUNT) return NULL;
    return &dll_modules[handle >> 16];
}

static void dll_module_main(struct dll_module *module, uint32_t reason)
{
    if (module->table[0] != 0)
    {
        uint32_t args[3] = { DLL_MODULE_HANDLE_BASE + (uint32_t)(module - dll_modules) * 0x10000u, reason, 0 };
        Winapi_CallGuest(module->table[0], 3, args);
    }
}

static uint32_t dll_module_load(const char *path)
{
    const char *name = path;
    size_t length;

    for (const char *c = path; *c; c++)
        if (*c == '/' || *c == '\\') name = c + 1;
    length = strlen(name);
    if (length > 4 && strcasecmp(name + length - 4, ".dll") == 0) length -= 4;
    for (size_t i = 0; i < DLL_MODULE_COUNT; i++)
    {
        if (strlen(dll_modules[i].name) == length && strncasecmp(name, dll_modules[i].name, length) == 0)
        {
            if (!dll_modules[i].loaded)
            {
                dll_modules[i].loaded = 1;
                dll_module_main(&dll_modules[i], 1);    /* DLL_PROCESS_ATTACH */
            }
            return DLL_MODULE_HANDLE_BASE + (uint32_t)i * 0x10000u;
        }
    }
    return 0;
}

static uint32_t dll_module_proc(struct dll_module *module, const char *name)
{
    for (const uint32_t *entry = module->table + 1; entry[0] != 0; entry += 2)
        if (strcmp((const char *)GUEST_MEM(entry[0]), name) == 0) return entry[1];
    return 0;
}

/* the modules the program imports by its import table (GAME_DLL_STATIC of
 * dll_modules.h): their calls are linked to the module, and Windows runs their
 * DllMain before the program's entry; Game-asm.c calls this there */
void Winapi_AttachStaticModules(void)
{
#ifdef GAME_DLL_STATIC
#define DLL_MODULE_ATTACH(name) dll_module_load(#name);
    GAME_DLL_STATIC(DLL_MODULE_ATTACH)
#undef DLL_MODULE_ATTACH
#endif
}
#else
void Winapi_AttachStaticModules(void)
{
}
#endif

uint32_t CCALL LoadLibraryA_c(uint32_t a0)
{
#ifdef GAME_DLL_MODULES
    if (a0 != 0)
    {
        uint32_t handle = dll_module_load((const char *)GUEST_MEM(a0));
        if (handle != 0) return handle;
    }
#else
    (void)a0;
#endif
    /* Pseudo handle; GetProcAddress ignores it.  Never 0 so a delay-load
     * helper sees success. */
    return 0x00060000u;
}

/* a program of the system (a 16-bit DLL such as DISPDIB.DLL) the port has not:
 * an HINSTANCE below 32 is an error, 2 the file was not found */
uint32_t CCALL LoadModule_c(uint32_t lpModuleName, uint32_t lpParameterBlock)
{
    (void)lpModuleName; (void)lpParameterBlock;
    return 2;
}

uint32_t CCALL FreeLibrary_c(uint32_t a0)
{
    /* A module stays in memory with its data as it is (no DllMain with DLL_PROCESS_DETACH):
     * the image is part of the program and not unmapped, and a later LoadLibrary of it would
     * start from the data the first run left; it does not run DllMain a second time either */
    (void)a0;
    return 1;
}

struct winapi_proc { const char *name; void (*proc)(void); };

#define WINAPI_PROC_EXTERN(name) extern void name##_asm2c(void);
#define WINAPI_PROC_ENTRY(name) { #name, name##_asm2c },
WINAPI_PROC_EXTERN(MessageBoxA)
WINAPI_PROC_EXTERN(DirectDrawCreate)
WINAPI_PROC_EXTERN(DirectDrawCreateClipper)
WINAPI_PROC_EXTERN(DirectSoundCreate)
#ifdef GAME_EXTRA_PROCS
GAME_EXTRA_PROCS(WINAPI_PROC_EXTERN)
#endif

/* what the guest may ask for with GetProcAddress: the exports of the layer that
 * a program loads late; a game adds its own with GAME_EXTRA_PROCS(X) in
 * Game_hooks.h (X(DirectInputCreateA) X(...)) */
static const struct winapi_proc winapi_proc_table[] = {
    WINAPI_PROC_ENTRY(MessageBoxA)
    WINAPI_PROC_ENTRY(DirectDrawCreate)
    WINAPI_PROC_ENTRY(DirectDrawCreateClipper)
    WINAPI_PROC_ENTRY(DirectSoundCreate)
#ifdef GAME_EXTRA_PROCS
    GAME_EXTRA_PROCS(WINAPI_PROC_ENTRY)
#endif
};

uint32_t CCALL GetProcAddress_c(uint32_t a0, uint32_t a1)
{
    const char *name;

    if (a1 == 0) return 0;
    name = (const char *)GUEST_MEM(a1);
#ifdef GAME_DLL_MODULES
    {
        struct dll_module *module = dll_module_by_handle(a0);
        if (module != NULL) return dll_module_proc(module, name);
    }
#else
    (void)a0;
#endif
#ifdef GAME_GLIDE
    {
        uint32_t found = Glide2x_ProcLookup(name);
        if (found != 0) return found;
    }
#endif
#ifdef GAME_WINDIRECT
    {
        uint32_t found = WinDirect_ProcLookup(name);
        if (found != 0) return found;
    }
#endif
#ifdef GAME_PROC_LOOKUP
    {
        uint32_t found = GAME_PROC_LOOKUP(name);
        if (found != 0) return found;
    }
#endif
    for (unsigned int i = 0; i < sizeof(winapi_proc_table) / sizeof(winapi_proc_table[0]); i++)
    {
        if (strcmp(name, winapi_proc_table[i].name) == 0)
        {
            return GUEST_ADDR((void *)winapi_proc_table[i].proc);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ ole32 */

/* COM: the classes are DirectSound and those of the DLLs the build recompiled
 * (dll_modules=), found as Windows finds an in-process server: by the DLL's
 * DllGetClassObject; for any other class a game falls back to its own code */
uint32_t CCALL CoInitialize_c(uint32_t a0)
{
    (void)a0;
    return 0;                                       /* S_OK */
}

uint32_t CCALL CoUninitialize_c(void)
{
    return 0;
}

static const uint8_t clsid_directsound[16] = {   /* {47D4D946-62E8-11CF-93BC-444553540000} */
    0x46, 0xD9, 0xD4, 0x47, 0xE8, 0x62, 0xCF, 0x11, 0x93, 0xBC, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00
};
static const uint8_t iid_iclassfactory[16] = {   /* {00000001-0000-0000-C000-000000000046} */
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46
};

#ifdef GAME_DLL_MODULES
/* the class factory of a recompiled DLL makes the object: S_OK, or the DLL's
 * error; REGDB_E_CLASSNOTREG when no DLL has the class */
static uint32_t dll_module_create(uint32_t clsid, uint32_t outer, uint32_t iid, uint32_t ppv)
{
    for (size_t i = 0; i < DLL_MODULE_COUNT; i++)
    {
        uint32_t get_class = dll_module_proc(&dll_modules[i], "DllGetClassObject");
        uint32_t *scratch, factory, result;
        const uint32_t *methods;

        if (get_class == 0) continue;
        dll_module_load(dll_modules[i].name);
        /* the interface's IID and the factory's pointer, in the guest's memory */
        scratch = (uint32_t *)x86_malloc(16 + 4);
        if (scratch == NULL) return 0x8007000Eu;                    /* E_OUTOFMEMORY */
        memcpy(scratch, iid_iclassfactory, 16);
        scratch[4] = 0;
        {
            uint32_t args[3] = { clsid, GUEST_ADDR(scratch), GUEST_ADDR(scratch + 4) };
            result = Winapi_CallGuest(get_class, 3, args);
        }
        factory = scratch[4];
        x86_free(scratch);
        if (result != 0 || factory == 0) continue;                   /* CLASS_E_CLASSNOTAVAILABLE */
        /* IClassFactory: QueryInterface, AddRef, Release, CreateInstance */
        methods = (const uint32_t *)GAME_GUEST32_TO_PTR(*(const uint32_t *)GAME_GUEST32_TO_PTR(factory));
        {
            uint32_t args[4] = { factory, outer, iid, ppv };
            result = Winapi_CallGuest(methods[3], 4, args);
        }
        {
            uint32_t args[1] = { factory };
            Winapi_CallGuest(methods[2], 1, args);
        }
        return result;
    }
    return 0x80040154u;                                             /* REGDB_E_CLASSNOTREG */
}
#endif

uint32_t CCALL CoCreateInstance_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a2;
    if (a4 == 0) return 0x80004003u;                                /* E_POINTER */
    *(uint32_t *)GUEST_MEM(a4) = 0;                                 /* *ppv */
    if (a0 == 0) return 0x80070057u;                                /* E_INVALIDARG */
    if (memcmp(GUEST_MEM(a0), clsid_directsound, 16) == 0)
    {
        /* IDirectSound (or IUnknown: the same object), to be initialized by IDirectSound::Initialize */
        (void)a3;
        if (a1 != 0) return 0x80040110u;                            /* CLASS_E_NOAGGREGATION */
        return DirectSoundCreate_c(NULL, (PTR32(struct IDirectSound_c) *)GUEST_MEM(a4), NULL);
    }
#ifdef GAME_DLL_MODULES
    return dll_module_create(a0, a1, a3, a4);
#else
    (void)a1; (void)a3;
    return 0x80040154u;                                             /* REGDB_E_CLASSNOTREG */
#endif
}

/* ------------------------------------------------------------- exceptions */

static uint32_t winapi_prev_filter;

uint32_t CCALL SetUnhandledExceptionFilter_c(uint32_t a0)
{
    uint32_t old = winapi_prev_filter;
    winapi_prev_filter = a0;
    return old;
}

uint32_t CCALL UnhandledExceptionFilter_c(uint32_t a0)
{
    (void)a0;
    return 1; /* EXCEPTION_EXECUTE_HANDLER */
}

/* -------------------------------------------------------------- heap/alloc */

#define WINAPI_HEAP_MAGIC  0x544e5048u
#define WINAPI_HEAP_ZERO   0x00000008u

typedef struct { uint32_t magic; uint32_t size; } winapi_alloc_hdr;

static int winapi_heaps[8];

static uint32_t winapi_alloc(uint32_t flags, uint32_t size)
{
    uint32_t alloc_size = size;
    if (alloc_size == 0) alloc_size = 1;
    winapi_alloc_hdr *block = (winapi_alloc_hdr *)x86_malloc(alloc_size + sizeof(winapi_alloc_hdr));
    if (block == NULL) { fprintf(stderr, "[winapi_alloc FAIL size=%x]\n", size); return 0; }
    /* Always zeroed: Windows hands out fresh zero pages for most early allocations
       and the program's C++ code (e.g. a display mode list) relies on that. */
    (void)flags;
    memset(block + 1, 0, alloc_size);
    block->magic = WINAPI_HEAP_MAGIC;
    block->size = size;
    return GUEST_ADDR(block + 1);
}

static int winapi_release(uint32_t address)
{
    winapi_alloc_hdr *block;
    if (address == 0) return 1;
    void *host = GUEST_MEM(address);
    block = (winapi_alloc_hdr *)((char *)host - sizeof(winapi_alloc_hdr));
    /* Basic sanity check */
    if ((uintptr_t)block < 0x1000) return 0;
    if (block->magic != WINAPI_HEAP_MAGIC) return 0;
    block->magic = 0;
    x86_free(block);
    return 1;
}

uint32_t CCALL HeapCreate_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    for (int i = 0; i < 8; i++)
    {
        if (!winapi_heaps[i]) { winapi_heaps[i] = 1; return 0x70000000u + (uint32_t)i; }
    }
    return 0;
}

uint32_t CCALL HeapDestroy_c(uint32_t a0)
{
    (void)a0;
    return 1;
}

uint32_t CCALL HeapAlloc_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    uint32_t r;
    (void)a0;
    r = winapi_alloc(a1, a2);
    return r;
}

uint32_t CCALL HeapFree_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    uint32_t r;
    (void)a0; (void)a1;
    r = (uint32_t)winapi_release(a2);
    return r;
}

uint32_t CCALL HeapSize_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    winapi_alloc_hdr *block;
    (void)a0; (void)a1;
    if (a2 == 0) return (uint32_t)-1;
    block = (winapi_alloc_hdr *)GUEST_MEM(a2) - 1;
    if (block->magic != WINAPI_HEAP_MAGIC) return (uint32_t)-1;
    return block->size;
}

uint32_t CCALL HeapReAlloc_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    winapi_alloc_hdr *block, *grown;
    uint32_t old_size;

    (void)a0;
    if (a2 == 0) return winapi_alloc(a1, a3);
    block = (winapi_alloc_hdr *)GUEST_MEM(a2) - 1;
    if (block->magic != WINAPI_HEAP_MAGIC) return 0;
    old_size = block->size;
    grown = (winapi_alloc_hdr *)x86_realloc(block, a3 + sizeof(winapi_alloc_hdr));
    if (grown == NULL) return 0;
    grown->magic = WINAPI_HEAP_MAGIC;
    grown->size = a3;
    if ((a1 & WINAPI_HEAP_ZERO) && a3 > old_size) memset((uint8_t *)(grown + 1) + old_size, 0, a3 - old_size);
    return GUEST_ADDR(grown + 1);
}

uint32_t CCALL GlobalAlloc_c(uint32_t a0, uint32_t a1)
{
    /* GMEM_ZEROINIT (0x40) must zero the block; MOVEABLE/other flags are
     * treated as a plain fixed allocation. */
    return winapi_alloc((a0 & 0x0040u) ? WINAPI_HEAP_ZERO : 0, a1);
}

uint32_t CCALL GlobalLock_c(uint32_t a0)
{
    return a0; /* a handle is the address */
}

uint32_t CCALL GlobalUnlock_c(uint32_t a0)
{
    (void)a0;
    return 0;
}

uint32_t CCALL GlobalHandle_c(uint32_t a0)
{
    return a0;
}

uint32_t CCALL GlobalFree_c(uint32_t a0)
{
    winapi_release(a0);
    return 0;
}

uint32_t CCALL GlobalSize_c(uint32_t a0)
{
    winapi_alloc_hdr *block;
    if (a0 == 0) return 0;
    block = (winapi_alloc_hdr *)GUEST_MEM(a0) - 1;
    if (block->magic != WINAPI_HEAP_MAGIC) return 0;
    return block->size;
}

uint32_t CCALL GlobalMemoryStatus_c(uint32_t a0)
{
    if (a0 != 0)
    {
        uint32_t *out = (uint32_t *)GUEST_MEM(a0);
        memset(out, 0, 32);
        out[0] = 32;          /* dwLength */
        out[1] = 50;          /* dwMemoryLoad */
        out[2] = 0x40000000u; /* dwTotalPhys  (1 GB, saturated) */
        out[3] = 0x20000000u; /* dwAvailPhys */
        out[4] = 0x40000000u; /* dwTotalPageFile */
        out[5] = 0x20000000u; /* dwAvailPageFile */
        out[6] = 0x7fffffffu; /* dwTotalVirtual */
        out[7] = 0x7fffffffu; /* dwAvailVirtual */
    }
    return 0;
}

/* WATCOM's C library grows its heap with it: LMEM_ZEROINIT (0x40) zeroes the
 * block, LMEM_MOVEABLE is a fixed block (the handle is the address, as with
 * GlobalAlloc) */
uint32_t CCALL LocalAlloc_c(uint32_t a0, uint32_t a1)
{
    return winapi_alloc((a0 & 0x0040u) ? WINAPI_HEAP_ZERO : 0, a1);
}

uint32_t CCALL LocalFree_c(uint32_t a0)
{
    winapi_release(a0);
    return 0;
}

/* A program's own pool allocator reserves a large contiguous region with
 * VirtualAlloc(MEM_RESERVE) and then commits sub-ranges inside it with
 * VirtualAlloc(addr, size, MEM_COMMIT) -- and crucially checks that the commit
 * returns the exact requested address (`cmp eax, edi` after the call).  So we map
 * the whole reserve range up front and let commits return their address. */
typedef struct va_block { struct va_block *next; uint32_t base; void *raw; } va_block;
static va_block *va_blocks = NULL;      /* what VirtualFree(MEM_RELEASE) gives back */
static pthread_mutex_t va_lock = PTHREAD_MUTEX_INITIALIZER;

static void va_remember(uint32_t base, void *raw)
{
    va_block *block = (va_block *)malloc(sizeof(*block));

    if (block == NULL) return;
    block->base = base;
    block->raw = raw;
    pthread_mutex_lock(&va_lock);
    block->next = va_blocks;
    va_blocks = block;
    pthread_mutex_unlock(&va_lock);
}

uint32_t CCALL VirtualAlloc_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    void *mem;
    uint32_t r;
    (void)a3;
    if (a2 & 0x00001000u) /* MEM_COMMIT */
    {
        if (a0 != 0)
        {
            /* Commit at a specific address inside a previously reserved (and
             * therefore already mapped) range. */
            if (a1 != 0) memset(GUEST_MEM(a0), 0, a1);
            return a0;
        }
        mem = x86_malloc(a1);
        if (mem == NULL) return 0;
        memset(mem, 0, a1);
        r = GUEST_ADDR(mem);
        va_remember(r, mem);
        return r;
    }

    /* MEM_RESERVE: map the whole range now so later commits just return their
     * address without further mapping. */
    if (a1 == 0) return 0;
    /* Windows hands out 64 KB-aligned reservations; the MSVC small-block heap
     * derives page/group indices from that alignment, so over-allocate and
     * align up (a misaligned base made free() miss its own blocks). */
    mem = x86_malloc(a1 + 0x10000u);
    if (mem == NULL) return 0;
    {
        void *raw = mem;
        uint32_t base;
        base = (GUEST_ADDR(raw) + 0xffffu) & ~0xffffu;
        mem = GUEST_MEM(base);
        memset(mem, 0, a1);
        va_remember(base, raw);
        return base;
    }
}

uint32_t CCALL VirtualFree_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a1;
    if (a0 == 0) return 1;
    if (a2 & 0x00008000u) /* MEM_RELEASE */
    {
        va_block **link, *block;

        pthread_mutex_lock(&va_lock);
        for (link = &va_blocks; (block = *link) != NULL; link = &block->next)
        {
            if (block->base == a0)
            {
                *link = block->next;
                break;
            }
        }
        pthread_mutex_unlock(&va_lock);
        /* NULL: not the base of a block, nothing to release */
        if (block != NULL)
        {
            x86_free(block->raw);
            free(block);
        }
        return 1;
    }
    /* MEM_DECOMMIT: our reserve range stays mapped, so this is a no-op */
    return 1;
}

uint32_t CCALL IsBadReadPtr_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    return 0;
}

uint32_t CCALL IsBadWritePtr_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    return 0;
}

uint32_t CCALL IsBadCodePtr_c(uint32_t a0)
{
    (void)a0;
    return 0;
}

/* ----------------------------------------------------------------- codepage */

uint32_t CCALL GetACP_c(void) { return 1252; }
uint32_t CCALL GetOEMCP_c(void) { return 437; }

uint32_t CCALL IsValidCodePage_c(uint32_t a0)
{
    (void)a0;
    return 1;
}

uint32_t CCALL IsValidLocale_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    return 1;
}

uint32_t CCALL GetUserDefaultLCID_c(void) { return 0x0409; } /* en-US */
uint32_t CCALL GetUserDefaultLangID_c(void) { return 0x0409; }

uint32_t CCALL GetCPInfo_c(uint32_t /*a0*/, uint32_t a1)
{
    if (a1 == 0) return 0;
    memset(GUEST_MEM(a1), 0, 20);
    return 1;
}

/* --------------------------------------------------------------- env / std */

uint32_t CCALL GetStdHandle_c(uint32_t a0)
{
    (void)a0;
    return (uint32_t)-1; /* INVALID_HANDLE_VALUE; a GUI program */
}

uint32_t CCALL SetStdHandle_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    return 1;
}

uint32_t CCALL GetFileType_c(uint32_t a0)
{
    (void)a0;
    return 1; /* FILE_TYPE_DISK: the CRT _open() fails on FILE_TYPE_UNKNOWN */
}

uint32_t CCALL SetHandleCount_c(uint32_t a0)
{
    return a0;
}

uint32_t CCALL FlushFileBuffers_c(uint32_t a0)
{
    (void)a0;
    return 1;
}

uint32_t CCALL SetEndOfFile_c(uint32_t a0)
{
    (void)a0;
    return 1;
}

uint32_t CCALL GetEnvironmentStrings_c(void)
{
    static char empty[2];
    return GUEST_ADDR(empty);
}

uint32_t CCALL GetEnvironmentStringsW_c(void)
{
    static uint16_t empty[2];
    return GUEST_ADDR(empty);
}

uint32_t CCALL FreeEnvironmentStringsA_c(uint32_t a0) { (void)a0; return 1; }
uint32_t CCALL FreeEnvironmentStringsW_c(uint32_t a0) { (void)a0; return 1; }

/* ------------------------------------------------------------- clib strings */

uint32_t CCALL lstrlenA_c(uint32_t a0)
{
    return (uint32_t)strlen((const char *)GUEST_MEM(a0));
}

uint32_t CCALL lstrcpyA_c(uint32_t a0, uint32_t a1)
{
    char *dst = (char *)GUEST_MEM(a0);
    const char *src = (const char *)GUEST_MEM(a1);
    strcpy(dst, src);
    return a0;
}

uint32_t CCALL lstrcatA_c(uint32_t a0, uint32_t a1)
{
    if (a0 == 0 || a1 == 0) return 0;
    strcat((char *)GUEST_MEM(a0), (const char *)GUEST_MEM(a1));
    return a0;
}

/* lstrcmpA/lstrcmpiA: -1, 0 or 1, by the bytes (Windows sorts by the locale's
 * word sort; the games compare names and keys, where the two agree) */
static uint32_t compare_strings(uint32_t a0, uint32_t a1, int ignore_case)
{
    const unsigned char *s1 = (const unsigned char *)GUEST_MEM(a0);
    const unsigned char *s2 = (const unsigned char *)GUEST_MEM(a1);
    int c1, c2;

    if (s1 == NULL) s1 = (const unsigned char *)"";
    if (s2 == NULL) s2 = (const unsigned char *)"";
    do
    {
        c1 = *s1++;
        c2 = *s2++;
        if (ignore_case)
        {
            if (c1 >= 'A' && c1 <= 'Z') c1 += 'a' - 'A';
            if (c2 >= 'A' && c2 <= 'Z') c2 += 'a' - 'A';
        }
    } while (c1 == c2 && c1 != 0);
    return (c1 < c2) ? 0xffffffffu : (c1 > c2) ? 1 : 0;
}

uint32_t CCALL lstrcmpA_c(uint32_t a0, uint32_t a1)
{
    return compare_strings(a0, a1, 0);
}

uint32_t CCALL lstrcmpiA_c(uint32_t a0, uint32_t a1)
{
    return compare_strings(a0, a1, 1);
}

uint32_t CCALL OutputDebugStringA_c(uint32_t a0)
{
    /* the program says why it gives up (no DirectX, ...) */
    if (a0 != 0) fprintf(stderr, "OutputDebugString: %s", (const char *)GUEST_MEM(a0));
    return 0;
}

/* -------------------------------------------------------------- file attrs */

void Winapi_ResolveGamePath(const char *src, char *dst);

uint32_t CCALL GetFileAttributesA_c(uint32_t a0)
{
    char path[4096], real[4096];
    struct stat st;

    if (a0 == 0) return 0xffffffffu;
    Winapi_ResolveGamePath((const char *)GUEST_MEM(a0), path);
    if (!CLIB_FindFile(path, real))
    {
        /* a directory only the write root has (the game made it) */
        char overlay[4096];

        if (CLIB_WriteOverlay(path, overlay, sizeof(overlay)) && CLIB_FindFile(overlay, real) &&
            stat(real, &st) == 0 && S_ISDIR(st.st_mode)) return 0x00000010u; /* FILE_ATTRIBUTE_DIRECTORY */
        return 0xffffffffu; /* INVALID_FILE_ATTRIBUTES */
    }
    if (stat(real, &st) == 0 && S_ISDIR(st.st_mode)) return 0x00000010u; /* FILE_ATTRIBUTE_DIRECTORY */
    return 0x00000080u; /* FILE_ATTRIBUTE_NORMAL */
}

/* ------------------------------------------------------------------- time */

/* the milliseconds of the wall clock: a program that times its frames by the
 * clock of the C library (_ftime) needs more than seconds */
static uint16_t winapi_time_milliseconds(time_t *seconds)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_REALTIME, &ts) != 0)
    {
        *seconds = time(NULL);
        return 0;
    }

    *seconds = ts.tv_sec;
    return (uint16_t)(ts.tv_nsec / 1000000);
}

uint32_t CCALL GetSystemTime_c(uint32_t a0)
{
    time_t now;
    struct tm parts;
    uint16_t *out;
    uint16_t millis;

    if (a0 == 0) return 0;
    millis = winapi_time_milliseconds(&now);
    parts = *gmtime(&now);
    out = (uint16_t *)GUEST_MEM(a0);
    out[0] = (uint16_t)(parts.tm_year + 1900);
    out[1] = (uint16_t)(parts.tm_mon + 1);
    out[2] = (uint16_t)parts.tm_wday;
    out[3] = (uint16_t)parts.tm_mday;
    out[4] = (uint16_t)parts.tm_hour;
    out[5] = (uint16_t)parts.tm_min;
    out[6] = (uint16_t)parts.tm_sec;
    out[7] = millis;
    return 0;
}

uint32_t CCALL GetLocalTime_c(uint32_t a0)
{
    time_t now;
    struct tm parts;
    uint16_t *out;
    uint16_t millis;

    if (a0 == 0) return 0;
    millis = winapi_time_milliseconds(&now);
    parts = *localtime(&now);
    out = (uint16_t *)GUEST_MEM(a0);
    out[0] = (uint16_t)(parts.tm_year + 1900);
    out[1] = (uint16_t)(parts.tm_mon + 1);
    out[2] = (uint16_t)parts.tm_wday;
    out[3] = (uint16_t)parts.tm_mday;
    out[4] = (uint16_t)parts.tm_hour;
    out[5] = (uint16_t)parts.tm_min;
    out[6] = (uint16_t)parts.tm_sec;
    out[7] = millis;
    return 0;
}

uint32_t CCALL GetTimeZoneInformation_c(uint32_t a0)
{
    if (a0 != 0) memset(GUEST_MEM(a0), 0, 172);
    return 0; /* TIME_ZONE_ID_UNKNOWN */
}

/* ------------------------------------------------------- locale conversion */

/* Western single-byte approximation of the ANSI/OEM codepages: enough for the
 * CRT startup (command line, environment) and the program's own strings. */
uint32_t CCALL WideCharToMultiByte_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                     uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7)
{
    const uint16_t *wide = (const uint16_t *)GUEST_MEM(a2);
    char *out = (char *)GUEST_MEM(a4);

    (void)a0; (void)a1; (void)a6; (void)a7;
    if (wide == NULL) return 0;
    if (a3 == (uint32_t)-1)
    {
        a3 = 0;
        while (wide[a3] != 0) a3++;
        a3++; /* include the terminating null */
    }
    if (a5 == 0) return a3;                  /* caller asks for the size */
    if (a4 == 0 || a5 < a3) return 0;
    for (uint32_t i = 0; i < a3; i++)
    {
        uint16_t c = wide[i];
        out[i] = (c < 0x100) ? (char)c : '?';
    }
    return a3;
}

uint32_t CCALL MultiByteToWideChar_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                     uint32_t a4, uint32_t a5)
{
    const uint8_t *mb = (const uint8_t *)GUEST_MEM(a2);
    uint16_t *wide = (uint16_t *)GUEST_MEM(a4);

    (void)a0; (void)a1;
    if (mb == NULL) return 0;
    if (a3 == (uint32_t)-1) a3 = (uint32_t)strlen((const char *)mb) + 1;
    if (a5 == 0) return a3;
    if (a4 == 0 || a5 < a3) return 0;
    for (uint32_t i = 0; i < a3; i++) wide[i] = (uint16_t)mb[i];
    return a3;
}

uint32_t CCALL GetStringTypeW_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    const uint16_t *src = (const uint16_t *)GUEST_MEM(a1);
    uint16_t *out = (uint16_t *)GUEST_MEM(a3);

    (void)a0;
    if (src == NULL || out == NULL) return 0;
    if (a2 == (uint32_t)-1)
    {
        a2 = 0;
        while (src[a2] != 0) a2++;
        a2++;
    }
    for (uint32_t i = 0; i < a2 && src[i] != 0; i++)
    {
        uint16_t c = src[i], type = 0;
        if (c < 0x80)
        {
            if (c >= 'A' && c <= 'Z') type |= 0x0001;
            if (c >= 'a' && c <= 'z') type |= 0x0002;
            if (c >= '0' && c <= '9') type |= 0x0004;
            if (c == ' ' || (c >= 9 && c <= 13)) type |= 0x0008;
        }
        out[i] = type;
    }
    return 1;
}

uint32_t CCALL GetStringTypeA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    const uint8_t *src = (const uint8_t *)GUEST_MEM(a2);
    uint16_t *out = (uint16_t *)GUEST_MEM(a4);

    (void)a0; (void)a1;
    if (src == NULL || out == NULL) return 0;
    if (a3 == (uint32_t)-1) a3 = (uint32_t)strlen((const char *)src) + 1;
    for (uint32_t i = 0; i < a3 && src[i] != 0; i++)
    {
        uint16_t c = src[i], type = 0;
        if (c >= 'A' && c <= 'Z') type |= 0x0001;
        if (c >= 'a' && c <= 'z') type |= 0x0002;
        if (c >= '0' && c <= '9') type |= 0x0004;
        if (c == ' ' || (c >= 9 && c <= 13)) type |= 0x0008;
        out[i] = type;
    }
    return 1;
}

uint32_t CCALL GetLocaleInfoA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1;
    if (a2 != 0 && a3 != 0) *(char *)GUEST_MEM(a2) = 0;
    return 0;
}

uint32_t CCALL GetLocaleInfoW_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1;
    if (a2 != 0 && a3 != 0) *(uint16_t *)GUEST_MEM(a2) = 0;
    return 0;
}

#ifdef __cplusplus
}
#endif
