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

/* Guest threads, semaphores and events (kernel32).
 *
 * A guest thread is an SDL thread that runs the recompiled start routine on a
 * CPU of its own (asm-cpu.c keeps one per host thread).  The functions take the
 * raw 32-bit guest values the import bridges of tools/gen_import_shim.py pass,
 * like the stubs of WinApi-stubs.c they replace.
 *
 * SuspendThread cannot stop a host thread from the outside: a suspended thread
 * stops at its next wait, Sleep or ReleaseSemaphore (Winapi_ThreadCheckpoint),
 * which is where a program that hands work over by semaphores is between two
 * pieces of work.
 *
 * An event is a flag that WaitForSingleObject polls.  A mutex has an owner
 * thread and a count of its waits, as Windows's: the owner waits on it again
 * without blocking and must release it as many times. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <SDL.h>
#include "WinApi.h"
#include "WinApi-guest.h"
#include "Game_memory.h"

#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 0x102
#define WAIT_FAILED 0xffffffffu
#define INFINITE 0xffffffffu
#define CREATE_SUSPENDED 4
#define NORMAL_PRIORITY_CLASS 0x20
#define THREAD_PRIORITY_ERROR_RETURN 0x7fffffff
#define ERROR_TOO_MANY_POSTS 298
#define ERROR_NOT_OWNER 288

#define PSEUDO_CURRENT_PROCESS 0xffffffffu
#define PSEUDO_CURRENT_THREAD 0xfffffffeu

#if defined(__cplusplus)
#define THREAD_LOCAL thread_local
#else
#define THREAD_LOCAL _Thread_local
#endif

#ifdef __cplusplus
extern "C" {
#endif

void x86_deinitialize_cpu(void);
void X86_InitFsThread(void);   /* X86_FS_mem.c: fs:[0] of a new thread */

struct winapi_thread {
    SDL_mutex *lock;
    SDL_cond *cond;
    uint32_t id;            /* GetCurrentThreadId, and the target of PostThreadMessage */
    int refs;               /* the handle and the running thread */
    int suspend;            /* SuspendThread count */
    int32_t finished;
    uint32_t exit_code;
    int32_t priority;
    uint32_t start;
    uint32_t param;
};

struct winapi_semaphore {
    SDL_mutex *lock;
    SDL_cond *cond;
    int32_t count;
    int32_t max;
};

struct winapi_mutex {
    SDL_mutex *lock;
    SDL_cond *cond;
    uint32_t owner;         /* the owner thread's id, 0 when free */
    int32_t count;          /* the owner's waits not released yet */
};

static THREAD_LOCAL struct winapi_thread *current_thread = NULL;
static THREAD_LOCAL uint32_t current_thread_id = 1;  /* id 1 is the host's main thread */
static SDL_atomic_t next_thread_id = { 2 };
static SDL_atomic_t threads_running = { 0 };
#define WINAPI_TLS_SLOTS 32
static THREAD_LOCAL uint32_t tls_values[WINAPI_TLS_SLOTS];
static SDL_atomic_t tls_used = { 0 };

/* WINAPI_THREAD_LOG=1 logs the thread calls */
static int thread_log(void)
{
    static int on = -1;

    if (on < 0) on = (getenv("WINAPI_THREAD_LOG") != NULL);
    return on;
}

static handle guest_handle(uint32_t value, handle_types type)
{
    handle h;

    if ((value == 0) || (value == PSEUDO_CURRENT_PROCESS) || (value == PSEUDO_CURRENT_THREAD)) return NULL;
    h = (handle)GAME_GUEST32_TO_PTR(value);
    return (h->handle_type == type) ? h : NULL;
}

static void thread_release(struct winapi_thread *t)
{
    int refs;

    SDL_LockMutex(t->lock);
    refs = --t->refs;
    SDL_UnlockMutex(t->lock);
    if (refs != 0) return;

    SDL_DestroyCond(t->cond);
    SDL_DestroyMutex(t->lock);
    free(t);
}

/* WinApi-user32.c: ends the game's main thread when the window was closed */
void Winapi_StopMainIfExiting(void);

void Winapi_ThreadCheckpoint(void)
{
    struct winapi_thread *t = current_thread;

    if ((t == NULL) || (t->id == 1))
    {
        /* the game's main thread sleeping in its own loop: a close of the window ends it here */
        Winapi_StopMainIfExiting();
        if (t == NULL) return;
    }
    SDL_LockMutex(t->lock);
    while (t->suspend > 0) SDL_CondWait(t->cond, t->lock);
    SDL_UnlockMutex(t->lock);
}

static int SDLCALL thread_main(void *data)
{
    struct winapi_thread *t = (struct winapi_thread *)data;
    uint32_t arg, code;

    current_thread = t;
    current_thread_id = t->id;
    X86_InitFsThread();
    Winapi_ThreadCheckpoint();  /* CREATE_SUSPENDED */

    arg = t->param;
    code = Winapi_CallGuest(t->start, 1, &arg);
    x86_deinitialize_cpu();

    SDL_LockMutex(t->lock);
    t->finished = 1;
    t->exit_code = code;
    SDL_CondBroadcast(t->cond);
    SDL_UnlockMutex(t->lock);

    current_thread = NULL;
    thread_release(t);
    SDL_AtomicAdd(&threads_running, -1);
    return 0;
}

int Winapi_ThreadsRunning(void)
{
    return SDL_AtomicGet(&threads_running);
}

uint32_t CCALL CreateThread_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    struct winapi_thread *t;
    SDL_Thread *thread;
    handle h;
    uint32_t id;

    (void)a0; (void)a1;     /* security attributes, stack size: the guest stack is 1 MB */
    if (a2 == 0) return 0;

    t = (struct winapi_thread *)calloc(1, sizeof(*t));
    if (t == NULL) return 0;
    h = Winapi_AllocHandle();
    if (h == NULL)
    {
        free(t);
        return 0;
    }
    t->lock = SDL_CreateMutex();
    t->cond = SDL_CreateCond();
    t->refs = 2;
    t->suspend = (a4 & CREATE_SUSPENDED) ? 1 : 0;
    t->start = a2;
    t->param = a3;

    h->oh.handle_type = HT_THREAD;
    h->oh.obj = t;

    id = (uint32_t)SDL_AtomicAdd(&next_thread_id, 1);
    t->id = id;
    SDL_AtomicAdd(&threads_running, 1);
    thread = SDL_CreateThread(thread_main, "guest", t);
    if (thread == NULL)
    {
        SDL_AtomicAdd(&threads_running, -1);
        SDL_DestroyCond(t->cond);
        SDL_DestroyMutex(t->lock);
        free(t);
        x86_free(h);
        return 0;
    }
    SDL_DetachThread(thread);

    if (thread_log())
        fprintf(stderr, "CreateThread: start 0x%x param 0x%x suspended %u -> id %u\n", a2, a3, t->suspend, id);
    if (a5 != 0) *(uint32_t *)GAME_GUEST32_TO_PTR(a5) = id;
    return GAME_PTR_TO_GUEST32(h);
}

uint32_t CCALL SuspendThread_c(uint32_t a0)
{
    handle h = guest_handle(a0, HT_THREAD);
    struct winapi_thread *t;
    int prev;

    if (h == NULL) return 0xffffffffu;
    t = (struct winapi_thread *)h->oh.obj;
    SDL_LockMutex(t->lock);
    prev = t->suspend++;
    SDL_UnlockMutex(t->lock);
    return (uint32_t)prev;
}

uint32_t CCALL ResumeThread_c(uint32_t a0)
{
    handle h = guest_handle(a0, HT_THREAD);
    struct winapi_thread *t;
    int prev;

    if (h == NULL) return 0xffffffffu;
    t = (struct winapi_thread *)h->oh.obj;
    SDL_LockMutex(t->lock);
    prev = t->suspend;
    if (thread_log()) fprintf(stderr, "ResumeThread: id %u suspend %d\n", t->id, prev);
    if (t->suspend > 0) t->suspend--;
    if (t->suspend == 0) SDL_CondBroadcast(t->cond);
    SDL_UnlockMutex(t->lock);
    return (uint32_t)prev;
}

uint32_t Winapi_SetThreadPriority(handle hThread, int32_t nPriority)
{
    struct winapi_thread *t;

    t = (hThread != NULL) ? (struct winapi_thread *)hThread->oh.obj : current_thread;
    if (t != NULL) t->priority = nPriority;
    /* the host priority is left as it is */
    return 1;
}

uint32_t CCALL GetThreadPriority_c(uint32_t a0)
{
    handle h;
    struct winapi_thread *t;

    if (a0 == PSEUDO_CURRENT_THREAD)
    {
        t = current_thread;
    }
    else
    {
        h = guest_handle(a0, HT_THREAD);
        if (h == NULL) return THREAD_PRIORITY_ERROR_RETURN;
        t = (struct winapi_thread *)h->oh.obj;
    }
    return (t != NULL) ? (uint32_t)t->priority : 0;
}

uint32_t CCALL GetCurrentThreadId_c(void)
{
    return current_thread_id;
}

uint32_t CCALL GetPriorityClass_c(uint32_t a0)
{
    (void)a0;
    return NORMAL_PRIORITY_CLASS;
}

/* The guest is cooperative here: an alertable wait has no APCs to run, so it is
 * a plain Sleep.  Return 0 (no APC was executed). */
uint32_t CCALL SleepEx_c(uint32_t dwMilliseconds, uint32_t bAlertable)
{
    (void)bAlertable;
    Winapi_ThreadCheckpoint();
    Winapi_FlipShow(dwMilliseconds != 0);
    SDL_Delay(dwMilliseconds);
    return 0;
}

uint32_t CCALL TlsAlloc_c(void)
{
    int index;

    for (index = 0; index < WINAPI_TLS_SLOTS; index++)
    {
        uint32_t bit = 1u << index;
        int old = SDL_AtomicGet(&tls_used);

        while (!(old & bit))
        {
            if (SDL_AtomicCAS(&tls_used, old, old | bit)) return (uint32_t)index;
            old = SDL_AtomicGet(&tls_used);
        }
    }
    return 0xffffffffu;     /* TLS_OUT_OF_INDEXES */
}

uint32_t CCALL TlsFree_c(uint32_t a0)
{
    uint32_t bit;
    int old;

    if (a0 >= WINAPI_TLS_SLOTS) return 0;
    bit = 1u << a0;
    old = SDL_AtomicGet(&tls_used);
    while (old & bit)
    {
        if (SDL_AtomicCAS(&tls_used, old, old & ~bit))
        {
            tls_values[a0] = 0;
            return 1;
        }
        old = SDL_AtomicGet(&tls_used);
    }
    return 0;
}

uint32_t CCALL TlsGetValue_c(uint32_t a0)
{
    if ((a0 >= WINAPI_TLS_SLOTS) || !(SDL_AtomicGet(&tls_used) & (1u << a0))) return 0;
    return tls_values[a0];
}

uint32_t CCALL TlsSetValue_c(uint32_t a0, uint32_t a1)
{
    if ((a0 >= WINAPI_TLS_SLOTS) || !(SDL_AtomicGet(&tls_used) & (1u << a0))) return 0;
    tls_values[a0] = a1;
    return 1;
}

uint32_t CCALL CreateSemaphoreA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    struct winapi_semaphore *s;
    handle h;

    (void)a0; (void)a3;     /* security attributes; a named semaphore is not shared */
    if (((int32_t)a2 <= 0) || ((int32_t)a1 < 0) || ((int32_t)a1 > (int32_t)a2))
    {
        Winapi_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    s = (struct winapi_semaphore *)calloc(1, sizeof(*s));
    if (s == NULL) return 0;
    h = Winapi_AllocHandle();
    if (h == NULL)
    {
        free(s);
        return 0;
    }
    s->lock = SDL_CreateMutex();
    s->cond = SDL_CreateCond();
    s->count = (int32_t)a1;
    s->max = (int32_t)a2;

    h->oh.handle_type = HT_SEMAPHORE;
    h->oh.obj = s;
    return GAME_PTR_TO_GUEST32(h);
}

uint32_t CCALL ReleaseSemaphore_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    handle h = guest_handle(a0, HT_SEMAPHORE);
    struct winapi_semaphore *s;
    int32_t prev;

    Winapi_ThreadCheckpoint();
    if (h == NULL)
    {
        Winapi_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    s = (struct winapi_semaphore *)h->oh.obj;

    SDL_LockMutex(s->lock);
    prev = s->count;
    if (((int32_t)a1 <= 0) || ((int32_t)a1 > s->max - s->count))
    {
        SDL_UnlockMutex(s->lock);
        Winapi_SetLastError(ERROR_TOO_MANY_POSTS);
        return 0;
    }
    s->count += (int32_t)a1;
    SDL_CondBroadcast(s->cond);
    SDL_UnlockMutex(s->lock);

    if (a2 != 0) *(int32_t *)GAME_GUEST32_TO_PTR(a2) = prev;
    return 1;
}

/* wait on cond, lock held, while *value is 0 or less: at most ms milliseconds */
static int wait_positive(SDL_cond *cond, SDL_mutex *lock, const int32_t *value, uint32_t ms)
{
    uint32_t start, elapsed;

    start = SDL_GetTicks();
    while (*value <= 0)
    {
        if (ms == INFINITE)
        {
            SDL_CondWait(cond, lock);
            continue;
        }
        elapsed = SDL_GetTicks() - start;
        if (elapsed >= ms) return 0;
        SDL_CondWaitTimeout(cond, lock, ms - elapsed);
    }
    return 1;
}

uint32_t CCALL WaitForSingleObject_c(uint32_t a0, uint32_t a1)
{
    handle h;
    uint32_t start;

    Winapi_ThreadCheckpoint();
    Winapi_FlipShow(a1 != 0);
    if ((a0 == 0) || (a0 == PSEUDO_CURRENT_PROCESS) || (a0 == PSEUDO_CURRENT_THREAD)) return WAIT_FAILED;
    h = (handle)GAME_GUEST32_TO_PTR(a0);

    switch (h->handle_type)
    {
        case HT_SEMAPHORE:
        {
            struct winapi_semaphore *s = (struct winapi_semaphore *)h->oh.obj;
            int done;

            SDL_LockMutex(s->lock);
            done = wait_positive(s->cond, s->lock, &s->count, a1);
            if (done) s->count--;
            SDL_UnlockMutex(s->lock);
            return done ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
        }
        case HT_THREAD:
        {
            struct winapi_thread *t = (struct winapi_thread *)h->oh.obj;
            int done;

            SDL_LockMutex(t->lock);
            done = wait_positive(t->cond, t->lock, &t->finished, a1);
            SDL_UnlockMutex(t->lock);
            return done ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
        }
        case HT_MUTEX:
        {
            struct winapi_mutex *m = (struct winapi_mutex *)h->oh.obj;
            uint32_t begin = SDL_GetTicks(), elapsed;
            int done = 1;

            SDL_LockMutex(m->lock);
            while ((m->owner != 0) && (m->owner != current_thread_id))
            {
                if (a1 == INFINITE)
                {
                    SDL_CondWait(m->cond, m->lock);
                    continue;
                }
                elapsed = SDL_GetTicks() - begin;
                if (elapsed >= a1)
                {
                    done = 0;
                    break;
                }
                SDL_CondWaitTimeout(m->cond, m->lock, a1 - elapsed);
            }
            if (done)
            {
                m->owner = current_thread_id;
                m->count++;
            }
            SDL_UnlockMutex(m->lock);
            return done ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
        }
        case HT_EVENT:
            start = SDL_GetTicks();
            while (!h->eh.signaled)
            {
                if ((a1 != INFINITE) && (SDL_GetTicks() - start >= a1)) return WAIT_TIMEOUT;
                SDL_Delay(1);
            }
            if (!h->eh.manual_reset) h->eh.signaled = 0;
            return WAIT_OBJECT_0;
        default:
            return WAIT_FAILED;
    }
}

/* a0 count, a1 handles, a2 wait all, a3 milliseconds, a4 alertable.  The
 * objects are polled, as an event is; wait-all is taken as wait-any.  (A timer
 * thread that waits here for ever span when this returned at once.) */
uint32_t CCALL WaitForMultipleObjectsEx_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    const uint32_t *handles;
    uint32_t start, i;

    (void)a2; (void)a4;
    if ((a0 == 0) || (a0 > 64) || (a1 == 0)) return WAIT_FAILED;
    handles = (const uint32_t *)GAME_GUEST32_TO_PTR(a1);
    Winapi_FlipShow(a3 != 0);
    if (thread_log())
    {
        static SDL_atomic_t logged;

        if (SDL_AtomicAdd(&logged, 1) < 5) fprintf(stderr, "WaitForMultipleObjectsEx: n %u first 0x%x ms 0x%x\n", a0, handles[0], a3);
    }

    start = SDL_GetTicks();
    for (;;)
    {
        uint32_t failed = 0;

        for (i = 0; i < a0; i++)
        {
            uint32_t r = WaitForSingleObject_c(handles[i], 0);

            if (r == WAIT_OBJECT_0) return WAIT_OBJECT_0 + i;
            if (r == WAIT_FAILED) failed++;
        }
        if (failed == a0) return WAIT_FAILED;
        if ((a3 != INFINITE) && (SDL_GetTicks() - start >= a3)) return WAIT_TIMEOUT;
        SDL_Delay(1);
    }
}

uint32_t CCALL WaitForMultipleObjects_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    return WaitForMultipleObjectsEx_c(a0, a1, a2, a3, 0);
}

void *Winapi_CreateMutex(int initially_owned)
{
    struct winapi_mutex *m;
    handle h;

    m = (struct winapi_mutex *)calloc(1, sizeof(*m));
    if (m == NULL) return NULL;
    h = Winapi_AllocHandle();
    if (h == NULL)
    {
        free(m);
        return NULL;
    }
    m->lock = SDL_CreateMutex();
    m->cond = SDL_CreateCond();
    if (initially_owned)
    {
        m->owner = current_thread_id;
        m->count = 1;
    }
    h->oh.handle_type = HT_MUTEX;
    h->oh.obj = m;
    return h;
}

/* a0 the mutex: 0 when the calling thread does not own it (ERROR_NOT_OWNER) */
uint32_t CCALL ReleaseMutex_c(uint32_t a0)
{
    handle h = guest_handle(a0, HT_MUTEX);
    struct winapi_mutex *m;
    int owned;

    if (h == NULL)
    {
        Winapi_SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    m = (struct winapi_mutex *)h->oh.obj;
    SDL_LockMutex(m->lock);
    owned = (m->owner == current_thread_id) && (m->count > 0);
    if (owned && (--m->count == 0))
    {
        m->owner = 0;
        SDL_CondBroadcast(m->cond);
    }
    SDL_UnlockMutex(m->lock);
    if (!owned) Winapi_SetLastError(ERROR_NOT_OWNER);
    return owned ? 1 : 0;
}

/* a DLL's DllMain asks for no thread notifications: it gets none anyway */
uint32_t CCALL DisableThreadLibraryCalls_c(uint32_t a0)
{
    (void)a0;
    return 1;
}

uint32_t CCALL CreateEventA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    handle h;

    (void)a0; (void)a3;     /* security attributes, name */
    h = Winapi_AllocHandle();
    if (h == NULL) return 0;

    h->handle_type = HT_EVENT;
    h->eh.manual_reset = (a1 != 0);
    h->eh.signaled = (a2 != 0);
    return GAME_PTR_TO_GUEST32(h);
}

uint32_t CCALL SetEvent_c(uint32_t a0)
{
    handle h = guest_handle(a0, HT_EVENT);

    if (h == NULL) return 0;
    if (thread_log())
    {
        static int n;

        if ((++n <= 10) || (n % 500 == 0)) fprintf(stderr, "SetEvent: 0x%x (call %d)\n", a0, n);
    }
    h->eh.signaled = 1;
    return 1;
}

uint32_t CCALL ResetEvent_c(uint32_t a0)
{
    handle h = guest_handle(a0, HT_EVENT);

    if (h == NULL) return 0;
    h->eh.signaled = 0;
    return 1;
}

/* DuplicateHandle of a thread: of the pseudo handle of the current one (GetCurrentThread),
 * a real handle, which another thread may suspend (the timer thread of the Miles Sound
 * System suspends the program's thread while it runs the callbacks; the main thread gets
 * its record here, and stops at its checkpoints while suspended); of a thread's handle,
 * another handle of the thread.  Other handles are not duplicated (0). */
uint32_t CCALL DuplicateHandle_c(uint32_t hSourceProcessHandle, uint32_t hSourceHandle, uint32_t hTargetProcessHandle,
                                 uint32_t lpTargetHandle, uint32_t dwDesiredAccess, uint32_t bInheritHandle, uint32_t dwOptions)
{
    struct winapi_thread *t;
    handle h;

    (void)hSourceProcessHandle; (void)hTargetProcessHandle; (void)dwDesiredAccess; (void)bInheritHandle; (void)dwOptions;
    if (lpTargetHandle == 0) return 0;
    if (hSourceHandle == PSEUDO_CURRENT_THREAD)
    {
        t = current_thread;
        if (t == NULL)
        {
            t = (struct winapi_thread *)calloc(1, sizeof(*t));
            if (t == NULL) return 0;
            t->lock = SDL_CreateMutex();
            t->cond = SDL_CreateCond();
            t->refs = 1;                /* the running thread */
            t->id = current_thread_id;
            current_thread = t;
        }
    }
    else
    {
        h = guest_handle(hSourceHandle, HT_THREAD);
        if (h == NULL) return 0;
        t = (struct winapi_thread *)h->oh.obj;
    }

    h = Winapi_AllocHandle();
    if (h == NULL) return 0;
    h->oh.handle_type = HT_THREAD;
    h->oh.obj = t;
    SDL_LockMutex(t->lock);
    t->refs++;
    SDL_UnlockMutex(t->lock);
    *(uint32_t *)GAME_GUEST32_TO_PTR(lpTargetHandle) = GAME_PTR_TO_GUEST32(h);
    return 1;
}

uint32_t Winapi_CloseObject(handle hObject)
{
    if (hObject->handle_type == HT_THREAD)
    {
        thread_release((struct winapi_thread *)hObject->oh.obj);
    }
    else if (hObject->handle_type == HT_MUTEX)
    {
        struct winapi_mutex *m = (struct winapi_mutex *)hObject->oh.obj;

        SDL_DestroyCond(m->cond);
        SDL_DestroyMutex(m->lock);
        free(m);
    }
    else
    {
        struct winapi_semaphore *s = (struct winapi_semaphore *)hObject->oh.obj;

        SDL_DestroyCond(s->cond);
        SDL_DestroyMutex(s->lock);
        free(s);
    }
    x86_free(hObject);
    return 1;
}

#ifdef __cplusplus
}
#endif
