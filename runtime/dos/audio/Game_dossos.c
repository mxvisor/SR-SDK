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

/* The digital sound of HMI's Sound Operating System 3.x (32-bit flat) a
 * DOS4GW game was linked with: the entry points its external_procedures.sci
 * routes to llasm/sos.llinc, over the SDK's sample pool (core/audio/Game_ail.c).
 *
 * SOS loads its card drivers and its mixer from HMIDET.386 and HMIDRV.386
 * into the program's memory and calls them near; nothing here can run them.
 * The detection finds the card the game names, the driver plays nothing of
 * its own, and SDL_mixer plays the samples: a sample's ID (0-31, the game's
 * own numbers) is a sample of the pool.  The data is PCM at the driver's
 * rate (the game loads the set of its sounds made for that rate), 8-bit
 * unsigned mono.  SOS's timer (sosTIMER*, no driver) stays the game's: the
 * game registers the driver's fill handler with it, and the driver's
 * initialization hands back llasm's SR_SOS_fill_handler, which does nothing.
 *
 * The far pointers of the API are an offset and a selector: the procedures
 * pass the offsets.  The structures, 32-bit SOS's (4-byte alignment):
 *   _SOS_CAPABILITIES +0 the name, +64h the driver's ID
 *   _SOS_HARDWARE     +0 port, +4 IRQ, +8 DMA (dwords)
 *   _SOS_INIT_DRIVER  +10h sample rate, +1Ch far fill handler (out)
 *   _SOS_START_SAMPLE +0 far data, +8 size, +0Ch loop count (word),
 *                     +10h volume (0-7FFFh), +12h ID, +1Ch flags (200h: the
 *                     pan is set, 4000h: the sample loops), +32h pan (0 left, 8000h middle, FFFFh right)
 * $<GAME>_NOSOUND=1 (0) turns the digital sound off (on) over the config
 * file's Sound, $<GAME>_NOMUSIC the music over its Music; $<GAME>_TRACE_SOUND
 * traces the calls.
 *
 * The music: SOS's sequencer (sosMIDI*, the song, its tracks, the game's
 * messages) stays the game's, and so do its built-in drivers; a driver of
 * HMIMDRV.386 (General MIDI on an MPU-401, say) is loaded code.  The loader
 * (_sosMIDILoadDriver: ID, slot, &code, far &memory) loads nothing here, and
 * the function that takes the driver's entry points into SOS's table of the
 * driver (its fourth argument: five far pointers, 6 bytes apart) puts the
 * host's in: send (far data, length, handle), init, uninit, reset, the
 * instruments (nothing).  The driver's functions are called far.  The
 * messages go to the SDK's synthesizer (core/audio/Game_midi.c, soundfont.sf2) as a
 * stream, each at its time plus SOS_MIDI_LATENCY_MS: the sequencer runs on the
 * game's timer, the synthesizer on the audio device's. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Game_hooks.h"
#include "Game_defs.h"
#include "Game_memory.h"
#include "Game_vars.h"
#include "Game_sound.h"
#include "Game_ail.h"
#include "Game_midi.h"

#include <SDL.h>

#define SOS_SAMPLES         32
#define SOS_NO_ERROR        0
#define SOS_INVALID_POINTER 2
#define SOS_NO_DRIVER       8

#define SOS_FLAG_PAN        0x0200u
#define SOS_FLAG_LOOP       0x4000u

#ifndef GAME_SOS_PORT
#define GAME_SOS_PORT 0x220u
#endif
#ifndef GAME_SOS_IRQ
#define GAME_SOS_IRQ 5u
#endif
#ifndef GAME_SOS_DMA
#define GAME_SOS_DMA 1u
#endif

static int sos_sample[SOS_SAMPLES];
static int sos_open;
static int32_t sos_master = 0x7fff;

static int trace_sound(void)
{
    static int enabled = -1;
    if (enabled < 0) enabled = getenv(GAME_ENV("TRACE_SOUND")) != NULL;
    return enabled;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

/* the pool's sample of an ID; -1 if there is none */
static int sample_of(uint32_t id)
{
    if (!sos_open || id >= SOS_SAMPLES) return -1;
    if (sos_sample[id] < 0) sos_sample[id] = Game_AilAllocateSample();
    return sos_sample[id];
}

static void close_samples(void)
{
    for (int id = 0; id < SOS_SAMPLES; id++) {
        if (sos_sample[id] >= 0) {
            Game_AilEndSample(sos_sample[id]);
            Game_AilReleaseSample(sos_sample[id]);
            sos_sample[id] = -1;
        }
    }
    sos_open = 0;
}

static void fill_hardware(uint8_t *hardware)
{
    if (hardware == NULL) return;
    wr32(hardware, GAME_SOS_PORT);
    wr32(hardware + 4, GAME_SOS_IRQ);
    wr32(hardware + 8, GAME_SOS_DMA);
}

#ifdef __cplusplus
extern "C" {
#endif

/* ---- detection ---- */

uint32_t Game_SOS_DIGIDetectInit(void)
{
    return SOS_NO_ERROR;
}

uint32_t Game_SOS_DIGIDetectUnInit(void)
{
    return SOS_NO_ERROR;
}

/* the card of the driver is there: its _SOS_CAPABILITIES (+0 the name, +64h
 * the driver's ID, the one the game hands sosDIGIInitDriver); *result the ID */
uint32_t Game_SOS_DIGIDetectFindHardware(uint32_t id, uint8_t *capabilities, uint32_t *result)
{
    if (capabilities == NULL) return SOS_INVALID_POINTER;
    memset(capabilities, 0, 0x20);
    strcpy((char *)capabilities, "Sound Blaster");
    wr32(capabilities + 0x64, id);
    if (result != NULL) *result = id;
    if (trace_sound()) fprintf(stderr, "SOUND sosDIGIDetectFindHardware %04X\n", id);
    return SOS_NO_ERROR;
}

uint32_t Game_SOS_DIGIDetectGetSettings(uint8_t *hardware)
{
    if (hardware == NULL) return SOS_INVALID_POINTER;
    fill_hardware(hardware);
    return SOS_NO_ERROR;
}

/* ---- the driver ---- */

uint32_t Game_SOS_DIGIInitSystem(void)
{
    return SOS_NO_ERROR;
}

uint32_t Game_SOS_DIGIUnInitSystem(void)
{
    close_samples();
    return SOS_NO_ERROR;
}

/* the fill handler is the procedure's to write; *handle 0 */
uint32_t Game_SOS_DIGIInitDriver(uint32_t id, uint8_t *hardware, uint8_t *init, uint32_t *handle)
{
    const char *nosound = getenv(GAME_ENV("NOSOUND"));
    int sound_enabled = (nosound != NULL && nosound[0] != 0) ? nosound[0] == '0' : Game_Sound != 0;
    uint32_t rate = (init != NULL) ? rd32(init + 0x10) : 11025;

    (void)hardware;
    if (trace_sound()) {
        fprintf(stderr, "SOUND sosDIGIInitDriver %04X %u Hz; device %d Hz, digital sound %s\n", id, rate,
                Game_AudioRate, sound_enabled ? "on" : "off");
    }
    if (!Game_AudioIsOpen() || !sound_enabled || handle == NULL) return SOS_NO_DRIVER;
    for (int index = 0; index < SOS_SAMPLES; index++) sos_sample[index] = -1;
    Game_AilSetDriverRate((int32_t)rate);
    sos_master = 0x7fff;
    sos_open = 1;
    *handle = 0;
    return SOS_NO_ERROR;
}

uint32_t Game_SOS_DIGIUnInitDriver(uint32_t handle)
{
    (void)handle;
    close_samples();
    return SOS_NO_ERROR;
}

/* ---- samples ---- */

static int32_t volume_of(uint32_t volume)
{
    if (volume > 0x7fff) volume = 0x7fff;
    return (int32_t)((volume * (uint32_t)sos_master / 0x7fff) >> 8);
}

/* the sample's ID, the handle of the sample; -1 if it does not play */
uint32_t Game_SOS_DIGIStartSample(uint32_t handle, uint8_t *start)
{
    uint32_t id, size, loops, volume, flags, pan;
    const void *data;
    int sample;

    (void)handle;
    if (start == NULL) return 0xffffffffu;
    id = rd16(start + 0x12);
    sample = sample_of(id);
    if (sample < 0) return 0xffffffffu;
    data = (const void *)GAME_GUEST32_TO_PTR(rd32(start));
    size = rd32(start + 8);
    loops = rd16(start + 0x0c);
    volume = rd16(start + 0x10);
    flags = rd16(start + 0x1c);
    pan = (flags & SOS_FLAG_PAN) ? rd16(start + 0x32) : 0x8000;
    Game_AilEndSample(sample);
    Game_AilInitSample(sample);
    Game_AilSetSampleType(sample, 0, 0);
    Game_AilSetSampleAddress(sample, data, size);
    Game_AilSetSampleVolume(sample, volume_of(volume));
    Game_AilSetSamplePan(sample, (int32_t)(pan >> 9));
    /* the count is of the repeats, FFFFh for ever, and only with the flag: a
     * game may leave a count in the structure for a sample that plays once */
    if (flags & SOS_FLAG_LOOP) Game_AilSetSampleLoopCount(sample, (loops == 0xffff) ? 0 : (int32_t)loops + 1);
    else Game_AilSetSampleLoopCount(sample, 1);
    Game_AilStartSample(sample);
    if (trace_sound()) {
        const uint8_t *pcm = (const uint8_t *)data;
        fprintf(stderr, "SOUND sosDIGIStartSample %u: %u bytes (%02x %02x %02x %02x), loops %u, volume %04x, flags %04x, pan %04x\n",
                id, size, size > 0 ? pcm[0] : 0, size > 1 ? pcm[1] : 0, size > 2 ? pcm[2] : 0, size > 3 ? pcm[3] : 0,
                loops, volume, flags, pan);
    }
    return id;
}

uint32_t Game_SOS_DIGIStopSample(uint32_t handle, uint32_t id)
{
    int sample = (id < SOS_SAMPLES && sos_open) ? sos_sample[id] : -1;

    (void)handle;
    if (sample >= 0) Game_AilEndSample(sample);
    return SOS_NO_ERROR;
}

/* 1 when the sample does not play (any more) */
uint32_t Game_SOS_DIGISampleDone(uint32_t handle, uint32_t id)
{
    int sample = (id < SOS_SAMPLES && sos_open) ? sos_sample[id] : -1;

    (void)handle;
    if (sample < 0) return 1;
    return (Game_AilSampleStatus(sample) == GAME_AIL_PLAYING) ? 0 : 1;
}

uint32_t Game_SOS_DIGISamplesPlaying(uint32_t handle)
{
    uint32_t count = 0;

    (void)handle;
    for (uint32_t id = 0; id < SOS_SAMPLES; id++) count += Game_SOS_DIGISampleDone(0, id) ? 0 : 1;
    return count;
}

uint32_t Game_SOS_DIGISetSampleVolume(uint32_t handle, uint32_t id, uint32_t volume)
{
    int sample = (id < SOS_SAMPLES && sos_open) ? sos_sample[id] : -1;

    (void)handle;
    if (sample >= 0) Game_AilSetSampleVolume(sample, volume_of(volume & 0xffff));
    return SOS_NO_ERROR;
}

/* the volume of every sample, 0-7FFFh, from the next one it sets */
uint32_t Game_SOS_DIGISetMasterVolume(uint32_t handle, uint32_t volume)
{
    (void)handle;
    sos_master = (int32_t)((volume > 0x7fff) ? 0x7fff : volume);
    if (sos_master == 0) {
        for (uint32_t id = 0; id < SOS_SAMPLES; id++) Game_SOS_DIGIStopSample(0, id);
    }
    return SOS_NO_ERROR;
}

/* ---- the music: a MIDI driver of HMIMDRV.386 on the host ---- */

#define SOS_MIDI_QUEUE      1024
#define SOS_MIDI_LATENCY_MS 40.0

static struct { double time; uint32_t msg; } midi_queue[SOS_MIDI_QUEUE];
static unsigned int midi_head, midi_tail;
static double midi_stream_ms;       /* the stream's clock, the audio thread's */
static double midi_offset_ms = -1;  /* host time - stream time, from the first message */
static uint8_t midi_status;
static void *midi_driver_block;
static int midi_open;

static double host_ms(void)
{
    return SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency();
}

/* the audio thread (under Game_MidiLock): the messages due by the end of the slice */
static void midi_pump(void *user, double ms)
{
    (void)user;
    midi_stream_ms += ms;
    while (midi_tail != midi_head) {
        double due = midi_queue[midi_tail].time - midi_offset_ms;
        if (due > midi_stream_ms) {
            /* far ahead: the clocks went apart (a stall), meet again */
            if (due > midi_stream_ms + 4 * SOS_MIDI_LATENCY_MS) midi_offset_ms = midi_queue[midi_tail].time - midi_stream_ms;
            else break;
        }
        Game_MidiShortMsg(midi_queue[midi_tail].msg);
        midi_tail = (midi_tail + 1) % SOS_MIDI_QUEUE;
    }
}

static void midi_queue_msg(uint32_t msg)
{
    double now = host_ms() + SOS_MIDI_LATENCY_MS;
    unsigned int next;

    Game_MidiLock();
    /* the first message, or late: the stream's time is now */
    if (midi_offset_ms < 0 || now - midi_offset_ms < midi_stream_ms) midi_offset_ms = now - midi_stream_ms;
    next = (midi_head + 1) % SOS_MIDI_QUEUE;
    if (next != midi_tail) {
        midi_queue[midi_head].time = now;
        midi_queue[midi_head].msg = msg;
        midi_head = next;
    }
    Game_MidiUnlock();
}

/* the length of a message of a status, the status's byte with it */
static unsigned int midi_length(uint8_t status)
{
    switch (status & 0xf0) {
    case 0xc0: case 0xd0: return 2;
    case 0xf0: return 0;
    default: return 3;
    }
}

uint32_t Game_SOS_MIDILoadDriver(uint32_t id, uint32_t slot, uint32_t *code, uint8_t *memory)
{
    if (trace_sound()) fprintf(stderr, "SOUND _sosMIDILoadDriver %04X slot %u\n", id, slot);
    if (midi_driver_block == NULL) midi_driver_block = x86_malloc(16);
    if (midi_driver_block == NULL) return 0x0f;     /* the loader's "no memory" */
    if (code != NULL) *code = GAME_PTR_TO_GUEST32(midi_driver_block);
    if (memory != NULL) {
        wr32(memory, GAME_PTR_TO_GUEST32(midi_driver_block));
        memory[4] = memory[5] = 0;
    }
    return SOS_NO_ERROR;
}

uint32_t Game_SOS_MIDIDriverInit(void)
{
    const char *nomusic = getenv(GAME_ENV("NOMUSIC"));
    int music_enabled = (nomusic != NULL && nomusic[0] != 0) ? nomusic[0] == '0' : Game_Music != 0;

    if (midi_open || !music_enabled || !Game_AudioIsOpen()) return SOS_NO_ERROR;
    Game_MidiLock();
    midi_head = midi_tail = 0;
    midi_stream_ms = 0;
    midi_offset_ms = -1;
    midi_status = 0;
    Game_MidiUnlock();
    midi_open = Game_MidiStreamOpen(midi_pump, NULL);
    if (midi_open) Game_MidiStreamPlay(1);
    if (trace_sound()) fprintf(stderr, "SOUND MIDI driver init: %s\n", midi_open ? "the synthesizer" : "no soundfont");
    return SOS_NO_ERROR;
}

uint32_t Game_SOS_MIDIDriverUnInit(void)
{
    if (midi_open) Game_MidiStreamClose();
    midi_open = 0;
    return SOS_NO_ERROR;
}

/* every note off: the queue goes, the synthesizer's state with it */
uint32_t Game_SOS_MIDIDriverReset(void)
{
    if (!midi_open) return SOS_NO_ERROR;
    Game_MidiLock();
    midi_head = midi_tail = 0;
    midi_status = 0;
    Game_MidiUnlock();
    Game_MidiReset();
    return SOS_NO_ERROR;
}

uint32_t Game_SOS_MIDIDriverNone(void)
{
    return SOS_NO_ERROR;
}

/* MIDI bytes of the song or of the game: messages, the running status kept */
uint32_t Game_SOS_MIDIDriverSend(uint8_t *data, uint32_t length, uint32_t handle)
{
    uint32_t at = 0;

    (void)handle;
    if (!midi_open || data == NULL) return SOS_NO_ERROR;
    while (at < length) {
        uint8_t byte = data[at];
        uint32_t msg;
        unsigned int size;

        if (byte >= 0x80) {
            if (byte >= 0xf0) {
                /* SysEx and the system's messages: not for the synthesizer */
                if (byte == 0xf0) {
                    while (at < length && data[at] != 0xf7) at++;
                }
                at++;
                midi_status = 0;
                continue;
            }
            midi_status = byte;
            at++;
        }
        if (midi_status == 0) { at++; continue; }
        size = midi_length(midi_status);
        if (at + size - 1 > length) break;
        msg = midi_status;
        if (size > 1) msg |= (uint32_t)data[at] << 8;
        if (size > 2) msg |= (uint32_t)data[at + 1] << 16;
        at += size - 1;
        if (trace_sound() && (msg & 0xf0) == 0xc0) fprintf(stderr, "SOUND MIDI program %u on channel %u\n", (msg >> 8) & 0x7f, msg & 0x0f);
        midi_queue_msg(msg);
    }
    return SOS_NO_ERROR;
}

#ifdef __cplusplus
}
#endif
