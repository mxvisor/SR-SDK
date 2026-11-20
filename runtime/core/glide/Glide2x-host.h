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

#if !defined(_GLIDE2X_HOST_H_INCLUDED_)
#define _GLIDE2X_HOST_H_INCLUDED_

/* What the platform gives the Glide layer (runtime/<platform>/glide/Glide2x-host.c):
 * the window it draws in, and the vertical retrace of the 3D card's monitor. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct SDL_Window;

/* grSstWinOpen: the window, at width x height (the mode's width, 4:3) until the player
 * resizes it, and an OpenGL context on it, current on the calling thread (with the
 * port's vsync); NULL if there is none */
void *Glide_HostOpen(uint32_t width, uint32_t height, struct SDL_Window **window);
/* grSstWinClose, the context current and what the layer made in it deleted: the
 * window goes back to what showed before */
void Glide_HostClose(void *context);
/* the retrace (Game_retrace.c and what the platform adds): Start at the mode's rate,
 * In: in the retrace now, Wait: until the next one, Flip: a swap shown at the next one */
void Glide_HostRetraceStart(double hz);
int Glide_HostRetraceIn(void);
void Glide_HostRetraceWait(void);
void Glide_HostRetraceFlip(void);

#ifdef __cplusplus
}
#endif

#endif /* _GLIDE2X_HOST_H_INCLUDED_ */
