/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/
#include <stdio.h>
#include "SDL_internal.h"

#ifdef SDL_AUDIO_DRIVER_PS5

/* PlayStation 5 audio output through sceAudioOut: the system user's main
 * port, 48 kHz, 16-bit stereo, 256-frame grains, the configuration the
 * console-tested homebrew titles use. sceAudioOutOutput blocks until the port
 * takes the grain, so it paces SDL's audio thread; SDL converts whatever the
 * application's streams carry to this format. */

#include "../SDL_sysaudio.h"
#include "../../core/ps5/SDL_ps5.h"

/* thebigs2: voice input (ps5/audioin_stub.c names the imports; the SDK has no library). As in the
 * OpenJam port, tested on the console: the initial user's voice input, 16 kHz mono, 256 frames. */
int sceAudioInOpen(int32_t user, int type, int index, uint32_t frames, uint32_t rate, uint32_t format);
int sceAudioInInput(int handle, void *buffer);
int sceAudioInClose(int handle);

#define PS5MIC_FRAMES 256
#define PS5MIC_RATE 16000
#define PS5AUDIO_GRAIN 256
#define PS5AUDIO_RATE 48000
#define PS5AUDIO_BUFFERS 2

struct SDL_PrivateAudioData
{
    int32_t port;
    Uint8 *rawbuf;
    Uint8 *mixbufs[PS5AUDIO_BUFFERS];
    int next_buffer;
    Sint16 mic[PS5MIC_FRAMES];
    int mic_bytes;  // captured and not yet handed to SDL
    bool mic_error;
};

static int PS5AUDIO_OpenMicPort(bool log)
{
    int32_t user = -1;
    sceUserServiceInitialize(NULL);  // Fails when already initialized, which is fine.
    if (sceUserServiceGetInitialUser(&user) < 0) {
        return -1;
    }
    // Type 0 is the voice chat input; 1, the general one, in case the console refuses it.
    int handle = -1;
    for (int type = 0; type < 2 && handle < 0; ++type) {
        handle = sceAudioInOpen(user, type, 0, PS5MIC_FRAMES, PS5MIC_RATE, 0);
        if (log) {
            SDL_Log("PS5 audio in open type %d: 0x%08x", type, (unsigned)handle);
        }
    }
    return handle;
}

static bool PS5AUDIO_WaitRecordingDevice(SDL_AudioDevice *device)
{
    struct SDL_PrivateAudioData *hidden = device->hidden;
    // Blocks for one block.
    const int result = hidden->port < 0 ? -1 : sceAudioInInput(hidden->port, hidden->mic);
    if (result < 0) {
        // The controller may have been turned off: nothing is captured until the port opens again.
        if (!hidden->mic_error) {
            SDL_Log("PS5 audio input 0x%08x", (unsigned)result);
            hidden->mic_error = true;
        }
        SDL_Delay(500);
        if (hidden->port >= 0) {
            (void)sceAudioInClose(hidden->port);
        }
        hidden->port = PS5AUDIO_OpenMicPort(false);
        hidden->mic_bytes = 0;
    } else {
        hidden->mic_error = false;
        // The samples read; a console that answers 0 for a full block is taken at its word.
        const int frames = result > 0 ? SDL_min(result, PS5MIC_FRAMES) : PS5MIC_FRAMES;
        hidden->mic_bytes = frames * (int)sizeof(Sint16);
    }
    return true;
}

static int PS5AUDIO_RecordDevice(SDL_AudioDevice *device, void *buffer, int buflen)
{
    struct SDL_PrivateAudioData *hidden = device->hidden;
    const int bytes = SDL_min(buflen, hidden->mic_bytes);
    SDL_memcpy(buffer, hidden->mic, (size_t)bytes);
    hidden->mic_bytes = 0;
    return bytes;
}

static void PS5AUDIO_FlushRecording(SDL_AudioDevice *device)
{
    device->hidden->mic_bytes = 0;
}

#define PS5AUDIO_FORMAT_S16_8CH_STD 6

static bool PS5AUDIO_OpenDevice(SDL_AudioDevice *device)
{
    device->hidden = (struct SDL_PrivateAudioData *)SDL_calloc(1, sizeof(*device->hidden));
    if (!device->hidden) {
        return false;
    }
    device->hidden->port = -1;

    if (device->recording) {
        device->spec.format = SDL_AUDIO_S16LE;
        device->spec.channels = 1;
        device->spec.freq = PS5MIC_RATE;
        device->sample_frames = PS5MIC_FRAMES;
        SDL_UpdatedAudioDeviceFormat(device);
        device->hidden->port = PS5AUDIO_OpenMicPort(true);
        if (device->hidden->port < 0) {
            return SDL_SetError("sceAudioInOpen failed: 0x%08x", (unsigned)device->hidden->port);
        }
        return true;
    }

    const int init = sceAudioOutInit();
    if (init < 0 && init != SDL_PS5_AUDIO_ALREADY_INITIALISED) {
        return SDL_SetError("sceAudioOutInit failed: 0x%08x", (unsigned)init);
    }

    device->spec.format = SDL_AUDIO_S16LE;
    // Surround as OpenJam does it: the 8-channel "standard" layout takes SDL's order (FL FR FC LFE BL BR SL SR)
    // and the console folds it down to what the TV or receiver has.
    device->spec.channels = 8;
    device->spec.freq = PS5AUDIO_RATE;
    device->sample_frames = PS5AUDIO_GRAIN;
    SDL_UpdatedAudioDeviceFormat(device);

    int port = sceAudioOutOpen(0xff, 0, 0, PS5AUDIO_GRAIN, PS5AUDIO_RATE, PS5AUDIO_FORMAT_S16_8CH_STD);
    if (port < 0) {
        fprintf(stderr, "boot: audio 7.1 refused 0x%08x, using stereo\n", (unsigned)port);
        device->spec.channels = 2;
        SDL_UpdatedAudioDeviceFormat(device);
        port = sceAudioOutOpen(0xff, 0, 0, PS5AUDIO_GRAIN, PS5AUDIO_RATE, SDL_PS5_AUDIO_FORMAT_S16_STEREO);
    }
    fprintf(stderr, "boot: audio open 0x%08x, %d channels\n", (unsigned)port, device->spec.channels);
    if (port < 0) {
        return SDL_SetError("sceAudioOutOpen failed: 0x%08x", (unsigned)port);
    }
    device->hidden->port = port;

    const int mixlen = device->buffer_size * PS5AUDIO_BUFFERS;
    device->hidden->rawbuf = (Uint8 *)SDL_aligned_alloc(64, mixlen);
    if (!device->hidden->rawbuf) {
        return false;
    }
    SDL_memset(device->hidden->rawbuf, 0, mixlen);
    for (int i = 0; i < PS5AUDIO_BUFFERS; ++i) {
        device->hidden->mixbufs[i] = &device->hidden->rawbuf[i * device->buffer_size];
    }
    return true;
}

static bool PS5AUDIO_PlayDevice(SDL_AudioDevice *device, const Uint8 *buffer, int buffer_size)
{
    // Blocks for one grain.
    if (sceAudioOutOutput(device->hidden->port, buffer) < 0) {
        // An output that stops taking grains must not spin the audio thread.
        SDL_Delay(5);
    }
    return true;
}

static bool PS5AUDIO_WaitDevice(SDL_AudioDevice *device)
{
    // PlayDevice already waits for the port.
    return true;
}

static Uint8 *PS5AUDIO_GetDeviceBuf(SDL_AudioDevice *device, int *buffer_size)
{
    Uint8 *result = device->hidden->mixbufs[device->hidden->next_buffer];
    device->hidden->next_buffer = (device->hidden->next_buffer + 1) % PS5AUDIO_BUFFERS;
    return result;
}

static void PS5AUDIO_CloseDevice(SDL_AudioDevice *device)
{
    if (device->hidden) {
        if (device->recording) {
            if (device->hidden->port >= 0) {
                (void)sceAudioInClose(device->hidden->port);
            }
        } else if (device->hidden->port >= 0) {
            (void)sceAudioOutOutput(device->hidden->port, NULL); // drain the queued grain
            (void)sceAudioOutClose(device->hidden->port);
        }
        SDL_aligned_free(device->hidden->rawbuf);
        SDL_free(device->hidden);
        device->hidden = NULL;
    }
}

static void PS5AUDIO_ThreadInit(SDL_AudioDevice *device)
{
    SDL_SetCurrentThreadPriority(device->recording ? SDL_THREAD_PRIORITY_HIGH : SDL_THREAD_PRIORITY_TIME_CRITICAL);
}

static bool PS5AUDIO_Init(SDL_AudioDriverImpl *impl)
{
    impl->OpenDevice = PS5AUDIO_OpenDevice;
    impl->PlayDevice = PS5AUDIO_PlayDevice;
    impl->WaitDevice = PS5AUDIO_WaitDevice;
    impl->GetDeviceBuf = PS5AUDIO_GetDeviceBuf;
    impl->CloseDevice = PS5AUDIO_CloseDevice;
    impl->ThreadInit = PS5AUDIO_ThreadInit;
    impl->OnlyHasDefaultPlaybackDevice = true;
    impl->WaitRecordingDevice = PS5AUDIO_WaitRecordingDevice;
    impl->RecordDevice = PS5AUDIO_RecordDevice;
    impl->FlushRecording = PS5AUDIO_FlushRecording;
    impl->HasRecordingSupport = true;
    impl->OnlyHasDefaultRecordingDevice = true;
    return true;
}

AudioBootStrap PS5AUDIO_bootstrap = {
    "ps5", "PlayStation 5 audio output", PS5AUDIO_Init, false, false
};

#endif // SDL_AUDIO_DRIVER_PS5
