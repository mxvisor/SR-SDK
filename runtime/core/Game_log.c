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

/* The log file of a Windows program without a console, the report of why it
 * stopped, and the report of a crash (Game_log.h).  Elsewhere only the report
 * of a crash. */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Game_log.h"
#include "Game_memory.h"

/* the registers of the guest code of this thread (Game-asm.c) */
#ifdef __cplusplus
extern "C"
#endif
int Game_GuestRegisters(uint32_t regs[8]);

/* copies guest memory without faulting again: 0 when it is not readable */
static int Crash_Copy(void *dst, uintptr_t src, size_t size);

/* The guest's side of a crash: an address in the guest's window as the guest
 * sees it, the registers of the guest code that ran on the thread and the top
 * of its stack. */
static void Crash_GuestAddress(FILE *f, const char *what, uintptr_t address)
{
    if (address >= (uintptr_t)pointer_offset && address - (uintptr_t)pointer_offset < 0x100000000ull)
    {
        fprintf(f, "  %s: guest address %08" PRIx32 "\n", what, (uint32_t)(address - (uintptr_t)pointer_offset));
    }
}

static void Crash_Guest(FILE *f)
{
    uint32_t regs[8], stack[16];
    unsigned int index;

    if (!Game_GuestRegisters(regs)) return;
    fprintf(f, "  guest: eax=%08" PRIx32 " ecx=%08" PRIx32 " edx=%08" PRIx32 " ebx=%08" PRIx32
               " esp=%08" PRIx32 " ebp=%08" PRIx32 " esi=%08" PRIx32 " edi=%08" PRIx32 "\n",
            regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6], regs[7]);
    if (Crash_Copy(stack, (uintptr_t)pointer_offset + regs[4], sizeof(stack)))
    {
        fprintf(f, "  guest stack:");
        for (index = 0; index < 16; index++) fprintf(f, "%s %08" PRIx32, (index == 8) ? "\n              " : "", stack[index]);
        fprintf(f, "\n");
    }
}

#if !defined(_WIN32)

#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#include <dlfcn.h>
#include <dirent.h>
#include <time.h>
#include <sys/syscall.h>
#include <pthread.h>
#if defined(__ANDROID__)
#include <SDL.h>
#endif

#include "Game_defs.h"

/* guest memory is read through a pipe: write() fails with EFAULT on an
 * address that is not readable, where a read would fault again */
static int Crash_Pipe[2] = { -1, -1 };

static int Crash_Copy(void *dst, uintptr_t src, size_t size)
{
    if (Crash_Pipe[1] < 0 || write(Crash_Pipe[1], (const void *)src, size) != (ssize_t)size) return 0;
    return read(Crash_Pipe[0], dst, size) == (ssize_t)size;
}

/* A signal nobody handles ends the process without a word.  Write what is
 * known (the signal, the address, the registers, the module and offset of the
 * code that ran) to stderr, and on Android also to crash-native.txt in
 * Android/data/<package>/files/ (the log pump may not get to the end of
 * stderr before the process is gone), then let the signal take its course. */
#if defined(__ANDROID__)
static char Crash_Path[1024];
#endif

static void Crash_Symbol(FILE *f, uintptr_t value)
{
    Dl_info info;

    if (value != 0 && dladdr((void *)value, &info) != 0 && info.dli_fbase != NULL)
    {
        fprintf(f, "  %p %s+0x%" PRIxPTR "\n", (void *)value, info.dli_fname, value - (uintptr_t)info.dli_fbase);
    }
    else
    {
        fprintf(f, "  %p ?\n", (void *)value);
    }
}

/* the words of the host stack that point into a module (the return address of
 * the code that jumped away first) */
static void Crash_HostStack(FILE *f, uintptr_t sp)
{
    uintptr_t stack[32];
    unsigned int index;
    Dl_info info;

    if (!Crash_Copy(stack, sp, sizeof(stack))) return;
    fprintf(f, "  host stack, code:\n");
    for (index = 0; index < 32; index++)
        if (stack[index] != 0 && dladdr((void *)stack[index], &info) != 0 && info.dli_fbase != NULL)
            fprintf(f, "  [rsp+%02x] %s+0x%" PRIxPTR "\n", index * 8, info.dli_fname, stack[index] - (uintptr_t)info.dli_fbase);
}

/* the words of the guest stack that are return addresses into the recompiled
 * code (pointer_offset + word lies in a module): module+offset, for addr2line */
static void Crash_GuestCode(FILE *f)
{
    uint32_t regs[8], stack[64];
    unsigned int index;
    Dl_info info;

    if (!Game_GuestRegisters(regs) || !Crash_Copy(stack, (uintptr_t)pointer_offset + regs[4], sizeof(stack))) return;
    fprintf(f, "  guest stack, code:\n");
    for (index = 0; index < 64; index++)
    {
        uintptr_t value = (uintptr_t)pointer_offset + stack[index];

        if (stack[index] != 0 && dladdr((void *)value, &info) != 0 && info.dli_fbase != NULL)
            fprintf(f, "  [esp+%02x] %s+0x%" PRIxPTR "\n", index * 4, info.dli_fname, value - (uintptr_t)info.dli_fbase);
    }
}

static void Crash_Report(FILE *f, int sig, uintptr_t addr, uintptr_t pc, const ucontext_t *context)
{
    fprintf(f, "\nCRASH: signal %d (%s) at %p, pc %p", sig, strsignal(sig), (void *)addr, (void *)pc);
    fprintf(f, ", pointer_offset %p", (void *)(uintptr_t)pointer_offset);
    fprintf(f, "\n");
    /* a jump to an address outside of the code is not a read of zeros */
    Crash_GuestAddress(f, (pc == addr) ? "a jump to the address" : "the address", addr);
    Crash_Symbol(f, pc);
#if defined(__x86_64__) && defined(REG_RIP)
    {
        const greg_t *g = context->uc_mcontext.gregs;

        fprintf(f, "  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx\n"
                   "  r8 =%016llx r9 =%016llx r10=%016llx r11=%016llx\n  r12=%016llx r13=%016llx r14=%016llx r15=%016llx\n",
                (unsigned long long)g[REG_RAX], (unsigned long long)g[REG_RBX], (unsigned long long)g[REG_RCX], (unsigned long long)g[REG_RDX],
                (unsigned long long)g[REG_RSI], (unsigned long long)g[REG_RDI], (unsigned long long)g[REG_RBP], (unsigned long long)g[REG_RSP],
                (unsigned long long)g[REG_R8], (unsigned long long)g[REG_R9], (unsigned long long)g[REG_R10], (unsigned long long)g[REG_R11],
                (unsigned long long)g[REG_R12], (unsigned long long)g[REG_R13], (unsigned long long)g[REG_R14], (unsigned long long)g[REG_R15]);
        Crash_HostStack(f, (uintptr_t)g[REG_RSP]);
    }
#elif defined(__aarch64__)
    {
        int index;

        for (index = 0; index < 31; index++) fprintf(f, "  x%02d=%016llx%s", index, (unsigned long long)context->uc_mcontext.regs[index], (index % 4 == 3) ? "\n" : "");
        fprintf(f, "  sp =%016llx\n  caller:\n", (unsigned long long)context->uc_mcontext.sp);
        Crash_Symbol(f, (uintptr_t)context->uc_mcontext.regs[30]);
    }
#else
    (void)context;
#endif
    Crash_Guest(f);
    Crash_GuestCode(f);
    fflush(f);
}

static void Crash_Handler(int sig, siginfo_t *info, void *uc)
{
    const ucontext_t *context = (const ucontext_t *)uc;
    uintptr_t addr = (uintptr_t)info->si_addr;
#if defined(__x86_64__) && defined(REG_RIP)
    uintptr_t pc = (uintptr_t)context->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    uintptr_t pc = (uintptr_t)context->uc_mcontext.pc;
#else
    uintptr_t pc = 0;
#endif

    Crash_Report(stderr, sig, addr, pc, context);
#if defined(__ANDROID__)
    if (Crash_Path[0] != 0)
    {
        FILE *f = fopen(Crash_Path, "a");

        if (f != NULL)
        {
            Crash_Report(f, sig, addr, pc, context);
            fclose(f);
        }
    }
#endif
    signal(sig, SIG_DFL);
    raise(sig);
}

void Game_CrashHandlerInstall(void)
{
    static const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE };
    struct sigaction action;
    unsigned int index;

#if defined(__ANDROID__)
    const char *external = SDL_AndroidGetExternalStoragePath();

    if (external != NULL) snprintf(Crash_Path, sizeof(Crash_Path), "%s/crash-native.txt", external);
#endif
    if (pipe(Crash_Pipe) != 0) Crash_Pipe[0] = Crash_Pipe[1] = -1;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = Crash_Handler;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    for (index = 0; index < sizeof(signals) / sizeof(signals[0]); index++) sigaction(signals[index], &action, NULL);
}

/* Game_ThreadDump: each other thread is asked with a signal of its own to fill
 * Dump_Slot (the code it runs, the chain of frame pointers, the guest's
 * registers and stack) and answers in its handler; the threads are asked one by
 * one, so one slot is enough.  A thread that does not answer (the signal is
 * blocked) is listed without them. */
#define DUMP_FRAMES 12
#define DUMP_STACK 24

static struct
{
    volatile int done;
    volatile int tid;      /* the thread asked: a late answer of another one is dropped */
    uintptr_t pc, sp;
    uintptr_t frames[DUMP_FRAMES];
    int frame_count;
    int has_guest, has_stack;
    uint32_t regs[8];
    uint32_t stack[DUMP_STACK];
    uint32_t guest_frames[DUMP_FRAMES];   /* the return addresses of the chain of ebp */
    int guest_frame_count;
} Dump_Slot;

/* the return addresses of the chain of frame records from fp: on arm64 and
 * x86-64 a record is the caller's fp and the return address */
static void Dump_Frames(uintptr_t fp, uintptr_t first)
{
    uintptr_t record[2];

    Dump_Slot.frame_count = 0;
    if (first != 0) Dump_Slot.frames[Dump_Slot.frame_count++] = first;
    while (Dump_Slot.frame_count < DUMP_FRAMES && fp != 0 && (fp & 7) == 0 && Crash_Copy(record, fp, sizeof(record)))
    {
        if (record[1] == 0) break;
        Dump_Slot.frames[Dump_Slot.frame_count++] = record[1];
        if (record[0] <= fp) break;
        fp = record[0];
    }
}

static void Dump_Guest(void)
{
    uint32_t ebp, record[2];

    Dump_Slot.has_guest = Game_GuestRegisters(Dump_Slot.regs);
    Dump_Slot.has_stack = Dump_Slot.has_guest && Crash_Copy(Dump_Slot.stack, (uintptr_t)pointer_offset + Dump_Slot.regs[4], sizeof(Dump_Slot.stack));
    Dump_Slot.guest_frame_count = 0;
    if (!Dump_Slot.has_guest) return;
    /* a frame of code that keeps ebp: [ebp] the caller's ebp, [ebp+4] the return address */
    ebp = Dump_Slot.regs[5];
    while (Dump_Slot.guest_frame_count < DUMP_FRAMES && ebp >= Dump_Slot.regs[4] && (ebp & 3) == 0 &&
           Crash_Copy(record, (uintptr_t)pointer_offset + ebp, sizeof(record)))
    {
        if (record[1] == 0) break;
        Dump_Slot.guest_frames[Dump_Slot.guest_frame_count++] = record[1];
        if (record[0] <= ebp) break;
        ebp = record[0];
    }
}

static void Dump_Handler(int sig, siginfo_t *info, void *uc)
{
    const ucontext_t *context = (const ucontext_t *)uc;

    (void)sig; (void)info;
    if (__atomic_load_n(&Dump_Slot.tid, __ATOMIC_ACQUIRE) != (int)syscall(SYS_gettid)) return;
#if defined(__x86_64__) && defined(REG_RIP)
    Dump_Slot.pc = (uintptr_t)context->uc_mcontext.gregs[REG_RIP];
    Dump_Slot.sp = (uintptr_t)context->uc_mcontext.gregs[REG_RSP];
    Dump_Frames((uintptr_t)context->uc_mcontext.gregs[REG_RBP], 0);
#elif defined(__aarch64__)
    Dump_Slot.pc = (uintptr_t)context->uc_mcontext.pc;
    Dump_Slot.sp = (uintptr_t)context->uc_mcontext.sp;
    /* the link register first: a leaf function keeps no frame record */
    Dump_Frames((uintptr_t)context->uc_mcontext.regs[29], (uintptr_t)context->uc_mcontext.regs[30]);
#else
    (void)context;
    Dump_Slot.pc = Dump_Slot.sp = 0;
    Dump_Slot.frame_count = 0;
#endif
    Dump_Guest();
    __atomic_store_n(&Dump_Slot.done, 1, __ATOMIC_RELEASE);
}

/* the name, the state (R running, S sleeping, D waiting on the disk...) and the
 * CPU time of the thread, from /proc */
static void Dump_ThreadInfo(FILE *f, int tid)
{
    char path[64], name[64] = "?", stat[512];
    char state = '?';
    unsigned long long user = 0, system = 0;
    FILE *in;

    snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
    if ((in = fopen(path, "r")) != NULL)
    {
        if (fgets(name, sizeof(name), in) != NULL) name[strcspn(name, "\n")] = 0;
        fclose(in);
    }
    snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
    if ((in = fopen(path, "r")) != NULL)
    {
        if (fgets(stat, sizeof(stat), in) != NULL)
        {
            /* after the name in parentheses: state, then fields 4..13, utime, stime */
            const char *rest = strrchr(stat, ')');

            if (rest != NULL) sscanf(rest + 1, " %c %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %llu %llu", &state, &user, &system);
        }
        fclose(in);
    }
    fprintf(f, "thread %d \"%s\" state %c cpu %llu+%llu ticks\n", tid, name, state, user, system);
}

static void Dump_Print(FILE *f)
{
    int index;

    if (Dump_Slot.pc != 0)
    {
        fprintf(f, "  pc:\n");
        Crash_Symbol(f, Dump_Slot.pc);
        Crash_GuestAddress(f, "pc", Dump_Slot.pc);
    }
    if (Dump_Slot.frame_count != 0) fprintf(f, "  callers:\n");
    for (index = 0; index < Dump_Slot.frame_count; index++) Crash_Symbol(f, Dump_Slot.frames[index]);
    if (Dump_Slot.has_guest)
    {
        const uint32_t *regs = Dump_Slot.regs;

        fprintf(f, "  guest: eax=%08" PRIx32 " ecx=%08" PRIx32 " edx=%08" PRIx32 " ebx=%08" PRIx32
                   " esp=%08" PRIx32 " ebp=%08" PRIx32 " esi=%08" PRIx32 " edi=%08" PRIx32 "\n",
                regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6], regs[7]);
    }
    if (Dump_Slot.guest_frame_count != 0)
    {
        fprintf(f, "  guest callers (ebp):");
        for (index = 0; index < Dump_Slot.guest_frame_count; index++) fprintf(f, " %08" PRIx32, Dump_Slot.guest_frames[index]);
        fprintf(f, "\n");
    }
    if (Dump_Slot.has_stack)
    {
        fprintf(f, "  guest stack:");
        for (index = 0; index < DUMP_STACK; index++) fprintf(f, "%s %08" PRIx32, (index != 0 && index % 8 == 0) ? "\n              " : "", Dump_Slot.stack[index]);
        fprintf(f, "\n");
    }
}

void Game_ThreadDump(const char *why)
{
    static int installed;
    const int sig = SIGRTMIN + 4;
    pid_t self = (pid_t)syscall(SYS_gettid);
    DIR *dir;
    struct dirent *entry;
    FILE *f = stderr;

    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;

    if (Crash_Pipe[1] < 0) return;
    /* one dump at a time: one slot, and lines that do not mix */
    if (pthread_mutex_trylock(&one) != 0) return;
    if (!installed)
    {
        struct sigaction action;

        memset(&action, 0, sizeof(action));
        action.sa_sigaction = Dump_Handler;
        action.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&action.sa_mask);
        if (sigaction(sig, &action, NULL) != 0)
        {
            pthread_mutex_unlock(&one);
            return;
        }
        installed = 1;
    }
    if ((dir = opendir("/proc/self/task")) == NULL)
    {
        pthread_mutex_unlock(&one);
        return;
    }
    {
        struct timespec now;

        clock_gettime(CLOCK_MONOTONIC, &now);
        fprintf(f, "\nTHREADS (%s) at %lld.%03ld s, pointer_offset %p\n", why, (long long)now.tv_sec, now.tv_nsec / 1000000,
                (void *)(uintptr_t)pointer_offset);
    }
    while ((entry = readdir(dir)) != NULL)
    {
        pid_t tid = (pid_t)atoi(entry->d_name);

        if (tid <= 0) continue;
        Dump_ThreadInfo(f, (int)tid);
        memset((void *)&Dump_Slot, 0, sizeof(Dump_Slot));
        if (tid == self)
        {
            fprintf(f, "  (this thread)\n");
            Dump_Frames((uintptr_t)__builtin_frame_address(0), 0);
            Dump_Guest();
        }
        else
        {
            int wait;

            __atomic_store_n(&Dump_Slot.tid, (int)tid, __ATOMIC_RELEASE);
            if (syscall(SYS_tgkill, (pid_t)getpid(), tid, sig) != 0) continue;
            /* up to 100 ms (a thread that blocks the signal, as the threads of a GL driver may, never answers) */
            for (wait = 0; wait < 100 && !__atomic_load_n(&Dump_Slot.done, __ATOMIC_ACQUIRE); wait++)
            {
                struct timespec ms = { 0, 1000000 };

                nanosleep(&ms, NULL);
            }
            __atomic_store_n(&Dump_Slot.tid, 0, __ATOMIC_RELEASE);
            if (!__atomic_load_n(&Dump_Slot.done, __ATOMIC_ACQUIRE))
            {
                fprintf(f, "  (no answer)\n");
                continue;
            }
        }
        Dump_Print(f);
    }
    closedir(dir);
    fprintf(f, "END THREADS\n");
    fflush(f);
    pthread_mutex_unlock(&one);
}

#else

#include <windows.h>

#include "Game_defs.h"
#include "Game_vfs.h"
#include "Game_hooks.h"

/* <program>.log: the port's files in the game directory are <program>, its
 * settings and its log, so they never take a name of the game's (one file on
 * Windows); a game names another file with GAME_LOG_FILE (Game_hooks.h) */
#ifndef GAME_LOG_FILE
#define GAME_LOG_FILE GAME_PROGRAM_NAME ".log"
#endif

/* A GUI program (-mwindows) starts without a console.  Unless the caller
 * gave it somewhere to write, the game's messages (stdout) and the port's
 * (stderr) go to GAME_LOG_FILE in the write root; the game's own
 * listing of C:\ skips the name, which is not 8.3. */
static char Log_Path[MAX_PATH];
static int Log_Has_Stdout;

static int Has_Std_Handle(DWORD which)
{
    HANDLE handle = GetStdHandle(which);
    return handle != NULL && handle != INVALID_HANDLE_VALUE && GetFileType(handle) != FILE_TYPE_UNKNOWN;
}

void Game_LogOpen(void)
{
    int has_stdout = Has_Std_Handle(STD_OUTPUT_HANDLE);
    int has_stderr = Has_Std_Handle(STD_ERROR_HANDLE);
    FILE *log;
    int length;

    if ((has_stdout && has_stderr) || Game_SelectWriteRoot() != 0) return;
    CreateDirectoryA(Game_WriteRoot(), NULL);
    length = snprintf(Log_Path, sizeof(Log_Path), "%s\\" GAME_LOG_FILE, Game_WriteRoot());
    if (length < 0 || length >= (int)sizeof(Log_Path) || (log = fopen(Log_Path, "w")) == NULL)
    {
        Log_Path[0] = 0;
        return;
    }
    fclose(log);
    for (char *separator = Log_Path; *separator != 0; separator++)
    {
        if (*separator == '/') *separator = '\\';
    }

    /* both in append mode and unbuffered, so their lines keep their order */
    if (!has_stdout && freopen(Log_Path, "a", stdout) != NULL)
    {
        setvbuf(stdout, NULL, _IONBF, 0);
        Log_Has_Stdout = 1;
    }
    if (!has_stderr && freopen(Log_Path, "a", stderr) != NULL) setvbuf(stderr, NULL, _IONBF, 0);
}

/* The last lines of the log, which say why the game stopped: its message
 * ("Insert the CD-ROM.") and the port's. */
void Game_LogShow(void)
{
    char buffer[4096];
    char text[sizeof(buffer) + MAX_PATH + 64];
    char *lines[256];
    int count = 0, first;
    size_t length;
    long size;
    FILE *log = fopen(Log_Path, "rb");

    if (log == NULL) return;
    fseek(log, 0, SEEK_END);
    size = ftell(log);
    fseek(log, (size >= (long)sizeof(buffer)) ? size - (long)(sizeof(buffer) - 1) : 0, SEEK_SET);
    length = fread(buffer, 1, sizeof(buffer) - 1, log);
    fclose(log);
    buffer[length] = 0;

    for (char *line = strtok(buffer, "\r\n"); line != NULL && count < 256; line = strtok(NULL, "\r\n"))
    {
        lines[count++] = line;
    }
    first = (size >= (long)sizeof(buffer)) ? 1 : 0;   /* a cut line */
    if (count - first > 12) first = count - 12;

    text[0] = 0;
    for (int index = first; index < count; index++)
    {
        strncat(text, lines[index], sizeof(text) - strlen(text) - 3);
        strcat(text, "\r\n");
    }
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "\r\nThe whole output is in %s", Log_Path);
    MessageBoxA(NULL, text, GAME_NAME, MB_OK | MB_ICONERROR);
}

static int Crash_Copy(void *dst, uintptr_t src, size_t size)
{
    SIZE_T done = 0;

    return ReadProcessMemory(GetCurrentProcess(), (LPCVOID)src, dst, size, &done) && done == size;
}

/* An exception nobody handles ends the process without a word, or leaves a
 * frozen window behind Windows' dialog.  Write what is known (code, address
 * with its module, registers, the faulting access, the stack, the guest's
 * registers) to the log and end the process.  What is not an error (a debug
 * message, a thread's name, a breakpoint) goes on to the next handler. */
static LONG WINAPI Crash_Filter(EXCEPTION_POINTERS *info)
{
    EXCEPTION_RECORD *record = info->ExceptionRecord;
    CONTEXT *context = info->ContextRecord;
    HMODULE module = NULL;
    char name[MAX_PATH] = "?";
    uintptr_t address = (uintptr_t)record->ExceptionAddress;

    if (record->ExceptionCode < 0x80000000u || record->ExceptionCode == EXCEPTION_BREAKPOINT ||
        record->ExceptionCode == EXCEPTION_SINGLE_STEP)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)address, &module))
    {
        GetModuleFileNameA(module, name, sizeof(name));
    }
    fprintf(stderr, "\nCRASH: exception %08lx at %p (%s+%#llx)\n", (unsigned long)record->ExceptionCode,
            record->ExceptionAddress, name, (unsigned long long)(address - (uintptr_t)module));
    if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2)
    {
        fprintf(stderr, "  %s address %p\n", record->ExceptionInformation[0] == 0 ? "read of" : (record->ExceptionInformation[0] == 1 ? "write to" : "execute of"),
                (void *)record->ExceptionInformation[1]);
        Crash_GuestAddress(stderr, "the address", (uintptr_t)record->ExceptionInformation[1]);
    }
#if defined(_M_X64) || defined(__x86_64__)
    fprintf(stderr, "  rax=%016llx rbx=%016llx rcx=%016llx rdx=%016llx\n  rsi=%016llx rdi=%016llx rbp=%016llx rsp=%016llx\n  r8 =%016llx r9 =%016llx r10=%016llx r11=%016llx\n  r12=%016llx r13=%016llx r14=%016llx r15=%016llx\n",
            (unsigned long long)context->Rax, (unsigned long long)context->Rbx, (unsigned long long)context->Rcx, (unsigned long long)context->Rdx,
            (unsigned long long)context->Rsi, (unsigned long long)context->Rdi, (unsigned long long)context->Rbp, (unsigned long long)context->Rsp,
            (unsigned long long)context->R8, (unsigned long long)context->R9, (unsigned long long)context->R10, (unsigned long long)context->R11,
            (unsigned long long)context->R12, (unsigned long long)context->R13, (unsigned long long)context->R14, (unsigned long long)context->R15);
    {
        const uintptr_t *stack = (const uintptr_t *)context->Rsp;
        fprintf(stderr, "  stack (module+offset where the value points into a module):\n");
        for (int index = 0; index < 64; index++)
        {
            HMODULE owner = NULL;
            uintptr_t value;
            if (IsBadReadPtr(&stack[index], sizeof(uintptr_t))) break;
            value = stack[index];
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)value, &owner))
            {
                char owner_name[MAX_PATH] = "?";
                GetModuleFileNameA(owner, owner_name, sizeof(owner_name));
                fprintf(stderr, "    [%2d] %s+%#llx\n", index, owner_name, (unsigned long long)(value - (uintptr_t)owner));
            }
        }
    }
#endif
    Crash_Guest(stderr);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_EXECUTE_HANDLER;
}

void Game_CrashHandlerInstall(void)
{
    SetUnhandledExceptionFilter(Crash_Filter);
}

int Game_LogHasStdout(void)
{
    return Log_Has_Stdout;
}
#endif /* _WIN32 */
