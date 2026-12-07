/**
 *
 *  Copyright (C) 2019-2026 Roman Pauer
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

#ifdef DEBUG_DSOUND
#include <inttypes.h>
#endif
#include <SDL.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include "WinApi-dsound.h"
#include "WinApi-config.h"
#include "Game_memory.h"
#include "Game_audiostream.h"
#include "Game_hooks.h"
#include "WinApi-guest.h"


#define make_hresult(s,f,c) ((uint32_t)(((unsigned long)(s)<<31)|((unsigned long)(f)<<16)|((unsigned long)(c))))

#define E_NOTIMPL ((uint32_t)0x80004001L)
#define E_NOINTERFACE ((uint32_t)0x80004002L)
#define E_POINTER ((uint32_t)0x80004003L)
#define E_OUTOFMEMORY ((uint32_t)0x8007000EL)
#define E_INVALIDARG ((uint32_t)0x80070057L)

#define DS_OK 0

#define _FACDS  0x878
#define MAKE_DSHRESULT(code)  make_hresult(1, _FACDS, code)

#define DSERR_OUTOFMEMORY               E_OUTOFMEMORY
#define DSERR_UNSUPPORTED               E_NOTIMPL
#define DSERR_INVALIDPARAM              E_INVALIDARG
#define DSERR_BADFORMAT                 MAKE_DSHRESULT(100)
#define DSERR_NODRIVER                  MAKE_DSHRESULT(120)

#define DSSCL_NORMAL                0x00000001
#define DSSCL_PRIORITY              0x00000002
#define DSSCL_EXCLUSIVE             0x00000003
#define DSSCL_WRITEPRIMARY          0x00000004

#define DSBCAPS_PRIMARYBUFFER       0x00000001
#define DSBCAPS_STATIC              0x00000002
#define DSBCAPS_LOCHARDWARE         0x00000004
#define DSBCAPS_LOCSOFTWARE         0x00000008
#define DSBCAPS_CTRL3D              0x00000010
#define DSBCAPS_CTRLFREQUENCY       0x00000020
#define DSBCAPS_CTRLPAN             0x00000040
#define DSBCAPS_CTRLVOLUME          0x00000080
#define DSBCAPS_CTRLPOSITIONNOTIFY  0x00000100
#define DSBCAPS_CTRLFX              0x00000200
#define DSBCAPS_STICKYFOCUS         0x00004000
#define DSBCAPS_GLOBALFOCUS         0x00008000
#define DSBCAPS_GETCURRENTPOSITION2 0x00010000
#define DSBCAPS_MUTE3DATMAXDISTANCE 0x00020000
#define DSBCAPS_LOCDEFER            0x00040000

#define DSCAPS_PRIMARYMONO          0x00000001
#define DSCAPS_PRIMARYSTEREO        0x00000002
#define DSCAPS_PRIMARY8BIT          0x00000004
#define DSCAPS_PRIMARY16BIT         0x00000008
#define DSCAPS_CONTINUOUSRATE       0x00000010
#define DSCAPS_EMULDRIVER           0x00000020
#define DSCAPS_CERTIFIED            0x00000040
#define DSCAPS_SECONDARYMONO        0x00000100
#define DSCAPS_SECONDARYSTEREO      0x00000200
#define DSCAPS_SECONDARY8BIT        0x00000400
#define DSCAPS_SECONDARY16BIT       0x00000800

#define WAVE_FORMAT_PCM 1
#define WAVE_FORMAT_EXTENSIBLE 0xFFFE

#define DSBPLAY_LOOPING             0x00000001

#define DSBLOCK_FROMWRITECURSOR     0x00000001
#define DSBLOCK_ENTIREBUFFER        0x00000002


struct IDirectSound_c {
    PTR32(void) lpVtbl;
    uint32_t RefCount;
    struct IDirectSoundBuffer_c *PrimaryBuffer;
    uint8_t write_primary;  /* DSSCL_WRITEPRIMARY (GAME_DSOUND_HARDWARE) */
    float listener_position[3], listener_velocity[3], listener_front[3], listener_top[3];
    float distance_factor, rolloff_factor, doppler_factor;
};

/* IDirectSound3DListener of a primary buffer or IDirectSound3DBuffer of a secondary
 * one: it lives in the buffer and shares its reference count. */
struct IDirectSound3D_c {
    PTR32(void) lpVtbl;
    struct IDirectSoundBuffer_c *owner;
    uint8_t available;  /* DSBCAPS_CTRL3D */
    uint32_t mode;
    float position[3], velocity[3], min_distance, max_distance;
    int32_t attenuation, pan;
};

struct IDirectSoundBuffer_c {
    PTR32(void) lpVtbl;
    uint32_t RefCount;
    struct IDirectSound_c *DirectSound;
    uint8_t primary, status, looping, sample_size_shift;
    int freq, base_freq;    /* base_freq: what the program set, freq: with the Doppler shift */
    uint16_t format;
    uint8_t channels;
    uint8_t silence;
    int32_t attenuation, pan;
    unsigned int left_volume, right_volume, conv_format;
    struct IDirectSound3D_c Iface3D;
    union {
        struct {
            struct IDirectSoundBuffer_c *first;
            unsigned int num_channels;
            int16_t *conv_data;
            int32_t *accum_data;
            Game_AudioSource *source;  /* the speakers (Game_audiostream.h) */
            unsigned int mix_samples;  /* what one mix of the speakers takes, in samples */
            struct IDirectSoundBuffer_c *written;  /* DSSCL_WRITEPRIMARY: what the program writes, played as it is */
        };
        struct {
            struct IDirectSoundBuffer_c *next;
            struct IDirectSoundBuffer_c *prev;
            uint8_t *data;
            uint32_t size, read_offset, write_offset;
            int16_t last_conv_sample[2];
            int resample_freq;
            int16_t *resample_buffer;
            int32_t resample_step, resample_position, resample_remaining;
        };
    };
};


#pragma pack(2)
typedef struct PACKED twaveformatex {
    uint16_t wFormatTag;
    uint16_t nChannels;
    uint32_t nSamplesPerSec;
    uint32_t nAvgBytesPerSec;
    uint16_t nBlockAlign;
    uint16_t wBitsPerSample;
    uint16_t cbSize;
} waveformatex,*pwaveforamtex,*lpwaveformatex;

#pragma pack()

typedef struct _dsbufferdesc {
    uint32_t dwSize;
    uint32_t dwFlags;
    uint32_t dwBufferBytes;
    uint32_t dwReserved;
    PTR32(waveformatex) lpwfxFormat;
} dsbufferdesc;


extern uint32_t IDirectSoundVtbl_asm2c;
extern uint32_t IDirectSoundBufferVtbl_asm2c;
extern uint32_t IDirectSound3DListenerVtbl_asm2c;
extern uint32_t IDirectSound3DBufferVtbl_asm2c;

static void Init3D(struct IDirectSoundBuffer_c *lpThis, uint32_t dwFlags);
static void Update3D(struct IDirectSoundBuffer_c *lpThis);
static uint32_t QueryInterface3D(struct IDirectSoundBuffer_c *lpThis, const void *riid, PTR32(void)* ppvObj);


#define eprintf(...) fprintf(stderr,__VA_ARGS__)


static void StopPrimaryBuffer(struct IDirectSoundBuffer_c *lpThis);

/* The primary buffer of the device: the DirectSound objects of a program share it,
 * their mixer and their 3D listener, as on Windows, where a program may make its
 * primary buffer with one object and its secondary buffers with another.  The
 * object that made it holds it (PrimaryBuffer); a secondary buffer of a program
 * that never asks for one gets it made, as DirectSound mixes without it. */
static struct IDirectSoundBuffer_c *device_primary;


static int same_format(struct IDirectSoundBuffer_c *buf1, struct IDirectSoundBuffer_c *buf2)
{
    if ((buf1->freq == buf2->freq) &&
        (buf1->format == buf2->format) &&
        (buf1->channels == buf2->channels)
       )
    {
        return 1;
    }
    else
    {
        return 0;
    }
}

static int calc_remaining(struct IDirectSoundBuffer_c *buf, int len, int *rem2)
{
    unsigned int read_offset, write_offset;
    int remaining1, remaining2;

    read_offset = buf->read_offset;
    write_offset = buf->write_offset;
    if (read_offset < write_offset)
    {
        remaining1 = write_offset - read_offset;
        if (remaining1 > len) remaining1 = len;
        remaining2 = 0;
    }
    else
    {
        remaining1 = buf->size - read_offset;
        if (remaining1 >= len)
        {
            remaining1 = len;
            remaining2 = 0;
        }
        else
        {
            if (buf->looping)
            {
                remaining2 = write_offset;
                if (remaining2 > len - remaining1) remaining2 = len - remaining1;
            }
            else
            {
                remaining2 = 0;
            }
        }
    }

    *rem2 = remaining2;
    return remaining1;
}

// only call from callback or with locked audio
static void remove_from_list(struct IDirectSoundBuffer_c *PrimaryBuffer, struct IDirectSoundBuffer_c *buf, int stop)
{
    if (PrimaryBuffer->first == buf)
    {
        PrimaryBuffer->first = (PrimaryBuffer->num_channels == 1)?NULL:buf->next;
    }
    PrimaryBuffer->num_channels--;

    buf->prev->next = buf->next;
    buf->next->prev = buf->prev;

    buf->next = NULL;
    buf->prev = NULL;

    if (stop)
    {
        buf->status = SDL_AUDIO_STOPPED;
        buf->read_offset = 0;
        buf->write_offset = 0;
        buf->last_conv_sample[0] = 0;
        buf->last_conv_sample[1] = 0;
        buf->resample_position = 0;
        buf->resample_remaining = 0;
    }
    else
    {
        buf->status = SDL_AUDIO_PAUSED;
    }
}

/* playback starts afresh: nothing of the samples converted before carries over
 * (DirectSound starts a stopped buffer, or one moved, from its new position) */
static void forget_converted(struct IDirectSoundBuffer_c *buf)
{
    buf->last_conv_sample[0] = 0;
    buf->last_conv_sample[1] = 0;
    buf->resample_position = 0;
    buf->resample_remaining = 0;
}

#include "WinApi-dsound-conv.h"

// callback procedure for filling audio data
static void fill_audio(void *udata, Uint8 *stream, int len)
{
    struct IDirectSoundBuffer_c *PrimaryBuffer, *buffer1, *current, *next;
    int num_playing, remaining1, remaining2, num_samples, remaining_samples, left_volume, right_volume, needed_samples;
    unsigned int conv_method, freq_diff_shift;
    int16_t *cur_src;
    int32_t *cur_dst;

    PrimaryBuffer = (struct IDirectSoundBuffer_c *)udata;

    buffer1 = NULL;
    num_playing = 0;

    if (PrimaryBuffer->first != NULL)
    {
        current = PrimaryBuffer->first;
        do {
            // read_offset == write_offset -> full buffer
            //if (current->read_offset != current->write_offset)
            {
                num_playing++;
                if (num_playing == 1)
                {
                    buffer1 = current;
                }
            }
            current = current->next;
        } while (current != PrimaryBuffer->first);
    }


    if (num_playing == 0)
    {
        // silence
        SDL_memset(stream, PrimaryBuffer->silence, len);
        return;
    }

    if (num_playing == 1)
    {
        if (same_format(PrimaryBuffer, buffer1) &&
            (PrimaryBuffer->attenuation == 0) &&
            (buffer1->attenuation == 0) &&
            (buffer1->Iface3D.attenuation == 0) &&
            (PrimaryBuffer->pan == 0) &&
            (buffer1->pan == 0) &&
            (buffer1->Iface3D.pan == 0)
           )
        {
            remaining1 = calc_remaining(buffer1, len, &remaining2);

            SDL_memcpy(stream, &(buffer1->data[buffer1->read_offset]), remaining1);
            stream = (Uint8 *)(remaining1 + (uintptr_t)stream);
            buffer1->read_offset += remaining1;
            if (buffer1->read_offset == buffer1->size)
            {
                if (buffer1->looping)
                {
                    buffer1->read_offset = 0;
                }
                else
                {
                    remove_from_list(PrimaryBuffer, buffer1, 1);
                }
            }
            len -= remaining1;
            if (len == 0) return;

            if (remaining2 != 0)
            {
                SDL_memcpy(stream, &(buffer1->data[buffer1->read_offset]), remaining2);
                stream = (Uint8 *)(remaining2 + (uintptr_t)stream);
                buffer1->read_offset += remaining2;
                len -= remaining2;
                if (len == 0) return;
            }

            // silence
            SDL_memset(stream, PrimaryBuffer->silence, len);
            return;
        }

        // do full processing
    }

    freq_diff_shift = 0; // silence warning

    num_samples = len >> PrimaryBuffer->sample_size_shift;
    // clear accumulator data
    SDL_memset(PrimaryBuffer->accum_data, 0, num_samples * 2 * sizeof(int32_t));

    /* num_playing buffers, counted and not by coming back to the first one: a
     * buffer that has played to its end leaves the list in the loop, and when it
     * was the first (or the only) one the list no longer leads back to it */
    current = PrimaryBuffer->first;
    for (; num_playing != 0; num_playing--, current = next)
    {
        next = current->next;

        if (current->freq == PrimaryBuffer->freq)
        {
            conv_method = 0;
        }
        else if ((current->freq == 2 * PrimaryBuffer->freq) && (current->channels == 1))
        {
            // use mono buffer with double frequency as stereo channel at normal frequency
            conv_method = 1;
        }
        else if (current->freq > PrimaryBuffer->freq)
        {
            conv_method = 2;
            freq_diff_shift = 1;
            while (current->freq > (PrimaryBuffer->freq << freq_diff_shift))
            {
                freq_diff_shift++;
            }
            if (current->freq != (PrimaryBuffer->freq << freq_diff_shift))
            {
                conv_method = 4;
            }
        }
        else
        {
            conv_method = 3;
            freq_diff_shift = 1;
            while ((current->freq << freq_diff_shift) < PrimaryBuffer->freq)
            {
                freq_diff_shift++;
            }
            if ((current->freq << freq_diff_shift) != PrimaryBuffer->freq || (num_samples & ((1 << freq_diff_shift) - 1)) != 0)
            {
                conv_method = 4;
            }
        }

        int resample = (conv_method == 4);
        if (resample)
        {
            if (current->resample_freq != PrimaryBuffer->freq)
            {
                void *old_buffer;

                current->resample_step = (((int64_t)current->freq) << 16) / PrimaryBuffer->freq;

                needed_samples = ((num_samples * (int64_t)current->resample_step) >> 16) + 4 + (current->resample_step >> 16);

                old_buffer = current->resample_buffer;
                current->resample_buffer = (int16_t *)realloc(current->resample_buffer, needed_samples * 2 * sizeof(int16_t));
                if (current->resample_buffer == NULL)
                {
                    if (old_buffer != NULL)
                    {
                        free(old_buffer);
                    }

                    current->resample_freq = 0;

                    remove_from_list(PrimaryBuffer, current, 1);
                    continue;
                }

                current->resample_freq = PrimaryBuffer->freq;
            }
        }

        left_volume = (PrimaryBuffer->left_volume == 0x10000)?current->left_volume:((PrimaryBuffer->left_volume * current->left_volume) >> 16);
        right_volume = (PrimaryBuffer->right_volume == 0x10000)?current->right_volume:((PrimaryBuffer->right_volume * current->right_volume) >> 16);

        cur_src = PrimaryBuffer->conv_data;
        cur_dst = PrimaryBuffer->accum_data;

        //remaining1 = calc_remaining(current, num_samples << current->sample_size_shift, &remaining2);
        remaining1 = calc_remaining(current, current->size, &remaining2);

        remaining_samples = num_samples;

        while ((remaining_samples != 0) &&
               ((remaining1 != 0) ||
                ((current->resample_remaining != 0) &&
                 ((conv_method == 4)
                 )
                )
               )
              )
        {
            int cur_num, src_pos, index;

            switch (conv_method)
            {
            case 0: // same frequency
            case 1: // mono buffer with double frequency as stereo channel at normal frequency
                if (remaining1 >= (remaining_samples << (current->sample_size_shift + conv_method)))
                {
                    remaining1 = (remaining_samples << (current->sample_size_shift + conv_method));
                    remaining2 = 0;
                }

                cur_num = remaining1 >> (current->sample_size_shift + conv_method);

                switch (current->conv_format + conv_method)
                {
                case 0: // U8 mono
                    conv_u8_mono((uint8_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 1: // U8 stereo
                    conv_u8_stereo((uint8_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 2: // S8 mono
                    conv_s8_mono((int8_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 3: // S8 stereo
                    conv_s8_stereo((int8_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 4: // U16 (native endian) mono
                    conv_u16_mono((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 5: // U16 (native endian) stereo
                    conv_u16_stereo((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 6: // S16 (native endian) mono
                    //conv_s16_mono((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    cur_src = (int16_t *) &(current->data[current->read_offset]);
                    break;
                case 7: // S16 (native endian) stereo
                    //conv_s16_stereo((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    cur_src = (int16_t *) &(current->data[current->read_offset]);
                    break;
                case 8: // U16 (swap endian) mono
                    conv_u16swap_mono((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 9: // U16 (swap endian) stereo
                    conv_u16swap_stereo((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 10: // S16 (swap endian) mono
                    conv_s16swap_mono((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                case 11: // S16 (swap endian) stereo
                    conv_s16swap_stereo((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num);
                    break;
                }

                break;
            case 2: // downsampling (integer ratio)
                if (remaining1 >= (remaining_samples << (current->sample_size_shift + freq_diff_shift)))
                {
                    remaining1 = remaining_samples << (current->sample_size_shift + freq_diff_shift);
                    remaining2 = 0;
                }
                else if ((current->read_offset + remaining1) != current->size)
                {
                    remaining1 = (remaining1 >> (current->sample_size_shift + freq_diff_shift)) << (current->sample_size_shift + freq_diff_shift);
                }

                cur_num = remaining1 >> (current->sample_size_shift + freq_diff_shift);

                switch (current->conv_format)
                {
                case 0: // U8 mono
                    downrate_u8_mono((uint8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 1: // U8 stereo
                    downrate_u8_stereo((uint8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 2: // S8 mono
                    downrate_s8_mono((int8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 3: // S8 stereo
                    downrate_s8_stereo((int8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 4: // U16 (native endian) mono
                    downrate_u16_mono((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 5: // U16 (native endian) stereo
                    downrate_u16_stereo((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 6: // S16 (native endian) mono
                    downrate_s16_mono((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 7: // S16 (native endian) stereo
                    downrate_s16_stereo((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 8: // U16 (swap endian) mono
                    downrate_u16swap_mono((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 9: // U16 (swap endian) stereo
                    downrate_u16swap_stereo((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 10: // S16 (swap endian) mono
                    downrate_s16swap_mono((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                case 11: // S16 (swap endian) stereo
                    downrate_s16swap_stereo((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift);
                    break;
                }

                break;
            case 3: // upsampling (integer ratio)
                if (remaining1 >= ((remaining_samples << current->sample_size_shift) >> freq_diff_shift))
                {
                    remaining1 = (remaining_samples << current->sample_size_shift) >> freq_diff_shift;
                    remaining2 = 0;
                }

                cur_num = (remaining1 >> current->sample_size_shift) << freq_diff_shift;

                switch (current->conv_format)
                {
                case 0: // U8 mono
                    uprate_u8_mono((uint8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 1: // U8 stereo
                    uprate_u8_stereo((uint8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 2: // S8 mono
                    uprate_s8_mono((int8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 3: // S8 stereo
                    uprate_s8_stereo((int8_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 4: // U16 (native endian) mono
                    uprate_u16_mono((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 5: // U16 (native endian) stereo
                    uprate_u16_stereo((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 6: // S16 (native endian) mono
                    uprate_s16_mono((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 7: // S16 (native endian) stereo
                    uprate_s16_stereo((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 8: // U16 (swap endian) mono
                    uprate_u16swap_mono((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 9: // U16 (swap endian) stereo
                    uprate_u16swap_stereo((uint16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 10: // S16 (swap endian) mono
                    uprate_s16swap_mono((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                case 11: // S16 (swap endian) stereo
                    uprate_s16swap_stereo((int16_t *) &(current->data[current->read_offset]), cur_src, cur_num, freq_diff_shift, &(current->last_conv_sample[0]));
                    break;
                }

                break;
            case 4: // resampling (non-integer ratio)
                needed_samples = ((remaining_samples * (int64_t)current->resample_step + current->resample_position) >> 16) + 2 + (current->resample_step >> 16);

                if (remaining1 >= (needed_samples - current->resample_remaining) << current->sample_size_shift)
                {
                    remaining1 = (needed_samples - current->resample_remaining) << current->sample_size_shift;
                    remaining2 = 0;
                }

                switch (current->conv_format)
                {
                case 0: // U8 mono
                    conv_u8_mono((uint8_t *) &(current->data[current->read_offset]), current->resample_buffer + current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 1: // U8 stereo
                    conv_u8_stereo((uint8_t *) &(current->data[current->read_offset]), current->resample_buffer + 2 * current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 2: // S8 mono
                    conv_s8_mono((int8_t *) &(current->data[current->read_offset]), current->resample_buffer + current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 3: // S8 stereo
                    conv_s8_stereo((int8_t *) &(current->data[current->read_offset]), current->resample_buffer + 2 * current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 4: // U16 (native endian) mono
                    conv_u16_mono((uint16_t *) &(current->data[current->read_offset]), current->resample_buffer + current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 5: // U16 (native endian) stereo
                    conv_u16_stereo((uint16_t *) &(current->data[current->read_offset]), current->resample_buffer + 2 * current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 6: // S16 (native endian) mono
                    conv_s16_mono((int16_t *) &(current->data[current->read_offset]), current->resample_buffer + current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 7: // S16 (native endian) stereo
                    conv_s16_stereo((int16_t *) &(current->data[current->read_offset]), current->resample_buffer + 2 * current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 8: // U16 (swap endian) mono
                    conv_u16swap_mono((uint16_t *) &(current->data[current->read_offset]), current->resample_buffer + current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 9: // U16 (swap endian) stereo
                    conv_u16swap_stereo((uint16_t *) &(current->data[current->read_offset]), current->resample_buffer + 2 * current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 10: // S16 (swap endian) mono
                    conv_s16swap_mono((int16_t *) &(current->data[current->read_offset]), current->resample_buffer + current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                case 11: // S16 (swap endian) stereo
                    conv_s16swap_stereo((int16_t *) &(current->data[current->read_offset]), current->resample_buffer + 2 * current->resample_remaining, remaining1 >> current->sample_size_shift);
                    break;
                }

                current->resample_remaining += remaining1 >> current->sample_size_shift;

                src_pos = 0;
                cur_num = 0;

                if (current->conv_format & 1)
                {
                    // stereo

                    while ((src_pos + 1 < current->resample_remaining) && (cur_num < remaining_samples))
                    {
                        cur_src[2 * cur_num] = ((current->resample_buffer[2 * src_pos] * (0x10000 - (int)current->resample_position)) >> 16) + ((current->resample_buffer[2 * (src_pos + 1)] * (int)current->resample_position) >> 16);
                        cur_src[2 * cur_num + 1] = ((current->resample_buffer[2 * src_pos + 1] * (0x10000 - (int)current->resample_position)) >> 16) + ((current->resample_buffer[2 * (src_pos + 1) + 1] * (int)current->resample_position) >> 16);
                        cur_num++;
                        current->resample_position += current->resample_step;
                        src_pos += current->resample_position >> 16;
                        current->resample_position &= 0xffff;
                    }

                    for (index = 0; index + src_pos < current->resample_remaining; index++)
                    {
                        current->resample_buffer[2 * index] = current->resample_buffer[2 * (index + src_pos)];
                        current->resample_buffer[2 * index + 1] = current->resample_buffer[2 * (index + src_pos) + 1];
                    }
                }
                else
                {
                    // mono

                    while ((src_pos + 1 < current->resample_remaining) && (cur_num < remaining_samples))
                    {
                        cur_src[cur_num] = ((current->resample_buffer[src_pos] * (0x10000 - (int)current->resample_position)) >> 16) + ((current->resample_buffer[src_pos + 1] * (int)current->resample_position) >> 16);
                        cur_num++;
                        current->resample_position += current->resample_step;
                        src_pos += current->resample_position >> 16;
                        current->resample_position &= 0xffff;
                    }

                    for (index = 0; index + src_pos < current->resample_remaining; index++)
                    {
                        current->resample_buffer[index] = current->resample_buffer[index + src_pos];
                    }
                }

                current->resample_remaining -= src_pos;
                if (current->resample_remaining < 0)
                {
                    current->resample_remaining = 0;
                }

                break;
            }

            current->read_offset += remaining1;
            if (current->read_offset == current->size)
            {
                if (current->looping)
                {
                    current->read_offset = 0;
                }
                else
                {
                    remaining2 = 0;
                    if (((conv_method != 4)
                        ) ||
                        (cur_num == 0) ||
                        (current->resample_remaining == 0)
                       )
                    {
                        remove_from_list(PrimaryBuffer, current, 1);
                    }
                }
            }

            if ((cur_num == 0) && (remaining1 == 0))
            {
                break;
            }

            // add converted data to accumulator data
            remaining_samples -= cur_num;

            if ((left_volume == 0x10000) && (right_volume == 0x10000))
            {
                if ((current->conv_format & 1) || (conv_method == 1))
                {
                    // stereo
#if defined(ARMV8)
                    for (; cur_num != 0; cur_num--)
                    {
                        int16x4_t srcval1;
                        int32x4_t srcval2;
                        uint64x2_t dstval;
                        srcval1 = vreinterpret_s16_u32(vld1_dup_u32((uint32_t *)cur_src));
                        cur_src += 2;
                        srcval2 = vreinterpretq_s32_u64(vld1q_dup_u64((uint64_t *)cur_dst));
                        dstval = vreinterpretq_u64_s32(vaddw_s16(srcval2, srcval1));
                        vst1q_lane_u64((uint64_t *)cur_dst, dstval, 0);
                        cur_dst += 2;
                    }
#elif defined(ARMV6)
                    for (; cur_num != 0; cur_num--)
                    {
                        uint32_t srcval;
                        int32_t dstval1, dstval2;
                        srcval = *(uint32_t *)cur_src;
                        cur_src += 2;
                        dstval1 = cur_dst[0];
                        dstval2 = cur_dst[1];
                        asm ( "sxtah %[result], %[value1], %[value2]" : [result] "=r" (dstval1) : [value1] "r" (dstval1), [value2] "r" (srcval) :  );
                        asm ( "sxtah %[result], %[value1], %[value2], ror #16" : [result] "=r" (dstval2) : [value1] "r" (dstval2), [value2] "r" (srcval) :  );
                        cur_dst[0] = dstval1;
                        cur_dst[1] = dstval2;
                        cur_dst += 2;
                    }
#else
                    for (; cur_num != 0; cur_num--)
                    {
                        cur_dst[0] += cur_src[0];
                        cur_dst[1] += cur_src[1];
                        cur_dst += 2;
                        cur_src += 2;
                    }
#endif
                }
                else
                {
                    // mono
                    for (; cur_num != 0; cur_num--)
                    {
                        int32_t srcval;
                        srcval = *cur_src;
                        cur_src++;
                        cur_dst[0] += srcval;
                        cur_dst[1] += srcval;
                        cur_dst += 2;
                    }
                }
            }
            else
            {
                if ((current->conv_format & 1) || (conv_method == 1))
                {
                    // stereo
#if defined(ARMV8)
                    int32x4_t lr_volume;

                    lr_volume = vmovq_n_s32(left_volume);
                    vsetq_lane_s32(right_volume, lr_volume, 1);

                    for (; cur_num != 0; cur_num--)
                    {
                        int16x4_t srcval1;
                        int32x4_t srcval2, tmpval1, tmpval2;
                        uint64x2_t dstval;

                        srcval1 = vreinterpret_s16_u32(vld1_dup_u32((uint32_t *)cur_src));
                        cur_src += 2;
                        srcval2 = vreinterpretq_s32_u64(vld1q_dup_u64((uint64_t *)cur_dst));
                        tmpval1 = vshll_n_s16(srcval1, 15);
                        tmpval2 = vqrdmulhq_s32(lr_volume, tmpval1);
                        dstval = vreinterpretq_u64_s32(vaddq_s32(srcval2, tmpval2));
                        vst1q_lane_u64((uint64_t *)cur_dst, dstval, 0);
                        cur_dst += 2;
                    }
#elif defined(ARMV6)
                    for (; cur_num != 0; cur_num--)
                    {
                        uint32_t srcval;
                        int32_t dstval1, dstval2;
                        srcval = *(uint32_t *)cur_src;
                        cur_src += 2;
                        dstval1 = cur_dst[0];
                        dstval2 = cur_dst[1];
#if defined(__ARM_ACLE) && __ARM_FEATURE_DSP
                        dstval1 = __smlawb(left_volume, srcval, dstval1);
                        dstval2 = __smlawt(right_volume, srcval, dstval2);
#else
                        asm ( "smlawb %[result], %[value1], %[value2], %[value3]" : [result] "=r" (dstval1) : [value1] "r" (left_volume), [value2] "r" (srcval), [value3] "r" (dstval1) : "cc" );
                        asm ( "smlawt %[result], %[value1], %[value2], %[value3]" : [result] "=r" (dstval2) : [value1] "r" (right_volume), [value2] "r" (srcval), [value3] "r" (dstval2) : "cc" );
#endif
                        cur_dst[0] = dstval1;
                        cur_dst[1] = dstval2;
                        cur_dst += 2;
                    }
#else
                    for (; cur_num != 0; cur_num--)
                    {
                        cur_dst[0] += (left_volume * (int)cur_src[0]) >> 16;
                        cur_dst[1] += (right_volume * (int)cur_src[1]) >> 16;
                        cur_dst += 2;
                        cur_src += 2;
                    }
#endif
                }
                else
                {
                    // mono
#if defined(ARMV8)
                    int32x4_t lr_volume;

                    lr_volume = vmovq_n_s32(left_volume);
                    vsetq_lane_s32(right_volume, lr_volume, 1);

                    for (; cur_num != 0; cur_num--)
                    {
                        int16x4_t srcval1;
                        int32x4_t srcval2, tmpval1, tmpval2;
                        uint64x2_t dstval;

                        srcval1 = vld1_dup_s16(cur_src);
                        cur_src++;
                        srcval2 = vreinterpretq_s32_u64(vld1q_dup_u64((uint64_t *)cur_dst));
                        tmpval1 = vshll_n_s16(srcval1, 15);
                        tmpval2 = vqrdmulhq_s32(lr_volume, tmpval1);
                        dstval = vreinterpretq_u64_s32(vaddq_s32(srcval2, tmpval2));
                        vst1q_lane_u64((uint64_t *)cur_dst, dstval, 0);
                        cur_dst += 2;
                    }
#elif defined(ARMV6)
                    for (; cur_num != 0; cur_num--)
                    {
                        int32_t srcval, dstval1, dstval2;
                        srcval = *cur_src;
                        cur_src++;
                        dstval1 = cur_dst[0];
                        dstval2 = cur_dst[1];
#if defined(__ARM_ACLE) && __ARM_FEATURE_DSP
                        dstval1 = __smlawb(left_volume, srcval, dstval1);
                        dstval2 = __smlawb(right_volume, srcval, dstval2);
#else
                        asm ( "smlawb %[result], %[value1], %[value2], %[value3]" : [result] "=r" (dstval1) : [value1] "r" (left_volume), [value2] "r" (srcval), [value3] "r" (dstval1) : "cc" );
                        asm ( "smlawb %[result], %[value1], %[value2], %[value3]" : [result] "=r" (dstval2) : [value1] "r" (right_volume), [value2] "r" (srcval), [value3] "r" (dstval2) : "cc" );
#endif
                        cur_dst[0] = dstval1;
                        cur_dst[1] = dstval2;
                        cur_dst += 2;
                    }
#else
                    for (; cur_num != 0; cur_num--)
                    {
                        int32_t srcval;
                        srcval = *cur_src;
                        cur_src++;
                        cur_dst[0] += (left_volume * srcval) >> 16;
                        cur_dst[1] += (right_volume * srcval) >> 16;
                        cur_dst += 2;
                    }
#endif
                }
            }

            remaining1 = remaining2;
            remaining2 = 0;
        }
    }


    switch (PrimaryBuffer->conv_format)
    {
    case 0: // U8 mono
        accum_2_u8_mono(PrimaryBuffer->accum_data, (uint8_t *)stream, num_samples);
        break;
    case 1: // U8 stereo
        accum_2_u8_stereo(PrimaryBuffer->accum_data, (uint8_t *)stream, num_samples);
        break;
    case 2: // S8 mono
        accum_2_s8_mono(PrimaryBuffer->accum_data, (int8_t *)stream, num_samples);
        break;
    case 3: // S8 stereo
        accum_2_s8_stereo(PrimaryBuffer->accum_data, (int8_t *)stream, num_samples);
        break;
    case 4: // U16 (native endian) mono
        accum_2_u16_mono(PrimaryBuffer->accum_data, (uint16_t *)stream, num_samples);
        break;
    case 5: // U16 (native endian) stereo
        accum_2_u16_stereo(PrimaryBuffer->accum_data, (uint16_t *)stream, num_samples);
        break;
    case 6: // S16 (native endian) mono
        accum_2_s16_mono(PrimaryBuffer->accum_data, (int16_t *)stream, num_samples);
        break;
    case 7: // S16 (native endian) stereo
        accum_2_s16_stereo(PrimaryBuffer->accum_data, (int16_t *)stream, num_samples);
        break;
    case 8: // U16 (swap endian) mono
        accum_2_u16swap_mono(PrimaryBuffer->accum_data, (uint16_t *)stream, num_samples);
        break;
    case 9: // U16 (swap endian) stereo
        accum_2_u16swap_stereo(PrimaryBuffer->accum_data, (uint16_t *)stream, num_samples);
        break;
    case 10: // S16 (swap endian) mono
        accum_2_s16swap_mono(PrimaryBuffer->accum_data, (int16_t *)stream, num_samples);
        break;
    case 11: // S16 (swap endian) stereo
        accum_2_s16swap_stereo(PrimaryBuffer->accum_data, (int16_t *)stream, num_samples);
        break;
    }
}


/* DirectSoundEnumerate: one device, the primary sound driver, which Windows
 * names with a NULL GUID (the one DirectSoundCreate takes).  The callback is a
 * guest LPDSENUMCALLBACKA (lpGuid, lpcstrDescription, lpcstrModule, lpContext),
 * its strings live in guest memory. */
uint32_t CCALL DirectSoundEnumerateA_c(uint32_t lpDSEnumCallback, uint32_t lpContext)
{
    static char *description, *module;
    uint32_t args[4];

    if (lpDSEnumCallback == 0) return DSERR_INVALIDPARAM;
    if (description == NULL)
    {
        description = (char *)x86_malloc(32);
        module = (char *)x86_malloc(4);
        if (description == NULL || module == NULL) return DSERR_OUTOFMEMORY;
        strcpy(description, "Primary Sound Driver");
        module[0] = 0;
    }
    args[0] = 0;
    args[1] = GAME_PTR_TO_GUEST32(description);
    args[2] = GAME_PTR_TO_GUEST32(module);
    args[3] = lpContext;
    Winapi_CallGuest(lpDSEnumCallback, 4, args);
    return DS_OK;
}

uint32_t CCALL DirectSoundCreate_c(void *lpGuid, PTR32(struct IDirectSound_c) *ppDS, void *pUnkOuter)
{
    struct IDirectSound_c *lpDS_c;

#ifdef DEBUG_DSOUND
    eprintf("DirectSoundCreate: 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR " - ", (uintptr_t)lpGuid, (uintptr_t)ppDS, (uintptr_t)pUnkOuter);
#endif

    if ((lpGuid != NULL) || (pUnkOuter != NULL))
    {
        return DSERR_INVALIDPARAM;
    }

    if (SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        eprintf("Error: SDL_InitSubSystem: Audio\n");
        exit(1);
    }

    lpDS_c = (struct IDirectSound_c *)x86_malloc(sizeof(struct IDirectSound_c));

    if (lpDS_c == NULL)
    {
        return DSERR_OUTOFMEMORY;
    }

    lpDS_c->lpVtbl = &IDirectSoundVtbl_asm2c;
    lpDS_c->RefCount = 1;
    lpDS_c->PrimaryBuffer = NULL;
    lpDS_c->write_primary = 0;
    memset(lpDS_c->listener_position, 0, sizeof(lpDS_c->listener_position));
    memset(lpDS_c->listener_velocity, 0, sizeof(lpDS_c->listener_velocity));
    memset(lpDS_c->listener_front, 0, sizeof(lpDS_c->listener_front));
    memset(lpDS_c->listener_top, 0, sizeof(lpDS_c->listener_top));
    lpDS_c->listener_front[2] = 1.0f;
    lpDS_c->listener_top[1] = 1.0f;
    lpDS_c->distance_factor = 1.0f;
    lpDS_c->rolloff_factor = 1.0f;
    lpDS_c->doppler_factor = 1.0f;

    *ppDS = lpDS_c;

#ifdef DEBUG_DSOUND
    eprintf("OK: 0x%" PRIxPTR "\n", (uintptr_t)lpDS_c);
#endif

    return DS_OK;
}


uint32_t CCALL IDirectSound_QueryInterface_c(struct IDirectSound_c *lpThis, void *riid, PTR32(void)* ppvObj)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSound_QueryInterface: 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR "\n", (uintptr_t)lpThis, (uintptr_t)riid, (uintptr_t)ppvObj);
#else
    (void)lpThis; (void)riid;
#endif

    if (ppvObj == NULL) return E_POINTER;
    return E_NOINTERFACE;
}

uint32_t CCALL IDirectSound_AddRef_c(struct IDirectSound_c *lpThis)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSound_AddRef: 0x%" PRIxPTR " - ", (uintptr_t)lpThis);
#endif

    if (lpThis != NULL)
    {
        lpThis->RefCount++;
#ifdef DEBUG_DSOUND
        eprintf("%i\n", lpThis->RefCount);
#endif
        return lpThis->RefCount;
    }

#ifdef DEBUG_DSOUND
    eprintf("%i\n", 0);
#endif

    return 0;
}

uint32_t CCALL IDirectSound_Release_c(struct IDirectSound_c *lpThis)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSound_Release: 0x%" PRIxPTR " - ", (uintptr_t)lpThis);
#endif

    if (lpThis == NULL)
    {
#ifdef DEBUG_DSOUND
        eprintf("%i\n", 0);
#endif
        return 0;
    }

    lpThis->RefCount--;
#ifdef DEBUG_DSOUND
    eprintf("%i\n", lpThis->RefCount);
#endif
    if (lpThis->RefCount == 0)
    {
        if (lpThis->PrimaryBuffer != NULL)
        {
            StopPrimaryBuffer(lpThis->PrimaryBuffer);
            if (device_primary == lpThis->PrimaryBuffer) device_primary = NULL;
            lpThis->PrimaryBuffer = NULL;
        }
        x86_free(lpThis);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return 0;
    }
    return lpThis->RefCount;
}

static void RecalculateConvFormat(struct IDirectSoundBuffer_c *lpThis)
{
    switch (lpThis->format)
    {
    case AUDIO_U8:
        lpThis->conv_format = 0;
        break;
    case AUDIO_S8:
        lpThis->conv_format = 2;
        break;
    case AUDIO_U16LSB:
        #if AUDIO_U16LSB == AUDIO_U16SYS
            lpThis->conv_format = 4;
        #else
            lpThis->conv_format = 8;
        #endif
        break;
    case AUDIO_S16LSB:
        #if AUDIO_S16LSB == AUDIO_S16SYS
            lpThis->conv_format = 6;
        #else
            lpThis->conv_format = 10;
        #endif
        break;
    case AUDIO_U16MSB:
        #if AUDIO_U16MSB == AUDIO_U16SYS
            lpThis->conv_format = 4;
        #else
            lpThis->conv_format = 8;
        #endif
        break;
    case AUDIO_S16MSB:
        #if AUDIO_S16MSB == AUDIO_S16SYS
            lpThis->conv_format = 6;
        #else
            lpThis->conv_format = 10;
        #endif
        break;
    default:
        lpThis->conv_format = 14;
        break;
    }

    lpThis->sample_size_shift = 0;
    if (lpThis->channels == 2)
    {
        lpThis->sample_size_shift++;
        lpThis->conv_format++;
    }
    if ((lpThis->format != AUDIO_U8) && (lpThis->format != AUDIO_S8))
    {
        lpThis->sample_size_shift++;
    }
}

/* A secondary buffer of that format, stopped and empty */
static uint32_t new_secondary(struct IDirectSound_c *ds, uint32_t flags, uint32_t bytes, int freq, int bits, int channels, struct IDirectSoundBuffer_c **out)
{
    struct IDirectSoundBuffer_c *lpDSB_c;

    lpDSB_c = (struct IDirectSoundBuffer_c *) x86_malloc(sizeof(struct IDirectSoundBuffer_c));

    if (lpDSB_c == NULL)
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_OUTOFMEMORY;
    }

    lpDSB_c->lpVtbl = &IDirectSoundBufferVtbl_asm2c;
    lpDSB_c->RefCount = 1;
    lpDSB_c->DirectSound = ds;

    lpDSB_c->primary = 0;
    lpDSB_c->status = SDL_AUDIO_STOPPED;
    lpDSB_c->looping = 0;

    lpDSB_c->freq = freq;
    lpDSB_c->format = (bits == 16)?AUDIO_S16LSB:AUDIO_U8;
    lpDSB_c->channels = (uint8_t)channels;
    lpDSB_c->silence = (bits == 16)?0:0x80;
    lpDSB_c->attenuation = 0;
    lpDSB_c->pan = 0;
    lpDSB_c->left_volume = 0x10000;
    lpDSB_c->right_volume = 0x10000;
    Init3D(lpDSB_c, flags);

    lpDSB_c->next = NULL;
    lpDSB_c->prev = NULL;

    RecalculateConvFormat(lpDSB_c);

    lpDSB_c->data = (uint8_t *)x86_malloc(bytes + 4); // allocate 4 more bytes to allow reading past the end of buffer
    if (lpDSB_c->data == NULL)
    {
        x86_free(lpDSB_c);
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_OUTOFMEMORY;
    }
    memset(lpDSB_c->data + bytes, lpDSB_c->silence, 4); // what is read past the end is silence

    lpDSB_c->size = bytes;
    lpDSB_c->read_offset = 0;
    lpDSB_c->write_offset = 0;
    lpDSB_c->last_conv_sample[0] = 0;
    lpDSB_c->last_conv_sample[1] = 0;

    lpDSB_c->resample_freq = 0;
    lpDSB_c->resample_buffer = NULL;
    lpDSB_c->resample_position = 0;
    lpDSB_c->resample_remaining = 0;

    *out = lpDSB_c;
    return DS_OK;
}

#ifdef GAME_DSOUND_HARDWARE
uint32_t CCALL IDirectSoundBuffer_Play_c(struct IDirectSoundBuffer_c *lpThis, uint32_t dwReserved1, uint32_t dwReserved2, uint32_t dwFlags);
uint32_t CCALL IDirectSoundBuffer_Stop_c(struct IDirectSoundBuffer_c *lpThis);
uint32_t CCALL IDirectSoundBuffer_Release_c(struct IDirectSoundBuffer_c *lpThis);

/* the samples of the primary buffer a program writes (DSSCL_WRITEPRIMARY), a multiple of 16 */
#define WRITTEN_PRIMARY_SAMPLES 4096

/* DSSCL_WRITEPRIMARY: the memory of the primary buffer is a secondary buffer of the
 * primary's format, which the mixer plays as it is; it is made at its first use, after
 * the program has set the format.  NULL: not that level, or not a buffer of it. */
static struct IDirectSoundBuffer_c *primary_written(struct IDirectSoundBuffer_c *primary)
{
    if ((primary == NULL) || !primary->primary || (primary->DirectSound == NULL) || !primary->DirectSound->write_primary) return NULL;
    if ((primary->written == NULL) && ((primary->format == AUDIO_S16LSB) || (primary->format == AUDIO_U8)))
    {
        const int bits = (primary->format == AUDIO_S16LSB) ? 16 : 8;
        const uint32_t bytes = WRITTEN_PRIMARY_SAMPLES * primary->channels * (bits / 8);
        struct IDirectSoundBuffer_c *written;

        if (new_secondary(primary->DirectSound, 0, bytes, primary->freq, bits, primary->channels, &written) == DS_OK)
        {
            memset(written->data, written->silence, bytes);
            primary->written = written;
        }
    }
    return primary->written;
}

/* the buffer a method of the primary one works on: the memory the program writes */
#define WRITTEN_OR_SELF(buffer) do { if (((buffer) != NULL) && (buffer)->primary && (primary_written(buffer) != NULL)) (buffer) = (buffer)->written; } while (0)
#else
#define WRITTEN_OR_SELF(buffer) do { } while (0)
#endif

static uint32_t new_primary(struct IDirectSound_c *ds, uint32_t flags, struct IDirectSoundBuffer_c **out)
{
    struct IDirectSoundBuffer_c *lpDSB_c;
    SDL_AudioSpec desired, obtained;

    lpDSB_c = (struct IDirectSoundBuffer_c *) x86_malloc(sizeof(struct IDirectSoundBuffer_c));

    if (lpDSB_c == NULL)
    {
        return DSERR_OUTOFMEMORY;
    }

    lpDSB_c->lpVtbl = &IDirectSoundBufferVtbl_asm2c;
    lpDSB_c->RefCount = 1;
    lpDSB_c->DirectSound = ds;

    lpDSB_c->primary = 1;
    lpDSB_c->status = SDL_AUDIO_STOPPED;
    lpDSB_c->looping = 1;

    lpDSB_c->first = NULL;
    lpDSB_c->num_channels = 0;
    lpDSB_c->written = NULL;

    desired.freq = (Audio_SampleRate) ? Audio_SampleRate : 44100;
    desired.format = AUDIO_S16LSB;
    desired.channels = 2;
    desired.samples = (Audio_BufferSize) ? (((Audio_BufferSize + 127) >> 7) << 7) : (256 * (desired.freq / 11025));
    desired.callback = &fill_audio;
    desired.userdata = lpDSB_c;

    lpDSB_c->source = Game_AudioSourceOpen(&desired, &obtained, SDL_AUDIO_ALLOW_ANY_CHANGE);
    if (lpDSB_c->source == NULL)
    {
        x86_free(lpDSB_c);

        return DSERR_OUTOFMEMORY;
    }

    if ((obtained.channels > 2) || ((obtained.size / (obtained.samples * obtained.channels)) > 2))
    {
        Game_AudioSourceClose(lpDSB_c->source);

        lpDSB_c->source = Game_AudioSourceOpen(&desired, &obtained, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE
            #ifdef SDL_AUDIO_ALLOW_SAMPLES_CHANGE
                | SDL_AUDIO_ALLOW_SAMPLES_CHANGE
            #endif
        );
        if (lpDSB_c->source == NULL)
        {
            x86_free(lpDSB_c);

            return DSERR_OUTOFMEMORY;
        }
    }

    lpDSB_c->freq = obtained.freq;
    lpDSB_c->format = obtained.format;
    lpDSB_c->channels = obtained.channels;
    lpDSB_c->silence = obtained.silence;
    lpDSB_c->attenuation = 0;
    lpDSB_c->pan = 0;
    lpDSB_c->left_volume = 0x10000;
    lpDSB_c->right_volume = 0x10000;
    Init3D(lpDSB_c, flags);

    RecalculateConvFormat(lpDSB_c);

    lpDSB_c->mix_samples = obtained.samples;
    lpDSB_c->conv_data = (int16_t *) malloc(obtained.samples * 2 * sizeof(int16_t));
    lpDSB_c->accum_data = (int32_t *) malloc(obtained.samples * 2 * sizeof(int32_t));
    if ((lpDSB_c->conv_data == NULL) || (lpDSB_c->accum_data == NULL))
    {
        if (lpDSB_c->conv_data != NULL) free(lpDSB_c->conv_data);
        if (lpDSB_c->accum_data != NULL) free(lpDSB_c->accum_data);
        Game_AudioSourceClose(lpDSB_c->source);
        lpDSB_c->source = NULL;

        x86_free(lpDSB_c);

        return DSERR_OUTOFMEMORY;
    }

    ds->PrimaryBuffer = lpDSB_c;
    device_primary = lpDSB_c;
    *out = lpDSB_c;
    return DS_OK;
}

static struct IDirectSoundBuffer_c *mixer_of(struct IDirectSound_c *ds)
{
    struct IDirectSoundBuffer_c *primary;

    if (ds->PrimaryBuffer != NULL) return ds->PrimaryBuffer;
    if (device_primary != NULL) return device_primary;
    return (new_primary(ds, DSBCAPS_PRIMARYBUFFER, &primary) == DS_OK) ? primary : NULL;
}

uint32_t CCALL IDirectSound_CreateSoundBuffer_c(struct IDirectSound_c *lpThis, const struct _dsbufferdesc * pcDSBufferDesc, PTR32(struct IDirectSoundBuffer_c)* ppDSBuffer, void * pUnkOuter)
{
    struct IDirectSoundBuffer_c *lpDSB_c;

#ifdef DEBUG_DSOUND
    eprintf("IDirectSound_CreateSoundBuffer: 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR " - ", (uintptr_t)lpThis, (uintptr_t)pcDSBufferDesc, (uintptr_t)ppDSBuffer, (uintptr_t)pUnkOuter);
#endif

    if ((lpThis == NULL) || (pcDSBufferDesc == NULL) || (ppDSBuffer == NULL) || (pUnkOuter != NULL))
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef DEBUG_DSOUND
    eprintf("%i, 0x%x, %i, 0x%" PRIxPTR " - ", pcDSBufferDesc->dwSize, pcDSBufferDesc->dwFlags, pcDSBufferDesc->dwBufferBytes, (uintptr_t)pcDSBufferDesc->lpwfxFormat);
#endif

    if ((pcDSBufferDesc->dwSize >= 20) &&
        ((pcDSBufferDesc->dwFlags & DSBCAPS_PRIMARYBUFFER) != 0) &&
        (pcDSBufferDesc->dwBufferBytes == 0) &&
        (pcDSBufferDesc->lpwfxFormat == NULL)
       )
    {
        /* the device's primary buffer, which another object may have made */
        if (device_primary != NULL)
        {
            if (pcDSBufferDesc->dwFlags & DSBCAPS_CTRL3D) device_primary->Iface3D.available = 1;
            device_primary->RefCount++;
            *ppDSBuffer = device_primary;
#ifdef DEBUG_DSOUND
            eprintf("OK: 0x%" PRIxPTR " (the device's)\n", (uintptr_t)device_primary);
#endif
            return DS_OK;
        }

        {
            uint32_t result = new_primary(lpThis, pcDSBufferDesc->dwFlags, &lpDSB_c);
            if (result != DS_OK)
            {
#ifdef DEBUG_DSOUND
                eprintf("error\n");
#endif
                return result;
            }
        }

        *ppDSBuffer = lpDSB_c;

#ifdef DEBUG_DSOUND
        eprintf("OK: 0x%" PRIxPTR "\n", (uintptr_t)lpDSB_c);
#endif
        return DS_OK;
    }


    if ((pcDSBufferDesc->dwSize >= 20) &&
        ((pcDSBufferDesc->dwFlags & DSBCAPS_PRIMARYBUFFER) == 0) && /* any control/location flags: they are only advisory here */
        (pcDSBufferDesc->dwBufferBytes != 0) &&
        (pcDSBufferDesc->lpwfxFormat != NULL)
       )
    {
        lpwaveformatex lpwfxFormat;
        uint32_t result;

        lpwfxFormat = pcDSBufferDesc->lpwfxFormat;

#ifdef DEBUG_DSOUND
        eprintf("%i, %i, %i, %i, %i - ", pcDSBufferDesc->dwBufferBytes, lpwfxFormat->wFormatTag, lpwfxFormat->wBitsPerSample, lpwfxFormat->nChannels, lpwfxFormat->nSamplesPerSec);
#endif

        if ((lpwfxFormat->wFormatTag != WAVE_FORMAT_PCM) ||
            ((lpwfxFormat->wBitsPerSample != 8) && (lpwfxFormat->wBitsPerSample != 16)) ||
            ((lpwfxFormat->nChannels != 1) && (lpwfxFormat->nChannels != 2)) ||
            (lpwfxFormat->nSamplesPerSec < 11025) ||
            (lpwfxFormat->nSamplesPerSec > 384000)
           )
        {
#ifdef DEBUG_DSOUND
            eprintf("error\n");
#endif
            return DSERR_INVALIDPARAM;
        }


        result = new_secondary(lpThis, pcDSBufferDesc->dwFlags, pcDSBufferDesc->dwBufferBytes, (int)lpwfxFormat->nSamplesPerSec, lpwfxFormat->wBitsPerSample, lpwfxFormat->nChannels, &lpDSB_c);
        if (result != DS_OK)
        {
            return result;
        }

        *ppDSBuffer = lpDSB_c;

#ifdef DEBUG_DSOUND
        eprintf("OK: 0x%" PRIxPTR "\n", (uintptr_t)lpDSB_c);
#endif
        return DS_OK;
    }


    eprintf("Unsupported method: %s (size %u flags 0x%x bytes %u fmt %p)\n", "IDirectSound_CreateSoundBuffer", (unsigned)pcDSBufferDesc->dwSize, (unsigned)pcDSBufferDesc->dwFlags, (unsigned)pcDSBufferDesc->dwBufferBytes, (void *)pcDSBufferDesc->lpwfxFormat);
    exit(1);
}

uint32_t CCALL IDirectSound_GetCaps_c(struct IDirectSound_c *lpThis, void * pDSCaps)
{
    uint32_t *caps = (uint32_t *)pDSCaps;   /* DSCAPS: 96 bytes, the counts of hardware resources stay zero */

    if ((lpThis == NULL) || (caps == NULL) || (caps[0] < 96)) return DSERR_INVALIDPARAM;

    memset(caps + 1, 0, caps[0] - sizeof(uint32_t));
    /* mono/stereo, 8/16 bit, primary and secondary; software emulated, continuous rate */
    caps[1] = 0x0001 | 0x0002 | 0x0004 | 0x0008 | 0x0010 | 0x0020 | 0x0100 | 0x0200 | 0x0400 | 0x0800;
#ifdef GAME_DSOUND_HARDWARE
    /* with the hardware's cursors it is a driver, not the emulation: a program that keeps
     * the emulation's long way ahead of the write cursor (a third of a second) plays late */
    caps[1] &= ~(uint32_t)DSCAPS_EMULDRIVER;
#endif
    caps[2] = 100;      /* dwMinSecondarySampleRate */
    caps[3] = 100000;   /* dwMaxSecondarySampleRate */
    caps[4] = 1;        /* dwPrimaryBuffers */
#ifdef GAME_DSOUND_HW_BUFFERS
    /* the mixing and 3D buffers of a sound card, all free: all, static, streaming
     * (dwMaxHwMixing*, dwFreeHwMixing*, dwMaxHw3D*, dwFreeHw3D*) */
    for (int i = 5; i <= 16; i++) caps[i] = GAME_DSOUND_HW_BUFFERS;
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSound_DuplicateSoundBuffer_c(struct IDirectSound_c *lpThis, struct IDirectSoundBuffer_c * pDSBufferOriginal, PTR32(struct IDirectSoundBuffer_c)* ppDSBufferDuplicate)
{
    struct IDirectSoundBuffer_c *lpDSB_c;

    if ((lpThis == NULL) || (pDSBufferOriginal == NULL) || (ppDSBufferDuplicate == NULL) || pDSBufferOriginal->primary)
    {
        return DSERR_INVALIDPARAM;
    }

    lpDSB_c = (struct IDirectSoundBuffer_c *) x86_malloc(sizeof(struct IDirectSoundBuffer_c));
    if (lpDSB_c == NULL) return DSERR_OUTOFMEMORY;

    memcpy(lpDSB_c, pDSBufferOriginal, sizeof(struct IDirectSoundBuffer_c));

    lpDSB_c->data = (uint8_t *)x86_malloc(pDSBufferOriginal->size + 4);
    if (lpDSB_c->data == NULL)
    {
        x86_free(lpDSB_c);
        return DSERR_OUTOFMEMORY;
    }
    memcpy(lpDSB_c->data, pDSBufferOriginal->data, pDSBufferOriginal->size + 4);

    /* an independent, stopped buffer: nothing of the original's playback state is shared */
    lpDSB_c->RefCount = 1;
    lpDSB_c->status = SDL_AUDIO_STOPPED;
    lpDSB_c->looping = 0;
    lpDSB_c->next = NULL;
    lpDSB_c->prev = NULL;
    lpDSB_c->read_offset = 0;
    lpDSB_c->last_conv_sample[0] = 0;
    lpDSB_c->last_conv_sample[1] = 0;
    lpDSB_c->resample_freq = 0;
    lpDSB_c->resample_buffer = NULL;
    lpDSB_c->resample_position = 0;
    lpDSB_c->resample_remaining = 0;
    RecalculateConvFormat(lpDSB_c);

    lpDSB_c->Iface3D.owner = lpDSB_c;

    *ppDSBufferDuplicate = lpDSB_c;
    return DS_OK;
}

uint32_t CCALL IDirectSound_SetCooperativeLevel_c(struct IDirectSound_c *lpThis, void * hwnd, uint32_t dwLevel)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSound_SetCooperativeLevel: 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%x - ", (uintptr_t)lpThis, (uintptr_t)hwnd, dwLevel);
#endif

    (void)hwnd; /* it only tells which window has the focus, and sound here does not follow it */
    if (lpThis == NULL)
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    /* The primary buffer cannot be written directly: the program is told so
     * and falls back to a level that lets it play through secondary buffers. */
#ifdef GAME_DSOUND_HARDWARE
    /* a sound card's driver lets the program write the primary buffer itself */
    lpThis->write_primary = (dwLevel == DSSCL_WRITEPRIMARY) ? 1 : 0;
    if (dwLevel == DSSCL_WRITEPRIMARY)
    {
        return DS_OK;
    }
#endif
    if (dwLevel == DSSCL_WRITEPRIMARY)
    {
#ifdef DEBUG_DSOUND
        eprintf("unsupported\n");
#endif
        return DSERR_UNSUPPORTED;
    }

    if ((dwLevel != DSSCL_NORMAL) && (dwLevel != DSSCL_EXCLUSIVE) && (dwLevel != DSSCL_PRIORITY))
    {
        eprintf("Unsupported method: %s (level %u)\n", "IDirectSound_SetCooperativeLevel", dwLevel);
        exit(1);
    }

#ifdef DEBUG_DSOUND
    eprintf("OK\n");
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSound_Compact_c(struct IDirectSound_c */*lpThis*/)
{
    eprintf("Unsupported method: %s\n", "IDirectSound_Compact");
    exit(1);
}

uint32_t CCALL IDirectSound_GetSpeakerConfig_c(struct IDirectSound_c */*lpThis*/, uint32_t * /*pdwSpeakerConfig*/)
{
    eprintf("Unsupported method: %s\n", "IDirectSound_GetSpeakerConfig");
    exit(1);
}

uint32_t CCALL IDirectSound_SetSpeakerConfig_c(struct IDirectSound_c *lpThis, uint32_t /*dwSpeakerConfig*/)
{
    /* the output is what SDL opened, whatever the speakers are said to be */
    return (lpThis != NULL) ? DS_OK : DSERR_INVALIDPARAM;
}

/* an object of CoCreateInstance is initialized by its creator: the default device, the
 * one there is (the object is the same as DirectSoundCreate's) */
uint32_t CCALL IDirectSound_Initialize_c(struct IDirectSound_c *lpThis, const void *pcGuidDevice)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSound_Initialize: 0x%" PRIxPTR ", 0x%" PRIxPTR "\n", (uintptr_t)lpThis, (uintptr_t)pcGuidDevice);
#else
    (void)lpThis; (void)pcGuidDevice;
#endif
    return DS_OK;
}


uint32_t CCALL IDirectSoundBuffer_QueryInterface_c(struct IDirectSoundBuffer_c *lpThis, void * riid, PTR32(void)* ppvObj)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_QueryInterface: 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR "\n", (uintptr_t)lpThis, (uintptr_t)riid, (uintptr_t)ppvObj);
#endif

    if (ppvObj == NULL) return E_POINTER;
    return QueryInterface3D(lpThis, riid, ppvObj);
}

uint32_t CCALL IDirectSoundBuffer_AddRef_c(struct IDirectSoundBuffer_c *lpThis)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_AddRef: 0x%" PRIxPTR " - ", (uintptr_t)lpThis);
#endif

    if (lpThis != NULL)
    {
        lpThis->RefCount++;
#ifdef DEBUG_DSOUND
        eprintf("%i\n", lpThis->RefCount);
#endif
        return lpThis->RefCount;
    }

#ifdef DEBUG_DSOUND
    eprintf("%i\n", 0);
#endif

    return 0;
}

static void StopPrimaryBuffer(struct IDirectSoundBuffer_c *lpThis)
{
    struct IDirectSoundBuffer_c *current, *next;

    if (lpThis->status == SDL_AUDIO_PLAYING)
    {
        Game_AudioSourceLock(lpThis->source);
        Game_AudioSourcePause(lpThis->source, 1);
        Game_AudioSourceUnlock(lpThis->source);
        lpThis->status = SDL_AUDIO_STOPPED;
    }

    Game_AudioSourceClose(lpThis->source);
    lpThis->source = NULL;

    current = lpThis->first;
    while (current != NULL)
    {
        next = current->next;

        current->next = NULL;
        current->prev = NULL;
        current->status = SDL_AUDIO_PAUSED;

        current = next;
    };

    lpThis->first = NULL;
    lpThis->num_channels = 0;
}

uint32_t CCALL IDirectSoundBuffer_Release_c(struct IDirectSoundBuffer_c *lpThis)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_Release: 0x%" PRIxPTR " - ", (uintptr_t)lpThis);
#endif

    if (lpThis == NULL)
    {
#ifdef DEBUG_DSOUND
        eprintf("%i\n", 0);
#endif
        return 0;
    }

    lpThis->RefCount--;
#ifdef DEBUG_DSOUND
    eprintf("%i\n", lpThis->RefCount);
#endif
    if (lpThis->RefCount == 0)
    {
        if (lpThis->primary)
        {
#ifdef GAME_DSOUND_HARDWARE
            if (lpThis->written != NULL)
            {
                IDirectSoundBuffer_Release_c(lpThis->written);
                lpThis->written = NULL;
            }
#endif
            StopPrimaryBuffer(lpThis);
            if (device_primary == lpThis) device_primary = NULL;
            if (lpThis->DirectSound->PrimaryBuffer == lpThis) lpThis->DirectSound->PrimaryBuffer = NULL;

            if (lpThis->conv_data != NULL)
            {
                free(lpThis->conv_data);
                lpThis->conv_data = NULL;
            }
            if (lpThis->accum_data != NULL)
            {
                free(lpThis->accum_data);
                lpThis->accum_data = NULL;
            }
        }
        else
        {
            if (lpThis->status == SDL_AUDIO_PLAYING)
            {
                struct IDirectSoundBuffer_c *PrimaryBuffer;

                PrimaryBuffer = mixer_of(lpThis->DirectSound);

                Game_AudioSourceLock(PrimaryBuffer->source);

                remove_from_list(PrimaryBuffer, lpThis, 1);

                Game_AudioSourceUnlock(PrimaryBuffer->source);
            }

            if (lpThis->data != NULL)
            {
                x86_free(lpThis->data);
                lpThis->data = NULL;
            }
            if (lpThis->resample_buffer != NULL)
            {
                free(lpThis->resample_buffer);
                lpThis->resample_buffer = NULL;
            }
        }
        x86_free(lpThis);
        return 0;
    }
    return lpThis->RefCount;
}

uint32_t CCALL IDirectSoundBuffer_GetCaps_c(struct IDirectSoundBuffer_c *lpThis, void * pDSBufferCaps)
{
    uint32_t *caps = (uint32_t *)pDSBufferCaps;   /* DSBCAPS: size, flags, bytes, transfer rate, cpu overhead */

    if ((lpThis == NULL) || (caps == NULL) || (caps[0] < 20)) return DSERR_INVALIDPARAM;

    caps[1] = DSBCAPS_LOCSOFTWARE | DSBCAPS_CTRLFREQUENCY | DSBCAPS_CTRLPAN | DSBCAPS_CTRLVOLUME;
    if (lpThis->primary) caps[1] |= DSBCAPS_PRIMARYBUFFER;
    WRITTEN_OR_SELF(lpThis);
    caps[2] = lpThis->primary ? 0 : (uint32_t)lpThis->size;
    caps[3] = 0;
    caps[4] = 0;
    return DS_OK;
}

/* The write cursor: where the program may write from.  By default the end of what it
 * has written, the buffer being a queue the mixer plays on to that end.  With
 * GAME_DSOUND_HARDWARE it is the hardware's: the play cursor and the
 * part of the buffer the next mix takes (the hardware has it already), whatever
 * the program wrote; a game that writes from there to a little way ahead
 * otherwise writes on from its own end of the data, ever further ahead. */
static uint32_t write_cursor(const struct IDirectSoundBuffer_c *lpThis)
{
#ifdef GAME_DSOUND_HARDWARE
    const struct IDirectSoundBuffer_c *primary = mixer_of(lpThis->DirectSound);
    uint64_t ahead = 0;

    if ((primary != NULL) && (primary->freq > 0))
    {
        ahead = (((uint64_t)primary->mix_samples * (uint32_t)lpThis->freq + (uint32_t)primary->freq - 1) / (uint32_t)primary->freq) << lpThis->sample_size_shift;
    }
    return (uint32_t)((lpThis->read_offset + ahead) % lpThis->size);
#else
    return lpThis->write_offset;
#endif
}

uint32_t CCALL IDirectSoundBuffer_GetCurrentPosition_c(struct IDirectSoundBuffer_c *lpThis, uint32_t * pdwCurrentPlayCursor, uint32_t * pdwCurrentWriteCursor)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_GetCurrentPosition: 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR " - ", (uintptr_t) lpThis, (uintptr_t) pdwCurrentPlayCursor, (uintptr_t) pdwCurrentWriteCursor);
#endif

    WRITTEN_OR_SELF(lpThis);

    if (lpThis == NULL)
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (lpThis->primary)
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (pdwCurrentPlayCursor != NULL)
    {
#ifdef GAME_DSOUND_CURSOR_BEHIND_MS
        /* a game that keeps its own mix a fixed way ahead of the play cursor
         * writes that much closer to what is really playing */
        *pdwCurrentPlayCursor = (lpThis->read_offset + lpThis->size - (((uint32_t)lpThis->freq * GAME_DSOUND_CURSOR_BEHIND_MS / 1000) << lpThis->sample_size_shift)) % lpThis->size;
#else
        *pdwCurrentPlayCursor = lpThis->read_offset;
#endif
    }

    if (pdwCurrentWriteCursor != NULL)
    {
        *pdwCurrentWriteCursor = write_cursor(lpThis);
    }

#ifdef DEBUG_DSOUND
    eprintf("OK - %i, %i\n", lpThis->read_offset, lpThis->write_offset);
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_GetFormat_c(struct IDirectSoundBuffer_c */*lpThis*/, void * /*pwfxFormat*/, uint32_t /*dwSizeAllocated*/, uint32_t * /*pdwSizeWritten*/)
{
    eprintf("Unsupported method: %s\n", "IDirectSoundBuffer_GetFormat");
    exit(1);
}

uint32_t CCALL IDirectSoundBuffer_GetVolume_c(struct IDirectSoundBuffer_c *lpThis, int32_t * plVolume)
{
    if ((lpThis == NULL) || (plVolume == NULL)) return DSERR_INVALIDPARAM;

    *plVolume = lpThis->attenuation;
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_GetPan_c(struct IDirectSoundBuffer_c *lpThis, int32_t * plPan)
{
    if ((lpThis == NULL) || (plPan == NULL)) return DSERR_INVALIDPARAM;

    *plPan = lpThis->pan;
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_GetFrequency_c(struct IDirectSoundBuffer_c *lpThis, uint32_t * pdwFrequency)
{
    if ((lpThis == NULL) || (pdwFrequency == NULL)) return DSERR_INVALIDPARAM;

    *pdwFrequency = (uint32_t)lpThis->base_freq;
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_GetStatus_c(struct IDirectSoundBuffer_c *lpThis, uint32_t * pdwStatus)
{
    if ((lpThis == NULL) || (pdwStatus == NULL)) return DSERR_INVALIDPARAM;

    // DSBSTATUS_PLAYING 1, DSBSTATUS_LOOPING 4
    *pdwStatus = 0;
    if (lpThis->status == SDL_AUDIO_PLAYING)
    {
        *pdwStatus = 1 | (lpThis->looping ? 4 : 0);
    }
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_Initialize_c(struct IDirectSoundBuffer_c */*lpThis*/, struct IDirectSound_c * /*pDirectSound*/, const void * /*pcDSBufferDesc*/)
{
    eprintf("Unsupported method: %s\n", "IDirectSoundBuffer_Initialize");
    exit(1);
}

uint32_t CCALL IDirectSoundBuffer_Lock_c(struct IDirectSoundBuffer_c *lpThis, uint32_t dwOffset, uint32_t dwBytes, PTR32(void)* ppvAudioPtr1, uint32_t * pdwAudioBytes1, PTR32(void)* ppvAudioPtr2, uint32_t * pdwAudioBytes2, uint32_t dwFlags)
{
    uint32_t locked_size;
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_Lock: 0x%" PRIxPTR ", %i, %i, 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%" PRIxPTR ", 0x%x - ", (uintptr_t) lpThis, dwOffset, dwBytes, (uintptr_t) ppvAudioPtr1, (uintptr_t) pdwAudioBytes1, (uintptr_t) ppvAudioPtr2, (uintptr_t) pdwAudioBytes2, dwFlags);
#endif

    WRITTEN_OR_SELF(lpThis);

    if ((lpThis == NULL) || (ppvAudioPtr1 == NULL) || (pdwAudioBytes1 == NULL))
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (dwFlags & DSBLOCK_FROMWRITECURSOR)
    {
        dwOffset = write_cursor(lpThis);
    }
    if (dwFlags & DSBLOCK_ENTIREBUFFER)
    {
        dwBytes = lpThis->size;
    }

    if (lpThis->primary || (dwOffset >= lpThis->size) || (dwBytes > lpThis->size))
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    *ppvAudioPtr1 = &(lpThis->data[dwOffset]);

    locked_size = lpThis->size - dwOffset;

    if (locked_size >= dwBytes)
    {
        *pdwAudioBytes1 = dwBytes;

        if (ppvAudioPtr2 != NULL)
        {
            *ppvAudioPtr2 = NULL;
        }
        if (pdwAudioBytes2 != NULL)
        {
            *pdwAudioBytes2 = 0;
        }
    }
    else
    {
        *pdwAudioBytes1 = locked_size;
        if (ppvAudioPtr2 != NULL)
        {
            *ppvAudioPtr2 = &(lpThis->data[0]);
            if (pdwAudioBytes2 != NULL)
            {
                *pdwAudioBytes2 = dwBytes - locked_size;
            }
        }
        else
        {
            if (pdwAudioBytes2 != NULL)
            {
                *pdwAudioBytes2 = 0;
            }
        }
    }

#ifdef DEBUG_DSOUND
        eprintf("OK\n");
#endif
        return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_Play_c(struct IDirectSoundBuffer_c *lpThis, uint32_t dwReserved1, uint32_t dwReserved2, uint32_t dwFlags)
{
    struct IDirectSoundBuffer_c *PrimaryBuffer;

#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_Play: 0x%" PRIxPTR ", 0x%x, 0x%x, 0x%x - ", (uintptr_t) lpThis, dwReserved1, dwReserved2, dwFlags);
#endif

    if ((lpThis == NULL) || (dwReserved1 != 0) || (dwReserved2 != 0))
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (lpThis->primary)
    {
        if (dwFlags != DSBPLAY_LOOPING)
        {
#ifdef DEBUG_DSOUND
            eprintf("error\n");
#endif
            return DSERR_INVALIDPARAM;
        }

        lpThis->status = SDL_AUDIO_PLAYING;
        lpThis->looping = 1;
        Game_AudioSourcePause(lpThis->source, 0);
#ifdef GAME_DSOUND_HARDWARE
        if (primary_written(lpThis) != NULL)
        {
            IDirectSoundBuffer_Play_c(lpThis->written, 0, 0, DSBPLAY_LOOPING);
        }
#endif

#ifdef DEBUG_DSOUND
        eprintf("OK\n");
#endif
        return DS_OK;
    }

    Update3D(lpThis);

    PrimaryBuffer = mixer_of(lpThis->DirectSound);

    Game_AudioSourceLock(PrimaryBuffer->source);

    lpThis->looping = (dwFlags & DSBPLAY_LOOPING)?1:0;
    if (lpThis->status != SDL_AUDIO_PLAYING)
    {
        struct IDirectSoundBuffer_c *first, *last;

        lpThis->status = SDL_AUDIO_PLAYING;
        forget_converted(lpThis);

        if (PrimaryBuffer->num_channels == 0)
        {
            PrimaryBuffer->num_channels = 1;
            PrimaryBuffer->first = lpThis;
            lpThis->next = lpThis;
            lpThis->prev = lpThis;
        }
        else
        {
            first = PrimaryBuffer->first;
            last = first->prev;
            last->next = lpThis;
            lpThis->prev = last;
            lpThis->next = first;
            first->prev = lpThis;
            PrimaryBuffer->num_channels++;
        }
    }

    Game_AudioSourceUnlock(PrimaryBuffer->source);

    /* DirectSound mixes into the primary buffer as soon as a secondary one plays;
     * only DSSCL_WRITEPRIMARY needs Play on the primary itself, and a program
     * that never calls it (the game) would otherwise stay silent. */
    if (PrimaryBuffer->status != SDL_AUDIO_PLAYING)
    {
        PrimaryBuffer->status = SDL_AUDIO_PLAYING;
        Game_AudioSourcePause(PrimaryBuffer->source, 0);
    }

#ifdef DEBUG_DSOUND
    eprintf("OK\n");
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_SetCurrentPosition_c(struct IDirectSoundBuffer_c *lpThis, uint32_t dwNewPosition)
{
    if ((lpThis == NULL) || lpThis->primary || (dwNewPosition >= lpThis->size)) return DSERR_INVALIDPARAM;

    if (lpThis->status == SDL_AUDIO_PLAYING)
    {
        Game_AudioSourceLock(mixer_of(lpThis->DirectSound)->source);
        if (lpThis->read_offset != dwNewPosition) forget_converted(lpThis);
        lpThis->read_offset = dwNewPosition;
        Game_AudioSourceUnlock(mixer_of(lpThis->DirectSound)->source);
    }
    else
    {
        if (lpThis->read_offset != dwNewPosition) forget_converted(lpThis);
        lpThis->read_offset = dwNewPosition;
    }
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_SetFormat_c(struct IDirectSoundBuffer_c *lpThis, const struct twaveformatex * pcfxFormat)
{
    SDL_AudioSpec desired, obtained;

#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_SetFormat: 0x%" PRIxPTR ", 0x%" PRIxPTR " - ", (uintptr_t) lpThis, (uintptr_t) pcfxFormat);
#endif

    if ((lpThis == NULL) || (pcfxFormat == NULL))
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (!lpThis->primary)
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

#ifdef DEBUG_DSOUND
    eprintf("%i, %i, %i, %i - ", pcfxFormat->wFormatTag, pcfxFormat->nChannels, pcfxFormat->nSamplesPerSec, pcfxFormat->wBitsPerSample);
#endif

    if ((pcfxFormat->wFormatTag != WAVE_FORMAT_PCM) ||
        ((pcfxFormat->nChannels != 1) && (pcfxFormat->nChannels != 2)) ||
        (pcfxFormat->nSamplesPerSec < 11025) ||
        (pcfxFormat->nSamplesPerSec > 384000) ||
        ((pcfxFormat->wBitsPerSample != 8) && (pcfxFormat->wBitsPerSample != 16))
       )
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    desired.freq = pcfxFormat->nSamplesPerSec;
    desired.format = (pcfxFormat->wBitsPerSample == 16)?AUDIO_S16LSB:AUDIO_U8;
    desired.channels = (Uint8)pcfxFormat->nChannels;

    if ((desired.freq == 22050) && (Audio_ResamplingQuality > 0))
    {
        desired.freq = 44100;
    }
    if (Audio_SampleRate)
    {
        desired.freq = Audio_SampleRate;
    }

    if ((desired.freq == lpThis->freq) &&
        (desired.format == lpThis->format) &&
        (desired.channels == lpThis->channels))
    {
#ifdef DEBUG_DSOUND
        eprintf("OK\n");
#endif
        return DS_OK;
    }

    desired.samples = (Audio_BufferSize) ? (((Audio_BufferSize + 127) >> 7) << 7) : (256 * (desired.freq / 11025));
    desired.callback = &fill_audio;
    desired.userdata = lpThis;

#ifdef GAME_DSOUND_HARDWARE
    /* the memory the program writes has the old format: a new one at its next use */
    if (lpThis->written != NULL)
    {
        IDirectSoundBuffer_Release_c(lpThis->written);
        lpThis->written = NULL;
    }
#endif

    if (lpThis->status == SDL_AUDIO_PLAYING)
    {
        Game_AudioSourceLock(lpThis->source);
        Game_AudioSourcePause(lpThis->source, 1);
        Game_AudioSourceUnlock(lpThis->source);
    }

    Game_AudioSourceClose(lpThis->source);
    lpThis->source = NULL;

    if (lpThis->conv_data != NULL)
    {
        free(lpThis->conv_data);
        lpThis->conv_data = NULL;
    }
    if (lpThis->accum_data != NULL)
    {
        free(lpThis->accum_data);
        lpThis->accum_data = NULL;
    }

    lpThis->source = Game_AudioSourceOpen(&desired, &obtained, SDL_AUDIO_ALLOW_ANY_CHANGE);
    if (lpThis->source == NULL)
    {
        lpThis->status = SDL_AUDIO_STOPPED;
#ifdef DEBUG_DSOUND
        eprintf("SDL error\n");
#endif
        return DSERR_BADFORMAT;
    }

    if ((obtained.channels > 2) || ((obtained.size / (obtained.samples * obtained.channels)) > 2))
    {
        Game_AudioSourceClose(lpThis->source);

        lpThis->source = Game_AudioSourceOpen(&desired, &obtained, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE
            #ifdef SDL_AUDIO_ALLOW_SAMPLES_CHANGE
                | SDL_AUDIO_ALLOW_SAMPLES_CHANGE
            #endif
        );
        if (lpThis->source == NULL)
        {
            lpThis->status = SDL_AUDIO_STOPPED;
#ifdef DEBUG_DSOUND
            eprintf("SDL error\n");
#endif
            return DSERR_BADFORMAT;
        }
    }

    lpThis->freq = obtained.freq;
    lpThis->format = obtained.format;
    lpThis->channels = obtained.channels;
    lpThis->silence = obtained.silence;

    RecalculateConvFormat(lpThis);

    lpThis->mix_samples = obtained.samples;
    lpThis->conv_data = (int16_t *) malloc(obtained.samples * 2 * sizeof(int16_t));
    lpThis->accum_data = (int32_t *) malloc(obtained.samples * 2 * sizeof(int32_t));
    if ((lpThis->conv_data == NULL) || (lpThis->accum_data == NULL))
    {
        if (lpThis->conv_data != NULL)
        {
            free(lpThis->conv_data);
            lpThis->conv_data = NULL;
        }
        if (lpThis->accum_data != NULL)
        {
            free(lpThis->accum_data);
            lpThis->accum_data = NULL;
        }
        Game_AudioSourceClose(lpThis->source);
        lpThis->source = NULL;

#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_OUTOFMEMORY;
    }

    if (lpThis->status == SDL_AUDIO_PLAYING)
    {
        Game_AudioSourcePause(lpThis->source, 0);
    }

#ifdef DEBUG_DSOUND
    eprintf("OK\n");
#endif
    return DS_OK;
}

static void RecalculateVolume(struct IDirectSoundBuffer_c *lpThis)
{
    int left_attenuation, right_attenuation, left_volume, right_volume;

    int pan = lpThis->pan + lpThis->Iface3D.pan;

    left_attenuation = right_attenuation = lpThis->attenuation + lpThis->Iface3D.attenuation;
    if (pan > 0)
    {
        left_attenuation -= pan;
    }
    else if (pan < 0)
    {
        right_attenuation += pan;
    }

    left_volume = (int) (powf(2.0f, left_attenuation / 600.0f) * 65536.0f);
    right_volume = (int) (powf(2.0f, right_attenuation / 600.0f) * 65536.0f);

    lpThis->left_volume = left_volume;
    lpThis->right_volume = right_volume;
}

uint32_t CCALL IDirectSoundBuffer_SetVolume_c(struct IDirectSoundBuffer_c *lpThis, int32_t lVolume)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_SetVolume: 0x%" PRIxPTR ", %i - ", (uintptr_t) lpThis, lVolume);
#endif

    if ((lpThis == NULL) || (lVolume > 0) || (lVolume < -10000))
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (lpThis->attenuation != lVolume)
    {
        lpThis->attenuation = lVolume;
        RecalculateVolume(lpThis);
    }

#ifdef DEBUG_DSOUND
    eprintf("OK\n");
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_SetPan_c(struct IDirectSoundBuffer_c *lpThis, int32_t lPan)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_SetPan: 0x%" PRIxPTR ", %i - ", (uintptr_t) lpThis, lPan);
#endif

    if ((lpThis == NULL) || (lPan > 10000) || (lPan < -10000))
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (lpThis->pan != lPan)
    {
        lpThis->pan = lPan;
        RecalculateVolume(lpThis);
    }

#ifdef DEBUG_DSOUND
    eprintf("OK\n");
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_SetFrequency_c(struct IDirectSoundBuffer_c *lpThis, uint32_t dwFrequency)
{
    if ((lpThis == NULL) || lpThis->primary) return DSERR_INVALIDPARAM;
    if (dwFrequency == 0) return DS_OK; // DSBFREQUENCY_ORIGINAL: the buffer keeps its own rate
    if ((dwFrequency < 100) || (dwFrequency > 200000)) return DSERR_INVALIDPARAM;

    if (lpThis->status == SDL_AUDIO_PLAYING)
    {
        Game_AudioSourceLock(mixer_of(lpThis->DirectSound)->source);
        lpThis->freq = lpThis->base_freq = (int)dwFrequency;
        lpThis->resample_freq = 0;
        Game_AudioSourceUnlock(mixer_of(lpThis->DirectSound)->source);
    }
    else
    {
        lpThis->freq = lpThis->base_freq = (int)dwFrequency;
        lpThis->resample_freq = 0;
    }
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_Stop_c(struct IDirectSoundBuffer_c *lpThis)
{
    struct IDirectSoundBuffer_c *PrimaryBuffer;

#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_Stop: 0x%" PRIxPTR " - ", (uintptr_t) lpThis);
#endif

    if (lpThis == NULL)
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (lpThis->primary)
    {
        Game_AudioSourceLock(lpThis->source);
        Game_AudioSourcePause(lpThis->source, 1);
        Game_AudioSourceUnlock(lpThis->source);
        lpThis->status = SDL_AUDIO_PAUSED;
#ifdef GAME_DSOUND_HARDWARE
        if (lpThis->written != NULL)
        {
            IDirectSoundBuffer_Stop_c(lpThis->written);
        }
#endif

#ifdef DEBUG_DSOUND
        eprintf("OK\n");
#endif
        return DS_OK;
    }

    PrimaryBuffer = mixer_of(lpThis->DirectSound);

    Game_AudioSourceLock(PrimaryBuffer->source);

    if (lpThis->status == SDL_AUDIO_PLAYING)
    {
        remove_from_list(PrimaryBuffer, lpThis, 0);
    }

    Game_AudioSourceUnlock(PrimaryBuffer->source);

#ifdef DEBUG_DSOUND
    eprintf("OK\n");
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_Unlock_c(struct IDirectSoundBuffer_c *lpThis, void * pvAudioPtr1, uint32_t dwAudioBytes1, void * pvAudioPtr2, uint32_t dwAudioBytes2)
{
#ifdef DEBUG_DSOUND
    eprintf("IDirectSoundBuffer_Unlock: 0x%" PRIxPTR ", 0x%" PRIxPTR ", %i, 0x%" PRIxPTR ", %i - ", (uintptr_t) lpThis, (uintptr_t) pvAudioPtr1, dwAudioBytes1, (uintptr_t) pvAudioPtr2, dwAudioBytes2);
#endif

    WRITTEN_OR_SELF(lpThis);

    if (lpThis == NULL)
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    if (lpThis->primary || (dwAudioBytes1 > lpThis->size) || (dwAudioBytes2 > lpThis->size))
    {
#ifdef DEBUG_DSOUND
        eprintf("error\n");
#endif
        return DSERR_INVALIDPARAM;
    }

    /* the end of what was written, the end of the data the mixer plays: a
     * program may lock at offsets of its own, not at the end of what it wrote
     * last (with a gap, or from a position of its own), so a region that ends
     * past that end moves it there; one inside the data not played yet (the
     * program writes it anew) leaves it */
    if ((pvAudioPtr1 != NULL) && (dwAudioBytes1 != 0) &&
        ((uint8_t *)pvAudioPtr1 >= lpThis->data) && ((uint8_t *)pvAudioPtr1 < lpThis->data + lpThis->size))
    {
        uint32_t size = lpThis->size;
        uint32_t start = (uint32_t)((uint8_t *)pvAudioPtr1 - lpThis->data);
        uint32_t bytes = dwAudioBytes1 + ((pvAudioPtr2 != NULL) ? dwAudioBytes2 : 0);
        uint32_t pending = (lpThis->write_offset + size - lpThis->read_offset) % size;
        uint32_t end = (start + size - lpThis->read_offset) % size + bytes;

        if (bytes > size) bytes = size;
        if (end > pending) lpThis->write_offset = (start + bytes) % size;
    }

#ifdef DEBUG_DSOUND
    eprintf("OK\n");
#endif
    return DS_OK;
}

uint32_t CCALL IDirectSoundBuffer_Restore_c(struct IDirectSoundBuffer_c *lpThis)
{
    (void)lpThis;
    return DS_OK;
}


/* DirectSound 3D, in software: the distance sets the volume, the side sets the pan and
 * the velocities set the Doppler shift. Sound cones are accepted and left out. */

#define DS3D_IMMEDIATE          0
#define DS3DMODE_HEADRELATIVE   1
#define DS3DMODE_DISABLE        2

/* how far a sound at the very side of the listener is turned down in the other ear */
#define DS3D_MAX_PAN            1500.0f

/* metres per second; the shift stays within an octave */
#define DS3D_SPEED_OF_SOUND     343.0f
#define DS3D_MAX_SHIFT          2.0f

typedef struct PACKED _ds3dlistener {
    uint32_t dwSize;
    float vPosition[3], vVelocity[3], vOrientFront[3], vOrientTop[3];
    float flDistanceFactor, flRolloffFactor, flDopplerFactor;
} ds3dlistener;

typedef struct PACKED _ds3dbuffer {
    uint32_t dwSize;
    float vPosition[3], vVelocity[3];
    uint32_t dwInsideConeAngle, dwOutsideConeAngle;
    float vConeOrientation[3];
    int32_t lConeOutsideVolume;
    float flMinDistance, flMaxDistance;
    uint32_t dwMode;
} ds3dbuffer;

static const uint8_t IID_IDirectSound3DListener_bytes[16] = { 0x84, 0xfa, 0x9a, 0x27, 0x81, 0x49, 0xce, 0x11, 0xa5, 0x21, 0x00, 0x20, 0xaf, 0x0b, 0xe5, 0x60 };
static const uint8_t IID_IDirectSound3DBuffer_bytes[16] = { 0x86, 0xfa, 0x9a, 0x27, 0x81, 0x49, 0xce, 0x11, 0xa5, 0x21, 0x00, 0x20, 0xaf, 0x0b, 0xe5, 0x60 };

static float GuestFloat(uint32_t value)
{
    float result;

    memcpy(&result, &value, sizeof(result));
    return result;
}

static void Init3D(struct IDirectSoundBuffer_c *lpThis, uint32_t dwFlags)
{
    struct IDirectSound3D_c *iface = &(lpThis->Iface3D);

    iface->lpVtbl = (dwFlags & DSBCAPS_PRIMARYBUFFER) ? &IDirectSound3DListenerVtbl_asm2c : &IDirectSound3DBufferVtbl_asm2c;
    iface->owner = lpThis;
    iface->available = (dwFlags & DSBCAPS_CTRL3D) ? 1 : 0;
    iface->mode = 0;
    iface->position[0] = iface->position[1] = iface->position[2] = 0.0f;
    iface->velocity[0] = iface->velocity[1] = iface->velocity[2] = 0.0f;
    iface->min_distance = 1.0f;
    iface->max_distance = 1000000000.0f;
    iface->attenuation = 0;
    iface->pan = 0;
    lpThis->base_freq = lpThis->freq;
}

/* A shift under 0.5 % cannot be heard, and each change makes the mixer set up its resampler again. */
static void SetDopplerShift(struct IDirectSoundBuffer_c *lpThis, float shift)
{
    int freq = (int)(lpThis->base_freq * shift);

    if (freq != lpThis->base_freq)
    {
        int difference = abs(freq - lpThis->freq);

        if (difference * 200 < lpThis->base_freq) return;
    }
    if (freq == lpThis->freq) return;

    Game_AudioSourceLock(mixer_of(lpThis->DirectSound)->source);
    lpThis->freq = freq;
    lpThis->resample_freq = 0;
    Game_AudioSourceUnlock(mixer_of(lpThis->DirectSound)->source);
}

static float DopplerSpeed(const float *velocity, const float *relative, float distance, float factor)
{
    float speed = factor * (velocity[0] * relative[0] + velocity[1] * relative[1] + velocity[2] * relative[2]) / distance;

    if (speed > DS3D_SPEED_OF_SOUND / 2.0f) return DS3D_SPEED_OF_SOUND / 2.0f;
    if (speed < -DS3D_SPEED_OF_SOUND / 2.0f) return -DS3D_SPEED_OF_SOUND / 2.0f;
    return speed;
}

static void Update3D(struct IDirectSoundBuffer_c *lpThis)
{
    struct IDirectSound3D_c *iface = &(lpThis->Iface3D);
    struct IDirectSound_c *ds = mixer_of(lpThis->DirectSound)->DirectSound;   /* the device's listener */
    float relative[3], right[3], distance, right_length, clamped, gain, shift;
    int i;

    if (lpThis->primary || !iface->available) return;

    if (iface->mode == DS3DMODE_DISABLE)
    {
        iface->attenuation = 0;
        iface->pan = 0;
        RecalculateVolume(lpThis);
        SetDopplerShift(lpThis, 1.0f);
        return;
    }

    for (i = 0; i < 3; i++)
    {
        relative[i] = iface->position[i];
        if (iface->mode != DS3DMODE_HEADRELATIVE) relative[i] -= ds->listener_position[i];
    }
    distance = sqrtf(relative[0] * relative[0] + relative[1] * relative[1] + relative[2] * relative[2]);

    clamped = distance;
    if (clamped > iface->max_distance) clamped = iface->max_distance;
    if (clamped < iface->min_distance) clamped = iface->min_distance;
    gain = iface->min_distance / (iface->min_distance + ds->rolloff_factor * (clamped - iface->min_distance));
    iface->attenuation = (gain > 0.00001f) ? (int32_t)(2000.0f * log10f(gain)) : -10000;

    /* left-handed: top x front points to the right */
    right[0] = ds->listener_top[1] * ds->listener_front[2] - ds->listener_top[2] * ds->listener_front[1];
    right[1] = ds->listener_top[2] * ds->listener_front[0] - ds->listener_top[0] * ds->listener_front[2];
    right[2] = ds->listener_top[0] * ds->listener_front[1] - ds->listener_top[1] * ds->listener_front[0];
    right_length = sqrtf(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    if ((distance > 0.0f) && (right_length > 0.0f))
    {
        iface->pan = (int32_t)(DS3D_MAX_PAN * (relative[0] * right[0] + relative[1] * right[1] + relative[2] * right[2]) / (distance * right_length));
    }
    else
    {
        iface->pan = 0;
    }

    RecalculateVolume(lpThis);

    /* positive: the listener moves to the sound, the sound moves away from the listener */
    shift = 1.0f;
    if ((distance > 0.0f) && (ds->doppler_factor > 0.0f))
    {
        float factor = ds->doppler_factor * ds->distance_factor;
        float listener_speed = (iface->mode == DS3DMODE_HEADRELATIVE) ? 0.0f : DopplerSpeed(ds->listener_velocity, relative, distance, factor);

        shift = (DS3D_SPEED_OF_SOUND + listener_speed) / (DS3D_SPEED_OF_SOUND + DopplerSpeed(iface->velocity, relative, distance, factor));
        if (shift > DS3D_MAX_SHIFT) shift = DS3D_MAX_SHIFT;
        if (shift < 1.0f / DS3D_MAX_SHIFT) shift = 1.0f / DS3D_MAX_SHIFT;
    }
    SetDopplerShift(lpThis, shift);
}

static uint32_t QueryInterface3D(struct IDirectSoundBuffer_c *lpThis, const void *riid, PTR32(void)* ppvObj)
{
    if ((lpThis == NULL) || (riid == NULL) || !lpThis->Iface3D.available) return E_NOINTERFACE;
    if (memcmp(riid, lpThis->primary ? IID_IDirectSound3DListener_bytes : IID_IDirectSound3DBuffer_bytes, 16) != 0) return E_NOINTERFACE;

    lpThis->RefCount++;
    *ppvObj = &(lpThis->Iface3D);
    return DS_OK;
}

uint32_t CCALL IDirectSound3D_QueryInterface_c(struct IDirectSound3D_c *lpThis, void * riid, PTR32(void)* ppvObj)
{
    if (ppvObj == NULL) return E_POINTER;
    return QueryInterface3D((lpThis != NULL) ? lpThis->owner : NULL, riid, ppvObj);
}

uint32_t CCALL IDirectSound3D_AddRef_c(struct IDirectSound3D_c *lpThis)
{
    return IDirectSoundBuffer_AddRef_c((lpThis != NULL) ? lpThis->owner : NULL);
}

uint32_t CCALL IDirectSound3D_Release_c(struct IDirectSound3D_c *lpThis)
{
    return IDirectSoundBuffer_Release_c((lpThis != NULL) ? lpThis->owner : NULL);
}

uint32_t CCALL IDirectSound3D_Ignored_c(void)
{
    return DS_OK;
}

uint32_t CCALL IDirectSound3D_Unsupported_c(void)
{
    return DSERR_UNSUPPORTED;
}

uint32_t CCALL IDirectSound3DListener_CommitDeferredSettings_c(struct IDirectSound3D_c *lpThis)
{
    struct IDirectSoundBuffer_c *PrimaryBuffer, *current;
    unsigned int index;

    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    PrimaryBuffer = lpThis->owner;

    Game_AudioSourceLock(PrimaryBuffer->source);
    current = PrimaryBuffer->first;
    for (index = 0; index < PrimaryBuffer->num_channels; index++)
    {
        Update3D(current);
        current = current->next;
    }
    Game_AudioSourceUnlock(PrimaryBuffer->source);

    return DS_OK;
}

static uint32_t Listener_Applied(struct IDirectSound3D_c *lpThis, uint32_t dwApply)
{
    return (dwApply == DS3D_IMMEDIATE) ? IDirectSound3DListener_CommitDeferredSettings_c(lpThis) : DS_OK;
}

uint32_t CCALL IDirectSound3DListener_SetAllParameters_c(struct IDirectSound3D_c *lpThis, const ds3dlistener * pcListener, uint32_t dwApply)
{
    struct IDirectSound_c *ds;

    if ((lpThis == NULL) || (pcListener == NULL) || (pcListener->dwSize < sizeof(ds3dlistener))) return DSERR_INVALIDPARAM;

    ds = lpThis->owner->DirectSound;
    memcpy(ds->listener_position, pcListener->vPosition, sizeof(ds->listener_position));
    memcpy(ds->listener_velocity, pcListener->vVelocity, sizeof(ds->listener_velocity));
    memcpy(ds->listener_front, pcListener->vOrientFront, sizeof(ds->listener_front));
    memcpy(ds->listener_top, pcListener->vOrientTop, sizeof(ds->listener_top));
    ds->distance_factor = pcListener->flDistanceFactor;
    ds->rolloff_factor = pcListener->flRolloffFactor;
    ds->doppler_factor = pcListener->flDopplerFactor;

    return Listener_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DListener_SetOrientation_c(struct IDirectSound3D_c *lpThis, uint32_t xFront, uint32_t yFront, uint32_t zFront, uint32_t xTop, uint32_t yTop, uint32_t zTop, uint32_t dwApply)
{
    struct IDirectSound_c *ds;

    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    ds = lpThis->owner->DirectSound;
    ds->listener_front[0] = GuestFloat(xFront);
    ds->listener_front[1] = GuestFloat(yFront);
    ds->listener_front[2] = GuestFloat(zFront);
    ds->listener_top[0] = GuestFloat(xTop);
    ds->listener_top[1] = GuestFloat(yTop);
    ds->listener_top[2] = GuestFloat(zTop);

    return Listener_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DListener_SetPosition_c(struct IDirectSound3D_c *lpThis, uint32_t x, uint32_t y, uint32_t z, uint32_t dwApply)
{
    struct IDirectSound_c *ds;

    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    ds = lpThis->owner->DirectSound;
    ds->listener_position[0] = GuestFloat(x);
    ds->listener_position[1] = GuestFloat(y);
    ds->listener_position[2] = GuestFloat(z);

    return Listener_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DListener_SetVelocity_c(struct IDirectSound3D_c *lpThis, uint32_t x, uint32_t y, uint32_t z, uint32_t dwApply)
{
    struct IDirectSound_c *ds;

    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    ds = lpThis->owner->DirectSound;
    ds->listener_velocity[0] = GuestFloat(x);
    ds->listener_velocity[1] = GuestFloat(y);
    ds->listener_velocity[2] = GuestFloat(z);

    return Listener_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DListener_SetDistanceFactor_c(struct IDirectSound3D_c *lpThis, uint32_t flDistanceFactor, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->owner->DirectSound->distance_factor = GuestFloat(flDistanceFactor);

    return Listener_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DListener_SetDopplerFactor_c(struct IDirectSound3D_c *lpThis, uint32_t flDopplerFactor, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->owner->DirectSound->doppler_factor = GuestFloat(flDopplerFactor);

    return Listener_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DListener_SetRolloffFactor_c(struct IDirectSound3D_c *lpThis, uint32_t flRolloffFactor, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->owner->DirectSound->rolloff_factor = GuestFloat(flRolloffFactor);

    return Listener_Applied(lpThis, dwApply);
}

static uint32_t Buffer_Applied(struct IDirectSound3D_c *lpThis, uint32_t dwApply)
{
    if (dwApply == DS3D_IMMEDIATE) Update3D(lpThis->owner);
    return DS_OK;
}

uint32_t CCALL IDirectSound3DBuffer_SetAllParameters_c(struct IDirectSound3D_c *lpThis, const ds3dbuffer * pcDs3dBuffer, uint32_t dwApply)
{
    if ((lpThis == NULL) || (pcDs3dBuffer == NULL) || (pcDs3dBuffer->dwSize < sizeof(ds3dbuffer))) return DSERR_INVALIDPARAM;

    memcpy(lpThis->position, pcDs3dBuffer->vPosition, sizeof(lpThis->position));
    memcpy(lpThis->velocity, pcDs3dBuffer->vVelocity, sizeof(lpThis->velocity));
    lpThis->min_distance = pcDs3dBuffer->flMinDistance;
    lpThis->max_distance = pcDs3dBuffer->flMaxDistance;
    lpThis->mode = pcDs3dBuffer->dwMode;

    return Buffer_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DBuffer_SetMaxDistance_c(struct IDirectSound3D_c *lpThis, uint32_t flMaxDistance, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->max_distance = GuestFloat(flMaxDistance);

    return Buffer_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DBuffer_SetMinDistance_c(struct IDirectSound3D_c *lpThis, uint32_t flMinDistance, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->min_distance = GuestFloat(flMinDistance);

    return Buffer_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DBuffer_SetMode_c(struct IDirectSound3D_c *lpThis, uint32_t dwMode, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->mode = dwMode;

    return Buffer_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DBuffer_SetPosition_c(struct IDirectSound3D_c *lpThis, uint32_t x, uint32_t y, uint32_t z, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->position[0] = GuestFloat(x);
    lpThis->position[1] = GuestFloat(y);
    lpThis->position[2] = GuestFloat(z);

    return Buffer_Applied(lpThis, dwApply);
}

uint32_t CCALL IDirectSound3DBuffer_SetVelocity_c(struct IDirectSound3D_c *lpThis, uint32_t x, uint32_t y, uint32_t z, uint32_t dwApply)
{
    if (lpThis == NULL) return DSERR_INVALIDPARAM;

    lpThis->velocity[0] = GuestFloat(x);
    lpThis->velocity[1] = GuestFloat(y);
    lpThis->velocity[2] = GuestFloat(z);

    return Buffer_Applied(lpThis, dwApply);
}
