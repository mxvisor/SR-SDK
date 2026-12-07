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

/* MASI (Epic MegaGames' sound system, 16-bit protected mode) on the host, for
 * a game that defines GAME_DOS_MASI (and GAME_DOS_NE16).
 *
 * The program loads two PMOD16 modules into blocks of its memory and calls
 * them far, the function's number in BX: the card's driver (a mixer of up to
 * 32 voices that plays the samples, entry [header + 28h]) and MLPR, the "line
 * processor" (the sequencer of the PSM songs, entry [header + 28h] too; its
 * tick, [header + 2Ch], the driver calls at the song's tempo).  Their code is
 * not run: Game_DosMasiCall answers both here.  MLPR keeps its state where
 * its code keeps it, in its block (the program reads it: the status, the
 * channels), so this file works on those bytes and reads the module's own
 * tables (sine, periods, sizes of the commands); the driver's voices are the
 * host's.  The layout below is that of MLPR's block (offsets from the module's
 * start) and of a sample's header (the program's, from the PSM's DSMP).
 *
 * The sound is mixed when the program polls the driver (function 4, from its
 * timer): as much as the host's stream lacks to hold MASI_LATENCY_US queued,
 * MLPR's ticks between, all on the program's thread.
 *
 * The driver's functions (registers in, out):
 *   0  init: EAX far tick of MLPR, ECX far status (MLPR +160h); out SI=1, AX DSP version
 *   1  close            4  poll (mix)          5  voices AX, amplification CX
 *   6  tempo AX (ticks: 2 * tempo / 5 a second)
 *   7  music start      8  music stop          9  pause (AX: stop the voices)   A  resume
 *   B  allocate a voice: DL owner (1 effects, 2 music), CH the voice to take if none is free; out BL
 *   C  play: ECX far sample header, EAX start offset, DL owner; out AL voice (FFh none)
 *   D  position: AL voice, ECX offset            E  as C, not started
 *   F  stop AL          10 volume AL, CL (0..7Fh; FFh: keep)    11 pan AL, CL (-127..127)
 *   12 sample: ECX far header, EAX far data: signed to unsigned, once (header bit 3)
 *   13 playing AL: out AL bit 0                 14 rate AL, ECX Hz
 *   1A music volume AL  1B effects volume AL     1C stop everything
 * MLPR's: 0 init (EDX: the driver's selector), 1 the song's order list (EAX far
 * song, ECX far table: out EAX count), 2 find a pattern, 3 its rows, 4 reset
 * the channels. */

#include "Game_hooks.h"
#include "Game_vars.h"

#ifdef GAME_DOS_MASI

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "Game_dosmasi.h"
#include "Game_memory.h"
#include "Game_audiostream.h"

#define MASI_RATE 44100
#define MASI_LATENCY_US 60000
#define MASI_VOICES 32

/* ---- guest memory ---- */

static uint8_t g8(uint32_t a) { return *(uint8_t *)GAME_GUEST32_TO_PTR(a); }
static uint16_t g16(uint32_t a) { uint16_t v; memcpy(&v, (void *)GAME_GUEST32_TO_PTR(a), 2); return v; }
static uint32_t g32(uint32_t a) { uint32_t v; memcpy(&v, (void *)GAME_GUEST32_TO_PTR(a), 4); return v; }
static void p8(uint32_t a, uint8_t v) { *(uint8_t *)GAME_GUEST32_TO_PTR(a) = v; }
static void p16(uint32_t a, uint16_t v) { memcpy((void *)GAME_GUEST32_TO_PTR(a), &v, 2); }
static void p32(uint32_t a, uint32_t v) { memcpy((void *)GAME_GUEST32_TO_PTR(a), &v, 4); }
static uint32_t far_at(uint32_t a) { return Game_Dos16FarLinear(g32(a)); }

/* ---- the driver ---- */

struct voice {
    uint8_t owner;          /* 0 free, 1 effects, 2 music */
    uint8_t playing, looped;
    uint8_t volume;         /* 0..7Fh */
    uint8_t class_volume;   /* the owner's: music or effects, 0..FFh */
    int8_t pan;
    uint32_t data;          /* linear address of the sample's first byte (the far pointer's) */
    uint32_t position;      /* bytes from data */
    uint32_t end, loop_start;
    uint32_t step;          /* 16.16 at MASI_RATE */
    uint32_t fraction;
};

static struct {
    int open;
    uint32_t status;        /* linear: MLPR +160h */
    uint32_t tick_far;      /* MLPR's tick (only its module is ours) */
    unsigned int voices;
    unsigned int amplification;
    uint8_t music_volume, effects_volume;
    uint32_t frames_per_tick, frames_to_tick;
    struct voice voice[MASI_VOICES];
} drv;

static uint32_t player;     /* linear base of MLPR's block, 0 until its init */

static Game_AudioSource *source;
static int source_failed;
static int16_t *mix_out;
static int32_t *mix_acc;
static unsigned int mix_frames;
static int trace = -1;

static void player_tick(void);

static int tracing(void)
{
    if (trace < 0) trace = getenv(GAME_ENV("TRACE_SOUND")) != NULL;
    return trace;
}

static void drv_tempo(unsigned int tempo)
{
    unsigned int per_second = ((tempo * 2) / 5) & 0xff;
    if (per_second == 0) per_second = 1;
    drv.frames_per_tick = MASI_RATE / per_second;
    drv.frames_to_tick = 0;
}

static uint8_t drv_state(void) { return drv.status ? g8(drv.status) : 1; }
static void drv_set_state(uint8_t state) { if (drv.status) p8(drv.status, state); }

/* the voices of an owner stop; the music's: MLPR's channels forget theirs */
static void drv_stop_owner(uint8_t owner)
{
    unsigned int index;
    if (owner == 2 && drv.status) {
        const uint32_t channels = far_at(drv.status + 0x58);
        if (channels) for (index = 0; index < 32; index++) p8(channels + index * 0x24 + 8, 0xff);
    }
    for (index = 0; index < drv.voices; index++)
        if (drv.voice[index].owner == owner) {
            drv.voice[index].owner = 0;
            drv.voice[index].playing = 0;
        }
}

static uint8_t drv_allocate(uint8_t owner, uint8_t fallback)
{
    unsigned int index;
    uint8_t found = fallback;
    for (index = 0; index < drv.voices; index++)
        if (drv.voice[index].owner == 0) { found = (uint8_t)index; break; }
    if (found != 0xff && found < MASI_VOICES) drv.voice[found].owner = owner;
    return found;
}

static void drv_rate(uint8_t index, uint32_t hz)
{
    if (hz == 0 || index >= MASI_VOICES) return;
    drv.voice[index].step = (uint32_t)(((uint64_t)hz << 16) / MASI_RATE);
}

static void drv_volume(uint8_t index, uint8_t volume)
{
    if (volume == 0xff || index >= MASI_VOICES) return;
    drv.voice[index].volume = volume;
}

static void drv_pan(uint8_t index, uint8_t pan)
{
    if (index >= MASI_VOICES) return;
    drv.voice[index].pan = (int8_t)pan;
}

/* the sample of a header on a voice of owner, not started */
static uint8_t drv_prepare(uint32_t header, uint8_t owner)
{
    struct voice *voice;
    uint32_t length, data_far;
    uint8_t index;

    data_far = g32(header + 0x2d);
    length = g32(header + 0x36);
    if (data_far == 0xffffffffu || length == 0) return 0xff;
    index = drv_allocate(owner, g8(header + 0x33));
    p8(header + 0x33, index);
    if (index == 0xff || index >= MASI_VOICES) return 0xff;
    voice = &drv.voice[index];
    voice->volume = g8(header + 0x44) == 0xff ? 0 : g8(header + 0x44);
    voice->class_volume = owner == 2 ? drv.music_volume : drv.effects_volume;
    voice->data = Game_Dos16FarLinear(data_far);
    voice->position = 0;
    voice->fraction = 0;
    voice->playing = 0;
    voice->looped = (g8(header) & 0x80) != 0;
    if (voice->looped) {
        uint32_t loop_start = g32(header + 0x3a), loop_end = g32(header + 0x3e);
        voice->loop_start = loop_start ? loop_start - 1 : 0;
        voice->end = loop_end ? loop_end - 1 : 0;
        if (voice->end <= voice->loop_start) voice->looped = 0, voice->end = length - 1;
    } else voice->end = length - 1;
    drv_rate(index, g32(header + 0x45));
    drv_pan(index, g8(header + 0x43));
    drv_volume(index, g8(header + 0x44));
    return index;
}

static void drv_position(uint8_t index, uint32_t offset)
{
    if (index >= MASI_VOICES) return;
    drv.voice[index].position = offset;
    drv.voice[index].fraction = 0;
    drv.voice[index].playing = 1;
}

static uint8_t drv_play(uint32_t header, uint32_t offset, uint8_t owner)
{
    const uint8_t index = drv_prepare(header, owner);
    drv_position(index, offset);
    return index;
}

static void drv_stop(uint8_t index)
{
    if (index >= MASI_VOICES) return;
    drv.voice[index].owner = 0;
    drv.voice[index].playing = 0;
    drv.voice[index].volume = 0;
}

/* the volume of the music's voices (owner 2, the status's +1) or of the
 * effects' (owner 1, +2) */
static void drv_class_volume(uint8_t owner, uint8_t volume)
{
    unsigned int index;
    if (drv.status) p8(drv.status + (owner == 2 ? 1 : 2), volume);
    if (owner == 2) drv.music_volume = volume; else drv.effects_volume = volume;
    for (index = 0; index < MASI_VOICES; index++)
        if (drv.voice[index].owner == owner) drv.voice[index].class_volume = volume;
}

static int open_source(void)
{
    SDL_AudioSpec desired, obtained;

    if (source != NULL) return 1;
    if (source_failed) return 0;
    memset(&desired, 0, sizeof(desired));
    desired.freq = MASI_RATE;
    desired.format = AUDIO_S16SYS;
    desired.channels = 2;
    desired.samples = 1024;
    source = Game_AudioSourceOpen(&desired, &obtained, 0);
    if (source == NULL) {
        source_failed = 1;
        fprintf(stderr, GAME_PROGRAM_NAME ": MASI: no audio stream: %s\n", SDL_GetError());
        return 0;
    }
    Game_AudioSourcePause(source, 0);
    return 1;
}

/* a voice into acc: to its end, then from the loop's start, or it stops */
static void mix_voice(struct voice *voice, int32_t *acc, unsigned int frames)
{
    const int level = (voice->volume * voice->class_volume) >> 8 & 0x7f;
    int left, right;
    const uint8_t *data;
    unsigned int index;

    if (!voice->playing || voice->step == 0) return;
    /* the pan as the driver's: -127 left only, 127 right only, 0 both at half */
    if (voice->pan <= -127) left = 2 * level, right = 0;
    else if (voice->pan >= 127) left = 0, right = 2 * level;
    else left = level * (127 - voice->pan) / 127, right = level * (127 + voice->pan) / 127;
    data = (const uint8_t *)GAME_GUEST32_TO_PTR(voice->data);
    for (index = 0; index < frames; index++) {
        int value;
        if (voice->position >= voice->end) {
            if (!voice->looped) {
                voice->playing = 0;
                return;
            }
            voice->position = voice->loop_start + (voice->position - voice->end) % (voice->end - voice->loop_start);
        }
        value = (int)data[voice->position] - 128;
        acc[2 * index] += value * left;
        acc[2 * index + 1] += value * right;
        voice->fraction += voice->step;
        voice->position += voice->fraction >> 16;
        voice->fraction &= 0xffff;
    }
}

static void mix(int32_t *acc, unsigned int frames)
{
    unsigned int index;
    for (index = 0; index < drv.voices && index < MASI_VOICES; index++) mix_voice(&drv.voice[index], acc, frames);
}

/* function 4: mix what the stream lacks, MLPR's ticks between */
static void drv_poll(void)
{
    uint64_t target, queued;
    unsigned int frames, done, index;
    int32_t gain;

    if (!drv.open || !open_source()) return;
    target = MASI_LATENCY_US;
    if (Game_AudioRate > 0) target += 2000000ull * (uint32_t)Game_AudioBufferSize / (uint32_t)Game_AudioRate;
    queued = (uint64_t)Game_AudioSourceQueued(source) * 1000000u / (MASI_RATE * 4);
    if (queued >= target) return;
    frames = (unsigned int)((target - queued) * MASI_RATE / 1000000u);
    if (frames == 0) return;
    if (frames > mix_frames) {
        free(mix_out);
        free(mix_acc);
        mix_out = (int16_t *)malloc(frames * 2 * sizeof(int16_t));
        mix_acc = (int32_t *)malloc(frames * 2 * sizeof(int32_t));
        if (mix_out == NULL || mix_acc == NULL) { mix_frames = 0; return; }
        mix_frames = frames;
    }
    memset(mix_acc, 0, frames * 2 * sizeof(int32_t));
    for (done = 0; done < frames; ) {
        unsigned int run = frames - done;
        if (drv_state() == 0 && player != 0) {
            if (drv.frames_to_tick == 0) {
                player_tick();
                if (drv_state() != 0) drv_stop_owner(2);
                drv.frames_to_tick = drv.frames_per_tick;
            }
            if (run > drv.frames_to_tick) run = drv.frames_to_tick;
            drv.frames_to_tick -= run;
        }
        mix(mix_acc + 2 * done, run);
        done += run;
    }
    /* a voice at full level is 128 * 127; the amplification (the program's
     * 0C0h, the driver's own 7Fh) as a factor of 80h */
    gain = (int32_t)drv.amplification;
    for (index = 0; index < frames * 2; index++) {
        int32_t value = (mix_acc[index] * gain) >> 9;
        if (value > 32767) value = 32767;
        if (value < -32768) value = -32768;
        mix_out[index] = (int16_t)value;
    }
    Game_AudioSourceQueue(source, mix_out, frames * 4);
}

static void drv_init(uint32_t tick_far, uint32_t status_far)
{
    memset(drv.voice, 0, sizeof(drv.voice));
    drv.open = 1;
    drv.tick_far = tick_far;
    drv.status = Game_Dos16FarLinear(status_far);
    drv.voices = MASI_VOICES;
    drv.amplification = 0x7f;
    drv_set_state(1);
    p16(drv.status + 6, MASI_VOICES);
    p16(drv.status + 4, 0);
    drv_class_volume(2, 0xff);
    drv_class_volume(1, 0xff);
    drv_tempo(0x7d);
}

static void drv_close(void)
{
    drv_set_state(1);
    drv_stop_owner(2);
    drv_stop_owner(1);
}

/* ---- MLPR, the line processor ---- */

/* its variables: offsets in its block */
#define P_STATE      0x160
#define P_VU         0x161   /* the music's volume (the driver's): the VU falls only with it */
#define P_CHANNELS   0x164
#define P_PATTERNS   0x16c   /* far: the list of the patterns' chunks */
#define P_SAMPLES    0x170   /* far: far pointers to the samples' headers */
#define P_MAP        0x174   /* far: words, an instrument's sample in the low byte */
#define P_ORDERS     0x178   /* far: the song's order list (its selector) */
#define P_ROW        0x180   /* dword */
#define P_ROWS       0x184
#define P_TICK       0x189
#define P_SPEED      0x18a
#define P_TEMPO      0x18b
#define P_ROW_AT     0x18c   /* far: the next row's data */
#define P_PATTERN    0x190   /* far */
#define P_DELAY      0x194
#define P_DELAY_NEXT 0x195
#define P_JUMP       0x196
#define P_LOOPS      0x197
#define P_ORDER_LOOP 0x198
#define P_BREAK      0x19c
#define P_LOOP_ROW   0x1a0
#define P_END_ROW    0x1a4
#define P_ORDER      0x1a8   /* dword */
#define P_ROW_TABLE  0x1b0   /* far: the rows' offsets, 4 bytes each */
#define P_ORDER_TABLE 0x1b4  /* far: the order commands' offsets, 4 bytes each */
#define P_CHANNEL    0x1c0   /* 32 channels of 24h bytes */
#define P_SINE       0x640
#define P_PERIODS    0x660
#define P_FINETUNE   0x678
#define P_EVENT      0x698
#define P_NEW_NOTE   0x699
#define P_HEADER     0x69c   /* the header of the sample being started, 60h bytes */
#define P_VOLUME_SET 0x700   /* FFh none */
#define P_PERIOD_SET 0x701   /* 0 none */
#define P_EFFECT_SIZE 0x703
#define P_COMMAND_SIZE 0x7e9

/* a channel's bytes */
#define C_NOTE 0x00
#define C_INSTRUMENT 0x01
#define C_EFFECT 0x02
#define C_PARAM 0x03
#define C_FLAGS 0x04
#define C_VOLUME 0x05
#define C_VU 0x07
#define C_VOICE 0x08
#define C_PAN 0x09
#define C_CHANNEL_VOLUME 0x0a
#define C_C2SPD 0x0c
#define C_OFFSET 0x10
#define C_OFFSET_SAVED 0x14
#define C_PERIOD 0x18
#define C_TARGET 0x1a
#define C_LAST_NOTE 0x1c
#define C_SLIDE 0x1d
#define C_PORTA 0x1e
#define C_VIBRATO 0x1f
#define C_VIBRATO_AT 0x20
#define C_TREMOLO 0x21
#define C_TREMOLO_AT 0x22
#define C_WAVES 0x23

static uint8_t v8(uint32_t offset) { return g8(player + offset); }
static uint16_t v16(uint32_t offset) { return g16(player + offset); }
static uint32_t v32(uint32_t offset) { return g32(player + offset); }
static void s8(uint32_t offset, uint8_t value) { p8(player + offset, value); }
static void s16(uint32_t offset, uint16_t value) { p16(player + offset, value); }
static void s32(uint32_t offset, uint32_t value) { p32(player + offset, value); }

static uint32_t channel_at(unsigned int index) { return player + P_CHANNEL + index * 0x24; }

static void player_reset_channels(void)
{
    unsigned int index;
    memset((void *)GAME_GUEST32_TO_PTR(player + P_CHANNEL), 0, 0x480);
    for (index = 0; index < 32; index++) {
        const uint32_t channel = channel_at(index);
        p32(channel + C_C2SPD, 0x2100);
        p8(channel + C_VOICE, 0xff);
        p16(channel + C_PERIOD, 0);
        p8(channel + C_CHANNEL_VOLUME, 0xff);
    }
}

/* the order commands of a song: their offsets into a table, out the count
 * (the song's selector above it) */
static uint32_t player_order_table(uint32_t song_far, uint32_t table_far)
{
    const uint32_t song = Game_Dos16FarLinear(song_far);
    const uint32_t list_far = g32(song + 0x16);
    const uint32_t list = Game_Dos16FarLinear(list_far);
    const uint32_t table = Game_Dos16FarLinear(table_far);
    const unsigned int count = g16(list + 4);
    uint32_t offset = (list_far & 0xffff) + 6;
    unsigned int index;

    for (index = 0; index < count; index++) {
        p16(table + index * 4, (uint16_t)offset);
        offset = (offset + v8(P_COMMAND_SIZE + g8(list - (list_far & 0xffff) + offset))) & 0xffff;
    }
    return count | (song_far & 0xffff0000u);
}

/* a pattern of the list of chunks by its id: the first chunk when none has
 * it; out the rows, and the far pattern */
static unsigned int player_find(uint32_t id, uint32_t list_far, uint32_t *pattern_far)
{
    uint32_t node_far = list_far;
    unsigned int guard;

    for (guard = 0; guard < 65536; guard++) {
        const uint32_t node = Game_Dos16FarLinear(node_far);
        if (g32(node + 8) == id) break;
        if (g32(node) == 0) { node_far = list_far; break; }
        node_far = g32(node);
    }
    *pattern_far = (node_far & 0xffff0000u) | ((node_far + 4) & 0xffff);
    return g8(Game_Dos16FarLinear(node_far) + 0x0c);
}

static void player_row_table(uint32_t pattern_far, uint32_t table_far)
{
    const uint32_t base = Game_Dos16FarLinear(pattern_far & 0xffff0000u);
    const uint32_t table = Game_Dos16FarLinear(table_far);
    uint16_t offset = (uint16_t)pattern_far;
    unsigned int rows = g8(base + offset + 8), index;

    offset += 0x0a;
    for (index = 0; index < rows; index++) {
        p16(table + index * 4, offset);
        offset = (uint16_t)(offset + g16(base + offset));
    }
}

static void player_goto_row(unsigned int row)
{
    if (row > v16(P_ROWS)) row = v16(P_ROWS);
    s32(P_ROW, row);
    s16(P_ROW_AT, g16(Game_Dos16FarLinear(v32(P_ROW_TABLE)) + row * 4));
    s16(P_ROW_AT + 2, v16(P_PATTERN + 2));
}

/* the next commands of the order list, to a pattern or the end */
static void player_next_order(void)
{
    unsigned int guard;

    for (guard = 0; guard < 4096; guard++) {
        const uint32_t index = v32(P_ORDER);
        const uint16_t offset = g16(Game_Dos16FarLinear(v32(P_ORDER_TABLE)) + index * 4);
        const uint32_t at = Game_Dos16FarLinear(v32(P_ORDERS) & 0xffff0000u) + offset;
        const uint8_t command = g8(at);
        const uint32_t arg = at + 1;
        uint32_t pattern_far;
        unsigned int rows;

        s32(P_ORDER, index + 1);
        switch (command) {
        case 0x00:
            s8(P_STATE, 1);
            return;
        case 0x01:
        case 0x02:
            rows = player_find(g32(arg), v32(P_PATTERNS), &pattern_far);
            s32(P_PATTERN, pattern_far);
            s16(P_ROWS, (uint16_t)rows);
            player_row_table(pattern_far, v32(P_ROW_TABLE));
            if (command == 0x01) {
                player_goto_row(0);
                s16(P_END_ROW, v16(P_ROWS));
            } else {
                player_goto_row(g8(arg + 4));
                s16(P_END_ROW, g8(arg + 5) > v16(P_ROWS) ? v16(P_ROWS) : g8(arg + 5));
            }
            return;
        case 0x03:
            s32(P_ORDER, (v32(P_ORDER) & 0xffff0000u) | g16(arg));
            if (v8(P_ORDER_LOOP) == 0) s8(P_ORDER_LOOP, g8(arg + 2));
            else s8(P_ORDER_LOOP, v8(P_ORDER_LOOP) - 1);
            break;
        case 0x04:
            s32(P_ORDER, (v32(P_ORDER) & 0xffff0000u) | g16(arg));
            break;
        case 0x05: {
            const uint32_t channel = channel_at(g8(arg));
            p8(channel + C_FLAGS, (g8(channel + C_FLAGS) & 0xfe) | g8(arg + 1));
            break;
        }
        case 0x07:
            s8(P_SPEED, g8(arg));
            break;
        case 0x08:
            s8(P_TEMPO, g8(arg));
            drv_tempo(g8(arg));
            break;
        case 0x0c: {
            const unsigned int first = g8(arg), last = g8(arg + 1);
            const uint32_t map = Game_Dos16FarLinear(v32(P_MAP));
            uint16_t value = g16(arg + 2);
            const uint16_t step = g16(arg + 4);
            unsigned int index2;
            for (index2 = first; index2 < last; index2++, value = (uint16_t)(value + step)) p16(map + index2 * 2, value);
            break;
        }
        case 0x0d: {
            const uint32_t channel = channel_at(g8(arg));
            p8(channel + C_PAN, g8(arg + 1));
            p8(channel + C_FLAGS, (g8(channel + C_FLAGS) & 0xf9) | g8(arg + 2));
            break;
        }
        case 0x0e:
            p8(channel_at(g8(arg)) + C_CHANNEL_VOLUME, g8(arg + 1));
            break;
        case 0x06: case 0x09: case 0x0a: case 0x0b:
            break;
        default:
            if (tracing()) fprintf(stderr, GAME_PROGRAM_NAME ": MASI: order command %02X\n", command);
            s8(P_STATE, 1);
            return;
        }
    }
    s8(P_STATE, 1);
}

/* the VU level falls by 2 a tick (only when the program asks for it) */
static void player_vu(uint32_t channel)
{
    if (v8(P_VU) == 0 || g8(channel + C_VU) <= 1) p8(channel + C_VU, 2);
    p8(channel + C_VU, g8(channel + C_VU) - 2);
}

/* a note (octave in the high nibble) to a period at the channel's C2SPD */
static uint16_t player_period(uint32_t channel, uint8_t note)
{
    const uint32_t base = (uint32_t)v16(P_PERIODS + (note & 0x0f) * 2) * 0x21000u >> (note >> 4);
    const int32_t c2spd = (int32_t)g32(channel + C_C2SPD);
    return c2spd ? (uint16_t)((int32_t)base / c2spd) : 0;
}

static void player_set_volume(uint32_t channel, uint8_t volume)
{
    p8(channel + C_VOLUME, volume);
    s8(P_VOLUME_SET, volume);
    p8(channel + C_VU, volume);
}

/* the channel's instrument: its sample's header into P_HEADER; keep: the
 * channel's volume stays (not the sample's) */
static void player_instrument(uint32_t channel, int keep)
{
    const uint32_t map = Game_Dos16FarLinear(v32(P_MAP));
    const uint8_t sample = g8(map + g8(channel + C_INSTRUMENT) * 2);
    const uint32_t header = far_at(Game_Dos16FarLinear(v32(P_SAMPLES)) + sample * 4);
    uint8_t volume;

    s8(P_NEW_NOTE, 1);
    memcpy((void *)GAME_GUEST32_TO_PTR(player + P_HEADER), (void *)GAME_GUEST32_TO_PTR(header), 0x60);
    s32(P_HEADER + 0x45, 0);
    s8(P_HEADER + 0x43, g8(channel + C_PAN));
    p32(channel + C_C2SPD, v32(P_HEADER + 0x49));
    if (!keep) {
        p8(channel + C_SLIDE, 0);
        volume = v8(P_HEADER + 0x44);
    } else volume = g8(channel + C_VOLUME);
    player_set_volume(channel, volume);
    s8(P_HEADER + 0x44, 0xff);
    p32(channel + C_OFFSET, 0);
    if (g8(channel + C_FLAGS) & 2) s8(P_HEADER + 0x42, v8(P_HEADER + 0x42) | 1);
    if (g8(channel + C_FLAGS) & 4) s8(P_HEADER + 0x42, v8(P_HEADER + 0x42) | 2);
}

static void slide_up(uint32_t channel, uint8_t amount)
{
    uint8_t volume;
    p8(channel + C_SLIDE, amount | 0x80);
    volume = (uint8_t)(g8(channel + C_VOLUME) + amount);
    if (volume >= 0x7f) volume = 0x7f;
    p8(channel + C_VOLUME, volume);
    s8(P_VOLUME_SET, volume);
    p8(channel + C_VU, volume);
}

static void slide_down(uint32_t channel, uint8_t amount)
{
    uint8_t volume;
    p8(channel + C_SLIDE, amount);
    volume = (uint8_t)(g8(channel + C_VOLUME) - amount);
    if (volume & 0x80) volume = 0;
    p8(channel + C_VOLUME, volume);
    s8(P_VOLUME_SET, volume);
    p8(channel + C_VU, volume);
}

/* the volume slides: an amount of 0 repeats the last slide, up or down */
static void volume_up(uint32_t channel)
{
    uint8_t amount = g8(channel + C_PARAM);
    if (amount == 0) {
        amount = g8(channel + C_SLIDE) & 0x7f;
        if (!(g8(channel + C_SLIDE) & 0x80)) { slide_down(channel, amount); return; }
    }
    slide_up(channel, amount);
}

static void volume_down(uint32_t channel)
{
    uint8_t amount = g8(channel + C_PARAM);
    if (amount == 0) {
        amount = g8(channel + C_SLIDE) & 0x7f;
        if (g8(channel + C_SLIDE) & 0x80) { slide_up(channel, amount); return; }
    }
    slide_down(channel, amount);
}

static void porta(uint32_t channel, int amount)
{
    int period = (int16_t)g16(channel + C_PERIOD) + amount;
    if (amount < 0 && (uint16_t)period < 0x1c4) period = 0x1c4;
    if (amount > 0 && (uint16_t)period >= 0xd60) period = 0xd60;
    p16(channel + C_PERIOD, (uint16_t)period);
    s16(P_PERIOD_SET, (uint16_t)period);
}

static void tone_porta(uint32_t channel, uint8_t speed_in)
{
    int16_t speed = g8(channel + C_PORTA), period = (int16_t)g16(channel + C_PERIOD);
    const int16_t target = (int16_t)g16(channel + C_TARGET);
    if (speed_in) speed = speed_in;
    p8(channel + C_PORTA, (uint8_t)speed);
    if (period == target) return;
    if (period > target) {
        period = (int16_t)(period - speed);
        if (period < target) period = target;
    } else {
        period = (int16_t)(period + speed);
        if (period > target) period = target;
    }
    p16(channel + C_PERIOD, (uint16_t)period);
    s16(P_PERIOD_SET, (uint16_t)period);
}

static void memory_nibbles(uint32_t channel, unsigned int at)
{
    const uint8_t param = g8(channel + C_PARAM);
    uint8_t value = g8(channel + at);
    if (param == 0) return;
    if (param & 0x0f) value = (value & 0xf0) | (param & 0x0f);
    if (param & 0xf0) value = (value & 0x0f) | (param & 0xf0);
    p8(channel + at, value);
}

static void vibrato(uint32_t channel)
{
    const uint8_t at = g8(channel + C_VIBRATO_AT), depth = g8(channel + C_VIBRATO);
    const uint8_t index = (at >> 2) & 0x1f;
    unsigned int shape, delta;
    int16_t period = (int16_t)g16(channel + C_PERIOD);

    switch (g8(channel + C_WAVES) & 3) {
    case 0: shape = v8(P_SINE + index); break;
    case 1: shape = (int8_t)at >= 0 ? (uint8_t)(index << 3) : (uint8_t)(0xff - (uint8_t)(index << 3)); break;
    default: shape = 0xff; break;
    }
    delta = (((depth & 0x0f) << 2) * shape) >> 7;
    period = (int16_t)((int8_t)at < 0 ? period - delta : period + delta);
    s16(P_PERIOD_SET, (uint16_t)period);
    p8(channel + C_VIBRATO_AT, (uint8_t)(at + ((depth >> 2) & 0x3c)));
}

static void tremolo(uint32_t channel)
{
    const uint8_t at = g8(channel + C_TREMOLO_AT), depth = g8(channel + C_TREMOLO);
    const uint8_t index = (at >> 2) & 0x1f;
    unsigned int shape, delta, volume;

    switch ((g8(channel + C_WAVES) >> 4) & 3) {
    case 0: shape = v8(P_SINE + index); break;
    case 1: shape = (uint8_t)(index << 3); break;
    default: shape = 0xff; break;
    }
    delta = ((depth & 0x0f) * shape) >> 6;
    volume = g8(channel + C_VOLUME);
    if ((int8_t)at < 0) volume = volume >= (delta & 0xff) ? volume - (delta & 0xff) : 0;
    else {
        volume += delta & 0xff;
        if (volume > 0xff) volume = 0;
    }
    if ((int8_t)volume >= 0x7f) volume = 0x7f;
    s8(P_VOLUME_SET, (uint8_t)volume);
    p8(channel + C_TREMOLO_AT, (uint8_t)(at + ((depth >> 2) & 0x3c)));
}

static void arpeggio(uint32_t channel)
{
    uint8_t add = g8(channel + C_PARAM), note, octave = 0;
    switch (v8(P_TICK) % 3) {
    case 1: add >>= 4; break;
    case 2: add &= 0x0f; break;
    default: add = 0; break;
    }
    note = (g8(channel + C_LAST_NOTE) & 0x0f) + add;
    while (note >= 12) octave += 0x10, note -= 12;
    note = (uint8_t)(((g8(channel + C_LAST_NOTE) & 0xf0) + note) | octave);
    s16(P_PERIOD_SET, player_period(channel, note));
}

static void retrigger(uint32_t channel)
{
    const uint8_t every = g8(channel + C_PARAM);
    if (every == 0) return;
    if (v8(P_TICK) == 0 && g8(channel + C_NOTE) != 0) return;
    if (v8(P_TICK) % every == 0) drv_position(g8(channel + C_VOICE), 0);
}

static void note_cut(uint32_t channel)
{
    if (g8(channel + C_PARAM) != v8(P_TICK)) return;
    p8(channel + C_VOLUME, 0);
    s8(P_VOLUME_SET, 0);
}

static void note_delay(uint32_t channel)
{
    uint8_t volume = 0xff;
    if (g8(channel + C_PARAM) == v8(P_TICK) && g8(channel + C_NOTE) != 0) {
        drv_position(g8(channel + C_VOICE), 0);
        volume = g8(channel + C_VOLUME);
    }
    s8(P_VOLUME_SET, volume);
}

static void finetune(uint32_t channel, uint8_t value)
{
    p32(channel + C_C2SPD, v16(P_FINETUNE + value * 2));
}

/* the effects of a row, once */
static void row_effect(uint32_t channel)
{
    const uint8_t param = g8(channel + C_PARAM);
    switch (g8(channel + C_EFFECT)) {
    case 0x0b: porta(channel, -(int)param); return;
    case 0x0d: porta(channel, param); return;
    case 0x01: volume_up(channel); return;
    case 0x03: volume_down(channel); return;
    case 0x16: p8(channel + C_WAVES, (g8(channel + C_WAVES) & 0xf0) | param); return;
    case 0x48: finetune(channel, param); return;
    case 0x20: p8(channel + C_WAVES, (g8(channel + C_WAVES) & 0x0f) | (uint8_t)(param << 4)); return;
    case 0x2d: p32(channel + C_OFFSET, g32(channel + C_OFFSET_SAVED)); return;
    case 0x29: {
        const uint32_t at = Game_Dos16FarLinear(v32(P_ROW_AT) & 0xffff0000u) + v16(P_ROW_AT);
        const uint32_t offset = g8(at - 1) << 16 | g8(at - 2) << 8 | g8(at - 3);
        p32(channel + C_OFFSET_SAVED, offset);
        p32(channel + C_OFFSET, offset);
        return;
    }
    case 0x34: s32(P_BREAK, param); s8(P_JUMP, 2); return;
    case 0x3d: if (param) { s8(P_TICK, 0); s8(P_SPEED, param); } return;
    case 0x3e: s8(P_TEMPO, param); drv_tempo(param); return;
    case 0x35:
        if (param == 0) { s16(P_LOOP_ROW, (uint16_t)v32(P_ROW)); return; }
        if (v8(P_LOOPS) == 0) s8(P_LOOPS, param);
        else if (--*(uint8_t *)GAME_GUEST32_TO_PTR(player + P_LOOPS) == 0) return;
        s32(P_ROW, (v32(P_ROW) & 0xffff0000u) | v16(P_LOOP_ROW));
        s8(P_JUMP, 1);
        return;
    case 0x49: p8(channel + C_PAN, param); return;
    case 0x36: if (v8(P_DELAY) == 0) s8(P_DELAY_NEXT, param); return;
    case 0x2a: retrigger(channel); return;
    case 0x2b: note_cut(channel); return;
    case 0x2c: note_delay(channel); return;
    default: s16(P_PERIOD_SET, g16(channel + C_PERIOD)); return;
    }
}

/* the effects of every tick but a row's first */
static void tick_effect(uint32_t channel)
{
    const uint8_t param = g8(channel + C_PARAM);
    switch (g8(channel + C_EFFECT)) {
    case 0x47: arpeggio(channel); return;
    case 0x0c: porta(channel, -(int)param); return;
    case 0x0e: porta(channel, param); return;
    case 0x0f: tone_porta(channel, param); return;
    case 0x15: memory_nibbles(channel, C_VIBRATO); vibrato(channel); return;
    case 0x10: tone_porta(channel, 0); volume_up(channel); return;
    case 0x11: tone_porta(channel, 0); volume_down(channel); return;
    case 0x17: vibrato(channel); volume_up(channel); return;
    case 0x18: vibrato(channel); volume_down(channel); return;
    case 0x2a: retrigger(channel); return;
    case 0x2b: note_cut(channel); return;
    case 0x2c: note_delay(channel); return;
    case 0x1f: memory_nibbles(channel, C_TREMOLO); tremolo(channel); return;
    case 0x02: case 0x05: volume_up(channel); return;
    case 0x04: volume_down(channel); return;
    default: return;
    }
}

/* the period and the volume a channel's effects set, to its voice */
static void player_apply(uint32_t channel)
{
    const uint16_t period = v16(P_PERIOD_SET);
    uint8_t volume = 0xff;

    if (period != 0) drv_rate(g8(channel + C_VOICE), (uint32_t)(0xdcb000 / (int32_t)period));
    if (v8(P_VOLUME_SET) != 0xff && !(g8(channel + C_FLAGS) & 1)) {
        unsigned int level = (uint8_t)(v8(P_VOLUME_SET) << 1) * g8(channel + C_CHANNEL_VOLUME);
        uint8_t high = level >> 8;
        if (high) high++;
        volume = high >> 1;
    }
    drv_volume(g8(channel + C_VOICE), volume);
}

/* an event of a row: the note, instrument, volume, effect it has */
static void player_event(uint32_t channel, uint32_t *at, uint32_t segment)
{
    const uint8_t flags = v8(P_EVENT);
    uint8_t effect;

    s8(P_NEW_NOTE, 0);
    if (flags & 0x80) {
        const uint8_t note = g8((*at)++);
        p8(channel + C_NOTE, note);
        p8(channel + C_LAST_NOTE, note);
    }
    if (flags & 0x40) {
        p8(channel + C_INSTRUMENT, g8((*at)++));
        player_instrument(channel, 0);
    }
    if (flags & 0x20) {
        uint8_t volume = g8((*at)++);
        if (volume > 0x7f) volume = 0x7f;
        p8(channel + C_VOLUME, volume);
        s8(P_VOLUME_SET, volume);
        p8(channel + C_VU, volume);
    }
    if (flags & 0x10) {
        const uint8_t size = v8(P_EFFECT_SIZE + g8(*at));
        effect = g8(*at);
        p8(channel + C_EFFECT, effect);
        if (size) p8(channel + C_PARAM, g8(*at + 1));
        *at += size + 1;
    }
    s16(P_ROW_AT, (uint16_t)(*at - segment));

    if (g8(channel + C_NOTE) == 0xff) {
        p8(channel + C_NOTE, 0);
        p8(channel + C_LAST_NOTE, 0);
        p8(channel + C_VOLUME, 0);
        row_effect(channel);
        return;
    }
    if (g8(channel + C_NOTE) == 0) {
        row_effect(channel);
        return;
    }
    effect = g8(channel + C_EFFECT);
    if (effect == 0x48) finetune(channel, g8(channel + C_PARAM));
    else if (effect == 0x0f || effect == 0x10 || effect == 0x11) {
        p16(channel + C_TARGET, player_period(channel, g8(channel + C_NOTE)));
        row_effect(channel);
        return;
    }
    if (v8(P_NEW_NOTE) != 1) player_instrument(channel, 1);
    if (effect == 0x2d) p32(channel + C_OFFSET, g32(channel + C_OFFSET_SAVED));
    else if (effect == 0x29) row_effect(channel);
    {
        const uint16_t period = player_period(channel, g8(channel + C_NOTE));
        p16(channel + C_PERIOD, period);
        s16(P_PERIOD_SET, period);
    }
    if (effect == 0x2c) {
        note_delay(channel);
        return;
    }
    if (!(g8(channel + C_WAVES) & 0x04)) p8(channel + C_VIBRATO_AT, 1); else p8(channel + C_VIBRATO_AT, 0);
    if (!(g8(channel + C_WAVES) & 0x40)) p8(channel + C_TREMOLO_AT, 1); else p8(channel + C_TREMOLO_AT, 0);
    if (v8(P_NEW_NOTE) == 1) {
        uint8_t voice;
        drv_stop(g8(channel + C_VOICE));
        s8(P_HEADER + 0x33, g8(channel + C_VOICE));
        voice = drv_play(player + P_HEADER, g32(channel + C_OFFSET), 2);
        p8(channel + C_VOICE, voice);
    }
    row_effect(channel);
}

static void player_row(void)
{
    const unsigned int channels = v16(P_CHANNELS) > 32 ? 32 : v16(P_CHANNELS);
    const uint32_t row_far = v32(P_ROW_AT);
    const uint32_t segment = Game_Dos16FarLinear(row_far & 0xffff0000u);
    const uint32_t start = segment + (row_far & 0xffff);
    const uint16_t length = g16(start);
    uint32_t at = start + 2;
    unsigned int index;

    for (index = 0; index < channels; index++) {
        p8(channel_at(index) + C_NOTE, 0);
        p8(channel_at(index) + C_EFFECT, 0);
    }
    while (at - start < length) {
        uint32_t channel;
        s8(P_EVENT, g8(at++));
        channel = channel_at(g8(at++) & 0x1f);
        s8(P_VOLUME_SET, 0xff);
        s16(P_PERIOD_SET, 0);
        player_vu(channel);
        if (g8(channel + C_VOICE) == 0xff) p8(channel + C_VOICE, drv_allocate(2, 0xff));
        player_event(channel, &at, segment);
        player_apply(channel);
    }
}

static void player_ticks(void)
{
    const unsigned int channels = v16(P_CHANNELS) > 32 ? 32 : v16(P_CHANNELS);
    unsigned int index;
    for (index = 0; index < channels; index++) {
        const uint32_t channel = channel_at(index);
        s8(P_VOLUME_SET, 0xff);
        s16(P_PERIOD_SET, 0);
        player_vu(channel);
        tick_effect(channel);
        player_apply(channel);
    }
}

/* MLPR's tick: the driver calls it at the tempo while the music plays */
static void player_tick(void)
{
    int next_order = 0;
    uint8_t jump;

    s8(P_TICK, v8(P_TICK) + 1);
    if (v8(P_TICK) < v8(P_SPEED)) {
        player_ticks();
        if (v8(P_JUMP) > 2) next_order = 1;
        else return;
    } else {
        s8(P_TICK, 0);
        s32(P_ROW, v32(P_ROW) + 1);
        if (v8(P_DELAY_NEXT)) {
            s8(P_DELAY, v8(P_DELAY_NEXT));
            s8(P_DELAY_NEXT, 0);
        }
        if (v8(P_DELAY)) {
            s8(P_DELAY, v8(P_DELAY) - 1);
            if (v8(P_DELAY)) s32(P_ROW, v32(P_ROW) - 1);
        }
        jump = v8(P_JUMP);
        if (jump) s8(P_JUMP, 0);
        if (jump == 1) player_goto_row(v16(P_LOOP_ROW));
        else if (jump == 2) {
            /* a pattern break: to the next order, its row not taken */
            s32(P_BREAK, 0);
            next_order = 1;
        } else if (v16(P_ROW) < v16(P_END_ROW)) {
            player_goto_row(v16(P_ROW));
        } else {
            s32(P_BREAK, 0);
            s8(P_JUMP, 0);
            next_order = 1;
        }
    }
    if (next_order) {
        player_next_order();
        s8(P_DELAY, 0);
        if (v8(P_STATE) == 1) return;
    }
    if (v8(P_DELAY)) player_ticks();
    else player_row();
}

static void player_init(uint32_t base, uint32_t driver_far)
{
    (void)driver_far;
    player = base;
    memset((void *)GAME_GUEST32_TO_PTR(player + P_STATE), 0, 0x5c);
    s8(0x188, 0);
    player_reset_channels();
}

/* ---- the calls ---- */

int Game_DosMasiCall(uint32_t base, uint32_t offset, Game_MasiRegs *regs)
{
    const uint8_t al = (uint8_t)regs->eax;
    const uint8_t cl = (uint8_t)regs->ecx;
    char name[5];

    (void)offset;
    memcpy(name, (const void *)GAME_GUEST32_TO_PTR(base + 8), 4);
    name[4] = 0;
    if (strcmp(name, "MLPR") == 0) {
        switch (regs->ebx & 0xffff) {
        case 0: player_init(base, regs->edx); break;
        case 1: player = base; regs->eax = player_order_table(regs->eax, regs->ecx); break;
        case 2: {
            uint32_t pattern_far;
            const unsigned int rows = player_find(regs->eax, regs->edx, &pattern_far);
            regs->eax = (regs->eax & 0xffff0000u) | rows;
            regs->edx = pattern_far;
            break;
        }
        case 3: player_row_table(regs->eax, regs->ecx); break;
        case 4: player = base; player_reset_channels(); break;
        default: return 0;
        }
        return 1;
    }

    switch (regs->ebx & 0xffff) {
    case 0x00:
        drv_init(regs->eax, regs->ecx);
        regs->esi = (regs->esi & 0xffff0000u) | 1;
        regs->edi = 0;
        regs->eax = (regs->eax & 0xffff0000u) | 0x0405;
        break;
    case 0x01: case 0x1c: drv_close(); break;
    case 0x04: drv_poll(); break;
    case 0x05:
        drv.voices = (regs->eax & 0xffff) > MASI_VOICES ? MASI_VOICES : regs->eax & 0xffff;
        if (drv.status) p16(drv.status + 6, (uint16_t)drv.voices);
        drv.amplification = regs->ecx & 0xffff;
        break;
    case 0x06: drv_tempo(regs->eax & 0xffff); break;
    case 0x07:
        if (drv.status) p8(drv.status + 0x2b, 0x7d);
        drv_tempo(0x7d);
        drv_set_state(0);
        break;
    case 0x08: drv_set_state(1); drv_stop_owner(2); break;
    case 0x09: drv_set_state(2); if (regs->eax & 0xffff) drv_stop_owner(2); break;
    case 0x0a:
        if (drv.status) drv_tempo(g8(drv.status + 0x2b));
        drv_set_state(0);
        break;
    case 0x0b:
        regs->ebx = (regs->ebx & 0xffffff00u) | drv_allocate((uint8_t)regs->edx, (uint8_t)(regs->ecx >> 8));
        break;
    case 0x0c:
        regs->eax = (regs->eax & 0xffffff00u) |
                    drv_play(Game_Dos16FarLinear(regs->ecx), regs->eax, (uint8_t)regs->edx);
        break;
    case 0x0d: drv_position(al, regs->ecx); break;
    case 0x0e: regs->eax = (regs->eax & 0xffffff00u) | drv_prepare(Game_Dos16FarLinear(regs->ecx), (uint8_t)regs->edx); break;
    case 0x0f: drv_stop(al); break;
    case 0x10: if (al != 0xff) drv_volume(al, cl); break;
    case 0x11: if (al != 0xff) drv_pan(al, cl); break;
    case 0x12: {
        const uint32_t header = Game_Dos16FarLinear(regs->ecx);
        if (!(g8(header) & 0x08)) {
            const uint32_t data = Game_Dos16FarLinear(regs->eax);
            const uint32_t length = g32(header + 0x36);
            uint8_t *bytes = (uint8_t *)GAME_GUEST32_TO_PTR(data);
            uint32_t index;
            p8(header, g8(header) | 0x08);
            for (index = 0; index < length; index++) bytes[index] ^= 0x80;
        }
        break;
    }
    case 0x13:
        if (al != 0xff) regs->eax = (regs->eax & 0xffffff00u) | (al < MASI_VOICES ? drv.voice[al].playing : 0);
        break;
    case 0x14: if (al != 0xff) drv_rate(al, regs->ecx); break;
    case 0x1a: drv_class_volume(2, al); break;
    case 0x1b: drv_class_volume(1, al); break;
    default: break;
    }
    if (tracing() && (regs->ebx & 0xffff) != 4)
        fprintf(stderr, GAME_PROGRAM_NAME ": MASI %.12s %02X eax=%08x ecx=%08x edx=%08x\n", name,
                (unsigned int)(regs->ebx & 0xffff), regs->eax, regs->ecx, regs->edx);
    return 1;
}

#endif /* GAME_DOS_MASI */
