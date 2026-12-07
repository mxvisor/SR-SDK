/**
 *
 *  Copyright (C) 2016-2026 Roman Pauer
 *  Copyright (C) 2026 mxvisor
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a copy
 *  of this software and associated documentation files (the "Software"), to deal
 *  in the Software without restriction, including without limitation the rights
 *  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 *  copies of the Software, and to permit persons to whom the Software is
 *  furnished to do so, subject to the following conditions:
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

/* ---- the vertical retrace, from a clock of the display mode's refresh rate ----
 * A flip (of DirectDraw, and 3dfx's grBufferSwap when it is asked to) is shown at the next
 * retrace; the caller goes on at once, and only a flip while the last one is not shown yet
 * waits for it. A game that draws as fast as it can is held at the rate of its monitor, as
 * on the machines it was made for, and one that needs a little more than a refresh period
 * for a frame loses no more than that. The clock counts the mode's rate (60 Hz when the
 * game names none), not the host display's. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <SDL.h>
#include "Game_retrace.h"
#include "Game_hooks.h"

/* <GAME>_FPS=1 prints to stderr, every 2 seconds: the presented frames per second,
 * the flips per second and the time the game waited for the retrace (ms per second) */
static uint32_t fps_flips;
static uint64_t fps_waited;   /* in performance counter ticks */

void Game_CountFrame(void)
{
    static int enabled = -1;
    static uint32_t t0, frames;
    uint32_t now;

    if (enabled < 0)
    {
        const char *e = getenv(GAME_ENV("FPS"));
        enabled = (e != NULL) && (e[0] == '1');
    }
    if (!enabled) return;
    now = SDL_GetTicks();
    if (frames == 0)
    {
        t0 = now;
        fps_flips = 0;
        fps_waited = 0;
    }
    frames++;
    if (now - t0 >= 2000)
    {
        double s = (now - t0) / 1000.0;

        fprintf(stderr, "FPS: %.1f (flips %.1f, waited for the retrace %.0f ms/s)\n", (frames - 1) / s,
                fps_flips / s, fps_waited * 1000.0 / (double)SDL_GetPerformanceFrequency() / s);
        frames = 0;
    }
}

#define RETRACE_PART 0.05   /* the part of a refresh period that counts as the retrace */

static double retrace_hz = 60.0;
static uint64_t retrace_base;
static uint64_t retrace_shown;   /* the retrace that shows the last flip */

void Game_RetraceStart(double hz)
{
    retrace_hz = (hz >= 1.0) ? hz : 60.0;
    retrace_base = SDL_GetPerformanceCounter();
    retrace_shown = 0;
}

/* the position on the clock, in refresh periods */
static double retrace_position(uint64_t now)
{
    if (retrace_base == 0) retrace_base = now;
    return (double)(now - retrace_base) / (double)SDL_GetPerformanceFrequency() * retrace_hz;
}

/* the start of the first retrace after now */
static uint64_t retrace_next(uint64_t now)
{
    double next = floor(retrace_position(now)) + 1.0;
    return retrace_base + (uint64_t)(next / retrace_hz * (double)SDL_GetPerformanceFrequency());
}

static void retrace_sleep_until(uint64_t when)
{
    uint64_t start = SDL_GetPerformanceCounter(), now = start;
    uint64_t ms;

    if (now >= when) return;
    ms = (when - now) * 1000 / SDL_GetPerformanceFrequency();
    if (ms > 1) SDL_Delay((uint32_t)(ms - 1));
    while ((now = SDL_GetPerformanceCounter()) < when) SDL_Delay(0);
    fps_waited += now - start;
}

int Game_RetraceFlipping(void)
{
    const uint64_t now = SDL_GetPerformanceCounter();

    return (retrace_shown != 0) &&
           (now < retrace_shown + (uint64_t)(2.0 / retrace_hz * (double)SDL_GetPerformanceFrequency()));
}

int Game_RetraceFlipPending(void)
{
    return (retrace_shown != 0) && (SDL_GetPerformanceCounter() < retrace_shown);
}

int Game_RetraceIn(void)
{
    double pos = retrace_position(SDL_GetPerformanceCounter());

    return (pos - floor(pos)) < RETRACE_PART;
}

void Game_RetraceWait(void)
{
    uint64_t now = SDL_GetPerformanceCounter();
    double pos = retrace_position(now);

    if ((pos - floor(pos)) < RETRACE_PART) return;
    retrace_sleep_until(retrace_next(now));
}

void Game_RetraceWaitFlip(void)
{
    retrace_sleep_until(retrace_shown);
}

void Game_RetraceFlip(int wait)
{
    fps_flips++;
    if (wait) retrace_sleep_until(retrace_shown);
    retrace_shown = retrace_next(SDL_GetPerformanceCounter());
}
