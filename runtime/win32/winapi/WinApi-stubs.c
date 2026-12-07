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


/* Link-correct stubs of Win32 imports that no runtime file implements.
 *
 * Each function is its own object of a static library (scons/game.py compiles
 * this file once per function, -DSTUB_<name>), and the linker takes a member
 * only for a symbol that is still undefined: a game that defines the real
 * <name>_c in its own source (game/WinApi-game-impl.c) wins.  (Weak symbols do
 * not do: the mingw linker leaves a reference to a weak COFF symbol
 * unresolved.)  A stub returns 0, or the success result the games expect
 * (1, CSTR_EQUAL, ...); one that needs real behavior gets implemented.  GAME_DEBUG_STUBS=1 reports the first calls of every function
 * that is still a stub.  tools/gen_import_shim.py writes a game's own stubs
 * only for the imports missing here.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform.h"
#include "Game_memory.h"

/* the object of a stub that does not report has no use for it */
static void __attribute__((unused)) StubLog(const char *name, int *calls)
{
    if (*calls < 3 && getenv("GAME_DEBUG_STUBS") != NULL) {
        (*calls)++;
        fprintf(stderr, "[stub %s]\n", name);
    }
}

#define GAME_STUBLOG(name) \
    do { \
        static int calls_; \
        StubLog(name, &calls_); \
    } while (0)

#ifdef __cplusplus
extern "C" {
#endif

/* from WinApi-ui.h, which is not included: it brings in SDL.h, and with it
 * this file, compiled once per stub, takes twenty times as long */
int Winapi_DialogMessage(uint32_t hWnd, uint32_t Msg, uint32_t wParam, uint32_t lParam, uint32_t *result);

#ifdef STUB_AVIFileExit
uint32_t CCALL AVIFileExit_c(void)
{
    GAME_STUBLOG("AVIFileExit");
    return 0;
}
#endif

#ifdef STUB_AVIFileInit
uint32_t CCALL AVIFileInit_c(void)
{
    GAME_STUBLOG("AVIFileInit");
    return 0;
}
#endif

#ifdef STUB_AVIStreamInfoA
uint32_t CCALL AVIStreamInfoA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("AVIStreamInfoA");
    return 0;
}
#endif

#ifdef STUB_AVIStreamLength
uint32_t CCALL AVIStreamLength_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("AVIStreamLength");
    return 0;
}
#endif

#ifdef STUB_AVIStreamOpenFromFileA
uint32_t CCALL AVIStreamOpenFromFileA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("AVIStreamOpenFromFileA");
    return 0;
}
#endif

#ifdef STUB_AVIStreamRead
uint32_t CCALL AVIStreamRead_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    GAME_STUBLOG("AVIStreamRead");
    return 0;
}
#endif

#ifdef STUB_AVIStreamReadFormat
uint32_t CCALL AVIStreamReadFormat_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("AVIStreamReadFormat");
    return 0;
}
#endif

#ifdef STUB_AVIStreamRelease
uint32_t CCALL AVIStreamRelease_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("AVIStreamRelease");
    return 0;
}
#endif

#ifdef STUB_AllocConsole
uint32_t CCALL AllocConsole_c(void)
{
    GAME_STUBLOG("AllocConsole");
    return 0;
}
#endif

#ifdef STUB_BeginPaint
uint32_t CCALL BeginPaint_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("BeginPaint");
    return 0;
}
#endif

#ifdef STUB_CallNextHookEx
uint32_t CCALL CallNextHookEx_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("CallNextHookEx");
    return 0;
}
#endif

#ifdef STUB_CharToOemA
uint32_t CCALL CharToOemA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("CharToOemA");
    return 0;
}
#endif

#ifdef STUB_CharUpperA
uint32_t CCALL CharUpperA_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("CharUpperA");
    return 0;
}
#endif

#ifdef STUB_CharUpperBuffA
uint32_t CCALL CharUpperBuffA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("CharUpperBuffA");
    return 0;
}
#endif

#ifdef STUB_ClientToScreen
uint32_t CCALL ClientToScreen_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ClientToScreen");
    return 1; /* success */
}
#endif

#ifdef STUB_CoCreateGuid
uint32_t CCALL CoCreateGuid_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("CoCreateGuid");
    return 0;
}
#endif

#ifdef STUB_CompareFileTime
uint32_t CCALL CompareFileTime_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("CompareFileTime");
    return 0;
}
#endif

#ifdef STUB_CompareStringA
uint32_t CCALL CompareStringA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("CompareStringA");
    return 2; /* CSTR_EQUAL */
}
#endif

#ifdef STUB_CompareStringW
uint32_t CCALL CompareStringW_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("CompareStringW");
    return 2; /* CSTR_EQUAL */
}
#endif

#ifdef STUB_CreateAcceleratorTableA
uint32_t CCALL CreateAcceleratorTableA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("CreateAcceleratorTableA");
    return 0;
}
#endif

#ifdef STUB_CreateProcessA
uint32_t CCALL CreateProcessA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7, uint32_t a8, uint32_t a9)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7; (void)a8; (void)a9;
    GAME_STUBLOG("CreateProcessA");
    return 0;
}
#endif

#ifdef STUB_CreateRectRgn
uint32_t CCALL CreateRectRgn_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("CreateRectRgn");
    return 0;
}
#endif

#ifdef STUB_DdeClientTransaction
uint32_t CCALL DdeClientTransaction_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; (void)a7;
    GAME_STUBLOG("DdeClientTransaction");
    return 0;
}
#endif

#ifdef STUB_DdeConnect
uint32_t CCALL DdeConnect_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("DdeConnect");
    return 0;
}
#endif

#ifdef STUB_DdeCreateStringHandleA
uint32_t CCALL DdeCreateStringHandleA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("DdeCreateStringHandleA");
    return 0;
}
#endif

#ifdef STUB_DdeGetLastError
uint32_t CCALL DdeGetLastError_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("DdeGetLastError");
    return 0;
}
#endif

#ifdef STUB_DdeInitializeA
uint32_t CCALL DdeInitializeA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("DdeInitializeA");
    return 0;
}
#endif

#ifdef STUB_DdeQueryStringA
uint32_t CCALL DdeQueryStringA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("DdeQueryStringA");
    return 0;
}
#endif

#ifdef STUB_DdeUninitialize
uint32_t CCALL DdeUninitialize_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("DdeUninitialize");
    return 0;
}
#endif

#ifdef STUB_DebugBreak
uint32_t CCALL DebugBreak_c(void)
{
    GAME_STUBLOG("DebugBreak");
    return 0;
}
#endif

#ifdef STUB_DestroyAcceleratorTable
uint32_t CCALL DestroyAcceleratorTable_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("DestroyAcceleratorTable");
    return 0;
}
#endif

#ifdef STUB_DirectInputCreateA
uint32_t CCALL DirectInputCreateA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("DirectInputCreateA");
    return 0;
}
#endif

#ifdef STUB_DirectPlayCreate
uint32_t CCALL DirectPlayCreate_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("DirectPlayCreate");
    return 0x80004001u;
}
#endif

#ifdef STUB_DirectPlayEnumerateA
uint32_t CCALL DirectPlayEnumerateA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("DirectPlayEnumerateA");
    return 0x80004001u;
}
#endif

#ifdef STUB_DirectPlayLobbyCreateA
uint32_t CCALL DirectPlayLobbyCreateA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("DirectPlayLobbyCreateA");
    return 0x80004001u;
}
#endif

#ifdef STUB_EnableWindow
uint32_t CCALL EnableWindow_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("EnableWindow");
    return 0;
}
#endif

#ifdef STUB_EndPaint
uint32_t CCALL EndPaint_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("EndPaint");
    return 1; /* success */
}
#endif

#ifdef STUB_EnumWindows
uint32_t CCALL EnumWindows_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("EnumWindows");
    return 0;
}
#endif

#ifdef STUB_EscapeCommFunction
uint32_t CCALL EscapeCommFunction_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("EscapeCommFunction");
    return 0;
}
#endif

#ifdef STUB_ExitThread
uint32_t CCALL ExitThread_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ExitThread");
    return 0;
}
#endif

#ifdef STUB_FillRect
uint32_t CCALL FillRect_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("FillRect");
    return 1; /* success */
}
#endif

#ifdef STUB_FindResourceA
uint32_t CCALL FindResourceA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("FindResourceA");
    return 0;
}
#endif

#ifdef STUB_FindWindowA
uint32_t CCALL FindWindowA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("FindWindowA");
    return 0;
}
#endif

#ifdef STUB_FormatMessageA
uint32_t CCALL FormatMessageA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    GAME_STUBLOG("FormatMessageA");
    return 0;
}
#endif

#ifdef STUB_FreeConsole
uint32_t CCALL FreeConsole_c(void)
{
    GAME_STUBLOG("FreeConsole");
    return 0;
}
#endif

#ifdef STUB_FreeResource
uint32_t CCALL FreeResource_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("FreeResource");
    return 0;
}
#endif

#ifdef STUB_GetClassNameA
uint32_t CCALL GetClassNameA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GetClassNameA");
    return 0;
}
#endif

#ifdef STUB_GetClientRect
uint32_t CCALL GetClientRect_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetClientRect");
    return 0;
}
#endif

#ifdef STUB_GetCommModemStatus
uint32_t CCALL GetCommModemStatus_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetCommModemStatus");
    return 0;
}
#endif

#ifdef STUB_GetCommProperties
uint32_t CCALL GetCommProperties_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetCommProperties");
    return 0;
}
#endif

#ifdef STUB_GetCommState
uint32_t CCALL GetCommState_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetCommState");
    return 0;
}
#endif

#ifdef STUB_GetCommandLineW
uint32_t CCALL GetCommandLineW_c(void)
{
    GAME_STUBLOG("GetCommandLineW");
    return 0;
}
#endif

#ifdef STUB_GetConsoleMode
uint32_t CCALL GetConsoleMode_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetConsoleMode");
    return 0;
}
#endif

#ifdef STUB_GetCurrentProcessId
uint32_t CCALL GetCurrentProcessId_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("GetCurrentProcessId");
    return 0;
}
#endif

#ifdef STUB_GetDC
uint32_t CCALL GetDC_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("GetDC");
    return 0;
}
#endif

#ifdef STUB_GetDeviceCaps
uint32_t CCALL GetDeviceCaps_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetDeviceCaps");
    return 0;
}
#endif

#ifdef STUB_GetDlgItemTextA
uint32_t CCALL GetDlgItemTextA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("GetDlgItemTextA");
    return 0;
}
#endif

#ifdef STUB_GetEnvironmentVariableA
/* the variable is not set: 0, the buffer untouched */
uint32_t CCALL GetEnvironmentVariableA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GetEnvironmentVariableA");
    return 0;
}
#endif

#ifdef STUB_GetExitCodeProcess
uint32_t CCALL GetExitCodeProcess_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetExitCodeProcess");
    return 0;
}
#endif

#ifdef STUB_GetFileInformationByHandle
uint32_t CCALL GetFileInformationByHandle_c(uint32_t a0, uint32_t a1)
{
    (void)a0;
    if (a1 != 0) memset(GUEST_MEM(a1), 0, 52); /* BY_HANDLE_FILE_INFORMATION */
    GAME_STUBLOG("GetFileInformationByHandle");
    return 1;
}
#endif

#ifdef STUB_GetKeyboardType
uint32_t CCALL GetKeyboardType_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("GetKeyboardType");
    return 0;
}
#endif

#ifdef STUB_GetModuleFileNameW
uint32_t CCALL GetModuleFileNameW_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GetModuleFileNameW");
    return 0;
}
#endif

#ifdef STUB_GetOverlappedResult
uint32_t CCALL GetOverlappedResult_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("GetOverlappedResult");
    return 0;
}
#endif

#ifdef STUB_GetProcessHeap
/* a handle that is none of HeapCreate's: HeapAlloc and HeapFree take any */
uint32_t CCALL GetProcessHeap_c(void)
{
    return 0x70010000u;
}
#endif

#ifdef STUB_GetProfileStringA
uint32_t CCALL GetProfileStringA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("GetProfileStringA");
    return 0;
}
#endif

#ifdef STUB_GetRegionData
uint32_t CCALL GetRegionData_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GetRegionData");
    return 0;
}
#endif

#ifdef STUB_GetSystemDefaultLangID
uint32_t CCALL GetSystemDefaultLangID_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("GetSystemDefaultLangID");
    return 0;
}
#endif

#ifdef STUB_GetSystemInfo
/* SYSTEM_INFO of a Pentium Pro / II with one processor */
uint32_t CCALL GetSystemInfo_c(uint32_t a0)
{
    uint32_t *info = (uint32_t *)GAME_GUEST32_TO_PTR(a0);

    if (a0 != 0)
    {
        memset(info, 0, 36);
        info[1] = 0x1000;       /* dwPageSize */
        info[2] = 0x10000;      /* lpMinimumApplicationAddress */
        info[3] = 0x7ffeffff;   /* lpMaximumApplicationAddress */
        info[4] = 1;            /* dwActiveProcessorMask */
        info[5] = 1;            /* dwNumberOfProcessors */
        info[6] = 586;          /* dwProcessorType: PROCESSOR_INTEL_PENTIUM */
        info[7] = 0x10000;      /* dwAllocationGranularity */
        info[8] = 6;            /* wProcessorLevel */
    }
    return 0;
}
#endif

#ifdef STUB_GetSystemPaletteEntries
uint32_t CCALL GetSystemPaletteEntries_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("GetSystemPaletteEntries");
    return 0;
}
#endif

#ifdef STUB_GetTempFileNameA
/* no temporary file: 0 is the error */
uint32_t CCALL GetTempFileNameA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("GetTempFileNameA");
    return 0;
}
#endif

#ifdef STUB_GetUpdateRect
uint32_t CCALL GetUpdateRect_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GetUpdateRect");
    return 0;
}
#endif

#ifdef STUB_GetUpdateRgn
uint32_t CCALL GetUpdateRgn_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GetUpdateRgn");
    return 0;
}
#endif

#ifdef STUB_GetWindowDC
uint32_t CCALL GetWindowDC_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("GetWindowDC");
    return 0;
}
#endif

#ifdef STUB_GetWindowRect
uint32_t CCALL GetWindowRect_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("GetWindowRect");
    return 0;
}
#endif

#ifdef STUB_GetWindowTextA
uint32_t CCALL GetWindowTextA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GetWindowTextA");
    return 0;
}
#endif

#ifdef STUB_GlobalCompact
uint32_t CCALL GlobalCompact_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("GlobalCompact");
    return 0;
}
#endif

#ifdef STUB_GlobalFlags
uint32_t CCALL GlobalFlags_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("GlobalFlags");
    return 0;
}
#endif

#ifdef STUB_GlobalReAlloc
uint32_t CCALL GlobalReAlloc_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("GlobalReAlloc");
    return 0;
}
#endif

#ifdef STUB_ICClose
uint32_t CCALL ICClose_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ICClose");
    return 0;
}
#endif

#ifdef STUB_ICDecompress
uint32_t CCALL ICDecompress_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("ICDecompress");
    return 0;
}
#endif

#ifdef STUB_ICLocate
uint32_t CCALL ICLocate_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("ICLocate");
    return 0;
}
#endif

#ifdef STUB_ICSendMessage
uint32_t CCALL ICSendMessage_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("ICSendMessage");
    return 0;
}
#endif

#ifdef STUB_InterlockedDecrement
/* the guest's threads are threads of the host: atomic */
uint32_t CCALL InterlockedDecrement_c(uint32_t a0)
{
    return __sync_sub_and_fetch((uint32_t *)GAME_GUEST32_TO_PTR(a0), 1);
}
#endif

#ifdef STUB_InterlockedExchange
uint32_t CCALL InterlockedExchange_c(uint32_t a0, uint32_t a1)
{
    return __atomic_exchange_n((uint32_t *)GAME_GUEST32_TO_PTR(a0), a1, __ATOMIC_SEQ_CST);
}
#endif

#ifdef STUB_InterlockedIncrement
uint32_t CCALL InterlockedIncrement_c(uint32_t a0)
{
    return __sync_add_and_fetch((uint32_t *)GAME_GUEST32_TO_PTR(a0), 1);
}
#endif

#ifdef STUB_InvalidateRgn
uint32_t CCALL InvalidateRgn_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("InvalidateRgn");
    return 0;
}
#endif

#ifdef STUB_IsWindow
/* a window the program made is still there */
uint32_t CCALL IsWindow_c(uint32_t a0)
{
    return (a0 != 0) ? 1 : 0;
}
#endif

#ifdef STUB_KillTimer
uint32_t CCALL KillTimer_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("KillTimer");
    return 1; /* success */
}
#endif

#ifdef STUB_LCMapStringA
uint32_t CCALL LCMapStringA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("LCMapStringA");
    return 0;
}
#endif

#ifdef STUB_LCMapStringW
uint32_t CCALL LCMapStringW_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("LCMapStringW");
    return 0;
}
#endif

#ifdef STUB_LoadAcceleratorsA
uint32_t CCALL LoadAcceleratorsA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("LoadAcceleratorsA");
    return 0; /* no table: TranslateAcceleratorA translates nothing */
}
#endif

#ifdef STUB_LoadResource
uint32_t CCALL LoadResource_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    GAME_STUBLOG("LoadResource");
    return 0;
}
#endif

#ifdef STUB_LockResource
uint32_t CCALL LockResource_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("LockResource");
    return 0;
}
#endif

#ifdef STUB_MapVirtualKeyA
/* The scan codes of an English keyboard: { virtual key, scan code }.  The
 * keys that share a scan code (the arrows and the keypad's numbers) are listed
 * with the arrows first: a scan code maps back to the arrow, as on Windows. */
static const uint8_t vk_scan[][2] = {
    {0x08, 0x0e}, {0x09, 0x0f}, {0x0d, 0x1c}, {0x10, 0x2a}, {0x11, 0x1d}, {0x12, 0x38}, {0x13, 0x45},
    {0x14, 0x3a}, {0x1b, 0x01}, {0x20, 0x39}, {0x21, 0x49}, {0x22, 0x51}, {0x23, 0x4f}, {0x24, 0x47},
    {0x25, 0x4b}, {0x26, 0x48}, {0x27, 0x4d}, {0x28, 0x50}, {0x2c, 0x54}, {0x2d, 0x52}, {0x2e, 0x53},
    {'1', 0x02}, {'2', 0x03}, {'3', 0x04}, {'4', 0x05}, {'5', 0x06}, {'6', 0x07}, {'7', 0x08},
    {'8', 0x09}, {'9', 0x0a}, {'0', 0x0b},
    {'Q', 0x10}, {'W', 0x11}, {'E', 0x12}, {'R', 0x13}, {'T', 0x14}, {'Y', 0x15}, {'U', 0x16},
    {'I', 0x17}, {'O', 0x18}, {'P', 0x19}, {'A', 0x1e}, {'S', 0x1f}, {'D', 0x20}, {'F', 0x21},
    {'G', 0x22}, {'H', 0x23}, {'J', 0x24}, {'K', 0x25}, {'L', 0x26}, {'Z', 0x2c}, {'X', 0x2d},
    {'C', 0x2e}, {'V', 0x2f}, {'B', 0x30}, {'N', 0x31}, {'M', 0x32},
    {0x5b, 0x5b}, {0x5c, 0x5c}, {0x5d, 0x5d},
    {0x60, 0x52}, {0x61, 0x4f}, {0x62, 0x50}, {0x63, 0x51}, {0x64, 0x4b}, {0x65, 0x4c}, {0x66, 0x4d},
    {0x67, 0x47}, {0x68, 0x48}, {0x69, 0x49}, {0x6a, 0x37}, {0x6b, 0x4e}, {0x6d, 0x4a}, {0x6e, 0x53},
    {0x6f, 0x35},
    {0x70, 0x3b}, {0x71, 0x3c}, {0x72, 0x3d}, {0x73, 0x3e}, {0x74, 0x3f}, {0x75, 0x40}, {0x76, 0x41},
    {0x77, 0x42}, {0x78, 0x43}, {0x79, 0x44}, {0x7a, 0x57}, {0x7b, 0x58},
    {0x90, 0x45}, {0x91, 0x46},
    {0xa0, 0x2a}, {0xa1, 0x36}, {0xa2, 0x1d}, {0xa3, 0x1d}, {0xa4, 0x38}, {0xa5, 0x38},
    {0xba, 0x27}, {0xbb, 0x0d}, {0xbc, 0x33}, {0xbd, 0x0c}, {0xbe, 0x34}, {0xbf, 0x35}, {0xc0, 0x29},
    {0xdb, 0x1a}, {0xdc, 0x2b}, {0xdd, 0x1b}, {0xde, 0x28},
};

/* the characters of the keys that have one (uMapType 2), unshifted */
static uint32_t vk_char(uint32_t vk)
{
    static const struct { uint8_t vk; char c; } oem[] = {
        {0xba, ';'}, {0xbb, '='}, {0xbc, ','}, {0xbd, '-'}, {0xbe, '.'}, {0xbf, '/'}, {0xc0, '`'},
        {0xdb, '['}, {0xdc, '\\'}, {0xdd, ']'}, {0xde, '\''}, {0x6a, '*'}, {0x6b, '+'}, {0x6d, '-'},
        {0x6e, '.'}, {0x6f, '/'},
    };
    unsigned int i;

    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return vk;
    if (vk >= 0x60 && vk <= 0x69) return '0' + (vk - 0x60);
    if (vk == 0x08 || vk == 0x09 || vk == 0x0d || vk == 0x1b || vk == 0x20) return vk;
    for (i = 0; i < sizeof(oem) / sizeof(oem[0]); i++)
    {
        if (oem[i].vk == vk) return (uint8_t)oem[i].c;
    }
    return 0;
}

/* uMapType 0: a virtual key's scan code (the left Shift, Ctrl and Alt for the
 * generic ones); 1: a scan code's virtual key (Shift, Ctrl, Alt); 2: a key's
 * character; 3: a scan code's virtual key, the left and right ones apart */
uint32_t CCALL MapVirtualKeyA_c(uint32_t uCode, uint32_t uMapType)
{
    unsigned int i, n = sizeof(vk_scan) / sizeof(vk_scan[0]);

    switch (uMapType)
    {
        case 0:
            for (i = 0; i < n; i++)
            {
                if (vk_scan[i][0] == uCode) return vk_scan[i][1];
            }
            return 0;
        case 1:
        case 3:
            if (uMapType == 3)
            {
                if (uCode == 0x2a) return 0xa0;
                if (uCode == 0x36) return 0xa1;
                if (uCode == 0x1d) return 0xa2;
                if (uCode == 0x38) return 0xa4;
            }
            if (uCode == 0x36) return 0x10;
            for (i = 0; i < n; i++)
            {
                if (vk_scan[i][1] == uCode) return vk_scan[i][0];
            }
            return 0;
        case 2:
            return vk_char(uCode);
        default:
            return 0;
    }
}
#endif

#ifdef STUB_MessageBeep
uint32_t CCALL MessageBeep_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("MessageBeep");
    return 0;
}
#endif

#ifdef STUB_MoveFileA
uint32_t CCALL MoveFileA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("MoveFileA");
    return 0;
}
#endif

#ifdef STUB_OpenFileMappingA
uint32_t CCALL OpenFileMappingA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("OpenFileMappingA");
    return 0;
}
#endif

#ifdef STUB_PeekConsoleInputA
uint32_t CCALL PeekConsoleInputA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    /* no console input: zero events read (a game that flushes the console
     * until the count is 0 never ended on a count left as it was) */
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("PeekConsoleInputA");
    if (a3 != 0) *(uint32_t *)GUEST_MEM(a3) = 0;
    return 1;
}
#endif

#ifdef STUB_PeekNamedPipe
uint32_t CCALL PeekNamedPipe_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("PeekNamedPipe");
    return 0;
}
#endif

#ifdef STUB_PulseEvent
uint32_t CCALL PulseEvent_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("PulseEvent");
    return 0;
}
#endif

#ifdef STUB_PurgeComm
uint32_t CCALL PurgeComm_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("PurgeComm");
    return 0;
}
#endif

#ifdef STUB_RaiseException
uint32_t CCALL RaiseException_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("RaiseException");
    return 0;
}
#endif

#ifdef STUB_ReadConsoleInputA
uint32_t CCALL ReadConsoleInputA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    /* no console input: zero events read (a game that flushes the console
     * until the count is 0 never ended on a count left as it was) */
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("ReadConsoleInputA");
    if (a3 != 0) *(uint32_t *)GUEST_MEM(a3) = 0;
    return 1;
}
#endif

#ifdef STUB_ReadProcessMemory
uint32_t CCALL ReadProcessMemory_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("ReadProcessMemory");
    return 0;
}
#endif

#ifdef STUB_RegisterWindowMessageA
uint32_t CCALL RegisterWindowMessageA_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("RegisterWindowMessageA");
    return 0;
}
#endif

#ifdef STUB_ReleaseDC
uint32_t CCALL ReleaseDC_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ReleaseDC");
    return 1; /* success */
}
#endif

#ifdef STUB_RemoveDirectoryA
uint32_t CCALL RemoveDirectoryA_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("RemoveDirectoryA");
    return 0;
}
#endif

#ifdef STUB_ReplyMessage
uint32_t CCALL ReplyMessage_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ReplyMessage");
    return 0;
}
#endif

#ifdef STUB_RtlUnwind
uint32_t CCALL RtlUnwind_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("RtlUnwind");
    return 0;
}
#endif

#ifdef STUB_ScreenToClient
uint32_t CCALL ScreenToClient_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ScreenToClient");
    return 0;
}
#endif

#ifdef STUB_SendNotifyMessageA
uint32_t CCALL SendNotifyMessageA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("SendNotifyMessageA");
    return 0;
}
#endif

#ifdef STUB_SetActiveWindow
uint32_t CCALL SetActiveWindow_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("SetActiveWindow");
    return 0;
}
#endif

#ifdef STUB_SetCommState
uint32_t CCALL SetCommState_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetCommState");
    return 0;
}
#endif

#ifdef STUB_SetCommTimeouts
uint32_t CCALL SetCommTimeouts_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetCommTimeouts");
    return 0;
}
#endif

#ifdef STUB_SetConsoleCtrlHandler
uint32_t CCALL SetConsoleCtrlHandler_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetConsoleCtrlHandler");
    return 1; /* success */
}
#endif

#ifdef STUB_SetConsoleMode
uint32_t CCALL SetConsoleMode_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetConsoleMode");
    return 0;
}
#endif

#ifdef STUB_SetConsoleTitleA
uint32_t CCALL SetConsoleTitleA_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("SetConsoleTitleA");
    return 1; /* success */
}
#endif

#ifdef STUB_SetEnvironmentVariableA
uint32_t CCALL SetEnvironmentVariableA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetEnvironmentVariableA");
    return 1; /* success */
}
#endif

#ifdef STUB_SetEnvironmentVariableW
uint32_t CCALL SetEnvironmentVariableW_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetEnvironmentVariableW");
    return 0;
}
#endif

#ifdef STUB_SetFileAttributesA
uint32_t CCALL SetFileAttributesA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetFileAttributesA");
    return 0;
}
#endif

#ifdef STUB_SetForegroundWindow
uint32_t CCALL SetForegroundWindow_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("SetForegroundWindow");
    return 1; /* success */
}
#endif

#ifdef STUB_SetLastError
uint32_t CCALL SetLastError_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("SetLastError");
    return 0;
}
#endif

#ifdef STUB_SetRect
uint32_t CCALL SetRect_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    int32_t *rect;

    if (a0 == 0) return 0;
    rect = (int32_t *)GAME_GUEST32_TO_PTR(a0);
    rect[0] = (int32_t)a1;   /* left, top, right, bottom */
    rect[1] = (int32_t)a2;
    rect[2] = (int32_t)a3;
    rect[3] = (int32_t)a4;
    return 1;
}
#endif

#ifdef STUB_SetTimer
uint32_t CCALL SetTimer_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("SetTimer");
    return 1; /* success */
}
#endif

#ifdef STUB_SetWindowPos
uint32_t CCALL SetWindowPos_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    GAME_STUBLOG("SetWindowPos");
    return 1; /* success */
}
#endif

#ifdef STUB_SetWindowTextA
uint32_t CCALL SetWindowTextA_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("SetWindowTextA");
    return 1; /* success */
}
#endif

#ifdef STUB_SetWindowsHookExA
uint32_t CCALL SetWindowsHookExA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("SetWindowsHookExA");
    return 0;
}
#endif

#ifdef STUB_ShellExecuteA
uint32_t CCALL ShellExecuteA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("ShellExecuteA");
    return 0;
}
#endif

#ifdef STUB_SwapMouseButton
uint32_t CCALL SwapMouseButton_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("SwapMouseButton");
    return 0;
}
#endif

#ifdef STUB_SystemParametersInfoA
uint32_t CCALL SystemParametersInfoA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("SystemParametersInfoA");
    return 0;
}
#endif

#ifdef STUB_TerminateProcess
uint32_t CCALL TerminateProcess_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("TerminateProcess");
    return 1; /* success */
}
#endif

#ifdef STUB_TerminateThread
uint32_t CCALL TerminateThread_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("TerminateThread");
    return 0;
}
#endif

#ifdef STUB_TranslateAcceleratorA
uint32_t CCALL TranslateAcceleratorA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("TranslateAcceleratorA");
    return 0;
}
#endif

#ifdef STUB_UnhookWindowsHookEx
uint32_t CCALL UnhookWindowsHookEx_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("UnhookWindowsHookEx");
    return 0;
}
#endif

#ifdef STUB_ValidateRgn
uint32_t CCALL ValidateRgn_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ValidateRgn");
    return 0;
}
#endif

#ifdef STUB_VirtualQuery
uint32_t CCALL VirtualQuery_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("VirtualQuery");
    return 0;
}
#endif

#ifdef STUB_WaitForInputIdle
uint32_t CCALL WaitForInputIdle_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("WaitForInputIdle");
    return 0;
}
#endif

#ifdef STUB_WinExec
uint32_t CCALL WinExec_c(uint32_t a0, uint32_t a1)
{
    (void)a1;
    fprintf(stderr, "WinExec: not started: %s\n", (a0 != 0) ? (const char *)GUEST_MEM(a0) : "");
    GAME_STUBLOG("WinExec");
    return 2; /* ERROR_FILE_NOT_FOUND */
}
#endif

#ifdef STUB_WinHelpA
uint32_t CCALL WinHelpA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("WinHelpA");
    return 0; /* no help viewer */
}
#endif

#ifdef STUB_WriteConsoleA
uint32_t CCALL WriteConsoleA_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("WriteConsoleA");
    return 1; /* success */
}
#endif

#ifdef STUB_keybd_event
uint32_t CCALL keybd_event_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("keybd_event");
    return 0;
}
#endif

/* RIFF files of the multimedia I/O: none is opened (mmioOpenA gives NULL), the rest fail */
#ifdef STUB_mmioAscend
uint32_t CCALL mmioAscend_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("mmioAscend");
    return 257;
}
#endif

#ifdef STUB_mmioClose
uint32_t CCALL mmioClose_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("mmioClose");
    return 0;
}
#endif

#ifdef STUB_mmioDescend
uint32_t CCALL mmioDescend_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("mmioDescend");
    return 257;
}
#endif

#ifdef STUB_mmioGetInfo
uint32_t CCALL mmioGetInfo_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("mmioGetInfo");
    return 257;
}
#endif

#ifdef STUB_mmioOpenA
uint32_t CCALL mmioOpenA_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("mmioOpenA");
    return 0;
}
#endif

#ifdef STUB_mmioRead
uint32_t CCALL mmioRead_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("mmioRead");
    return 0xFFFFFFFFu;
}
#endif

#ifdef STUB_mmioSeek
uint32_t CCALL mmioSeek_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("mmioSeek");
    return 0xFFFFFFFFu;
}
#endif

#ifdef STUB_mmioSetInfo
uint32_t CCALL mmioSetInfo_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("mmioSetInfo");
    return 257;
}
#endif

#ifdef STUB_ws2_32_WSACleanup
uint32_t CCALL ws2_32_WSACleanup_c(void)
{
    GAME_STUBLOG("ws2_32_WSACleanup");
    return 0;
}
#endif

#ifdef STUB_ws2_32_WSAGetLastError
uint32_t CCALL ws2_32_WSAGetLastError_c(void)
{
    GAME_STUBLOG("ws2_32_WSAGetLastError");
    return 0;
}
#endif

#ifdef STUB_ws2_32_WSAStartup
uint32_t CCALL ws2_32_WSAStartup_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ws2_32_WSAStartup");
    return 0;
}
#endif

#ifdef STUB_ws2_32___WSAFDIsSet
uint32_t CCALL ws2_32___WSAFDIsSet_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ws2_32___WSAFDIsSet");
    return 0;
}
#endif

#ifdef STUB_ws2_32_accept
uint32_t CCALL ws2_32_accept_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("ws2_32_accept");
    return 0;
}
#endif

#ifdef STUB_ws2_32_bind
uint32_t CCALL ws2_32_bind_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("ws2_32_bind");
    return 0;
}
#endif

#ifdef STUB_ws2_32_closesocket
uint32_t CCALL ws2_32_closesocket_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ws2_32_closesocket");
    return 0;
}
#endif

#ifdef STUB_ws2_32_connect
uint32_t CCALL ws2_32_connect_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("ws2_32_connect");
    return 0;
}
#endif

#ifdef STUB_ws2_32_gethostbyname
uint32_t CCALL ws2_32_gethostbyname_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ws2_32_gethostbyname");
    return 0;
}
#endif

#ifdef STUB_ws2_32_gethostname
uint32_t CCALL ws2_32_gethostname_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ws2_32_gethostname");
    return 0;
}
#endif

#ifdef STUB_ws2_32_getsockname
uint32_t CCALL ws2_32_getsockname_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("ws2_32_getsockname");
    return 0;
}
#endif

#ifdef STUB_ws2_32_htonl
uint32_t CCALL ws2_32_htonl_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ws2_32_htonl");
    return 0;
}
#endif

#ifdef STUB_ws2_32_htons
uint32_t CCALL ws2_32_htons_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ws2_32_htons");
    return 0;
}
#endif

#ifdef STUB_ws2_32_inet_addr
uint32_t CCALL ws2_32_inet_addr_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ws2_32_inet_addr");
    return 0;
}
#endif

#ifdef STUB_ws2_32_inet_ntoa
uint32_t CCALL ws2_32_inet_ntoa_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ws2_32_inet_ntoa");
    return 0;
}
#endif

#ifdef STUB_ws2_32_ioctlsocket
uint32_t CCALL ws2_32_ioctlsocket_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("ws2_32_ioctlsocket");
    return 0;
}
#endif

#ifdef STUB_ws2_32_listen
uint32_t CCALL ws2_32_listen_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ws2_32_listen");
    return 0;
}
#endif

#ifdef STUB_ws2_32_ntohs
uint32_t CCALL ws2_32_ntohs_c(uint32_t a0)
{
    (void)a0;
    GAME_STUBLOG("ws2_32_ntohs");
    return 0;
}
#endif

#ifdef STUB_ws2_32_recv
uint32_t CCALL ws2_32_recv_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("ws2_32_recv");
    return 0;
}
#endif

#ifdef STUB_ws2_32_recvfrom
uint32_t CCALL ws2_32_recvfrom_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("ws2_32_recvfrom");
    return 0;
}
#endif

#ifdef STUB_ws2_32_select
uint32_t CCALL ws2_32_select_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("ws2_32_select");
    return 0;
}
#endif

#ifdef STUB_ws2_32_send
uint32_t CCALL ws2_32_send_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    (void)a0; (void)a1; (void)a2; (void)a3;
    GAME_STUBLOG("ws2_32_send");
    return 0;
}
#endif

#ifdef STUB_ws2_32_sendto
uint32_t CCALL ws2_32_sendto_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    GAME_STUBLOG("ws2_32_sendto");
    return 0;
}
#endif

#ifdef STUB_ws2_32_setsockopt
uint32_t CCALL ws2_32_setsockopt_c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4)
{
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4;
    GAME_STUBLOG("ws2_32_setsockopt");
    return 0;
}
#endif

#ifdef STUB_ws2_32_shutdown
uint32_t CCALL ws2_32_shutdown_c(uint32_t a0, uint32_t a1)
{
    (void)a0; (void)a1;
    GAME_STUBLOG("ws2_32_shutdown");
    return 0;
}
#endif

#ifdef STUB_ws2_32_socket
uint32_t CCALL ws2_32_socket_c(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)a0; (void)a1; (void)a2;
    GAME_STUBLOG("ws2_32_socket");
    return 0;
}
#endif

#ifdef __cplusplus
}
#endif
