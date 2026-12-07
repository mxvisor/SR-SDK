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
 * a jump table, a table of function pointers, arrays of each width, strings,
 * cmovcc and a division of bytes (sel), lock xadd, lock cmpxchg and seto (atom),
 * compares and selects of floats (fsel), shifts of 64-bit values, bit scans
 * and byte swaps (bits). */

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

/* compiled for the i686 (-O2 -march=i686): cmovcc for the min, max, abs and
 * selects; a division of unsigned chars (div by a byte, in a register or in
 * memory) */
__attribute__((noinline)) int sel(int x, int y)
{
    int a = x < y ? x : y;
    int b = (unsigned)x > (unsigned)y ? x : y;
    int c = x < 0 ? -x : x;
    short d = (short)x == stab[y & 31] ? (short)y : stab[x & 31];
    unsigned char q = (unsigned char)x / (unsigned char)(btab[y & 31] | 1);
    unsigned char m = (unsigned char)y % (unsigned char)(btab[x & 31] | 1);
    return a + b + c + d + q + m + (tab[x & 63] > tab[y & 63] ? tab[x & 63] : 7);
}

/* lock xadd and lock cmpxchg (the atomic builtins), seto (an overflow check) */
static volatile int counter;
__attribute__((noinline)) int atom(int x)
{
    int old = __sync_fetch_and_add(&counter, x);
    int prev = __sync_val_compare_and_swap(&counter, old + x, x * 2);
    int sum;
    if (__builtin_add_overflow(x, prev, &sum)) sum = 0;
    return old + prev + sum;
}

/* compares and selects of floats (fucomip, fcomip and fcmovcc for the i686) */
static float fv[8] = {1.5f, -2.0f, 3.25f, 0.0f, -0.5f, 8.0f, 2.0f, 1.0f};
static double dv[4] = {0.25, -1.0, 4.5, 2.0};
__attribute__((noinline)) int fsel(int x)
{
    float a = fv[x & 7], b = fv[(x >> 3) & 7];
    double c = dv[x & 3], d = dv[(x >> 2) & 3];
    float m = a > b ? a : b;
    double n = c < d ? c : d;
    fv[x & 7] = m + (float)n;
    return (a == b) + (c >= d) * 2 + (int)(m * 4.0f) + (int)n;
}

/* shld and shrd (shifts of 64-bit values by a variable count), bsr and bsf
 * (__builtin_clz and __builtin_ctz), bswap */
static unsigned long long qv[4] = {0x123456789abcdefULL, 1, 0x8000000000000000ULL, 77};
static unsigned int bset[4] = {0x5555aaaa, 0xf00f, 0, 0x80000001};
__attribute__((noinline)) int bits(int x)
{
    unsigned long long a = qv[x & 3] << (x & 63);
    unsigned long long b = qv[(x >> 2) & 3] >> ((x * 3) & 63);
    unsigned int u = (unsigned int)x | 1;
    int r = __builtin_clz(u) + __builtin_ctz(u) + (int)__builtin_bswap32(u);
    if ((bset[(x >> 5) & 3] >> (x & 31)) & 1) r += 5;
    qv[x & 3] = a ^ b;
    return r + (int)(a >> 32) + (int)b;
}

void start(void)
{
    int s = 0, i;
    DWORD w;
    for (i = 0; i < 100; i++) s += calc(i, i * 7) + sel(i - 50, i * 3) + atom(i) + fsel(i) + bits(i);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), names[s & 3], slen(names[s & 3]), &w, 0);
    ExitProcess(s);
}
