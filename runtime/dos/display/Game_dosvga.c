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

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>

#include "Game_defs.h"
#include "Game_vars.h"
#include "display.h"
#include "Game_dosvga.h"
#include "Game_thread.h"
#include "Game_osd.h"
#include "Game_dosmem.h"
#include "Game_dospit.h"
#include "Game_dosrt.h"
#include "Game_hooks.h"

/* The DAC as the game programs it: 6-bit R, G, B per entry.  Kept apart from
 * the display's 8-bit copy (Set_Palette_Value) because a game reads colours
 * back, e.g. to save the whole DAC before a fade. */
static uint8_t dac[256][3];
static uint8_t dac_write_index;
static uint8_t dac_write_component;
static uint8_t dac_read_index;
static uint8_t dac_read_component;
static uint8_t dac_state; /* port 3C7h read: 0 after 3C8h (writing), 3 after 3C7h (reading) */
/* the attribute controller's other registers, 10h-14h (Mode Control, Overscan,
 * Color Plane Enable, Horizontal Pixel Panning, Color Select), its index and
 * the flip-flop of port 3C0h (0: the next write is an index; a read of port
 * 3DAh clears it) */
static uint8_t attribute_more[5], attribute_index, attribute_data;

/* 6-bit DAC level -> 8 bits, linear and rounded to nearest (63 -> 255).  This
 * is dosbox-staging's mapping, so port frames match the reference pixel for
 * pixel; (level << 2) | (level >> 4) is up to one step off it. */
static uint32_t dac_level_to_8bit(uint8_t level)
{
    return ((uint32_t)level * 255u + 31u) / 63u;
}

/* The VGA's frame, timed as dosbox-staging times it: lines of 800 dots of
 * 25.175 MHz (31.469 kHz in every standard mode), the total and the vertical
 * sync pulse from the CRTC (06h, 07h, 10h, 11h).  Mode 13h and the text modes
 * have 449 lines, the sync on 412-414 (70.086 Hz); the modes of 480 lines (11h,
 * 12h, the VESA ones, and mode X of 240 lines doubled) 525, the sync on 490-492
 * (59.94 Hz).  A game whose frame is locked to the retrace runs at this rate;
 * loops that wait for the retrace to start, and then to end, both finish. */
static uint32_t lines_total = 449, sync_first = 412, sync_last = 414;
static uint64_t frame_ticks;
/* where the timing was last set: the counter at line 0 of a frame, the number of
 * its retrace (the numbers go on across a change of the timing; 1 is the first) */
static uint64_t epoch, epoch_index = 1;

static uint64_t retrace_frame(void)
{
    if (frame_ticks == 0) {
        frame_ticks = SDL_GetPerformanceFrequency() * (lines_total * 800u) / 25175000u;
        Game_OsdRefresh((int)(25175000000ull / 800u / lines_total));
        /* the frame cap's ticks are the starts of the retraces */
        Game_FrameCapGrid(epoch + frame_ticks * sync_first / lines_total, frame_ticks);
    }
    return frame_ticks;
}

/* The number of the retrace a time is in or after: it changes at the start of
 * each, the frame's line sync_first. */
static uint64_t retrace_index(uint64_t now)
{
    const uint64_t frame = retrace_frame(), first = frame * sync_first / lines_total;
    if (now < epoch + first) return epoch_index - 1;
    return epoch_index + (now - epoch - first) / frame;
}

/* the retrace's timing, the sequencer (3C4h/3C5h) and the graphics controller (3CEh/3CFh) */
static int trace_vga(void)
{
    static int enabled = -1;
    if (enabled < 0) enabled = getenv(GAME_ENV("TRACE_VGA")) != NULL;
    return enabled;
}

/* A new timing: its frame begins now, after the retrace now is in or after */
static void retrace_lines(uint32_t total, uint32_t first, uint32_t last)
{
    uint64_t now, index;
    if (total == lines_total && first == sync_first && last == sync_last) return;
    now = SDL_GetPerformanceCounter();
    index = retrace_index(now);
    lines_total = total;
    sync_first = first;
    sync_last = last;
    frame_ticks = 0;
    epoch = now;
    epoch_index = index + 1;
    if (trace_vga()) fprintf(stderr, "VGA retrace: %u lines, the sync on %u-%u, %.3f Hz\n", total, first, last, 25175000.0 / 800.0 / total);
}

/* shown: the retrace the frame was presented at; own: 1 + the retrace a game
 * presented a picture of its own after (Game_DosRequestPresent: its frame hook,
 * a page flip through the CRTC's start address; Game_DosRequestRefresh: a new
 * mode), 0 if none */
static uint64_t shown = UINT64_MAX;
static volatile uint64_t own;

void Game_DosVgaOwnFrame(void)
{
    own = retrace_index(SDL_GetPerformanceCounter()) + 1;
}

/* The VGA sends its picture out at every retrace, whatever the game does: the
 * frame is presented once a retrace, unless the game presented one of its own
 * since the start of the retrace before (a game that shows its frames itself
 * gets them shown once each, a game that skips retraces gets its frame again).
 * Such a picture is not a frame the game asked for (Game_RequestRefresh). */
static void present_at(uint64_t index)
{
    if (index == shown) return;
    shown = index;
    if (own >= index) return;
    Game_RequestRefresh();
}

static uint8_t input_status1(void)
{
    const uint64_t frame = retrace_frame();
    const uint64_t now = SDL_GetPerformanceCounter(), position = (now - epoch) % frame;
    attribute_data = 0;
    if (position >= frame * sync_first / lines_total && position < frame * sync_last / lines_total) {
        /* a game that waits for the retrace has finished the frame before
         * (it shows the next one at the retrace) */
        present_at(retrace_index(now));
        return 0x08;
    }
    return 0x00;
}

/* SR_CheckTimer, after the interrupts: the present of the retrace for a game
 * that neither waits for it nor shows its frames itself */
void Game_DosVgaRetraceTick(void)
{
    present_at(retrace_index(SDL_GetPerformanceCounter()));
}

/* Waits for the start of the next retrace and presents the frame there, as a
 * frame of the game's.  A game whose frame loop draws and copies with no wait
 * of its own ran at the speed of the CPU; its instruction_replacements.sci
 * calls this before the copy of a frame, so the loop runs at the retrace rate,
 * as a loop waiting on port 3DAh does. */
uint32_t Game_DosVgaWaitRetrace(void)
{
    const uint64_t frame = retrace_frame(), hz = SDL_GetPerformanceFrequency();
    uint64_t now = SDL_GetPerformanceCounter();
    uint64_t start = now - (now - epoch) % frame + frame * sync_first / lines_total;
    if (start <= now) start += frame;
    while ((now = SDL_GetPerformanceCounter()) < start) {
        /* the timer's interrupts come while it waits, as at a wait on port
         * 3DAh: a game that programs the PIT anew in its handler counts the
         * next tick from there, and a tick held till the retrace would make
         * the ticks as few as the frames */
        const uint64_t due = Game_DosPitDueIn();
        const uint64_t until = (due < start - now) ? now + due : start;
        const uint64_t ms = (until - now) * 1000u / hz;
        if (ms > 1) SDL_Delay((uint32_t)(ms - 1));
        else if (due == 0) SR_CheckTimer();
    }
    shown = retrace_index(now);
    Game_DosRequestPresent();
    return 0;
}

/* A frame of the game is whole in the VGA's memory: counted as a frame the game
 * asked for (the FPS's second number); the VGA shows it at its next retrace, as
 * it shows the memory at every one (a game that draws faster than the retrace
 * has frames the screen never shows, as it had them on the VGA).  With the frame
 * cap (Game_FrameCapWait) the game waits here for the start of the next
 * retrace, so it draws no more frames than are shown. */
uint32_t Game_DosGameFrame(void)
{
    Game_FrameCapWait();
    Game_OsdFrameRequested();
    return 0;
}

/* Mode 12h, 640x480 in 16 colours: four bit planes of 38400 bytes each at
 * A0000h, a byte of a plane being eight pixels.  The translated code writes the
 * VGA window as plain memory, so the sequencer cannot route a write to the
 * planes of its Map Mask; the window holds one plane at a time instead.  When
 * the Map Mask or the Read Map Select of the graphics controller changes, the
 * window goes back into the planes it was written for and the plane now
 * addressed comes into it: the plane to read if the Read Map Select was set
 * after the Map Mask (a game reading the planes one by one, to save what it
 * draws over), else the plane of the Map Mask (with several planes there, the
 * one to read if it is one of them).  A write reaches the planes of the Map
 * Mask, as far as it changed the byte of the plane the window held.  Only write mode 0 with all bits of the Bit Mask
 * is there (no latches, no set/reset): what a game drawing whole bytes per
 * plane uses.  The picture is the four planes through the attribute
 * controller's 16 palette registers into the DAC; the flip thread makes it
 * under planes_lock, which the game's thread holds while the window changes
 * planes (a game copying a picture tile by tile changes them hundreds of times
 * a frame), so a picture never has a plane that is halfway into the window.
 *
 * Mode 13h with the Chain 4 bit of the sequencer's Memory Mode cleared (index
 * 4, "mode X"): 256 colours on the same four planes, 64 KB each, the pixel x of
 * a line in plane x & 3, the window holding a plane as in mode 12h.  The
 * picture is 320 pixels a line from the CRTC's Start Address (0Ch/0Dh), a line
 * every Offset (13h) words, as many lines as its Vertical Display End and Maximum
 * Scan Line give (200 or 240).  A copy through the latches (write mode 1, or
 * write mode 0 with a Bit Mask of 0: a read loads a byte of each plane, a write
 * stores them) cannot go through a window of one plane: the game's instruction_replacements.sci
 * routes such copies to Game_DosVgaCopy. */
#define PLANAR_WIDTH 640
#define PLANAR_HEIGHT 480
#define PLANE_BYTES (PLANAR_WIDTH / 8 * PLANAR_HEIGHT)
#define PLANE_MAX DOS_VGA_SIZE

enum { PLANAR_NONE, PLANAR_16, PLANAR_256 };
static uint8_t planes[4][PLANE_MAX];
static uint8_t snapshot[PLANE_MAX];     /* the window as it was loaded */
static int planar;                      /* PLANAR_16: mode 12h, PLANAR_256: mode 13h unchained */
static uint32_t plane_bytes = PLANE_BYTES;
static uint8_t bios_mode = 0x03;        /* the mode of INT 10h AH=00h */
static uint8_t memory_mode;             /* the sequencer's Memory Mode (index 4) */
static uint8_t crtc_index, crtc[0x19];  /* the standard CRTC registers */
static int latch_copy;                  /* a latch copy was set up and Game_DosVgaCopy not called */
static int window_plane = -1;           /* the plane in the window, -1: none */
static int direct;                      /* Game_DosVgaPlanarBegin: the planes taken without the window */
static uint8_t latches[4];              /* the latches, loaded by a read of Game_DosVgaPlanarRead */
static uint8_t window_mask;             /* the planes its writes go to */
static SDL_mutex *planes_lock;
static uint8_t seq_index, map_mask = 0x0f;
static int reading;                     /* Read Map Select set after the Map Mask */
static uint8_t gc_index, gc[9] = { 0, 0, 0, 0, 0, 0, 0, 0x0f, 0xff };
static uint8_t attribute[16];
static Game_Flip_Procedure display_flip;
static uint32_t display_width, display_height;

/* The VESA BIOS, VBE 1.2: the 256-colour modes of vbe_modes, packed pixels in
 * a frame of VBE_MEMORY bytes (the card's memory) of which the 64 KB window at
 * A0000h shows one bank, as the card's window A does with a granularity of
 * 64 KB.  The translated code writes the window as plain memory; when the bank
 * changes (4F05h) the window goes back into the frame and the new bank comes
 * into it.  The picture is the frame from the display start (4F07h), a line
 * every vbe_pitch bytes (4F06h), the bank in the window from the window; the
 * flip thread makes it under planes_lock, which the game's thread holds while
 * the window changes banks.  No linear frame buffer (VBE 2.0), no window B,
 * no window function to call (WinFuncPtr 0): a game changes banks with
 * INT 10h.  The modes of 32K and 64K colours (high colour) are there too:
 * 10Dh and 10Eh (320x200), 110h and 111h (640x480), two bytes a pixel in the
 * direct colours 5:5:5 or 5:6:5 (green: 5 or 6 bits). */
#define VBE_MEMORY (2u * 1024u * 1024u)
#define VBE_BANK 0x10000u
static const struct { uint16_t mode, width, height, bytes, green; } vbe_modes[] = {
    { 0x100, 640, 400, 1, 0 }, { 0x101, 640, 480, 1, 0 }, { 0x103, 800, 600, 1, 0 }, { 0x105, 1024, 768, 1, 0 },
    { 0x10d, 320, 200, 2, 5 }, { 0x10e, 320, 200, 2, 6 }, { 0x110, 640, 480, 2, 5 }, { 0x111, 640, 480, 2, 6 },
};
static uint8_t *vbe_frame;
static int vbe_mode = -1;               /* the index of the mode set in vbe_modes, -1: none */

/* The timing of the retrace for the mode set and the CRTC (retrace_lines) */
static void retrace_update(void)
{
    if (vbe_mode >= 0 || bios_mode == 0x11 || bios_mode == 0x12) {
        if (vbe_mode >= 0 && vbe_modes[vbe_mode].height <= 400) retrace_lines(449, 412, 414);
        else retrace_lines(525, 490, 492);
    } else if (bios_mode == 0x13) {
        /* mode 13h as the game programs its CRTC (mode X of 240 lines) */
        const uint32_t total = (crtc[0x06] | (crtc[0x07] & 0x01u) << 8 | (crtc[0x07] & 0x20u) << 4) + 2u;
        const uint32_t first = crtc[0x10] | (crtc[0x07] & 0x04u) << 6 | (crtc[0x07] & 0x80u) << 2;
        uint32_t last = (first & ~0x0fu) | (crtc[0x11] & 0x0fu);
        if (last <= first) last += 0x10;
        if (total >= 262 && total <= 1024 && last < total) retrace_lines(total, first, last);
        else retrace_lines(449, 412, 414);
    } else retrace_lines(449, 412, 414);
}
static uint32_t vbe_bank;               /* the bank in the window */
static uint32_t vbe_pitch;              /* bytes from a line to the next */
static uint32_t vbe_start;              /* the frame's byte at the top left of the picture */

static void window_flush(void)
{
    const uint8_t *window = Game_FrameBuffer;
    unsigned int plane, index;

    if (window_plane < 0 || window_mask == 0) return;
    if (window_mask == (1u << window_plane)) {
        memcpy(planes[window_plane], window, plane_bytes);
        return;
    }
    for (index = 0; index < plane_bytes; index++) {
        if (window[index] == snapshot[index]) continue;
        for (plane = 0; plane < 4; plane++)
            if (window_mask & (1u << plane)) planes[plane][index] = window[index];
    }
}

/* the plane the window shows for the Map Mask and the Read Map Select */
static void window_select(void)
{
    const uint8_t mask = map_mask & 0x0f, read_map = gc[4] & 3;
    int plane;

    if (reading) plane = read_map;
    else if (mask == 1 || mask == 2 || mask == 4 || mask == 8) plane = mask == 1 ? 0 : mask == 2 ? 1 : mask == 4 ? 2 : 3;
    else if (mask == 0 || (mask & (1u << read_map))) plane = read_map;
    else plane = (mask & 1) ? 0 : (mask & 2) ? 1 : (mask & 4) ? 2 : 3;
    if (plane == window_plane && mask == window_mask) return;
    SDL_LockMutex(planes_lock);
    window_flush();
    window_plane = plane;
    window_mask = mask;
    memcpy(Game_FrameBuffer, planes[plane], plane_bytes);
    if (mask != (1u << plane)) memcpy(snapshot, Game_FrameBuffer, plane_bytes);
    SDL_UnlockMutex(planes_lock);
}

/* Bytes of the planes a character clock (four pixels) of mode 13h steps: 4 in
 * the CRTC's doubleword mode, 2 in its word mode, 1 in its byte mode */
static uint32_t crtc_step(void)
{
    if (crtc[0x14] & 0x40) return 4;
    return (crtc[0x17] & 0x40) ? 1 : 2;
}

/* The flip thread: mode 13h unchained from the planes (the window flushed into
 * them first) through the palette.  The lines after the scan line of the
 * CRTC's Line Compare (18h, bit 8 in bit 4 of 07h, bit 9 in bit 6 of 09h) come
 * from address 0 (a split screen: a status bar under a scrolled picture); the
 * Horizontal Pixel Panning of the attribute controller (13h: 0, 2, 4, 6 in
 * 256 colours) shifts the picture by up to three pixels, the lines of the
 * split too unless bit 5 of its Mode Control (10h) says otherwise. */
static void flip_unchained(uint32_t *out)
{
    const uint32_t *palette = Game_GetPalette();
    const uint32_t step = crtc_step(), pitch = crtc[0x13] * 2u * step;
    const uint32_t start = (((uint32_t)crtc[0x0c] << 8) | crtc[0x0d]) * step;
    const uint32_t end = (crtc[0x12] | ((crtc[0x07] & 0x02u) << 7) | ((crtc[0x07] & 0x40u) << 3)) + 1u;
    const uint32_t scans = ((crtc[0x09] & 0x1fu) + 1u) * ((crtc[0x09] & 0x80) ? 2u : 1u);
    const uint32_t compare = crtc[0x18] | ((crtc[0x07] & 0x10u) << 4) | ((crtc[0x09] & 0x40u) << 3);
    const uint32_t split = compare / scans + 1u;
    const uint32_t pan = (attribute_more[3] & 7u) >> 1;
    const uint32_t split_pan = (attribute_more[0] & 0x20) ? 0 : pan;
    uint32_t height = end / scans, x, y;

    if (height < 200 || height > 240) height = 200;
    Render_Width = 320;
    Render_Height = height;
    SDL_LockMutex(planes_lock);
    window_flush();
    if (window_plane >= 0 && window_mask != (1u << window_plane)) memcpy(snapshot, Game_FrameBuffer, plane_bytes);
    for (y = 0; y < height; y++) {
        const uint32_t line = y < split ? start + y * pitch : (y - split) * pitch;
        const uint32_t shift = y < split ? pan : split_pan;
        for (x = 0; x < 320; x++) {
            const uint32_t pixel = x + shift;
            out[x] = palette[planes[pixel & 3][(line + (pixel >> 2) * step) & (PLANE_MAX - 1)]];
        }
        out += 320;
    }
    SDL_UnlockMutex(planes_lock);
}

/* the window into the bank of the frame it shows (under planes_lock) */
static void vbe_window_flush(void)
{
    const uint32_t offset = vbe_bank * VBE_BANK;
    if (offset < VBE_MEMORY) memcpy(vbe_frame + offset, Game_FrameBuffer, VBE_MEMORY - offset < VBE_BANK ? VBE_MEMORY - offset : VBE_BANK);
}

static void vbe_set_bank(uint32_t bank)
{
    const uint32_t offset = bank * VBE_BANK;
    SDL_LockMutex(planes_lock);
    vbe_window_flush();
    vbe_bank = bank;
    if (offset < VBE_MEMORY) memcpy(Game_FrameBuffer, vbe_frame + offset, VBE_MEMORY - offset < VBE_BANK ? VBE_MEMORY - offset : VBE_BANK);
    else memset(Game_FrameBuffer, 0, VBE_BANK);
    SDL_UnlockMutex(planes_lock);
}

/* The flip thread: a VESA mode from the frame, through the palette or from
 * the colours 5:5:5 or 5:6:5 of its pixels */
static void flip_vbe(uint32_t *out)
{
    const uint32_t *palette = Game_GetPalette();
    const uint32_t width = vbe_modes[vbe_mode].width, height = vbe_modes[vbe_mode].height;
    const uint32_t bytes = vbe_modes[vbe_mode].bytes;
    uint32_t x, y;

    Render_Width = width;
    Render_Height = height;
    SDL_LockMutex(planes_lock);
    vbe_window_flush();
    for (y = 0; y < height; y++) {
        const uint32_t line = vbe_start + y * vbe_pitch;
        const uint8_t *pixels = vbe_frame + line;
        if (line + width * bytes > VBE_MEMORY) {
            memset(out, 0, (size_t)(height - y) * width * sizeof(*out));
            break;
        }
        if (bytes == 2 && vbe_modes[vbe_mode].green == 6) {
            for (x = 0; x < width; x++) {
                const uint32_t pixel = pixels[2 * x] | (uint32_t)pixels[2 * x + 1] << 8;
                const uint32_t r = pixel >> 11, g = (pixel >> 5) & 0x3fu, b = pixel & 0x1fu;
                out[x] = 0xff000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
            }
        } else if (bytes == 2) {
            for (x = 0; x < width; x++) {
                const uint32_t pixel = pixels[2 * x] | (uint32_t)pixels[2 * x + 1] << 8;
                const uint32_t r = (pixel >> 10) & 0x1fu, g = (pixel >> 5) & 0x1fu, b = pixel & 0x1fu;
                out[x] = 0xff000000u | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
            }
        } else {
            for (x = 0; x < width; x++) out[x] = palette[pixels[x]];
        }
        out += width;
    }
    SDL_UnlockMutex(planes_lock);
}

/* The flip thread: mode 12h from the planes (the plane in the window from the
 * window, where the game may have written since), a VESA mode from its frame,
 * the other modes as the display shows them. */
static void flip_planar(void *src, void *dst)
{
    static uint64_t spread[256];
    const uint32_t *palette = Game_GetPalette();
    const uint8_t *window = Game_FrameBuffer;
    uint32_t *out = (uint32_t *)dst;
    uint32_t colours[16];
    const uint8_t *source[4];
    unsigned int index, plane, bit;

    if (vbe_mode >= 0) {
        flip_vbe((uint32_t *)dst);
        return;
    }
    if (planar == PLANAR_256) {
        flip_unchained((uint32_t *)dst);
        return;
    }
    if (!planar) {
        Render_Width = display_width;
        Render_Height = display_height;
        display_flip(src, dst);
        return;
    }
    Render_Width = PLANAR_WIDTH;
    Render_Height = PLANAR_HEIGHT;
    if (spread[1] == 0) {
        /* bit 7 of a byte is its first pixel: to byte 0 of the eight */
        for (index = 0; index < 256; index++)
            for (bit = 0; bit < 8; bit++)
                if (index & (0x80u >> bit)) spread[index] |= (uint64_t)1 << (bit * 8);
    }
    for (index = 0; index < 16; index++) colours[index] = palette[attribute[index] & 0x3f];
    SDL_LockMutex(planes_lock);
    for (plane = 0; plane < 4; plane++)
        source[plane] = (window_plane == (int)plane && window_mask == (1u << plane)) ? window : planes[plane];
    for (index = 0; index < PLANE_BYTES; index++) {
        const uint64_t pixels = spread[source[0][index]] | (spread[source[1][index]] << 1) |
                                (spread[source[2][index]] << 2) | (spread[source[3][index]] << 3);
        for (bit = 0; bit < 8; bit++) out[bit] = colours[(pixels >> (bit * 8)) & 0x0f];
        out += 8;
    }
    SDL_UnlockMutex(planes_lock);
}

/* the flip of mode 12h and of the VESA modes in place of the display's */
static void install_flip(void)
{
    if (display_flip != NULL) return;
    planes_lock = SDL_CreateMutex();
    display_flip = Display_Flip_Procedure;
    display_width = Render_Width;
    display_height = Render_Height;
    Display_Flip_Procedure = &flip_planar;
}

#ifdef GAME_DOS_VGA_DEFAULT_PALETTE
/* The beginning of the palette a VGA BIOS installs when it sets a mode: the
 * standard 16 EGA/VGA colours; the higher entries are a grey ramp here, not the
 * BIOS's 216-colour table.  Enough for a game that draws with the first 16
 * default colours and never programs the DAC itself (its copy-protection
 * screen, its text).  The full table is still to do. */
static void dac_default(void)
{
    static const uint8_t colors[16][3] = {
        {0,0,0},{0,0,42},{0,42,0},{0,42,42},{42,0,0},{42,0,42},{42,21,0},{42,42,42},
        {21,21,21},{21,21,63},{21,63,21},{21,63,63},{63,21,21},{63,21,63},{63,63,21},{63,63,63}
    };
    unsigned int index;

    for (index = 0; index < 16; index++) {
        dac[index][0] = colors[index][0]; dac[index][1] = colors[index][1]; dac[index][2] = colors[index][2];
        Set_Palette_Value(index, dac_level_to_8bit(dac[index][0]),
                          dac_level_to_8bit(dac[index][1]), dac_level_to_8bit(dac[index][2]));
    }
    for (index = 16; index < 256; index++) {
        const uint8_t level = (uint8_t)((index - 16) * 63u / 239u);
        dac[index][0] = dac[index][1] = dac[index][2] = level;
        Set_Palette_Value(index, dac_level_to_8bit(level), dac_level_to_8bit(level), dac_level_to_8bit(level));
    }
}
#endif

void Game_DosVgaSetMode(uint8_t mode, int clear)
{
    static const uint8_t ega_palette[16] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07,
                                             0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f };
    /* the CRTC of mode 13h, for a game that unchains it */
    static const uint8_t crtc_13h[sizeof(crtc)] = {
        0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff
    };
    bios_mode = mode & 0x7f;
    memset(attribute_more, 0, sizeof(attribute_more));
    attribute_more[0] = bios_mode == 0x13 ? 0x41 : 0x01;
    attribute_more[2] = 0x0f;
    memory_mode = bios_mode == 0x13 ? 0x0e : 0x06;
    if (bios_mode == 0x13) memcpy(crtc, crtc_13h, sizeof(crtc));
    else memset(crtc, 0, sizeof(crtc));
    /* the BIOS clears the video memory when it sets a mode: a game leaving
     * mode 12h does not see its planes in the window as a picture */
    if (mode != 0x12) {
        if (planes_lock != NULL) SDL_LockMutex(planes_lock);
        planar = PLANAR_NONE;
        window_plane = -1;
        vbe_mode = -1;
        if (clear) memset(Game_FrameBuffer, 0, DOS_VGA_SIZE);
        if (planes_lock != NULL) SDL_UnlockMutex(planes_lock);
#ifdef GAME_DOS_VGA_DEFAULT_PALETTE
        dac_default();
#endif
        retrace_update();
        return;
    }
    install_flip();
    vbe_mode = -1;
    memcpy(attribute, ega_palette, sizeof(attribute));
    SDL_LockMutex(planes_lock);
    plane_bytes = PLANE_BYTES;
    if (clear) {
        memset(planes, 0, sizeof(planes));
        memset(Game_FrameBuffer, 0, DOS_VGA_SIZE);
    }
    map_mask = 0x0f;
    gc[4] = 0;
    reading = 0;
    window_plane = -1;
    window_mask = 0;
    planar = PLANAR_16;
    SDL_UnlockMutex(planes_lock);
    window_select();
    retrace_update();
}

/* Chain 4 cleared in mode 13h: its picture goes into the planes as the VGA
 * keeps it (the byte at offset o of the window in plane o & 3, at o with its
 * low two bits cleared), and the window holds a plane from now on; Chain 4
 * set again: back to the window as the picture */
static void set_memory_mode(uint8_t value)
{
    const uint8_t *window = Game_FrameBuffer;
    uint32_t offset;

    memory_mode = value;
    if (bios_mode != 0x13 || vbe_mode >= 0) return;
    if ((value & 0x08) == 0 && planar == PLANAR_NONE) {
        install_flip();
        SDL_LockMutex(planes_lock);
        memset(planes, 0, sizeof(planes));
        for (offset = 0; offset < DOS_VGA_SIZE; offset++) planes[offset & 3][offset & ~3u] = window[offset];
        plane_bytes = PLANE_MAX;
        reading = 0;
        window_plane = -1;
        window_mask = 0;
        planar = PLANAR_256;
        SDL_UnlockMutex(planes_lock);
        window_select();
    } else if ((value & 0x08) != 0 && planar == PLANAR_256) {
        SDL_LockMutex(planes_lock);
        window_flush();
        for (offset = 0; offset < DOS_VGA_SIZE; offset++) Game_FrameBuffer[offset] = planes[offset & 3][offset & ~3u];
        window_plane = -1;
        planar = PLANAR_NONE;
        SDL_UnlockMutex(planes_lock);
    }
}

uint32_t Game_DosVgaCopy(uint32_t destination, uint32_t source, uint32_t count)
{
    const uint8_t mask = map_mask & 0x0f;
    uint32_t index, plane;

    if (planar == PLANAR_256 && ((gc[5] & 3) == 1 || ((gc[5] & 3) == 0 && gc[8] == 0)) &&
        destination >= DOS_VGA_ADDRESS && destination - DOS_VGA_ADDRESS + count <= DOS_VGA_SIZE &&
        source >= DOS_VGA_ADDRESS && source - DOS_VGA_ADDRESS + count <= DOS_VGA_SIZE) {
        /* through the latches: each plane of the Map Mask from itself */
        const uint32_t to = destination - DOS_VGA_ADDRESS, from = source - DOS_VGA_ADDRESS;
        latch_copy = 0;
        SDL_LockMutex(planes_lock);
        window_flush();
        for (plane = 0; plane < 4; plane++)
            if (mask & (1u << plane))
                for (index = 0; index < count; index++) planes[plane][to + index] = planes[plane][from + index];
        if (window_plane >= 0) {
            memcpy(Game_FrameBuffer, planes[window_plane], plane_bytes);
            memcpy(snapshot, Game_FrameBuffer, plane_bytes);
        }
        SDL_UnlockMutex(planes_lock);
        return count;
    }
    /* rep movsb */
    {
        uint8_t *to = (uint8_t *)Game_DosMemPtr(destination, count);
        const uint8_t *from = (const uint8_t *)Game_DosMemPtr(source, count);
        if (to == NULL || from == NULL) return 0;
        for (index = 0; index < count; index++) to[index] = from[index];
    }
    return count;
}

/* A byte of a plane with what the window holds for it: the plane in the
 * window when the window writes to it alone, a byte the window changed (from
 * its snapshot) when it writes to several planes, else the plane. */
static uint8_t plane_byte(unsigned int plane, uint32_t offset)
{
    const uint8_t *window = Game_FrameBuffer;
    if (window_plane >= 0 && offset < plane_bytes && (window_mask & (1u << plane))) {
        if (window_mask == (1u << window_plane)) return window[offset];
        if (window[offset] != snapshot[offset]) return window[offset];
    }
    return planes[plane][offset];
}

/* Stores a byte of a plane so that a flush of the window keeps it: a byte the
 * window changed for several planes goes into them first, a byte of the plane
 * in the window goes into the window and its snapshot too. */
static void set_plane_byte(unsigned int plane, uint32_t offset, uint8_t value)
{
    uint8_t *window = Game_FrameBuffer;
    if (window_plane >= 0 && offset < plane_bytes) {
        if (window_mask != 0 && window_mask != (1u << window_plane) && window[offset] != snapshot[offset]) {
            for (unsigned int other = 0; other < 4; other++)
                if (window_mask & (1u << other)) planes[other][offset] = window[offset];
            snapshot[offset] = window[offset];
        }
        if ((int)plane == window_plane) {
            window[offset] = value;
            snapshot[offset] = value;
        }
    }
    planes[plane][offset] = value;
}

int Game_DosVgaPlanarBegin(void)
{
    if (!planar || direct) return direct;
    /* the window stays: plane_byte and set_plane_byte keep to it */
    SDL_LockMutex(planes_lock);
    direct = 1;
    return 1;
}

uint8_t Game_DosVgaPlanarRead(uint32_t offset)
{
    offset &= PLANE_MAX - 1;
    uint8_t same = 0xff;
    for (unsigned int plane = 0; plane < 4; plane++) latches[plane] = plane_byte(plane, offset);
    if (!(gc[5] & 0x08)) return latches[gc[4] & 3];
    /* read mode 1: the pixels of the Color Compare (02h) in the planes of Color Don't Care (07h) */
    for (unsigned int plane = 0; plane < 4; plane++)
        if (gc[7] & (1u << plane)) same &= (uint8_t)~(latches[plane] ^ ((gc[2] & (1u << plane)) ? 0xff : 0x00));
    return same;
}

void Game_DosVgaPlanarWrite(uint32_t offset, uint8_t value)
{
    /* the graphics controller's write: mode (05h), rotation and function (03h),
     * set/reset and its enable (00h, 01h), bit mask (08h), against the latches */
    const uint8_t mask = map_mask & 0x0f, mode = gc[5] & 3, function = (gc[3] >> 3) & 3;
    const unsigned int rotate = gc[3] & 7;
    const uint8_t rotated = (uint8_t)((value >> rotate) | (value << ((8 - rotate) & 7)));
    uint8_t bits = gc[8];

    offset &= PLANE_MAX - 1;
    if (mode == 1 || bits == 0) latch_copy = 0;
    if (mode == 3) bits &= rotated;
    for (unsigned int plane = 0; plane < 4; plane++) {
        uint8_t data;
        if (!(mask & (1u << plane))) continue;
        if (mode == 1) {
            set_plane_byte(plane, offset, latches[plane]);
            continue;
        }
        if (mode == 2) data = (value & (1u << plane)) ? 0xff : 0x00;
        else if (mode == 3 || (gc[1] & (1u << plane))) data = (gc[0] & (1u << plane)) ? 0xff : 0x00;
        else data = rotated;
        switch (function) {
        case 1: data &= latches[plane]; break;
        case 2: data |= latches[plane]; break;
        case 3: data ^= latches[plane]; break;
        default: break;
        }
        set_plane_byte(plane, offset, (uint8_t)((data & bits) | (latches[plane] & ~bits)));
    }
}

void Game_DosVgaPlanarEnd(void)
{
    if (!direct) return;
    direct = 0;
    SDL_UnlockMutex(planes_lock);
    window_select();
}

void Game_DosVgaSetAttribute(uint8_t index, uint8_t value)
{
    if (index < 16) attribute[index] = value;
}

uint8_t Game_DosVgaAttribute(uint8_t index)
{
    return index < 16 ? attribute[index] : 0;
}

void Game_DosVgaSetAttributes(const uint8_t *values)
{
    if (values == NULL) return;
    for (unsigned int index = 0; index < 16; index++) attribute[index] = values[index];
}

void Game_DosVgaSetDacEntry(uint8_t index, uint8_t red, uint8_t green, uint8_t blue)
{
    dac[index][0] = red & 0x3f;
    dac[index][1] = green & 0x3f;
    dac[index][2] = blue & 0x3f;
    Set_Palette_Value(index, dac_level_to_8bit(dac[index][0]),
                      dac_level_to_8bit(dac[index][1]), dac_level_to_8bit(dac[index][2]));
}

void Game_DosVgaSetDacBlock(uint8_t first, unsigned int count, const uint8_t *values)
{
    if (values == NULL) return;
    for (unsigned int entry = 0; entry < count; entry++)
        Game_DosVgaSetDacEntry((uint8_t)(first + entry), values[3 * entry],
                               values[3 * entry + 1], values[3 * entry + 2]);
}

void Game_DosVgaGetDacBlock(uint8_t first, unsigned int count, uint8_t *values)
{
    if (values == NULL) return;
    for (unsigned int entry = 0; entry < count; entry++) {
        const uint8_t *colour = dac[(uint8_t)(first + entry)];

        values[3 * entry] = colour[0];
        values[3 * entry + 1] = colour[1];
        values[3 * entry + 2] = colour[2];
    }
}

static void put16(uint8_t *block, unsigned int offset, uint16_t value) { memcpy(block + offset, &value, 2); }
static void put32(uint8_t *block, unsigned int offset, uint32_t value) { memcpy(block + offset, &value, 4); }

static int vbe_find(uint16_t mode)
{
    unsigned int index;
    for (index = 0; index < sizeof(vbe_modes) / sizeof(vbe_modes[0]); index++)
        if (vbe_modes[index].mode == (mode & 0x1ffu)) return (int)index;
    return -1;
}

int Game_DosVgaModeSize(uint16_t mode, int *width, int *height)
{
    const int index = mode >= 0x100 ? vbe_find(mode) : -1;
    if (index >= 0) {
        *width = vbe_modes[index].width;
        *height = vbe_modes[index].height;
        return 1;
    }
    switch (mode & 0x7f) {
    case 0x00: case 0x01: case 0x04: case 0x05: case 0x0d: case 0x13:
        *width = 320; *height = 200; return 1;
    case 0x02: case 0x03: case 0x06: case 0x07: case 0x0e:
        *width = 640; *height = 200; return 1;
    case 0x0f: case 0x10:
        *width = 640; *height = 350; return 1;
    case 0x11: case 0x12:
        *width = 640; *height = 480; return 1;
    default:
        return 0;
    }
}

/* AH=4Fh.  The block of 4F00h (VbeInfoBlock, 256 bytes) and of 4F01h
 * (ModeInfoBlock, 256 bytes) at buffer; the mode list of 4F00h is in the
 * reserved part of its block, at offset E0h. */
int Game_DosVbe(Game_DosRegs *regs, uint32_t buffer)
{
    static int warned;
    uint8_t *block;
    int index;

    switch (Game_DosAL(regs)) {
    case 0x00: {
        /* the controller: "VESA", 1.2, the modes, the memory */
        static const char oem[] = GAME_NAME " VBE";
        unsigned int count;
        block = (uint8_t *)Game_DosMemPtr(buffer, 256);
        if (block == NULL) break;
        memset(block, 0, 256);
        memcpy(block, "VESA", 4);
        put16(block, 0x04, 0x0102);
        memcpy(block + 0xc0, oem, sizeof(oem) < 0x20 ? sizeof(oem) : 0x1f);
        put32(block, 0x06, ((buffer >> 4) << 16) | ((buffer & 0x0f) + 0xc0));
        put32(block, 0x0a, 0);                  /* capabilities: a 6-bit DAC */
        put32(block, 0x0e, ((buffer >> 4) << 16) | ((buffer & 0x0f) + 0xe0));
        for (count = 0; count < sizeof(vbe_modes) / sizeof(vbe_modes[0]); count++) put16(block, 0xe0 + 2 * count, vbe_modes[count].mode);
        put16(block, 0xe0 + 2 * count, 0xffff);
        put16(block, 0x12, VBE_MEMORY / VBE_BANK);
        Game_DosSetAX(regs, 0x004f);
        return 1;
    }
    case 0x01:
        /* a mode: CX */
        index = vbe_find(Game_DosCX(regs));
        block = (uint8_t *)Game_DosMemPtr(buffer, 256);
        if (index < 0 || block == NULL) break;
        memset(block, 0, 256);
        put16(block, 0x00, 0x001b);             /* supported, extra information, colour, graphics */
        block[0x02] = 0x07;                     /* window A: there, readable, writable */
        put16(block, 0x04, VBE_BANK / 1024);    /* granularity and size, KB */
        put16(block, 0x06, VBE_BANK / 1024);
        put16(block, 0x08, DOS_VGA_ADDRESS >> 4);
        put16(block, 0x10, vbe_modes[index].width * vbe_modes[index].bytes);
        put16(block, 0x12, vbe_modes[index].width);
        put16(block, 0x14, vbe_modes[index].height);
        block[0x16] = 8;                        /* the character cell */
        block[0x17] = 16;
        block[0x18] = 1;                        /* planes */
        block[0x19] = (uint8_t)(vbe_modes[index].bytes == 2 ? 10 + vbe_modes[index].green : 8);  /* bits per pixel */
        block[0x1a] = 1;                        /* banks (of the memory model) */
        block[0x1b] = vbe_modes[index].bytes == 2 ? 6 : 4;  /* direct colour, packed pixels */
        block[0x1d] = (uint8_t)(VBE_MEMORY / ((uint32_t)vbe_modes[index].width * vbe_modes[index].bytes * vbe_modes[index].height) - 1);
        block[0x1e] = 1;
        if (vbe_modes[index].bytes == 2) {
            /* blue 5 bits from bit 0, green 5 or 6 from bit 5, red 5 above them;
             * 5:5:5 has a reserved bit on top */
            block[0x1f] = 5; block[0x20] = (uint8_t)(5 + vbe_modes[index].green);
            block[0x21] = (uint8_t)vbe_modes[index].green; block[0x22] = 5;
            block[0x23] = 5; block[0x24] = 0;
            if (vbe_modes[index].green == 5) { block[0x25] = 1; block[0x26] = 15; }
        }
        Game_DosSetAX(regs, 0x004f);
        return 1;
    case 0x02:
        /* set a mode: BX, bit 15 = keep the memory */
        index = vbe_find(Game_DosBX(regs));
        if (index < 0) break;
        if (vbe_frame == NULL) {
            vbe_frame = (uint8_t *)calloc(VBE_MEMORY, 1);
            if (vbe_frame == NULL) break;
        }
        install_flip();
        SDL_LockMutex(planes_lock);
        planar = 0;
        window_plane = -1;
        if ((Game_DosBX(regs) & 0x8000u) == 0) {
            memset(vbe_frame, 0, VBE_MEMORY);
            memset(Game_FrameBuffer, 0, DOS_VGA_SIZE);
        }
        vbe_mode = index;
        if (trace_vga()) fprintf(stderr, "VGA VESA mode %03xh: %ux%u, %u bits\n", vbe_modes[index].mode, vbe_modes[index].width,
                                 vbe_modes[index].height, vbe_modes[index].bytes == 2 ? 10u + vbe_modes[index].green : 8u);
        retrace_update();
        vbe_bank = 0;
        vbe_pitch = vbe_modes[index].width * vbe_modes[index].bytes;
        vbe_start = 0;
        SDL_UnlockMutex(planes_lock);
        if (Game_DosBX(regs) & 0x4000u) {
            /* a linear frame buffer (VBE 2.0) is not there */
            vbe_mode = -1;
            retrace_update();
            break;
        }
        Game_DosRequestRefresh();
        Game_DosSetAX(regs, 0x004f);
        return 1;
    case 0x03:
        Game_DosSetBX(regs, vbe_mode >= 0 ? vbe_modes[vbe_mode].mode : 0x0013);
        Game_DosSetAX(regs, 0x004f);
        return 1;
    case 0x05:
        /* the window: BH = 0 set, 1 get; BL = the window (A); DX = the bank */
        if ((uint8_t)regs->ebx != 0 || vbe_mode < 0) break;
        if ((uint8_t)(regs->ebx >> 8) == 0) vbe_set_bank(Game_DosDX(regs));
        else Game_DosSetDX(regs, (uint16_t)vbe_bank);
        Game_DosSetAX(regs, 0x004f);
        return 1;
    case 0x06: {
        /* the logical line: BL = 0 set CX pixels, 1 get, 2 set CX bytes, 3 the largest */
        const uint8_t function = (uint8_t)regs->ebx;
        if (vbe_mode < 0 || function > 3) break;
        if (function == 0 || function == 2) {
            const uint32_t pitch = Game_DosCX(regs) * (function == 0 ? vbe_modes[vbe_mode].bytes : 1u);
            if (pitch < vbe_modes[vbe_mode].width * vbe_modes[vbe_mode].bytes || pitch * vbe_modes[vbe_mode].height > VBE_MEMORY) break;
            SDL_LockMutex(planes_lock);
            vbe_pitch = pitch;
            SDL_UnlockMutex(planes_lock);
        }
        if (function == 3) {
            Game_DosSetBX(regs, (uint16_t)(VBE_MEMORY / vbe_modes[vbe_mode].height > 0xffffu ? 0xffffu : VBE_MEMORY / vbe_modes[vbe_mode].height));
            Game_DosSetCX(regs, (uint16_t)(Game_DosBX(regs) / vbe_modes[vbe_mode].bytes));
        } else {
            Game_DosSetBX(regs, (uint16_t)vbe_pitch);
            Game_DosSetCX(regs, (uint16_t)(vbe_pitch / vbe_modes[vbe_mode].bytes));
            Game_DosSetDX(regs, (uint16_t)(VBE_MEMORY / vbe_pitch > 0xffffu ? 0xffffu : VBE_MEMORY / vbe_pitch));
        }
        Game_DosSetAX(regs, 0x004f);
        return 1;
    }
    case 0x07: {
        /* the display start: BL = 00h/80h set (CX pixel, DX line), 01h get */
        const uint8_t function = (uint8_t)regs->ebx;
        if (vbe_mode < 0) break;
        if (function == 0x00 || function == 0x80) {
            SDL_LockMutex(planes_lock);
            vbe_start = Game_DosDX(regs) * vbe_pitch + Game_DosCX(regs) * vbe_modes[vbe_mode].bytes;
            SDL_UnlockMutex(planes_lock);
            Game_DosRequestPresent();
        } else if (function == 0x01) {
            regs->ebx &= 0xffff00ffu;
            Game_DosSetCX(regs, (uint16_t)(vbe_start % vbe_pitch / vbe_modes[vbe_mode].bytes));
            Game_DosSetDX(regs, (uint16_t)(vbe_start / vbe_pitch));
        } else break;
        Game_DosSetAX(regs, 0x004f);
        return 1;
    }
    case 0x08:
        /* the DAC's width: 6 bits, whatever is asked */
        if ((uint8_t)regs->ebx > 1) break;
        regs->ebx = (regs->ebx & 0xffff00ffu) | 0x0600u;
        Game_DosSetAX(regs, 0x004f);
        return 1;
    default:
        break;
    }
    if (!warned) {
        warned = 1;
        fprintf(stderr, GAME_NAME ": VESA BIOS function %04x (BX=%04x CX=%04x) not supported\n", Game_DosAX(regs), Game_DosBX(regs), Game_DosCX(regs));
    }
    Game_DosSetAX(regs, 0x014f);
    return 1;
}

static void register_out(uint16_t port, uint8_t value)
{
    static int warned;

    switch (port) {
    case 0x3c4: seq_index = value; break;
    case 0x3c5:
        if (seq_index == 2) {
            map_mask = value;
            reading = 0;
            if (planar && !direct) window_select();
        } else if (seq_index == 4) set_memory_mode(value);
        if (trace_vga() && (seq_index == 2 || seq_index == 4))
            fprintf(stderr, "VGA seq[%u]=%02x\n", seq_index, value);
        break;
    case 0x3ce: gc_index = value; break;
    case 0x3cf:
        if (trace_vga() && gc_index <= 8) fprintf(stderr, "VGA gc[%u]=%02x\n", gc_index, value);
        if (gc_index < sizeof(gc)) gc[gc_index] = value;
        if (gc_index == 4) {
            reading = 1;
            if (planar && !direct) window_select();
        }
#ifdef GAME_DOS_VGA_DIRECT
        /* the game's loads and stores in A0000h go through the planes (SR's
         * real_mode_vga): the latches, the write modes and the function are there */
        break;
#endif
        if (planar == PLANAR_256 && ((gc[5] & 3) == 1 || ((gc[5] & 3) == 0 && gc[8] == 0))) {
            /* a latch copy: Game_DosVgaCopy is to be called before it ends */
            latch_copy = 1;
            break;
        }
        if (latch_copy && !warned) {
            warned = 1;
            fprintf(stderr, GAME_NAME ": a VGA latch copy without Game_DosVgaCopy: route the game's copy to it (instruction_replacements.sci)\n");
        }
        latch_copy = 0;
        if (planar && !warned && ((gc[5] & 3) != 0 || gc[8] != 0xff || gc[1] != 0)) {
            warned = 1;
            fprintf(stderr, GAME_NAME ": VGA write mode %u, bit mask %02x, set/reset %02x not emulated\n", gc[5] & 3, gc[8], gc[1]);
        }
        break;
    case 0x3c0:
        attribute_data ^= 1;
        if (attribute_data) {
            attribute_index = value;
            break;
        }
        if ((attribute_index & 0x1f) < 16) attribute[attribute_index & 0x0f] = value;
        else if ((attribute_index & 0x1f) < 0x15) {
            attribute_more[(attribute_index & 0x1f) - 0x10] = value;
            /* the panning goes with the start address of a frame: no frame of its own */
            if (planar == PLANAR_256 && (attribute_index & 0x1f) == 0x13) Game_DosRequestRefresh();
        }
        break;
    case 0x3d4: crtc_index = value; break;
    case 0x3d5:
        if (crtc_index < sizeof(crtc)) {
            crtc[crtc_index] = value;
            /* a frame of the game: the start address, its low byte last (a game
             * writes 0Ch, then 0Dh); the high byte, the split's line: shown, not counted */
            if (planar == PLANAR_256 && crtc_index == 0x0d) Game_DosRequestPresent();
            else if (planar == PLANAR_256 && (crtc_index == 0x0c || crtc_index == 0x18)) Game_DosRequestRefresh();
            if (crtc_index == 0x06 || crtc_index == 0x07 || crtc_index == 0x10 || crtc_index == 0x11) retrace_update();
        }
        break;
    }
}

int Game_DosVgaIn(uint16_t port, uint32_t *value)
{
    switch (port) {
    case 0x3c7:
        *value = dac_state;
        return 1;
    case 0x3c8:
        *value = dac_write_index;
        return 1;
    case 0x3c9:
        *value = dac[dac_read_index][dac_read_component];
        if (++dac_read_component == 3) {
            dac_read_component = 0;
            dac_read_index++;
        }
        return 1;
    case 0x3da:
        *value = input_status1();
        return 1;
    case 0x3c0: *value = attribute_index; return 1;
    case 0x3c1:
        *value = (attribute_index & 0x1f) < 16 ? attribute[attribute_index & 0x0f]
               : (attribute_index & 0x1f) < 0x15 ? attribute_more[(attribute_index & 0x1f) - 0x10] : 0;
        return 1;
    case 0x3c4: *value = seq_index; return 1;
    case 0x3c5: *value = seq_index == 2 ? map_mask : seq_index == 4 ? memory_mode : 0; return 1;
    case 0x3d4: *value = crtc_index; return 1;
    case 0x3d5: *value = crtc_index < sizeof(crtc) ? crtc[crtc_index] : 0; return 1;
    case 0x3ce: *value = gc_index; return 1;
    case 0x3cf: *value = gc_index < sizeof(gc) ? gc[gc_index] : 0; return 1;
    default:
        return 0;
    }
}

int Game_DosVgaOut(uint16_t port, uint8_t value)
{
    switch (port) {
    case 0x3c7:
        dac_read_index = value;
        dac_read_component = 0;
        dac_state = 3;
        return 1;
    case 0x3c8:
        dac_write_index = value;
        dac_write_component = 0;
        dac_state = 0;
        return 1;
    case 0x3c9:
        dac[dac_write_index][dac_write_component] = value & 0x3f;
        if (++dac_write_component == 3) {
            const uint8_t *colour = dac[dac_write_index];
            Set_Palette_Value(dac_write_index, dac_level_to_8bit(colour[0]),
                              dac_level_to_8bit(colour[1]), dac_level_to_8bit(colour[2]));
            dac_write_component = 0;
            dac_write_index++;
        }
        return 1;
    case 0x3c0:
    case 0x3c4:
    case 0x3c5:
    case 0x3ce:
    case 0x3cf:
    case 0x3d4:
    case 0x3d5:
        register_out(port, value);
        return 1;
    default:
        return 0;
    }
}
