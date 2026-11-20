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

/* The host of the Glide layer (runtime/core/glide) in a DOS game: a 3dfx card
 * took the monitor from the VGA while it showed its 3D mode, and gave it back
 * at grSstWinClose.  Here the window and the OpenGL context of the DOS display
 * (display/pc.c) go to the game's thread (Game_Display_Yield), the window at the
 * mode's size until the player resizes it (Game_WindowFit), and come back at
 * the close; the retrace is the clock of Game_retrace.c at the mode's rate.
 * Android is left out: there the flip thread pumps SDL's events and keeps the
 * context (GAME_GUEST_PUMP). */

#include <SDL.h>
#include "Glide2x-host.h"
#include "Game_gl.h"
#include "Game_defs.h"
#include "Game_retrace.h"
#include "Game_thread.h"
#include "Game_vars.h"
#include "main.h"

void *Glide_HostOpen(uint32_t width, uint32_t height, struct SDL_Window **window)
{
    void *context;

    *window = Game_Window;
    if (Game_Window == NULL) return NULL;
    Game_WindowFit(Game_Window, width, height);
    context = Game_Display_Yield();
    if (context == NULL) return NULL;
    if (SDL_GL_MakeCurrent(Game_Window, context) != 0)
    {
        Game_Display_Reclaim();
        return NULL;
    }
    return context;
}

/* the state the DOS display's drawing takes for granted, then the context
 * back to the flip thread */
void Glide_HostClose(void *context)
{
    (void)context;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    SDL_GL_MakeCurrent(Game_Window, NULL);
    Game_Display_Reclaim();
}

void Glide_HostRetraceStart(double hz)
{
    Game_RetraceStart(hz);
}

int Glide_HostRetraceIn(void)
{
    return Game_RetraceIn();
}

void Glide_HostRetraceWait(void)
{
    Game_RetraceWait();
}

void Glide_HostRetraceFlip(void)
{
    Game_RetraceFlip(1);
}
