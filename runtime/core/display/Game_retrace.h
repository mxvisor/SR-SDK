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

#if !defined(_GAME_RETRACE_H_INCLUDED_)
#define _GAME_RETRACE_H_INCLUDED_

/* The vertical retrace of a renderer that has no VGA under it (DirectDraw,
 * Glide), from a clock of its display mode's refresh rate (60 Hz until a mode
 * names one), and the count of the frames shown (<GAME>_FPS=1). */

#ifdef __cplusplus
extern "C" {
#endif

/* the rate of the clock, from now */
void Game_RetraceStart(double hz);
/* whether the clock is in the retrace */
int Game_RetraceIn(void);
/* sleeps until the next retrace begins (at once when it is in one) */
void Game_RetraceWait(void);
/* a flip, shown at the next retrace; wait: the caller goes on only once the
 * last flip is shown */
void Game_RetraceFlip(int wait);
/* the last flip is shown at most two refresh periods ago: the game flips */
int Game_RetraceFlipping(void);
/* the last flip is not shown yet: its retrace has not come */
int Game_RetraceFlipPending(void);
/* sleeps until the last flip is shown */
void Game_RetraceWaitFlip(void);
/* <GAME>_FPS=1: one more frame shown (DirectDraw's present, Glide's swap) */
void Game_CountFrame(void);

#ifdef __cplusplus
}
#endif

#endif /* _GAME_RETRACE_H_INCLUDED_ */
