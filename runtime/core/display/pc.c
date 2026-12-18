/**
 *
 *  Copyright (C) 2016-2026 Roman Pauer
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

/* The default display of a port: a resizable window, 4:3 in shape,
 * showing the game's video mode.
 *
 * The flip thread expands the frame (Render_Width x Render_Height, 8 bits) through
 * the palette into 32-bit pixels (Display_Flip_Procedure); Game_Display_Flip,
 * on the same thread, shows that through OpenGL (Game_GlPresentAspect), 4:3 inside the window, by
 * the nearest pixel, or through the 2D filter of Display_Shader (Game_GlFilter).
 * Without OpenGL there is no picture: Game_GlCreateContext says so and ends.
 * The host's main thread makes the window and changes it; the OpenGL is the
 * flip thread's alone, made at its first frame and deleted as it ends
 * (Game_Display_FlipEnd), so the filters and the swap, which waits for the
 * screen, never hold up the input (stage 61).
 * The window opens at the size of mode 13h on a 4:3 monitor, 320x240
 * (Game_WindowCreate); a DOS game's new graphics mode gives it that mode's
 * size on a 4:3 monitor (Game_dosint.c, Game_WindowFit) until the player
 * resizes it.
 * The palette is the game's DAC in 8-bit levels, set by the port 3C9h through
 * Set_Palette_Value (Game_dosvga.c) or by the Win32 palette calls.
 *
 * A DOS game's Glide (glide=yes) draws in the same window, with the same
 * OpenGL context, while it has its 3D mode (Game_Display_Yield).
 * A Win32 game draws in a window of its own (WinApi-ddraw.c); the one made here
 * stays hidden, because shown it would be a second, black window that covers
 * the game and takes the mouse.
 *
 * What a game adds comes through Game_hooks.h, all optional:
 *   GAME_DISPLAY_INIT()                 after the defaults of Init_Display
 *   GAME_DISPLAY_INIT2()                at the end of Init_Display2: it may change Render_Width and
 *                                       Render_Height and Display_Flip_Procedure
 *   GAME_DISPLAY_CLEANUP()              in Cleanup_Display
 *   GAME_DISPLAY_WINDOW_FLAGS           more SDL_WINDOW_* flags of the window
 *   GAME_DISPLAY_MAX_PIXELS             the most pixels the frame has, when the game's
 *                                       Display_Flip_Procedure changes Render_Width and
 *                                       Render_Height as it runs (else 1024x768)
 *   GAME_DISPLAY_FLIP()                 at the start of Game_Display_Flip (the flip thread): nonzero, the game showed
 *                                       the frame itself (another renderer)
 *   GAME_DISPLAY_DESTROY()              in Game_Display_Destroy, before the OpenGL goes
 * A game with a display altogether its own has its own game/display/pc.c with
 * Init_Display, Init_Display2, Config_Display, Cleanup_Display, Set_Palette_Value,
 * Game_Display_Create, Game_Display_Destroy, Game_Display_Flip and Game_Display_FlipEnd. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "Game_defs.h"
#include "Game_vars.h"
#include "display.h"
#include "main.h"
#include "Game_ui.h"
#include "Game_osd.h"
#include "Game_thread.h"
#include "palette32bgra.h"
#if defined(GAME_WINAPI)
#include "WinApi-ddraw.h"
#else
#include "Game_gl.h"
#endif
#include "Game_hooks.h"

#if !defined(GAME_WINAPI)
/* The OpenGL of Game_Window: made, used and deleted on the flip thread. */
static SDL_GLContext gl_context;
static GLuint gl_texture;
static int gl_width, gl_height;

static int gl_create(void)
{
    gl_context = Game_GlCreateContext(Game_Window, 1);
    if (gl_context == NULL) return -1;
    glGenTextures(1, &gl_texture);
    glBindTexture(GL_TEXTURE_2D, gl_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl_width = gl_height = 0;
    return 0;
}

static void gl_flip(void)
{
    if (!Game_Window || gl_texture == 0)
        return;                     /* not created (yet): nothing to show */
    if (Render_Width <= 0 || Render_Height <= 0)
        return;                     /* bad surface during a mode change */
    glBindTexture(GL_TEXTURE_2D, gl_texture);
    if (gl_width != (int)Render_Width || gl_height != (int)Render_Height)
    {
        gl_width = Render_Width;
        gl_height = Render_Height;
        Game_GlTexImageBgra(0, gl_width, gl_height, Game_TextureData);
    }
    else
    {
        Game_GlTexSubImageBgra(gl_width, gl_height, Game_TextureData);
    }
    Game_OsdFrame(gl_width, gl_height, "OpenGL");
    /* mode 13h has non-square pixels made for a 4:3 monitor */
    Game_GlPresentAspect(Game_Window, gl_texture, gl_width, gl_height, 4, 3, 1, 0, Game_GlFilter());
}
#endif

#if defined(GAME_GLIDE) && !defined(GAME_WINAPI)
/* A DOS game's Glide (runtime/dos/glide) draws in Game_Window from the game's
 * thread, as a 3dfx card took the monitor from the VGA: it asks for the window
 * (Game_Display_Yield), and this thread, at its next frame, makes its OpenGL if
 * it has none yet, lets the context go and shows nothing until
 * Game_Display_Reclaim; then it takes the context back.  The one context goes
 * from thread to thread: the caches of Game_gl.c keep to it, and EGL lets a
 * window be current in one context only.  yield_asked is the number of the
 * Game_Display_Yield that holds the window, 0 when none does. */
static SDL_atomic_t yield_asked;
static int yield_count;             /* the game's thread's */
static SDL_sem *yield_done;
static SDL_GLContext yield_context;
static int yielded;                 /* the flip thread's: the number it answered */

void *Game_Display_Yield(void)
{
    if (yield_done == NULL) yield_done = SDL_CreateSemaphore(0);
    if (yield_done == NULL) return NULL;
    if (++yield_count == 0) yield_count = 1;
    SDL_AtomicSet(&yield_asked, yield_count);
    for (;;)
    {
        Game_RequestFlip();
        if (SDL_SemWaitTimeout(yield_done, 100) == 0) return yield_context;
        if (Thread_Exit) return NULL;
    }
}

void Game_Display_Reclaim(void)
{
    SDL_AtomicSet(&yield_asked, 0);
    Game_RequestFlip();
}

/* the flip thread: 1 while the window is Glide's */
static int glide_holds(void)
{
    const int asked = SDL_AtomicGet(&yield_asked);

    if (asked != 0)
    {
        if (asked != yielded)
        {
            if (gl_context == NULL) gl_create();
            if ((gl_context != NULL) && (SDL_GL_GetCurrentContext() == gl_context)) SDL_GL_MakeCurrent(Game_Window, NULL);
            yield_context = gl_context;
            yielded = asked;
            SDL_SemPost(yield_done);
        }
        return 1;
    }
    if (yielded != 0)
    {
        int tries;

        yielded = 0;
        /* Glide let it go before Game_Display_Reclaim */
        for (tries = 0; (gl_context != NULL) && (SDL_GL_MakeCurrent(Game_Window, gl_context) != 0) && (tries < 500); tries++)
        {
            SDL_Delay(1);
        }
    }
    return 0;
}
#endif

static void Set_Palette_Value2(uint32_t index, uint32_t r, uint32_t g, uint32_t b)
{
    (void)r;
    (void)g;
    (void)b;

    /* opaque: the texture is ARGB8888 */
    Game_Palette[index].s.a = 255;
}

/* The frame is Render_Width x Render_Height, whatever mode the game set. */
static void Flip_8_to_32(const uint8_t *src, uint32_t *dst)
{
    int counter;

    if (Render_Width <= 0 || Render_Height <= 0)
        return;

    for (counter = Render_Width * Render_Height; counter != 0; counter-=8)
    {
        dst[0] = Game_Palette[src[0]].pix;
        dst[1] = Game_Palette[src[1]].pix;
        dst[2] = Game_Palette[src[2]].pix;
        dst[3] = Game_Palette[src[3]].pix;
        dst[4] = Game_Palette[src[4]].pix;
        dst[5] = Game_Palette[src[5]].pix;
        dst[6] = Game_Palette[src[6]].pix;
        dst[7] = Game_Palette[src[7]].pix;

        src+=8;
        dst+=8;
    }
}

/* the display colours as 32-bit pixels (Game_Palette is static here) */
uint32_t *Game_GetPalette(void)
{
    return &Game_Palette[0].pix;
}

void Init_Display(void)
{
#ifdef GAME_DISPLAY_INIT
    GAME_DISPLAY_INIT();
#endif
}

void Init_Display2(void)
{
    int index;

    Init_Palette();
    for (index = 0; index < 256; index++)
    {
        Game_Palette[index].s.a = 255;
    }

    Display_Bitsperpixel = 32;
    Display_MouseLocked = 0;
    Render_Width = 320;
    Render_Height = 200;
    Display_Flip_Procedure = (Game_Flip_Procedure) &Flip_8_to_32;
#ifdef GAME_DISPLAY_INIT2
    GAME_DISPLAY_INIT2();
#endif
}

int Config_Display(char *str, char *param)
{
    (void)str;
    (void)param;

    return 0;
}

void Cleanup_Display(void)
{
#ifdef GAME_DISPLAY_CLEANUP
    GAME_DISPLAY_CLEANUP();
#endif
#if defined(GAME_WINAPI)
    Winapi_DestroyDirectDrawWindow();
#endif
}
#if defined(GAME_WINAPI)
#define WINDOW_SHOWN_FLAG SDL_WINDOW_HIDDEN
#else
#define WINDOW_SHOWN_FLAG 0
#endif
#ifndef GAME_DISPLAY_WINDOW_FLAGS
#define GAME_DISPLAY_WINDOW_FLAGS 0
#endif
#ifndef GAME_DISPLAY_MAX_PIXELS
#define GAME_DISPLAY_MAX_PIXELS (1024 * 768)
#endif

/* The window, mode 13h's 320x200 at 4:3 (a game's bigger frame, as a port's
 * enhanced 3D, is the same picture), and what the flip thread draws into:
 * Game_TextureData, Render_Width x Render_Height 32-bit pixels. */
int Game_Display_Create(void)
{
#if defined(GAME_WINAPI) && defined(__ANDROID__)
    /* Android has one window, and a Win32 game opens its own: nothing here
     * may take it. */
    Game_TextureData = calloc(1024 * 768, Display_Bitsperpixel / 8);
    if (Game_TextureData == NULL)
    {
        SDL_OutOfMemory();
        return -1;
    }
    return 0;
#endif

#if !defined(GAME_WINAPI)
#if defined(GAME_GLES)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
#define WINDOW_GL_FLAG SDL_WINDOW_OPENGL
#else
#define WINDOW_GL_FLAG 0
#endif
#if defined(GAME_WINAPI)
    /* hidden for good: not the window of the picture */
    Game_Window = SDL_CreateWindow(GAME_NAME, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   320, 240, WINDOW_SHOWN_FLAG | WINDOW_GL_FLAG | GAME_DISPLAY_WINDOW_FLAGS);
#else
    /* resizable; the picture keeps 4:3 inside whatever size the window gets */
    Game_Window = Game_WindowCreate(320, 240, WINDOW_SHOWN_FLAG | WINDOW_GL_FLAG | GAME_DISPLAY_WINDOW_FLAGS);
#endif
    if (Game_Window == NULL) return -1;

    /* sized for the largest frame, so a change never moves it under the flip thread */
    Game_TextureData = calloc((Render_Width * Render_Height > GAME_DISPLAY_MAX_PIXELS) ? Render_Width * Render_Height
                              : GAME_DISPLAY_MAX_PIXELS, Display_Bitsperpixel / 8);
    if (Game_TextureData == NULL)
    {
        SDL_OutOfMemory();
        return -1;
    }

    return 0;
}

void Game_Display_Destroy(void)
{
#ifdef GAME_DISPLAY_DESTROY
    GAME_DISPLAY_DESTROY();
#endif
    if (Game_Window != NULL) SDL_DestroyWindow(Game_Window);
    free(Game_TextureData);

    Game_Window = NULL;
    Game_TextureData = NULL;
}

/* The flip thread only, after Display_Flip_Procedure. */
void Game_Display_Flip(void)
{
#ifdef GAME_DISPLAY_FLIP
    if (GAME_DISPLAY_FLIP()) return;
#endif
#if !defined(GAME_WINAPI)
    if (Game_Window == NULL) return;
#if defined(GAME_GLIDE)
    if (glide_holds()) return;
#endif
    if ((gl_context == NULL) && (gl_create() != 0)) return;
    gl_flip();
#endif
}

/* The flip thread, as it ends: its OpenGL, before the main thread destroys the window. */
void Game_Display_FlipEnd(void)
{
#if !defined(GAME_WINAPI)
    if (gl_context != NULL)
    {
#if defined(GAME_GLIDE)
        /* not the flip thread's while Glide holds it */
        if (SDL_GL_GetCurrentContext() != gl_context) SDL_GL_MakeCurrent(Game_Window, gl_context);
#endif
        if (gl_texture != 0) glDeleteTextures(1, &gl_texture);
        SDL_GL_MakeCurrent(Game_Window, NULL);
        SDL_GL_DeleteContext(gl_context);
        gl_texture = 0;
        gl_context = NULL;
    }
#endif
}
