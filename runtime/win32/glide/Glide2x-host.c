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

/* The host of the Glide layer (runtime/core/glide) in a Win32 game: the window is
 * the one of the winapi layer's DirectDraw (Winapi_ScreenOpenGL), the retrace that
 * of its flips (a palette change waiting for it, a loading screen not held). */

#include <SDL.h>
#include "Glide2x-host.h"
#include "Game_gl.h"
#include "WinApi-config.h"
#include "WinApi-ddraw.h"

void *Glide_HostOpen(uint32_t width, uint32_t height, struct SDL_Window **window)
{
    *window = Winapi_ScreenOpenGL(width, height);
    return Game_GlCreateContext(*window, Display_VSync);
}

/* the context deleted, the window hidden as DirectDraw's own */
void Glide_HostClose(void *context)
{
    SDL_GL_DeleteContext(context);
    Winapi_ScreenCloseGL();
}

void Glide_HostRetraceStart(double hz)
{
    Winapi_RetraceStart(hz);
}

int Glide_HostRetraceIn(void)
{
    return Winapi_RetraceIn();
}

void Glide_HostRetraceWait(void)
{
    Winapi_RetraceWait();
}

void Glide_HostRetraceFlip(void)
{
    Winapi_RetraceFlip();
}
