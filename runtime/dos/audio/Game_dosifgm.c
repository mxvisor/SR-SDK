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

/* A sample driver of the IFGM kind on the host (GAME_DOS_IFGM in
 * Game_hooks.h, with GAME_DOS_REAL16).  Such a driver is a resident .COM
 * (DRV_SB.COM, DRV_SS.COM, DRV_BZ.COM...) that the game runs with system()
 * before it starts: it finds its card, points INT F1h at its handler, with
 * "IFGM" two bytes into it, and stays.  The game checks the signature and
 * calls INT F1h:
 *
 *   AH=00h  install (the card's IRQ)         AX = 1, the game's "there is sound"
 *   AH=02h  unload                           AH=04h  remove the IRQ
 *   AH=06h  play the VOC file at ES:SI, CL times (0: 65536 times, the driver
 *           counts a word down), stopping what plays
 *   AH=08h  stop                             AH=0Ah  CL added to the time
 *           constant of the next samples (the pitch)
 *   AH=0Ch  AX = 0                           AH=0Eh  AX = the status word
 *   AH=10h  DX:AX = the status word, which the game then reads by itself:
 *           not 0 while a sample plays
 *
 * Here no driver runs: INT 21h AH=4Bh of such a .COM (Game_DosIfgmExec) only
 * points the vector at a block of the runtime, and INT F1h plays the VOC's
 * first block (type 1, 8-bit PCM: its time constant and its samples) into a
 * stream of its own, as the card would.  The status goes to 0 by the clock
 * (Game_DosIfgmTick), when the card's last DMA would have ended.  With
 * Sound=off in the settings the vector is not set: the game finds no driver
 * and plays no samples. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "Game_defs.h"
#include "Game_hooks.h"
#include "Game_vars.h"

#ifdef GAME_DOS_IFGM

#include "Game_vfs.h"
#include "Game_dosint.h"
#include "Game_dosifgm.h"
#include "Game_audiostream.h"

static int trace_ifgm(void)
{
    static int enabled = -1;
    if (enabled < 0) enabled = getenv(GAME_ENV("TRACE_IFGM")) != NULL;
    return enabled;
}

static uint8_t *status;             /* the status word in the guest's block */
static uint8_t pitch;

static Game_AudioSource *source;
static int out_rate;
/* what plays, under the source's lock */
static uint8_t *voice;
static uint32_t voice_length;
static uint64_t voice_position;     /* 32.32, in the samples */
static uint64_t voice_step;
static uint32_t voice_repeats;
/* the end of the sample by the clock, for the status */
static int timed;
static uint64_t end_counter;

static void set_status(uint16_t value)
{
    if (status == NULL) return;
    status[0] = (uint8_t)value;
    status[1] = (uint8_t)(value >> 8);
}

static void SDLCALL audio_callback(void *userdata, Uint8 *bytes, int size)
{
    int16_t *stream = (int16_t *)bytes;
    const int length = size / 2;
    int index = 0;

    (void)userdata;
    for (; voice != NULL && index < length; index++) {
        const uint32_t at = (uint32_t)(voice_position >> 32);
        const uint32_t fraction = (uint32_t)(voice_position >> 16) & 0xffffu;
        const int s0 = voice[at] - 0x80;
        const int s1 = (at + 1 < voice_length ? voice[at + 1] : voice[at]) - 0x80;

        stream[index] = (int16_t)(s0 * 256 + (((s1 - s0) * (int32_t)fraction) >> 8));
        voice_position += voice_step;
        if ((voice_position >> 32) >= voice_length) {
            voice_position -= (uint64_t)voice_length << 32;
            if (--voice_repeats == 0) {
                free(voice);
                voice = NULL;
            }
        }
    }
    for (; index < length; index++) stream[index] = 0;
}

static void audio_open(void)
{
    SDL_AudioSpec want, have;

    if (source != NULL) return;
    SDL_zero(want);
    want.freq = Game_AudioRate > 0 ? Game_AudioRate : 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    want.callback = audio_callback;
    source = Game_AudioSourceOpen(&want, &have, 0);
    if (source == NULL) {
        fprintf(stderr, GAME_NAME ": no output for the sample driver: %s\n", SDL_GetError());
        return;
    }
    out_rate = want.freq;
    Game_AudioSourcePause(source, 0);
}

static void stop(void)
{
    if (source != NULL) {
        Game_AudioSourceLock(source);
        free(voice);
        voice = NULL;
        Game_AudioSourceUnlock(source);
    }
    timed = 0;
    set_status(0);
}

/* AH=06h: the VOC file's header gives the place of its first block (the word
 * at 14h); a block of type 1 is the size (3 bytes, with the next two), the
 * time constant, the packing (0: 8-bit PCM) and the samples. */
static uint16_t play(const uint8_t *file, uint8_t times)
{
    const uint8_t *block;
    uint32_t size, rate;
    uint8_t constant;
    uint8_t *copy;

    stop();
    if (file == NULL) return 0;
    block = file + (file[0x14] | (uint32_t)file[0x15] << 8);
    if (block[0] != 1) {
        if (trace_ifgm()) fprintf(stderr, "ifgm: play: a block of type %u\n", block[0]);
        return 0;
    }
    size = (uint32_t)block[1] | (uint32_t)block[2] << 8 | (uint32_t)block[3] << 16;
    if (size < 3 || size > 0x100000u) return 0;
    if (block[5] != 0) {
        /* the driver plays the card's ADPCM too; the game's samples are PCM */
        if (trace_ifgm()) fprintf(stderr, "ifgm: play: packing %u, not played\n", block[5]);
        return 1;
    }
    constant = (uint8_t)(block[4] + pitch);
    rate = 1000000u / (256u - constant);
    size -= 2;
    copy = (uint8_t *)malloc(size);
    if (copy == NULL) return 0;
    memcpy(copy, block + 6, size);
    if (trace_ifgm()) fprintf(stderr, "ifgm: play %u samples at %u Hz, %u times\n", size, rate, times != 0 ? times : 65536u);

    audio_open();
    if (source == NULL) {
        free(copy);
        return 1;
    }
    Game_AudioSourceLock(source);
    voice = copy;
    voice_length = size;
    voice_position = 0;
    voice_step = ((uint64_t)rate << 32) / (uint32_t)out_rate;
    voice_repeats = times != 0 ? times : 65536u;
    Game_AudioSourceUnlock(source);

    end_counter = SDL_GetPerformanceCounter()
                + (uint64_t)size * (times != 0 ? times : 65536u) * SDL_GetPerformanceFrequency() / rate;
    timed = 1;
    set_status(1);
    return 1;
}

void Game_DosIfgmCall(Game_DosRegs *regs, const uint8_t *sample)
{
    const uint8_t function = Game_DosAH(regs);
    uint16_t result = 1;

    switch (function) {
    case 0x00: case 0x02: case 0x04: case 0x08:
        stop();
        break;
    case 0x06:
        result = play(sample, (uint8_t)Game_DosCX(regs));
        break;
    case 0x0a:
        pitch = (uint8_t)Game_DosCX(regs);
        break;
    case 0x0c:
        result = 0;
        break;
    case 0x0e:
        result = status != NULL ? (uint16_t)(status[0] | status[1] << 8) : 0;
        break;
    case 0x10:
        Game_DosSetDX(regs, GAME_IFGM_SEGMENT);
        result = GAME_IFGM_OFFSET + GAME_IFGM_STATUS;
        break;
    default:
        if (trace_ifgm()) fprintf(stderr, "ifgm: function %02x\n", function);
        result = 0;
        break;
    }
    if (trace_ifgm() && function != 0x0e) fprintf(stderr, "ifgm: ah=%02x -> %04x\n", function, result);
    Game_DosSetAX(regs, result);
}

void Game_DosIfgmTick(void)
{
    if (timed && SDL_GetPerformanceCounter() >= end_counter) {
        timed = 0;
        set_status(0);
    }
}

void Game_DosIfgmBlock(uint8_t *block)
{
    static const char name[] = "IFGM SAMPLES";

    memset(block, 0, 0x20);
    block[0] = 0xcf;            /* iret */
    memcpy(block + 2, name, sizeof(name) - 1);
    status = block + GAME_IFGM_STATUS;
    pitch = 0;
    set_status(0);
}

/* A file with "IFGM" in it, in the game's directory */
static int is_driver(const char *name)
{
    char path[4096];
    FILE *file;
    uint8_t buffer[4096];
    size_t count;
    int found = 0;
    char dos_path[160];

    /* a name alone is in the current directory, the game's (C:\) */
    snprintf(dos_path, sizeof(dos_path), "%s%s", strchr(name, '\\') != NULL || name[1] == ':' ? "" : "C:\\", name);
    if (Game_ResolveDataPath(dos_path, path, sizeof(path)) != 0) return 0;
    file = fopen(path, "rb");
    if (file == NULL) return 0;
    count = fread(buffer, 1, sizeof(buffer), file);
    fclose(file);
    for (size_t index = 0; index + 4 <= count && !found; index++)
        found = memcmp(buffer + index, "IFGM", 4) == 0;
    return found;
}

int Game_DosIfgmExec(const char *program, const char *tail)
{
    char word[128];
    const char *text = tail;
    int driver = 0;

    /* the command interpreter's "/c NAME", or the program itself */
    while (*text == ' ') text++;
    if ((text[0] == '/' || text[0] == '-') && (text[1] == 'c' || text[1] == 'C')) {
        size_t length = 0;
        text += 2;
        while (*text == ' ') text++;
        while (text[length] != 0 && text[length] != ' ' && text[length] != '>' && length + 1 < sizeof(word)) length++;
        memcpy(word, text, length);
        word[length] = 0;
    } else {
        snprintf(word, sizeof(word), "%s", program);
    }
    driver = is_driver(word);
    if (trace_ifgm()) fprintf(stderr, "ifgm: exec %s %s: %s\n", program, tail, !driver ? "nothing to do" : Game_Sound ? "a sample driver" : "a sample driver, not set (Sound=off)");
    return driver && Game_Sound;
}

void Game_DosIfgmShutdown(void)
{
    stop();
    Game_AudioSourceClose(source);
    source = NULL;
}

#endif
