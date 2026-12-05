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

/* A Win32 PE (MinGW, no C library, kernel32 only) of ordinary compiled code:
 * a jump table, a table of function pointers, arrays of each width, strings. */

#include <windows.h>

static int tab[64];
static short stab[32];
static unsigned char btab[32];
static const char *names[] = {"a", "bb", "ccc", "dddd"};
typedef int (*fn)(int);
static int f1(int x) { return x * 3 + tab[x & 63]; }
static int f2(int x) { return x - stab[x & 31]; }
static fn fns[] = {f1, f2};
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

__attribute__((noinline)) int calc(int x, int y)
{
    int r = 0;
    switch (x & 7)
    {
        case 0: r = tab[y & 63]; break;
        case 1: r = stab[y & 31]; break;
        case 2: r = btab[y & 31]; break;
        case 3: r = slen(names[y & 3]); break;
        case 4: r = fns[y & 1](x); break;
        case 5: r = tab[3] * tab[5]; break;
        case 6: r = (unsigned short)stab[y & 31] + (signed char)btab[x & 31]; break;
        default: r = -1;
    }
    tab[x & 63] += r;
    stab[y & 31] ^= (short)r;
    btab[r & 31] = (unsigned char)x;
    return r;
}

void start(void)
{
    int s = 0, i;
    DWORD w;
    for (i = 0; i < 100; i++) s += calc(i, i * 7);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), names[s & 3], slen(names[s & 3]), &w, 0);
    ExitProcess(s);
}
